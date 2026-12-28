// 2D / 3D-XYZ native vector + editable text dimension annotation reader and writer.
const XMP_MARKER = 'https://15100px.menu/ns/dimension/1.0/';

module.exports = function createDimensionTools(ps, session, captureSelection, options = {}) {
  let snapshot = null;
  const reference = options.canvasReference || require('./canvas-reference.js')(ps, options);
  const { readLayerIndex } = reference;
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

  function xmpCommand(docId, layerId) {
    return {
      _obj: 'get',
      _target: [
        { _ref: 'property', _property: 'XMPMetadataAsUTF8' },
        { _ref: 'layer', _id: layerId },
        { _ref: 'document', _id: docId }
      ],
      _options: { dialogOptions: 'dontDisplay' }
    };
  }

  function dimensionXmp(res) {
    const xmp = res?.XMPMetadataAsUTF8;
    return typeof xmp === 'string' && xmp.includes(XMP_MARKER) ? xmp : '';
  }

  async function readLayerXmp(docId, layerId) {
    try {
      const [res] = await batch([xmpCommand(docId, layerId)]);
      return dimensionXmp(res);
    } catch (_) {
      return '';
    }
  }


  // Scope the cache (including missing metadata) to this single observation.
  // Keep the original group/child search order, including child-only metadata.
  function metadataReader(docId, metrics) {
    const items = new Map();
    async function load(ids) {
      const missing = [...new Set(ids)].filter(id => !items.has(id));
      for (let i = 0; i < missing.length; i += 32) {
        if (ps.app.activeDocument?.id !== docId) throw Error('标注读取期间文档已切换');
        const keys = missing.slice(i, i + 32);
        let values;
        metrics.xmp_batches++;
        metrics.xmp_layers += keys.length;
        try {
          values = await ps.action.batchPlay(keys.map(id => xmpCommand(docId, id)), { continueOnError: true });
        } catch (_) {}
        if (!Array.isArray(values) || values.length !== keys.length) {
          // Some older hosts reject a mixed batch. No modifying command is repeated.
          for (const key of keys) items.set(key, await readLayerXmp(docId, key));
        } else keys.forEach((key, j) => items.set(key, dimensionXmp(values[j])));
      }
    }
    return { load, read: async id => {
      if (!items.has(id)) await load([id]);
      return items.get(id);
    }};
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

  const isSize = layer => typeof layer?.name === 'string' && layer.name.trim().toUpperCase() === 'SIZE';

  // SIZE is an organizer, never an implicit replacement target. Inspect its
  // subgroups first so unrelated folders cannot spend the metadata budget.
  async function findAllDimensionGroups(doc, metadata, indexed) {
    const groups = [], sizeProofs = new Map(), size = [], other = [];
    const kGroup = ps.constants.LayerKind.GROUP;
    let complete = true, visited = 0;
    const collect = (list, container = 0) => {
      for (const layer of Array.from(list || [])) {
        if (layer.kind !== kGroup) continue;
        if (!indexed && ++visited > 512) { complete = false; return; }
        const wrapper = isSize(layer);
        if (!wrapper) (container ? size : other).push({ layer, container });
        collect(layer.layers, wrapper ? layer.id : container);
      }
    };
    collect(doc.layers);
    const candidates = size.concat(other).slice(0, 64);
    if (size.length > candidates.length) complete = false;
    await metadata.load(candidates.map(({ layer }) => layer.id));
    const lookups = [];
    for (const entry of candidates) {
      entry.xmp = await metadata.read(entry.layer.id);
      if (!entry.container && entry.xmp) continue;
      entry.children = Array.from(entry.layer.layers || []);
      if (entry.xmp) continue;
      const leaves = (entry.container ? entry.children : entry.children.slice(0, 32)).filter(l => l.kind !== kGroup);
      entry.ids = leaves.slice(0, 256 - candidates.length - lookups.length).map(l => l.id);
      entry.truncated = entry.ids.length < leaves.length;
      lookups.push(...entry.ids);
    }
    await metadata.load(lookups);
    for (const { layer, container, children, ids, truncated, xmp: own } of candidates) {
      let owner = layer.id, xmp = own;
      if (!own) {
        for (const id of ids) {
          xmp = await metadata.read(id);
          if (xmp) { owner = id; break; }
        }
        if (container && !xmp && truncated) complete = false;
      }
      if (!xmp) continue;
      const name = String(layer.name || '').trim() || '尺寸标注';
      groups.push({ id: layer.id, name, xmp });
      if (container) {
        sizeProofs.set(layer.id, { container, owner, xmp, children: children.map(l => l.id),
          hasFolders: children.some(l => l.kind === kGroup) });
      }
    }
    const only = complete && sizeProofs.size === 1 ? groups.find(g => sizeProofs.has(g.id)) : null;
    const autoGroup = only && !sizeProofs.get(only.id).hasFolders ? only : null;
    return { groups, sizeProofs, autoGroup };
  }

  async function findExistingGroup(doc, existingGroups, metadata) {
    const active = doc.activeLayers && doc.activeLayers.length ? doc.activeLayers[0] : null;
    if (!active) return { groupId: 0, groupName: '', xmp: '' };
    const byId = new Map((existingGroups || []).map(g => [g.id, g]));
    const kGroup = ps.constants.LayerKind.GROUP;
    let cur = active;
    while (cur && (cur === active || cur.kind === kGroup)) {
      if (cur.kind === kGroup && byId.has(cur.id)) {
        const hit = byId.get(cur.id);
        return { groupId: hit.id, groupName: hit.name, xmp: hit.xmp };
      }
      cur = cur.parent;
    }
    const candidate = active.kind === kGroup ? active : active.parent;
    if (candidate?.kind === kGroup && isSize(candidate)) return { groupId: 0, groupName: '', xmp: '' };
    if (!candidate || candidate.kind !== kGroup) {
      const own = await metadata.read(active.id);
      return own ? { groupId: 0, groupName: '', xmp: own } : { groupId: 0, groupName: '', xmp: '' };
    }
    const candName = typeof candidate.name === 'string' ? candidate.name.trim() : '';
    const groupXmp = await metadata.read(candidate.id);
    const children = candidate.layers ? Array.from(candidate.layers) : [];
    if (groupXmp) return { groupId: candidate.id, groupName: candName, xmp: groupXmp, candidate, owner: candidate.id };
    const limit = Math.min(children.length, 64);
    await metadata.load(children.slice(0, limit).filter(child => child.kind !== kGroup).map(child => child.id));
    for (let i = 0; i < limit; i++) {
      if (children[i].kind === kGroup) continue;
      const childXmp = await metadata.read(children[i].id);
      if (childXmp) return { groupId: candidate.id, groupName: candName, xmp: childXmp, candidate, owner: children[i].id };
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
    if (target.session !== session || target.document_id !== doc.id) throw Error('标注读取期间文档已切换');
    const w = doc.width, h = doc.height, res = doc.resolution;
    if (![w, h, res].every(v => Number.isFinite(v) && v > 0)) {
      throw Error('当前文档尺寸或分辨率无效');
    }
    const hist = await historyID(doc.id);
    const started = Date.now();
    let index;
    try { index = await readLayerIndex(target); } catch (_) {}
    const metrics = { route: index ? 'multiGet' : 'dom', tree_ms: Date.now() - started,
      xmp_batches: 0, xmp_layers: 0 };
    const tree = index || doc, metadata = metadataReader(doc.id, metrics);
    const { groups: existingGroups, sizeProofs, autoGroup } = await findAllDimensionGroups(tree, metadata, !!index);
    const selected = await findExistingGroup(tree, existingGroups, metadata);
    // An explicitly selected group can lie beyond the bounded automatic scan.
    if (selected.candidate) {
      let parent = selected.candidate.parent;
      while (parent?.kind === ps.constants.LayerKind.GROUP && !isSize(parent)) parent = parent.parent;
      if (parent?.kind === ps.constants.LayerKind.GROUP && isSize(parent)) {
        sizeProofs.set(selected.groupId, { container: parent.id, owner: selected.owner, xmp: selected.xmp,
          children: Array.from(selected.candidate.layers || [], l => l.id) });
      }
    }
    const useSize = !selected.xmp && !!autoGroup;
    const groupId = useSize ? autoGroup.id : selected.groupId;
    const existingGroupName = useSize ? autoGroup.name : selected.groupName;
    const xmp = useSize ? autoGroup.xmp : selected.xmp;
    metrics.size_groups = sizeProofs.size;
    metrics.auto_size_group_id = useSize ? groupId : 0;
    const existingGroupIds = new Set(existingGroups.map(g => g.id));
    if (groupId > 0) existingGroupIds.add(groupId);
    const existingGroupNames = collectGroupNames(tree);
    metrics.groups_ms = Date.now() - started - metrics.tree_ms;
    if (hist !== await historyID(doc.id) || !sameTarget(target, await safeTarget()) ||
        doc.width !== w || doc.height !== h || doc.resolution !== res) {
      throw Error('标注读取期间文档、选层或历史已改变，请重新读取画布');
    }
    const revision = `${session}:dim:${++revisionSeq}`;
    const canvasRefAvailable = reference.available(doc);
    snapshot = {
      revision,
      target,
      history: hist,
      visibility: index?.visibility,
      document: [w, h, res],
      existingGroupId: groupId,
      existingGroupIds,
      sizeProofs,
      time: Date.now()
    };
    return {
      revision,
      target,
      document: [w, h, res],
      canvas_history: hist,
      canvas_reference_available: canvasRefAvailable,
      read_metrics: metrics,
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
        !Number.isSafeInteger(expected.history) || expected.history !== saved.history ||
        !sameTarget(saved.target, request.target)) {
      return { stale: true };
    }
    const excludeGroupId = Number.isSafeInteger(expected.exclude_group_id) && expected.exclude_group_id > 0
      ? expected.exclude_group_id : 0;
    if (excludeGroupId > 0 && !(saved.existingGroupIds && saved.existingGroupIds.has(excludeGroupId))) {
      return { stale: true };
    }
    const current = async () => {
      if (!sameTarget(await safeTarget(), saved.target) ||
          await historyID(saved.target.document_id) !== expected.history) return false;
      const active = ps.app.activeDocument;
      return active.id === saved.target.document_id && active.width === saved.document[0] &&
        active.height === saved.document[1] && active.resolution === saved.document[2];
    };
    const doc = ps.app.activeDocument;
    async function withOptionalHiddenGroup(context, fn) {
      if (excludeGroupId <= 0) return fn(false);
      let targetGroup;
      try {
        const [row] = await batch([{
          _obj: 'multiGet', _target: { _ref: [{ _ref: 'layer', _id: excludeGroupId }, { _ref: 'document', _id: doc.id }] },
          extendedReference: [['layerID', 'layerSection', 'visible']],
          options: { failOnMissingProperty: false, failOnMissingElement: true }, _options: silent
        }]);
        if (row?.layerID === excludeGroupId && row.layerSection?._value === 'layerSectionStart' &&
            typeof row.visible === 'boolean') targetGroup = { id: excludeGroupId, kind: ps.constants.LayerKind.GROUP, visible: row.visible };
      } catch (_) {}
      if (!targetGroup) targetGroup = findGroupById(doc.layers, excludeGroupId);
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
          const group = findGroupById(doc.layers, excludeGroupId);
          if (!group || group.kind !== ps.constants.LayerKind.GROUP) throw Error('标注组已改变');
          await unlockAncestorChain(doc.id, group);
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
    return reference.read({ request, saved, expected, current, writePixels, excludeGroupId, withOptionalHiddenGroup });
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

  async function createTextLayer(doc, item, face) {
    const text = String(item.text);
    const fontPx = Math.max(4, item.font_pt * doc.resolution / 72);
    const character = {
      _obj: 'textStyle',
      ...(face || { fontPostScriptName: 'MicrosoftYaHei', fontName: 'Microsoft YaHei',
        fontStyleName: 'Regular', fontScript: 25, fontTechnology: 1 }),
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
      if (l.kind === kGroup && (l.name === name || (name === 'SIZE' && isSize(l)))) return l;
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
    // applyLocking propagates to all descendants. Photoshop also applies
    // set(layerLocking) to the active selection even with an explicit ID.
    await selectLayerIds([layerId]);
    const active = ps.app.activeDocument?.activeLayers;
    if (active?.length !== 1 || active[0].id !== layerId) throw Error('标注锁定目标已改变');
    await batch([{
      _obj: 'set',
      _target: [{ _ref: 'layer', _id: layerId }],
      to: { _obj: 'layer', layerLocking: { _obj: 'layerLocking', ...locking } },
      _options: silent
    }]);
  }

  // Unlock a node and any locked ancestor groups top-down; returns saved states for optional restoration.
  async function unlockAncestorChain(docId, node) {
    const chain = [];
    let cur = node;
    while (cur?.kind === ps.constants.LayerKind.GROUP && Number.isSafeInteger(cur.id) && cur.id > 0) {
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
      } else if (isSize(item)) {
        // Keep its place between any locked outer folders and descendants.
        savedLocks.push({ id: item.id, locking: null });
      }
    }
    return savedLocks;
  }

  function sourceToken(xmp) {
    const match = /m15100:dimensionSource="([^"]+)"/.exec(xmp) ||
      /<m15100:dimensionSource[^>]*>([^<]+)<\/m15100:dimensionSource>/.exec(xmp);
    return match ? match[1].replace(/\s+/g, '') : '';
  }

  async function writeXmpWithVerify(docId, candidateIds, xmp) {
    const token = sourceToken(xmp);
    if (!token) throw Error('无法识别待保存的尺寸标注源数据');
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
        return sourceToken(back) === token;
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
      // Resolve explicit faces in the active PS session before touching any existing group.
      const faces = new Map();
      let catalog;
      for (const item of params.rendered) {
        const id = item.font_ps;
        if (id === undefined || faces.has(id)) continue;
        let font;
        try { font = ps.app.fonts.getByName(id); } catch (_) {}
        if (font?.postScriptName === id && font.family && typeof font.style === 'string') {
          faces.set(id, { fontPostScriptName: id, fontName: font.family, fontStyleName: font.style });
        } else {
          // Some hosts expose the exact face only via the application fontList descriptor.
          if (!catalog) catalog = options.readFonts ? await options.readFonts(true) : [];
          const row = catalog.find(face => face[2] === id);
          if (!row) throw Error('Photoshop 未找到所选标注字体，请重新选择字体');
          faces.set(id, { fontPostScriptName: id, fontName: row[0], fontStyleName: row[1] });
        }
      }
      if (faces.size && (context.isCancelled || Date.now() > request.expires_at_ms ||
          ps.app.activeDocument?.id !== doc.id || !sameTarget(await safeTarget(), request.target))) {
        throw Error('Photoshop 文档或选区已改变，未写入标注');
      }
      // Revalidate before unlocking or deleting anything. A stale edit may
      // never fall through to creation, or replace another folder by name.
      let reuseGroup = null;
      if (existingGroupId > 0) {
        reuseGroup = findGroupById(doc.layers, existingGroupId);
        if (!reuseGroup || reuseGroup.kind !== ps.constants.LayerKind.GROUP || isSize(reuseGroup)) {
          throw Error('原标注组已不存在或已变更，请重新打开尺寸标注');
        }
        const proof = saved.sizeProofs.get(existingGroupId);
        if (proof) {
          let parent = reuseGroup.parent;
          while (parent?.kind === ps.constants.LayerKind.GROUP && !isSize(parent)) parent = parent.parent;
          const ids = Array.from(reuseGroup.layers || [], l => l.id);
          if (parent?.id !== proof.container || !isSize(parent) ||
              ids.length !== proof.children.length || ids.some((id, i) => id !== proof.children[i]) ||
              (await readLayerXmp(doc.id, proof.owner)) !== proof.xmp) {
            throw Error('SIZE 中的标注组或标注源已改变，请重新读取');
          }
        }
        if (saved.history !== await historyID(doc.id) || !sameTarget(await safeTarget(), saved.target) ||
            ps.app.activeDocument?.id !== doc.id || context.isCancelled || Date.now() > request.expires_at_ms) {
          throw Error('标注读取后文档、选层或历史已改变，未写入标注');
        }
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
        // Track any temporarily unlocked ancestor groups (e.g. SIZE if user locked it) to restore afterward.
        const restoreLocks = [];
        let targetParentGroup = null;
        let createdInsideParent = false;

        const oldChildIds = [];
        if (reuseGroup) {
          // Unlock reuseGroup and any locked parent groups (e.g. SIZE) before modifying children or XMP
          const unlocked = await unlockAncestorChain(doc.id, reuseGroup);
          for (const entry of unlocked) {
            if (entry.id !== reuseGroup.id || !saved.sizeProofs.has(reuseGroup.id)) restoreLocks.push(entry);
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
        const fontChecks = [];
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
          if (item.arrow_segments?.length) {
            createdIds.push(await createStrokedShapeLayer(doc, `${item.name} · 箭头`,
              item.arrow_segments, item.arrow_color, item.stroke_width, item.line_style || 'solid'));
          }
          if (Array.isArray(item.fill_polygons) && item.fill_polygons.length) {
            const arrowId = await createFilledShapeLayer(
              doc,
              `${item.name} · 箭头`,
              item.fill_polygons,
              item.arrow_color || item.color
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
          const textId = await createTextLayer(doc, item, faces.get(item.font_ps));
          if (item.font_ps) fontChecks.push({ id: textId, font: item.font_ps });
          if (!firstTextId) firstTextId = textId;
          createdIds.push(textId);
        }

        if (fontChecks.length) {
          const readback = await batch(fontChecks.map(({ id }) => ({
            _obj: 'get', _target: [{ _ref: 'property', _property: 'textKey' },
              { _ref: 'layer', _id: id }, { _ref: 'document', _id: doc.id }]
          })));
          if (readback.length !== fontChecks.length || fontChecks.some(({ font }, i) => {
            const runs = readback[i]?.textKey?.textStyleRange;
            return !Array.isArray(runs) || !runs.length ||
              runs.some(run => run.textStyle?.fontPostScriptName !== font);
          })) throw Error('标注字体读回不符，请确认字体可用');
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

        if (params.xmp && !xmpLayerId) throw Error('标注源写入后无法核验，已取消本次标注操作');
        if (reuseGroup && xmpLayerId !== groupId && params.xmp &&
            saved.sizeProofs.get(groupId)?.owner === groupId) {
          // A stale group property would shadow a successful child fallback on reopen.
          const current = await readLayerXmp(doc.id, groupId);
          if (sourceToken(current) !== sourceToken(params.xmp)) throw Error('原标注组的源数据未更新，请重新读取');
        }

        // Existing locks outside this edit belong to the user. Never apply
        // an automatic lock to the subgroup or to an arbitrary containing folder.
        const sizeId = reuseGroup ? saved.sizeProofs.get(groupId)?.container
          : (isSize({ name: resolvedParentName }) ? resolvedParentId : 0);
        const lockParentId = lockGroup && sizeId ? sizeId : 0;
        if (sizeId) {
          let node = findGroupById(doc.layers, groupId)?.parent;
          while (node?.kind === ps.constants.LayerKind.GROUP && !isSize(node)) node = node.parent;
          if (node?.id !== sizeId || node.kind !== ps.constants.LayerKind.GROUP || !isSize(node)) {
            throw Error('无法核验标注组所在的 SIZE 父组，已取消写入');
          }
          // Check before locking the parent so inherited locks cannot mask
          // whether the old subgroup's own lock has actually been removed.
          const childLock = await getLayerLocking(doc.id, groupId);
          if (!childLock || isLockingActive(childLock)) throw Error('无法核验标注子组已解锁，已取消写入');
        }

        // Restore from the inside out. Lock SIZE before restoring any of
        // its ancestors, but after restoring temporary locks inside SIZE.
        if (lockParentId && !restoreLocks.some(e => e.id === lockParentId)) {
          restoreLocks.unshift({ id: lockParentId });
        }
        for (let i = restoreLocks.length - 1; i >= 0; i--) {
          const entry = restoreLocks[i];
          if (entry.id === lockParentId) {
            await setLayerLocking(entry.id, { protectAll: true });
            if (!(await getLayerLocking(doc.id, entry.id))?.protectAll) {
              throw Error('SIZE 父组锁定核验失败，已取消写入');
            }
          } else if (entry.locking) {
            await setLayerLocking(entry.id, lockingToDescriptor(entry.locking));
          }
        }

        if (sizeId) {
          const finalLock = await getLayerLocking(doc.id, groupId);
          if (!finalLock || isLockingActive(finalLock)) throw Error('标注子组仍被锁定，已取消写入');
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
          locked: restoreLocks.some(entry => entry.id === groupId && isLockingActive(entry.locking)),
          locked_parent_id: lockParentId,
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
