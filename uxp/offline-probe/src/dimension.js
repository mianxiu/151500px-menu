// 2D / 3D-XYZ native vector + editable text dimension annotation reader and writer.
const XMP_MARKER = 'https://15100px.menu/ns/dimension/1.0/';

module.exports = function createDimensionTools(ps, session, captureSelection, options = {}) {
  let snapshot = null;
  let revisionSeq = 0;

  const batch = commands => ps.action.batchPlay(commands, {});
  const px = value => ({ _unit: 'pixelsUnit', _value: value });
  const pt = value => ({ _unit: 'pointsUnit', _value: value });
  const pct = value => ({ _unit: 'percentUnit', _value: value });
  const choice = (type, value) => ({ _enum: type, _value: value });
  const rgb = c => ({ _obj: 'RGBColor', red: c[0], grain: c[1], blue: c[2] });
  const silent = { dialogOptions: 'silent' };

  async function historyID(docId) {
    try {
      const [res] = await batch([{
        _obj: 'get',
        _target: [{ _ref: 'property', _property: 'ID' }, { _ref: 'historyState', _enum: 'ordinal', _value: 'targetEnum' }],
        _options: { dialogOptions: 'dontDisplay' }
      }]);
      return Number.isSafeInteger(res?.ID) ? res.ID : null;
    } catch (_) {
      return null;
    }
  }

  async function readLayerXmp(docId, layerId) {
    try {
      const [res] = await batch([{
        _obj: 'get',
        _target: [
          { _ref: 'property', _property: 'XMPMetadataAsUTF8' },
          { _ref: 'layer', _id: layerId },
          { _ref: 'document', _id: docId }
        ],
        _options: { dialogOptions: 'dontDisplay' }
      }]);
      const xmp = res?.XMPMetadataAsUTF8;
      return typeof xmp === 'string' && xmp.includes(XMP_MARKER) ? xmp : '';
    } catch (_) {
      return '';
    }
  }

  function collectGroupNames(doc) {
    const names = [];
    const seen = new Set();
    const kGroup = ps.constants.LayerKind.GROUP;
    let visited = 0;
    const walk = list => {
      if (!list || visited >= 512) return;
      for (let i = 0; i < list.length && visited < 512; i++) {
        visited++;
        const l = list[i];
        if (l.kind === kGroup) {
          const nm = typeof l.name === 'string' ? l.name.trim() : '';
          if (nm && !seen.has(nm)) { seen.add(nm); names.push(nm); }
          if (l.layers && l.layers.length) walk(l.layers);
        }
      }
    };
    try { walk(doc.layers); } catch (_) {}
    return names;
  }

  function deduplicateGroupName(desired, existingNames) {
    const base = String(desired || '尺寸标注').trim() || '尺寸标注';
    const used = new Set(existingNames || []);
    if (!used.has(base)) return base;
    for (let n = 2; n <= 999; n++) {
      const cand = `${base} #${n}`;
      if (!used.has(cand)) return cand;
    }
    return `${base} #${Date.now().toString(16).slice(-4)}`;
  }

  function findGroupById(list, targetId) {
    if (!list || !targetId) return null;
    for (let i = 0; i < list.length; i++) {
      const l = list[i];
      if (l.id === targetId) return l;
      if (l.layers && l.layers.length) {
        const nested = findGroupById(l.layers, targetId);
        if (nested) return nested;
      }
    }
    return null;
  }

  async function findAllDimensionGroups(doc) {
    const groups = [];
    const kGroup = ps.constants.LayerKind.GROUP;
    let groupChecks = 0;
    let totalChecks = 0;
    const walk = async list => {
      if (!list || groupChecks >= 64 || totalChecks >= 256) return;
      const arr = Array.from(list);
      for (let i = 0; i < arr.length && groupChecks < 64 && totalChecks < 256; i++) {
        const l = arr[i];
        if (l.kind !== kGroup) continue;
        groupChecks++;
        totalChecks++;
        const candName = typeof l.name === 'string' && l.name.trim() ? l.name.trim() : '尺寸标注';
        let foundXmp = await readLayerXmp(doc.id, l.id);
        const children = l.layers ? Array.from(l.layers) : [];
        if (!foundXmp) {
          const limit = Math.min(children.length, 32);
          for (let c = 0; c < limit && totalChecks < 256; c++) {
            if (children[c].kind === kGroup) continue;
            totalChecks++;
            const childXmp = await readLayerXmp(doc.id, children[c].id);
            if (childXmp) { foundXmp = childXmp; break; }
          }
        }
        if (foundXmp) {
          groups.push({ id: l.id, name: candName, xmp: foundXmp });
        } else if (children.length) {
          await walk(children);
        }
      }
    };
    try { await walk(doc.layers); } catch (_) {}
    return groups;
  }

  async function findExistingGroup(doc, existingGroups) {
    const active = doc.activeLayers && doc.activeLayers.length ? doc.activeLayers[0] : null;
    if (!active) return { groupId: 0, groupName: '', xmp: '' };
    const byId = new Map((existingGroups || []).map(g => [g.id, g]));
    const kGroup = ps.constants.LayerKind.GROUP;
    let cur = active;
    while (cur) {
      if (cur.kind === kGroup && byId.has(cur.id)) {
        const hit = byId.get(cur.id);
        return { groupId: hit.id, groupName: hit.name, xmp: hit.xmp };
      }
      cur = cur.parent;
    }
    let candidate = active.kind === kGroup ? active : active.parent;
    while (candidate && candidate.kind !== kGroup) candidate = candidate.parent;
    if (!candidate) {
      const own = await readLayerXmp(doc.id, active.id);
      return own ? { groupId: 0, groupName: '', xmp: own } : { groupId: 0, groupName: '', xmp: '' };
    }
    const candName = typeof candidate.name === 'string' ? candidate.name.trim() : '';
    const groupXmp = await readLayerXmp(doc.id, candidate.id);
    if (groupXmp) return { groupId: candidate.id, groupName: candName, xmp: groupXmp };
    const children = candidate.layers ? Array.from(candidate.layers) : [];
    const limit = Math.min(children.length, 64);
    for (let i = 0; i < limit; i++) {
      if (children[i].kind === kGroup) continue;
      const childXmp = await readLayerXmp(doc.id, children[i].id);
      if (childXmp) return { groupId: candidate.id, groupName: candName, xmp: childXmp };
    }
    return { groupId: 0, groupName: '', xmp: '' };
  }

  async function safeTarget() {
    if (!ps.app.documents.length) throw Error('请先在 Photoshop 中打开文档');
    const doc = ps.app.activeDocument;
    if (!doc.activeLayers || !doc.activeLayers.length) {
      return { session, document_id: doc.id, active_layer_id: null, layer_ids: [] };
    }
    return captureSelection();
  }

  function sameTarget(a, b) {
    return !!a && !!b && a.session === b.session && a.document_id === b.document_id &&
      a.active_layer_id === b.active_layer_id &&
      Array.isArray(a.layer_ids) && Array.isArray(b.layer_ids) &&
      a.layer_ids.join(',') === b.layer_ids.join(',');
  }

  async function inspect() {
    if (!ps.app.documents.length) throw Error('请先在 Photoshop 中打开文档');
    const doc = ps.app.activeDocument;
    const target = await safeTarget();
    const w = doc.width, h = doc.height, res = doc.resolution;
    if (![w, h, res].every(v => Number.isFinite(v) && v > 0)) {
      throw Error('当前文档尺寸或分辨率无效');
    }
    const hist = await historyID(doc.id);
    const existingGroups = await findAllDimensionGroups(doc);
    const { groupId, groupName: existingGroupName, xmp } = await findExistingGroup(doc, existingGroups);
    const existingGroupIds = new Set(existingGroups.map(g => g.id));
    if (groupId > 0) existingGroupIds.add(groupId);
    const existingGroupNames = collectGroupNames(doc);
    const revision = `${session}:dim:${++revisionSeq}`;
    const hasImaging = typeof ps.imaging?.getPixels === 'function';
    const hasSaveProof = typeof options.saveProof === 'function' &&
      doc.mode === ps.constants.DocumentMode.RGB &&
      (doc.bitsPerChannel === ps.constants.BitsPerChannelType.EIGHT ||
       doc.bitsPerChannel === ps.constants.BitsPerChannelType.SIXTEEN);
    const canvasRefAvailable = hasImaging || hasSaveProof;
    snapshot = {
      revision,
      target,
      history: hist,
      document: [w, h, res],
      existingGroupId: groupId,
      existingGroupIds,
      time: Date.now()
    };
    return {
      revision,
      target,
      document: [w, h, res],
      canvas_history: hist,
      canvas_reference_available: canvasRefAvailable,
      existing_group_id: groupId,
      existing_group_name: existingGroupName,
      existing_group_names: existingGroupNames,
      existing_groups: existingGroups,
      xmp
    };
  }

  async function canvas(request, writePixels) {
    const saved = snapshot;
    const expected = request.dimension_canvas;
    if (!saved || !expected || expected.revision !== saved.revision ||
        !Number.isSafeInteger(expected.history) || !sameTarget(saved.target, request.target)) {
      return { stale: true };
    }
    const excludeGroupId = Number.isSafeInteger(expected.exclude_group_id) && expected.exclude_group_id > 0
      ? expected.exclude_group_id : 0;
    if (excludeGroupId > 0 && !(saved.existingGroupIds && saved.existingGroupIds.has(excludeGroupId))) {
      return { stale: true };
    }
    const current = async () => sameTarget(await safeTarget(), saved.target) &&
      await historyID(saved.target.document_id) === expected.history;
    if (!await current()) return { stale: true };
    const doc = ps.app.activeDocument;
    const w = doc.width, h = doc.height;
    if (![w, h].every(n => Number.isSafeInteger(n) && n > 0)) throw Error('画布尺寸无效');
    const frame = {
      frame_id: request.id,
      document_id: doc.id,
      layer_id: saved.target.active_layer_id,
      source_width: w,
      source_height: h,
      history: expected.history
    };
    async function withOptionalHiddenGroup(context, fn) {
      if (excludeGroupId <= 0) return fn(false);
      const targetGroup = findGroupById(doc.layers, excludeGroupId);
      if (!targetGroup || targetGroup.kind !== ps.constants.LayerKind.GROUP || !targetGroup.visible) {
        return fn(false);
      }
      const history = await context.hostControl.suspendHistory({
        documentID: doc.id,
        name: '读取标注参考画布'
      });
      try {
        try {
          await batch([{
            _obj: 'hide',
            _target: [{ _ref: 'layer', _id: excludeGroupId }],
            _options: silent
          }]);
        } catch (_) {
          // If locked ancestor/group blocks hide in some PS builds, temporarily unlock inside suspendHistory
          await unlockAncestorChain(doc.id, targetGroup);
          await batch([{
            _obj: 'hide',
            _target: [{ _ref: 'layer', _id: excludeGroupId }],
            _options: silent
          }]);
        }
        return await fn(true);
      } finally {
        try {
          await batch([{
            _obj: 'show',
            _target: [{ _ref: 'layer', _id: excludeGroupId }],
            _options: silent
          }]);
        } catch (_) {}
        await context.hostControl.resumeHistory(history, false);
      }
    }
    if (typeof ps.imaging?.getPixels !== 'function') {
      if (typeof options.saveProof !== 'function') return { unavailable: true };
      return ps.core.executeAsModal(async context => {
        if (!await current()) return { stale: true };
        await withOptionalHiddenGroup(context, async () => {
          await options.saveProof(request, doc);
        });
        if (!await current()) return { stale: true };
        return { ...frame, width: w, height: h, encoding: 'png', restored: true };
      }, { commandName: '读取标注参考画布', timeOut: 0 });
    }
    const scale = Math.min(1, 1024 / Math.max(w, h));
    const width = Math.max(1, Math.round(w * scale));
    const height = Math.max(1, Math.round(h * scale));
    return ps.core.executeAsModal(async context => {
      if (!await current()) return { stale: true };
      const captured = await withOptionalHiddenGroup(context, async hiddenActive => {
        const opts = {
          documentID: doc.id,
          sourceBounds: { left: 0, top: 0, right: w, bottom: h },
          targetSize: { width, height },
          componentSize: 8,
          colorSpace: 'RGB',
          colorProfile: 'sRGB IEC61966-2.1',
          applyAlpha: false
        };
        if (!hiddenActive) opts.historyStateID = expected.history;
        const image = await ps.imaging.getPixels(opts);
        try {
          const data = image.imageData, b = image.sourceBounds, level = image.level ?? 0;
          if (!Number.isInteger(level) || level < 0 || level > 30 || !data || data.componentSize !== 8 ||
              ![3, 4].includes(data.components) || ![data.width, data.height].every(n => Number.isSafeInteger(n) && n >= 0 && n <= 1024)) {
            throw Error('原画布像素格式无效');
          }
          const rgba = new Uint8Array(width * height * 4);
          if (data.width && data.height) {
            const raw = await data.getData({ chunky: true }), step = 2 ** level;
            if (raw.length !== data.width * data.height * data.components || !b ||
                ![b.left, b.top, b.right, b.bottom].every(Number.isFinite)) {
              throw Error('原画布像素数据不完整');
            }
            const ox = Math.max(0, Math.min(width - data.width, Math.round((b.left / step) * width / (w / step))));
            const oy = Math.max(0, Math.min(height - data.height, Math.round((b.top / step) * height / (h / step))));
            const comp = data.components;
            for (let y = 0; y < data.height; y++) {
              for (let x = 0; x < data.width; x++) {
                const s = (y * data.width + x) * comp;
                const d = ((oy + y) * width + (ox + x)) * 4;
                rgba[d] = raw[s];
                rgba[d + 1] = raw[s + 1];
                rgba[d + 2] = raw[s + 2];
                rgba[d + 3] = comp === 4 ? raw[s + 3] : 255;
              }
            }
          }
          await writePixels(rgba);
          return { ...frame, width, height, encoding: 'rgba' };
        } finally {
          image?.imageData?.dispose?.();
        }
      });
      if (!await current()) return { stale: true };
      return captured;
    }, { commandName: '读取标注参考画布', timeOut: 0 });
  }

  function makePathPoint(doc, x, y) {
    const toPt = 72 / (doc.resolution || 72);
    const hx = pt(x * toPt), vy = pt(y * toPt);
    return {
      _obj: 'pathPoint',
      anchor: { _obj: 'paint', horizontal: hx, vertical: vy },
      forward: { _obj: 'paint', horizontal: hx, vertical: vy },
      backward: { _obj: 'paint', horizontal: hx, vertical: vy },
      smooth: false
    };
  }

  function makeSubpath(doc, points, closed) {
    return {
      _obj: 'subpathListKey',
      closedSubpath: !!closed,
      points: points.map(p => makePathPoint(doc, p[0], p[1]))
    };
  }

  async function setWorkPath(subpaths) {
    const [res] = await batch([{
      _obj: 'set',
      _target: [{ _ref: 'path', _property: 'workPath' }],
      to: [{
        _obj: 'pathComponent',
        shapeOperation: choice('shapeOperation', 'add'),
        subpathListKey: subpaths
      }],
      _options: silent
    }]);
    if (res?.message) throw Error(`矢量路径失败: ${res.message}`);
  }

  async function createStrokedShapeLayer(doc, name, segments, color, strokeWidth, lineStyle = 'solid') {
    const subpaths = segments.map(seg => makeSubpath(doc, [seg[0], seg[1]], false));
    const dashPattern = lineStyle === 'dashed'
      ? [4, 2.5].map(_value => ({ _unit: 'noneUnit', _value }))
      : lineStyle === 'dashdot'
        ? [6, 2.2, 1.2, 2.2].map(_value => ({ _unit: 'noneUnit', _value }))
        : [];
    await setWorkPath(subpaths);
    const [made] = await batch([{
      _obj: 'make',
      _target: [{ _ref: 'contentLayer' }],
      using: {
        _obj: 'contentLayer',
        name,
        type: { _obj: 'solidColorLayer', color: rgb(color) },
        strokeStyle: {
          _obj: 'strokeStyle',
          strokeStyleVersion: 2,
          strokeEnabled: true,
          fillEnabled: false,
          strokeStyleLineWidth: px(strokeWidth),
          strokeStyleLineDashOffset: pt(0),
          strokeStyleMiterLimit: 100,
          strokeStyleLineCapType: choice('strokeStyleLineCapType', 'strokeStyleButtCap'),
          strokeStyleLineJoinType: choice('strokeStyleLineJoinType', 'strokeStyleMiterJoin'),
          strokeStyleLineAlignment: choice('strokeStyleLineAlignment', 'strokeStyleAlignCenter'),
          strokeStyleScaleLock: false,
          strokeStyleStrokeAdjust: true,
          strokeStyleLineDashSet: dashPattern,
          strokeStyleBlendMode: choice('blendMode', 'normal'),
          strokeStyleOpacity: pct(100),
          strokeStyleContent: { _obj: 'solidColorLayer', color: rgb(color) },
          strokeStyleResolution: doc.resolution || 72
        }
      },
      _options: silent
    }]);
    if (made?.message) throw Error(`矢量线层失败: ${made.message}`);
    const id = Number.isSafeInteger(made?.layerID) && made.layerID > 0
      ? made.layerID : (doc.activeLayers?.[0]?.id ?? 0);
    if (!Number.isSafeInteger(id) || id <= 0) {
      throw Error(`矢量线层ID无效: ${JSON.stringify(made).slice(0, 120)}`);
    }
    return id;
  }

  async function createFilledShapeLayer(doc, name, polygons, color, strokeColor = null, strokeWidth = 1) {
    const subpaths = polygons.map(poly => makeSubpath(doc, poly, true));
    const hasStroke = Array.isArray(strokeColor) && strokeColor.length === 3;
    await setWorkPath(subpaths);
    const [made] = await batch([{
      _obj: 'make',
      _target: [{ _ref: 'contentLayer' }],
      using: {
        _obj: 'contentLayer',
        name,
        type: { _obj: 'solidColorLayer', color: rgb(color) },
        strokeStyle: {
          _obj: 'strokeStyle',
          strokeStyleVersion: 2,
          strokeEnabled: hasStroke,
          fillEnabled: true,
          strokeStyleLineWidth: px(hasStroke ? Math.max(1, strokeWidth) : 1),
          strokeStyleLineDashOffset: pt(0),
          strokeStyleMiterLimit: 100,
          strokeStyleLineCapType: choice('strokeStyleLineCapType', 'strokeStyleButtCap'),
          strokeStyleLineJoinType: choice('strokeStyleLineJoinType', 'strokeStyleMiterJoin'),
          strokeStyleLineAlignment: choice('strokeStyleLineAlignment', 'strokeStyleAlignCenter'),
          strokeStyleScaleLock: false,
          strokeStyleStrokeAdjust: hasStroke,
          strokeStyleLineDashSet: [],
          strokeStyleBlendMode: choice('blendMode', 'normal'),
          strokeStyleOpacity: pct(100),
          strokeStyleContent: { _obj: 'solidColorLayer', color: rgb(hasStroke ? strokeColor : color) },
          strokeStyleResolution: doc.resolution || 72
        }
      },
      _options: silent
    }]);
    if (made?.message) throw Error(`矢量箭头层失败: ${made.message}`);
    const id = Number.isSafeInteger(made?.layerID) && made.layerID > 0
      ? made.layerID : (doc.activeLayers?.[0]?.id ?? 0);
    if (!Number.isSafeInteger(id) || id <= 0) {
      throw Error(`矢量箭头层ID无效: ${JSON.stringify(made).slice(0, 120)}`);
    }
    return id;
  }

  async function createTextLayer(doc, item) {
    const text = String(item.text);
    const fontPx = Math.max(4, item.font_pt * doc.resolution / 72);
    const character = {
      _obj: 'textStyle',
      fontPostScriptName: 'MicrosoftYaHei',
      fontName: 'Microsoft YaHei',
      fontStyleName: 'Regular',
      fontScript: 25,
      fontTechnology: 1,
      fontAvailable: true,
      horizontalScale: 100,
      verticalScale: 100,
      syntheticBold: !!item.text_bold,
      syntheticItalic: false,
      autoLeading: true,
      tracking: 0,
      baselineShift: px(0),
      impliedBaselineShift: px(0),
      characterRotation: 0,
      autoKern: choice('autoKern', 'metricsKern'),
      fontCaps: choice('fontCaps', 'normal'),
      baseline: choice('baseline', 'normal'),
      strikethrough: choice('strikethrough', 'strikethroughOff'),
      underline: choice('underline', 'underlineOff'),
      ligature: true,
      color: rgb(item.text_color || item.color),
      fill: true,
      stroke: false,
      styleSheetHasParent: true,
      size: px(fontPx),
      impliedFontSize: px(fontPx)
    };
    const paragraph = {
      _obj: 'paragraphStyle',
      styleSheetHasParent: true,
      align: choice('alignmentType', 'center'),
      firstLineIndent: px(0),
      impliedFirstLineIndent: px(0),
      startIndent: px(0),
      impliedStartIndent: px(0),
      endIndent: px(0),
      impliedEndIndent: px(0),
      spaceBefore: px(0),
      impliedSpaceBefore: px(0),
      spaceAfter: px(0),
      impliedSpaceAfter: px(0),
      autoLeadingPercentage: 1.2,
      directionType: choice('directionType', 'dirLeftToRight'),
      hyphenate: false
    };
    const rad = (item.text_angle || 0) * Math.PI / 180;
    const hasMatrix = Array.isArray(item.text_matrix) && item.text_matrix.length === 4 &&
      item.text_matrix.every(v => Number.isFinite(v));
    const xx = hasMatrix ? item.text_matrix[0] : Math.cos(rad);
    const xy = hasMatrix ? item.text_matrix[1] : Math.sin(rad);
    const yx = hasMatrix ? item.text_matrix[2] : -Math.sin(rad);
    const yy = hasMatrix ? item.text_matrix[3] : Math.cos(rad);
    const isNonIdentity = Math.abs(xx - 1) > 1e-3 || Math.abs(xy) > 1e-3 ||
      Math.abs(yx) > 1e-3 || Math.abs(yy - 1) > 1e-3;
    // Offset click point along text local +Y ("down") vector so baseline centers vertically around text_pos
    const halfAscent = fontPx * 0.36;
    const cx = item.text_pos[0] + yx * halfAscent;
    const cy = item.text_pos[1] + yy * halfAscent;
    const shape = {
      _obj: 'textShape',
      char: choice('char', 'paint'),
      orientation: choice('orientation', 'horizontal'),
      transform: { _obj: 'transform', xx: 1, xy: 0, yx: 0, yy: 1, tx: 0, ty: 0 },
      rowCount: 1,
      columnCount: 1,
      rowMajorOrder: true,
      rowGutter: px(0),
      columnGutter: px(0),
      spacing: px(0),
      frameBaselineAlignment: choice('frameBaselineAlignment', 'alignByAscent'),
      firstBaselineMinimum: px(0),
      base: { _obj: 'paint', horizontal: 0, vertical: 0 }
    };
    const using = {
      _obj: 'textLayer',
      textKey: text,
      textStyleRange: [{ _obj: 'textStyleRange', from: 0, to: text.length + 1, textStyle: character }],
      paragraphStyleRange: [{ _obj: 'paragraphStyleRange', from: 0, to: text.length + 1, paragraphStyle: paragraph }],
      orientation: shape.orientation,
      antiAlias: choice('antiAliasType', 'antiAliasSharp'),
      textGridding: choice('textGridding', 'none'),
      textShape: [shape],
      kerningRange: [],
      warp: {
        _obj: 'warp',
        warpStyle: choice('warpStyle', 'warpNone'),
        warpValue: 0,
        warpPerspective: 0,
        warpPerspectiveOther: 0,
        warpRotate: shape.orientation
      },
      textClickPoint: {
        _obj: 'paint',
        horizontal: pct(cx * 100 / doc.width),
        vertical: pct(cy * 100 / doc.height)
      }
    };
    if (isNonIdentity) {
      using.transform = { _obj: 'transform', xx, xy, yx, yy, tx: 0, ty: 0 };
    }
    const [made] = await batch([{
      _obj: 'make',
      _target: [{ _ref: 'textLayer' }],
      using,
      _options: { dialogOptions: 'silent' }
    }]);
    if (!Number.isSafeInteger(made?.layerID) || made.layerID <= 0) {
      throw Error('标注文字图层创建失败');
    }
    return made.layerID;
  }

  async function selectLayerIds(ids) {
    if (!ids.length) return;
    await batch([{
      _obj: 'select',
      _target: [{ _ref: 'layer', _id: ids[0] }],
      makeVisible: false,
      _options: { dialogOptions: 'dontDisplay' }
    }]);
    for (let i = 1; i < ids.length; i++) {
      await batch([{
        _obj: 'select',
        _target: [{ _ref: 'layer', _id: ids[i] }],
        selectionModifier: choice('selectionModifierType', 'addToSelection'),
        makeVisible: false,
        _options: { dialogOptions: 'dontDisplay' }
      }]);
    }
  }

  function findTopLevelGroupByName(doc, name) {
    if (!doc || !name || !doc.layers) return null;
    const kGroup = ps.constants.LayerKind.GROUP;
    for (let i = 0; i < doc.layers.length; i++) {
      const l = doc.layers[i];
      if (l.kind === kGroup && l.name === name) return l;
    }
    return null;
  }

  async function getLayerLocking(docId, layerId) {
    if (!Number.isSafeInteger(layerId) || layerId <= 0) return null;
    try {
      const [res] = await batch([{
        _obj: 'get',
        _target: [
          { _ref: 'property', _property: 'layerLocking' },
          { _ref: 'layer', _id: layerId },
          { _ref: 'document', _id: docId }
        ],
        _options: { dialogOptions: 'dontDisplay' }
      }]);
      return res?.layerLocking && typeof res.layerLocking === 'object' ? res.layerLocking : null;
    } catch (_) {
      return null;
    }
  }

  function isLockingActive(lk) {
    return !!(lk && (lk.protectAll || lk.protectPosition || lk.protectComposite ||
      lk.protectTransparency || lk.protectArtboardAutonest));
  }

  function lockingToDescriptor(lk) {
    if (!lk || !isLockingActive(lk)) return { protectNone: true };
    if (lk.protectAll) return { protectAll: true };
    const out = {};
    if (lk.protectPosition) out.protectPosition = true;
    if (lk.protectComposite) out.protectComposite = true;
    if (lk.protectTransparency) out.protectTransparency = true;
    if (lk.protectArtboardAutonest) out.protectArtboardAutonest = true;
    return Object.keys(out).length ? out : { protectNone: true };
  }

  async function setLayerLocking(layerId, locking) {
    if (!Number.isSafeInteger(layerId) || layerId <= 0) return;
    await batch([{
      _obj: 'applyLocking',
      _target: [{ _ref: 'layer', _id: layerId }],
      layerLocking: { _obj: 'layerLocking', ...locking },
      _options: silent
    }]);
  }

  // Unlock a node and any locked ancestor groups top-down; returns saved states for optional restoration.
  async function unlockAncestorChain(docId, node) {
    const chain = [];
    let cur = node;
    while (cur && Number.isSafeInteger(cur.id) && cur.id > 0) {
      chain.push(cur);
      cur = cur.parent;
    }
    chain.reverse(); // Top-most ancestor first so child unlocks always succeed
    const savedLocks = [];
    for (const item of chain) {
      const lk = await getLayerLocking(docId, item.id);
      if (isLockingActive(lk)) {
        savedLocks.push({ id: item.id, locking: lk });
        await setLayerLocking(item.id, { protectNone: true });
      }
    }
    return savedLocks;
  }

  async function writeXmpWithVerify(docId, candidateIds, xmp) {
    const attempt = async layerId => {
      if (!Number.isSafeInteger(layerId) || layerId <= 0) return false;
      try {
        await selectLayerIds([layerId]);
        await batch([{
          _obj: 'set',
          _target: [
            { _ref: 'property', _property: 'XMPMetadataAsUTF8' },
            { _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }
          ],
          to: { _obj: 'layer', XMPMetadataAsUTF8: xmp },
          _options: silent
        }]);
        const back = await readLayerXmp(docId, layerId);
        return back.includes(XMP_MARKER);
      } catch (_) {
        return false;
      }
    };
    const seen = new Set();
    for (const id of candidateIds) {
      if (!id || seen.has(id)) continue;
      seen.add(id);
      if (await attempt(id)) return id;
    }
    return 0;
  }

  async function apply(request) {
    const saved = snapshot;
    const params = request.dimension;
    if (!saved || !params || params.revision !== saved.revision || !sameTarget(saved.target, request.target)) {
      throw Error('尺寸标注目标或会话已改变，请重新打开');
    }
    if (!Array.isArray(params.rendered) || !params.rendered.length) {
      throw Error('没有可写入的尺寸标注');
    }
    const requestedGroupName = String(params.group_name || '尺寸标注').trim() || '尺寸标注';
    const parentGroupName = typeof params.parent_group_name === 'string' ? params.parent_group_name.trim() : '';
    const lockGroup = params.lock_group !== false;
    const existingGroupId = Number.isSafeInteger(params.existing_group_id) && params.existing_group_id > 0
      ? params.existing_group_id : 0;
    if (existingGroupId > 0 && !(saved.existingGroupIds && saved.existingGroupIds.has(existingGroupId))) {
      throw Error('目标标注图层组身份不匹配，请重新读取');
    }

    return ps.core.executeAsModal(async context => {
      if (context.isCancelled || Date.now() > request.expires_at_ms) throw Error('尺寸标注操作已取消');
      const doc = ps.app.activeDocument;
      if (!doc || doc.id !== request.target.document_id || !sameTarget(await safeTarget(), request.target)) {
        throw Error('Photoshop 文档或选区已改变，未写入标注');
      }
      const groupName = existingGroupId > 0
        ? requestedGroupName
        : deduplicateGroupName(requestedGroupName, collectGroupNames(doc));
      const history = await context.hostControl.suspendHistory({
        documentID: doc.id,
        name: `尺寸标注 · ${groupName}`
      });
      let commit = false;
      try {
        let reuseGroup = null;
        if (existingGroupId > 0) {
          const found = findGroupById(doc.layers, existingGroupId);
          if (found && found.kind === ps.constants.LayerKind.GROUP) reuseGroup = found;
        }

        // Track any temporarily unlocked ancestor groups (e.g. SIZE if user locked it) to restore afterward.
        const restoreLocks = [];
        let targetParentGroup = null;
        let createdInsideParent = false;

        const oldChildIds = [];
        if (reuseGroup) {
          // Unlock reuseGroup and any locked parent groups (e.g. SIZE) before modifying children or XMP
          const unlocked = await unlockAncestorChain(doc.id, reuseGroup);
          for (const entry of unlocked) {
            if (entry.id !== reuseGroup.id) restoreLocks.push(entry);
          }
          const children = reuseGroup.layers ? Array.from(reuseGroup.layers) : [];
          for (const ch of children) {
            oldChildIds.push(ch.id);
            const chLock = await getLayerLocking(doc.id, ch.id);
            if (isLockingActive(chLock)) {
              await setLayerLocking(ch.id, { protectNone: true });
            }
          }
          // Select an existing child INSIDE reuseGroup so every newly created layer
          // lands directly inside reuseGroup natively (immune to itemIndex offsets).
          if (oldChildIds.length > 0) {
            await selectLayerIds([oldChildIds[0]]);
          } else {
            await selectLayerIds([reuseGroup.id]);
          }
        } else {
          if (parentGroupName) {
            targetParentGroup = findTopLevelGroupByName(doc, parentGroupName);
            if (targetParentGroup) {
              const unlocked = await unlockAncestorChain(doc.id, targetParentGroup);
              for (const entry of unlocked) restoreLocks.push(entry);
              if (targetParentGroup.layers && targetParentGroup.layers.length > 0) {
                const topChild = targetParentGroup.layers[0];
                const topChildLock = await getLayerLocking(doc.id, topChild.id);
                if (isLockingActive(topChildLock)) {
                  restoreLocks.push({ id: topChild.id, locking: topChildLock });
                  await setLayerLocking(topChild.id, { protectNone: true });
                }
                // Select top child inside existing SIZE group so new layers & subgroup land natively inside SIZE
                await selectLayerIds([topChild.id]);
                createdInsideParent = true;
              }
            }
          }
          if (!createdInsideParent) {
            // Deselect layers so new vector/text layers land cleanly at document root top
            // instead of nesting inside a top-level MAIN group (even if MAIN is expanded or locked).
            try {
              await batch([{
                _obj: 'selectNoLayers',
                _target: [{ _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }],
                _options: { dialogOptions: 'dontDisplay' }
              }]);
            } catch (_) {
              if (doc.layers.length > 0 && doc.layers[0].kind !== ps.constants.LayerKind.GROUP) {
                await selectLayerIds([doc.layers[0].id]);
              }
            }
          }
        }

        const createdIds = [];
        let firstTextId = 0;
        for (const item of params.rendered) {
          if (context.isCancelled || Date.now() > request.expires_at_ms) throw Error('尺寸标注操作已取消');
          const lineId = await createStrokedShapeLayer(
            doc,
            `${item.name} · 线`,
            item.stroke_segments,
            item.color,
            item.stroke_width,
            item.line_style || 'solid'
          );
          createdIds.push(lineId);
          if (Array.isArray(item.fill_polygons) && item.fill_polygons.length) {
            const arrowId = await createFilledShapeLayer(
              doc,
              `${item.name} · 箭头`,
              item.fill_polygons,
              item.color
            );
            createdIds.push(arrowId);
          }
          if (Array.isArray(item.badge_polygon) && item.badge_polygon.length >= 3 && Array.isArray(item.badge_fill)) {
            const badgeId = await createFilledShapeLayer(
              doc,
              `${item.name} · 底框`,
              [item.badge_polygon],
              item.badge_fill,
              item.badge_stroke || null,
              Math.max(1, item.stroke_width * 0.85)
            );
            createdIds.push(badgeId);
          }
          const textId = await createTextLayer(doc, item);
          if (!firstTextId) firstTextId = textId;
          createdIds.push(textId);
        }

        let groupId = 0;
        let resolvedParentId = 0;
        let resolvedParentName = '';
        if (reuseGroup) {
          if (oldChildIds.length === 0) {
            const placeInside = ps.constants.ElementPlacement.PLACEINSIDE;
            for (const cid of createdIds) {
              const node = findGroupById(doc.layers, cid);
              if (node && typeof node.move === 'function') {
                node.move(reuseGroup, placeInside);
              }
            }
          } else {
            await selectLayerIds(oldChildIds);
            await batch([{
              _obj: 'delete',
              _target: [{ _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }],
              _options: { dialogOptions: 'dontDisplay' }
            }]);
          }
          await batch([{
            _obj: 'set',
            _target: [{ _ref: 'layer', _id: reuseGroup.id }],
            to: { _obj: 'layer', name: groupName },
            _options: { dialogOptions: 'dontDisplay' }
          }]);
          const refreshed = findGroupById(doc.layers, reuseGroup.id);
          if (!refreshed || !refreshed.layers || refreshed.layers.length !== createdIds.length) {
            throw Error('原位更新标注图层组子层核验失败');
          }
          groupId = reuseGroup.id;
          if (refreshed.parent && refreshed.parent.kind === ps.constants.LayerKind.GROUP) {
            resolvedParentId = refreshed.parent.id;
            resolvedParentName = refreshed.parent.name || '';
          }
          await selectLayerIds([groupId]);
        } else {
          await selectLayerIds(createdIds);
          const [grouped] = await batch([{
            _obj: 'make',
            _target: [{ _ref: 'layerSection' }],
            from: { _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' },
            using: { _obj: 'layerSection', name: groupName },
            _options: { dialogOptions: 'dontDisplay' }
          }]);
          groupId = grouped?.layerID || (doc.activeLayers?.[0]?.id ?? 0);
          if (!Number.isSafeInteger(groupId) || groupId <= 0) {
            throw Error('标注图层组创建失败');
          }
          await batch([{
            _obj: 'set',
            _target: [{ _ref: 'layer', _id: groupId }],
            to: { _obj: 'layer', name: groupName },
            _options: { dialogOptions: 'dontDisplay' }
          }]);

          // Place newly created dimension group inside top-level SIZE group (151500px-py convention)
          if (parentGroupName) {
            if (createdInsideParent && targetParentGroup) {
              resolvedParentId = targetParentGroup.id;
              resolvedParentName = targetParentGroup.name;
            } else if (targetParentGroup) {
              const groupNode = findGroupById(doc.layers, groupId);
              if (groupNode && typeof groupNode.move === 'function') {
                groupNode.move(targetParentGroup, ps.constants.ElementPlacement.PLACEINSIDE);
              }
              const verifiedParent = findTopLevelGroupByName(doc, parentGroupName);
              if (!verifiedParent || !findGroupById(verifiedParent.layers, groupId)) {
                throw Error(`未能将标注组放入 ${parentGroupName} 组`);
              }
              resolvedParentId = verifiedParent.id;
              resolvedParentName = verifiedParent.name;
            } else {
              // No top-level SIZE group exists yet: wrap groupId directly inside a new top-level SIZE group
              await selectLayerIds([groupId]);
              const [parentMade] = await batch([{
                _obj: 'make',
                _target: [{ _ref: 'layerSection' }],
                from: { _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' },
                using: { _obj: 'layerSection', name: parentGroupName },
                _options: { dialogOptions: 'dontDisplay' }
              }]);
              resolvedParentId = parentMade?.layerID || (doc.activeLayers?.[0]?.id ?? 0);
              if (!Number.isSafeInteger(resolvedParentId) || resolvedParentId <= 0) {
                throw Error(`创建顶层 ${parentGroupName} 组失败`);
              }
              await batch([{
                _obj: 'set',
                _target: [{ _ref: 'layer', _id: resolvedParentId }],
                to: { _obj: 'layer', name: parentGroupName },
                _options: { dialogOptions: 'dontDisplay' }
              }]);
              resolvedParentName = parentGroupName;
            }
          }

          // Guarantee newly created top-level SIZE (or standalone dimension group) sits at document root
          // above any existing top-level group (such as MAIN) so 151500px-py always finds top-level SIZE.
          const topMostId = (parentGroupName && !createdInsideParent && !targetParentGroup)
            ? resolvedParentId
            : (!parentGroupName ? groupId : 0);
          if (topMostId > 0) {
            const topMostNode = findGroupById(doc.layers, topMostId);
            if (topMostNode && topMostNode.parent && doc.layers.length > 0 && topMostNode.id !== doc.layers[0].id &&
                typeof topMostNode.move === 'function') {
              topMostNode.move(doc.layers[0], ps.constants.ElementPlacement.PLACEBEFORE);
            }
          }
          if (parentGroupName && !findTopLevelGroupByName(doc, parentGroupName)) {
            throw Error(`未能将 ${parentGroupName} 组置于文档顶层`);
          }
        }

        // Write XMP while group is unlocked so Photoshop persists metadata cleanly
        const xmpLayerId = params.xmp
          ? await writeXmpWithVerify(doc.id, [groupId, firstTextId, createdIds[0]], params.xmp)
          : 0;

        // Auto-lock the generated dimension group (prevents accidental move/edit in Photoshop)
        let appliedLocked = false;
        if (lockGroup) {
          await setLayerLocking(groupId, { protectAll: true });
          const afterLock = await getLayerLocking(doc.id, groupId);
          appliedLocked = isLockingActive(afterLock);
        }

        // Restore any previously-locked ancestor group (bottom-up)
        for (let i = restoreLocks.length - 1; i >= 0; i--) {
          await setLayerLocking(restoreLocks[i].id, lockingToDescriptor(restoreLocks[i].locking));
        }

        await selectLayerIds([groupId]);

        commit = true;
        snapshot = null;
        return {
          verified: true,
          group_id: groupId,
          group_name: groupName,
          parent_group_id: resolvedParentId,
          parent_group_name: resolvedParentName,
          locked: appliedLocked,
          layer_ids: createdIds,
          count: params.rendered.length,
          xmp_layer_id: xmpLayerId,
          updated: !!reuseGroup
        };
      } finally {
        await context.hostControl.resumeHistory(history, commit);
      }
    }, { commandName: `尺寸标注 · ${requestedGroupName}`, timeOut: 0 });
  }

  return { inspect, canvas, apply };
};
