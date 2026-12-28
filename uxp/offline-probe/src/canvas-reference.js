// A session holds only an identity and visibility stamp. Pixels live in
// the backend, and only an unmodified original composite is ever reusable.
module.exports = function createCanvasReference(ps, options = {}) {
  const batch = commands => ps.action.batchPlay(commands, {});
  const silent = { dialogOptions: 'silent' };
  let lastFrame = null;

  // Read only the columns needed by the picker. Photoshop DOM collection
  // access (even .length and .kind) can require a separate host round trip.
  async function readLayerIndex(target) {
    const id = target.document_id, ref = { _ref: 'document', _id: id };
    const headers = await batch(['numberOfLayers', 'hasBackgroundLayer'].map(key => ({
      _obj: 'get', _target: [{ _ref: 'property', _property: key }, ref], _options: silent
    })));
    const count = headers[0]?.numberOfLayers, bg = headers[1]?.hasBackgroundLayer;
    if (!Number.isSafeInteger(count) || count < 0 || count > 16384 || typeof bg !== 'boolean') return null;
    const total = count + (bg ? 1 : 0);
    if (!total) return null;
    const [result] = await batch([{
      _obj: 'multiGet', _target: { _ref: [ref] },
      extendedReference: [['layerID','parentLayerID','itemIndex','layerSection','name','visible'],
        { _obj: 'layer', index: bg ? 0 : 1, count: total }],
      options: { failOnMissingProperty: false, failOnMissingElement: false }, _options: silent
    }]);
    if (!Array.isArray(result?.list) || result.list.length !== total) return null;
    const rows = result.list.slice().sort((a,b) => b.itemIndex - a.itemIndex);
    const layers = [], byId = new Map(), parents = [];
    for (let i = 0; i < total; i++) {
      const row = rows[i], part = row.layerSection?._value;
      if (row.itemIndex !== total - i) return null;
      if (part === 'layerSectionEnd') {
        if (!parents.length) return null;
        parents.pop();
        continue;
      }
      const parent = parents[parents.length - 1], group = part === 'layerSectionStart';
      if ((!group && part !== 'layerSectionContent') || !Number.isSafeInteger(row.layerID) ||
          row.layerID <= 0 || byId.has(row.layerID) || !Number.isSafeInteger(row.parentLayerID) ||
          (row.parentLayerID > 0 ? row.parentLayerID : 0) !== (parent?.id || 0) ||
          (group && typeof row.name !== 'string')) return null;
      const layer = { id: row.layerID, name: row.name, parent, layers: [],
        kind: group ? ps.constants.LayerKind.GROUP : null };
      byId.set(layer.id, layer);
      (parent ? parent.layers : layers).push(layer);
      if (group) parents.push(layer);
    }
    if (parents.length || target.layer_ids.some(key => !byId.has(key)) ||
        (target.active_layer_id !== null && !byId.has(target.active_layer_id))) return null;
    const visibility = rows.every(row => row.layerSection?._value === 'layerSectionEnd' || typeof row.visible === 'boolean')
      ? JSON.stringify(rows.map(row => [row.layerID, row.parentLayerID, row.visible])) : null;
    return { id, layers, visibility, activeLayers: target.active_layer_id === null ? [] : [byId.get(target.active_layer_id)] };
  }

  function sameTarget(a, b) {
    return !!a && !!b && a.session === b.session && a.document_id === b.document_id &&
      a.active_layer_id === b.active_layer_id &&
      Array.isArray(a.layer_ids) && Array.isArray(b.layer_ids) &&
      a.layer_ids.join(',') === b.layer_ids.join(',');
  }

  function pixelReader() {
    if (typeof ps.imaging?.getPixels === 'function') return ps.imaging;
    // Some 24.x builds exposed the pixel API under its prerelease name.
    // A version number alone does not guarantee that the module is present.
    try {
      if (typeof ps.imaging_beta?.getPixels === 'function') return ps.imaging_beta;
    } catch (_) {}
    return null;
  }

  function canSave(doc) {
    return typeof options.saveProof === 'function' && doc.mode === ps.constants.DocumentMode.RGB &&
      (doc.bitsPerChannel === ps.constants.BitsPerChannelType.EIGHT ||
       doc.bitsPerChannel === ps.constants.BitsPerChannelType.SIXTEEN);
  }

  async function read({ request, saved, expected, current, writePixels, excludeGroupId = 0,
                        withOptionalHiddenGroup = (_, fn) => fn(false), proofStamp, legacyProof }) {
    const started = Date.now(), metrics = {};
    if (!await current()) return { stale: true };
    const doc = ps.app.activeDocument;
    const w = doc.width, h = doc.height;
    if (![w, h].every(n => Number.isSafeInteger(n) && n > 0)) throw Error('画布尺寸无效');
    const frame = {
      canvas_metrics: metrics,
      frame_id: request.id,
      document_id: doc.id,
      layer_id: saved.target.active_layer_id,
      source_width: w,
      source_height: h,
      history: expected.history
    };
    const reader = pixelReader();
    const modern = request.dimension_receipt === true;
    const legacyText = !modern && !!request.text_canvas;
    // Just above a cache level Photoshop may have to render the entire
    // larger level. Use the exact power-of-two size within 3% of the cap.
    const longest = Math.max(w, h);
    let scale = legacyText && !reader ? 1 : Math.min(1, 1024 / longest);
    if (reader && modern && scale < 1) {
      const step = 2 ** Math.ceil(Math.log2(longest / 1024));
      if (longest / step >= 994 && w % step === 0 && h % step === 0) scale = 1 / step;
    }
    const width = Math.max(1, Math.round(w * scale));
    const height = Math.max(1, Math.round(h * scale));
    const canPng = () => legacyText ? legacyProof(doc) : canSave(doc);
    if (!reader && !canPng()) return { unavailable: true };
    async function pngReference(context) {
      const stamp = proofStamp && await proofStamp(doc);
      const result = await saveThumbnail(context);
      if (stamp && JSON.stringify(stamp) !== JSON.stringify(await proofStamp(doc))) return { stale: true };
      return result;
    }
    async function saveThumbnail(context) {
      metrics.prepare_ms = Date.now() - started;
      if (scale === 1) {
        await options.saveProof(request, doc);
        return { ...frame, width, height, encoding: 'png', restored: true };
      }
      // Older hosts encode the entire document for saveAs.png. Resize a
      // merged temporary document only, never the user's layered source.
      const inventory = () => Array.from(ps.app.documents, d => d.id);
      const before = inventory();
      if (context.isCancelled || !before.includes(doc.id) || ps.app.activeDocument.id !== doc.id)
        throw Error('参考画布的文档已改变');
      const copy = await doc.duplicate('Canvas-' + request.id, true);
      metrics.duplicate_ms = Date.now() - started - metrics.prepare_ms;
      const id = copy?.id;
      if (!Number.isSafeInteger(id) || id <= 0 || before.includes(id))
        throw Error('无法确认参考画布副本');
      const active = () => !context.isCancelled && ps.app.activeDocument.id === id && copy.id === id;
      try {
        if (!active() || copy.width !== w || copy.height !== h) throw Error('参考画布副本不匹配');
        await copy.resizeImage(width, height, copy.resolution, ps.constants.ResampleMethod.BICUBIC);
        metrics.resize_ms = Date.now() - started - metrics.prepare_ms - metrics.duplicate_ms;
        if (!active() || copy.width !== width || copy.height !== height) throw Error('参考图缩放失败');
        const encode = Date.now();
        await options.saveProof(request, copy);
        metrics.encode_ms = Date.now() - encode;
      } finally {
        if (copy.id === id && inventory().includes(id)) await copy.closeWithoutSaving();
      }
      const after = inventory();
      if (after.length !== before.length || !before.every(key => after.includes(key)) ||
          ps.app.activeDocument.id !== doc.id) throw Error('参考图读取后原文档未恢复');
      return { ...frame, width, height, encoding: 'png', restored: true };
    }
    return ps.core.executeAsModal(async context => {
      if (!await current()) return { stale: true };
      // Only a complete, current layer view may authorize reusing an image.
      // Photoshop can change visibility without adding a history state.
      let view = null;
      if (!excludeGroupId && modern && (request.text_canvas || saved.visibility)) {
        try {
          const index = await readLayerIndex(saved.target);
          if (index?.visibility && (request.text_canvas || index.visibility === saved.visibility))
            view = JSON.stringify([index.visibility, saved.document, doc.mode, doc.bitsPerChannel, doc.colorProfileName]);
        } catch (_) {}
        if (!await current()) return { stale: true };
      }
      const prior = lastFrame;
      if (view && prior && expected.reuse_frame_id === prior.id && prior.view === view && prior.width === width && prior.height === height &&
          prior.history === expected.history && sameTarget(prior.target, saved.target) &&
          Date.now() >= prior.time && Date.now() - prior.time < 20000 && !context.isCancelled) {
        return { ...frame, width, height, reuse_frame_id: prior.id, encoding: prior.encoding };
      }
      lastFrame = null;
      const captured = await withOptionalHiddenGroup(context, async () => {
        if (!reader) return pngReference(context);
        const opts = {
          documentID: doc.id,
          ...(legacyText ? { historyStateID: expected.history } : {}),
          sourceBounds: { left: 0, top: 0, right: w, bottom: h },
          targetSize: { width, height },
          componentSize: 8,
          colorSpace: 'RGB',
          colorProfile: 'sRGB IEC61966-2.1',
          applyAlpha: false
        };
        // The current composite is guarded inside this modal, on both sides
        // of the read. Do not ask Photoshop for a historical rendering.
        const sampling = Date.now();
        metrics.prepare_ms = sampling - started;
        metrics.beta = reader === ps.imaging ? 0 : 1;
        let image;
        try {
          image = await reader.getPixels(opts);
        } catch (error) {
          // Only a rejected, read-only prerelease call can fall through.
          // Stay inside the same visibility transaction and never retry output.
          if (!metrics.beta || context.isCancelled || !canPng() ||
              ps.app.activeDocument.id !== doc.id || (!excludeGroupId && !await current())) throw error;
          return pngReference(context);
        }
        try {
          const reading = Date.now();
          metrics.sample_ms = reading - sampling;
          const data = image.imageData, b = image.sourceBounds, level = image.level ?? 0;
          // UXP image properties are host getters. Avoid invoking them for
          // every single RGB pixel on an opaque document.
          const dw = data?.width, dh = data?.height, comp = data?.components;
          if (!Number.isInteger(level) || level < 0 || level > 30 || !data || data.componentSize !== 8 ||
              ![3, 4].includes(comp) || ![dw, dh].every(n => Number.isSafeInteger(n) && n >= 0 && n <= 1024) ||
              dw > width || dh > height) {
            throw Error('原画布像素格式无效');
          }
          let rgba;
          if (dw && dh) {
            const raw = await data.getData({ chunky: true }), step = 2 ** level;
            metrics.data_ms = Date.now() - reading;
            metrics.components = comp;
            metrics.level = level;
            if (raw.length !== dw * dh * comp || !b ||
                ![b.left, b.top, b.right, b.bottom].every(Number.isFinite)) {
              throw Error('原画布像素数据不完整');
            }
            if (b.left < 0 || b.top < 0 || b.right <= b.left || b.bottom <= b.top ||
                b.right > Math.ceil(w / step) || b.bottom > Math.ceil(h / step))
              throw Error('原画布像素边界无效');
            // Bounds are in the returned pyramid level, not source pixels.
            const ox = Math.min(width - 1, Math.round(b.left * step * width / w));
            const oy = Math.min(height - 1, Math.round(b.top * step * height / h));
            const cols = Math.max(1, Math.min(width, Math.round(b.right * step * width / w)) - ox);
            const rows = Math.max(1, Math.min(height, Math.round(b.bottom * step * height / h)) - oy);
            if (!excludeGroupId && !await current()) return { stale: true };
            // Only pass through a tightly packed full frame. An offset view
            // can share a backing buffer containing unrelated image data.
            if (modern && dw === width && dh === height && cols === width && rows === height &&
                raw instanceof Uint8Array && raw.byteOffset === 0 && raw.byteLength === raw.buffer.byteLength) {
              const encoding = comp === 3 ? 'rgb' : 'rgba';
              const output = Date.now();
              await writePixels(raw, encoding);
              metrics.output_ms = Date.now() - output;
              return { ...frame, width, height, encoding };
            }
            rgba = new Uint8Array(width * height * 4);
            for (let y = 0; y < rows; y++) {
              const sy = Math.floor(y * dh / rows);
              if (comp === 4 && cols === dw && typeof raw.subarray === 'function') {
                rgba.set(raw.subarray(sy * dw * 4, (sy + 1) * dw * 4), ((oy + y) * width + ox) * 4);
                continue;
              }
              for (let x = 0; x < cols; x++) {
                const s = (sy * dw + Math.floor(x * dw / cols)) * comp;
                const d = ((oy + y) * width + (ox + x)) * 4;
                rgba[d] = raw[s];
                rgba[d + 1] = raw[s + 1];
                rgba[d + 2] = raw[s + 2];
                rgba[d + 3] = comp === 4 ? raw[s + 3] : 255;
              }
            }
          }
          const output = Date.now();
          await writePixels(rgba || new Uint8Array(width * height * 4), 'rgba');
          metrics.output_ms = Date.now() - output;
          return { ...frame, width, height, encoding: 'rgba' };
        } finally {
          image?.imageData?.dispose?.();
        }
      });
      if (captured.stale || !await current()) return { stale: true };
      if (view && !context.isCancelled) {
        lastFrame = { id: request.id, target: saved.target, history: expected.history,
          encoding: captured.encoding, width, height, view, time: Date.now() };
        captured.reusable = true;
      }
      return captured;
    }, { commandName: excludeGroupId ? '读取标注参考画布' : '读取原画布', timeOut: 0 });
  }
  return { readLayerIndex, available: doc => !!pixelReader() || canSave(doc), read };
};
