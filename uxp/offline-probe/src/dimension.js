// 2D / 3D-XYZ native vector + editable text dimension annotation reader and writer.
const XMP_MARKER = 'https://15100px.menu/ns/dimension/1.0/';

module.exports = function createDimensionTools(ps, session, captureSelection, options = {}) {
  let snapshot = null;
  // One completed write in this UXP session. Never use this to discover or
  // authorize a target. It only avoids rebuilding an unchanged vector layout.
  let lastLayout = null;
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
    const primary = [];
    for (const entry of candidates) {
      entry.children = Array.from(entry.layer.layers || []);
      const top = entry.children[0];
      primary.push(entry.layer.id);
      if (top && top.kind !== kGroup) {
        entry.top = top.id;
        primary.push(top.id);
      }
    }
    await metadata.load(primary);
    const lookups = [];
    for (const entry of candidates) {
      const top = entry.top && await metadata.read(entry.top);
      entry.owner = isStep(top) ? entry.top : entry.layer.id;
      entry.xmp = await metadata.read(entry.owner);
      if (entry.xmp) continue;
      const leaves = (entry.container ? entry.children : entry.children.slice(0, 32)).filter(l => l.kind !== kGroup);
      entry.ids = leaves.slice(0, 256 - candidates.length - lookups.length).map(l => l.id);
      entry.truncated = entry.ids.length < leaves.length;
      lookups.push(...entry.ids);
    }
    await metadata.load(lookups);
    for (const { layer, container, children, ids, truncated, xmp: own, owner: sourceId } of candidates) {
      let owner = sourceId, xmp = own;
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
    if (children.length && children[0].kind !== kGroup) {
      const top = await metadata.read(children[0].id);
      if (isStep(top)) return { groupId: candidate.id, groupName: candName, xmp: top, candidate, owner: children[0].id };
    }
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
      // Photoshop recycles numeric document IDs after restart. Return the
      // live name with this observation, even when the Caps context is gone.
      document_name: typeof doc.name === 'string' ? doc.name : '',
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
      // Even a rolled-back visibility change can destroy a redo branch in PS 24.
      // At a non-terminal or unconfirmed state read the composite without edits.
      let atTip = false;
      try {
        const states = doc.historyStates, n = states.length;
        atTip = Number.isSafeInteger(n) && n > 0 && states[n - 1].id === expected.history &&
          states.length === n && doc.activeHistoryState.id === expected.history;
      } catch (_) {}
      if (!atTip) return fn(false);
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

  function queuePath(commands, subpaths) {
    commands.push({
      _obj: 'set',
      _target: [{ _ref: 'path', _property: 'workPath' }],
      to: [{
        _obj: 'pathComponent',
        shapeOperation: choice('shapeOperation', 'add'),
        subpathListKey: subpaths
      }],
      _options: silent
    });
  }

  function queueStroke(commands, doc, name, segments, color, strokeWidth, lineStyle = 'solid') {
    const subpaths = segments.map(seg => makeSubpath(doc, [seg[0], seg[1]], false));
    const dashPattern = lineStyle === 'dashed'
      ? [4, 2.5].map(_value => ({ _unit: 'noneUnit', _value }))
      : lineStyle === 'dashdot'
        ? [6, 2.2, 1.2, 2.2].map(_value => ({ _unit: 'noneUnit', _value }))
        : [];
    queuePath(commands, subpaths);
    commands.push({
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
    }, activeLayerIdCommand());
  }

  function activeLayerIdCommand() {
    return { _obj: 'get', _target: [{ _ref: 'property', _property: 'layerID' },
      { _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }], _options: silent };
  }

  function queueFill(commands, doc, name, polygons, color, strokeColor = null, strokeWidth = 1, contours = null) {
    const subpaths = contours || polygons.map(poly => makeSubpath(doc, poly, true));
    const hasStroke = Array.isArray(strokeColor) && strokeColor.length === 3;
    queuePath(commands, subpaths);
    commands.push({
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
    }, activeLayerIdCommand());
  }

  function textDescriptor(doc, item, face) {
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
    return using;
  }

  function queueText(commands, doc, item, face) {
    commands.push({
      _obj: 'make',
      _target: [{ _ref: 'textLayer' }],
      using: textDescriptor(doc, item, face),
      _options: { dialogOptions: 'silent' }
    });
  }

  // Build a bounded number of Photoshop commands at a time. The work path and
  // its make must stay adjacent, and each ID must come from that exact make.
  function queueVectors(commands, doc, item) {
    const name = item.name;
    queueStroke(commands, doc, name + ' · 线', item.stroke_segments, item.color,
      item.stroke_width, item.line_style);
    if (item.arrow_segments?.length) {
      queueStroke(commands, doc, name + ' · 箭头', item.arrow_segments, item.arrow_color,
        item.stroke_width, item.line_style);
    }
    if (item.fill_polygons?.length) {
      queueFill(commands, doc, name + ' · 箭头', item.fill_polygons, item.arrow_color || item.color);
    }
  }

  function queueLabel(commands, doc, item, face) {
    if (item.badge_polygon?.length >= 3 && Array.isArray(item.badge_fill)) {
      queueFill(commands, doc, item.name + ' · 底框', [item.badge_polygon], item.badge_fill,
        item.badge_stroke, Math.max(1, item.stroke_width * 0.85));
    }
    queueText(commands, doc, item, face);
  }

  // Keep the original per-item layer layout for groups up to 64. In larger
  // groups, collect compatible vector subpaths within this batch only. Every
  // label retains its own text layer, transform, face, badge and source ID.
  function queueVectorBatch(commands, doc, chunk, offset) {
    const styles = new Map();
    for (const item of chunk) {
      const key = JSON.stringify([item.color, item.stroke_width, item.line_style,
        item.arrow_color || item.color]);
      let paths = styles.get(key);
      if (!paths) {
        paths = { ...item, name: '标注 ' + (offset + 1) + '–' + (offset + chunk.length),
          stroke_segments: [], arrow_segments: [], fill_polygons: [] };
        styles.set(key, paths);
      }
      paths.stroke_segments.push(...item.stroke_segments);
      if (item.arrow_segments) paths.arrow_segments.push(...item.arrow_segments);
      if (item.fill_polygons) paths.fill_polygons.push(...item.fill_polygons);
    }
    for (const paths of styles.values()) queueVectors(commands, doc, paths);
  }

  // Glyphs use em units, with incoming cubic handles stored after the endpoint.
  // Keep both inner and outer contours in the same component (counter holes).
  function outlineLabel(doc, item, atlas) {
    const prefix = item.text_bold ? 'b' : 'r';
    const glyphs = Array.from(item.text, c => atlas[prefix + c]);
    const em = Math.max(4, item.font_pt * doc.resolution / 72);
    const rad = (item.text_angle || 0) * Math.PI / 180;
    const [xx, xy, yx, yy] = item.text_matrix ||
      [Math.cos(rad), Math.sin(rad), -Math.sin(rad), Math.cos(rad)];
    let pen = -glyphs.reduce((width, g) => width + g[0], 0) / 2;
    const path = [], k = 72 / doc.resolution;
    function map(x, y) {
      x = (pen + x) * em;
      y = (0.36 + y) * em;
      return { _obj: 'paint', horizontal: pt((item.text_pos[0] + x * xx + y * yx) * k),
        vertical: pt((item.text_pos[1] + x * xy + y * yy) * k) };
    }
    for (const [advance, loops] of glyphs) {
      for (const loop of loops) {
        const points = [];
        for (const p of loop) {
          const anchor = map(p[0], p[1]);
          const point = { _obj: 'pathPoint', anchor, backward: anchor, forward: anchor, smooth: false };
          if (p.length === 6) {
            points[points.length - 1].forward = map(p[2], p[3]);
            point.backward = map(p[4], p[5]);
          }
          points.push(point);
        }
        const last = loop[loop.length - 1];
        if (last[0] === loop[0][0] && last[1] === loop[0][1]) {
          points[0].backward = points.pop().backward;
        }
        path.push({ _obj: 'subpathListKey', closedSubpath: true, points });
      }
      pen += advance;
    }
    if (!path.length) throw Error('标注轮廓为空，已取消写入');
    return path;
  }

  function queueOutlines(commands, doc, chunk, offset) {
    const labels = new Map(), badges = new Map();
    for (const item of chunk) {
      if (item.badge_polygon) {
        const key = JSON.stringify([item.badge_fill, item.badge_stroke, item.stroke_width]);
        if (!badges.has(key)) badges.set(key, { item, polygons: [] });
        badges.get(key).polygons.push(item.badge_polygon);
      }
      const color = item.text_color || item.color;
      const key = color.join(',');
      if (!labels.has(key)) labels.set(key, { color, paths: [] });
      labels.get(key).paths.push(...outlineLabel(doc, item, doc.outlines));
    }
    const name = '标注 ' + (offset + 1) + '–' + (offset + chunk.length);
    for (const { item, polygons } of badges.values()) {
      queueFill(commands, doc, name + ' · 底框', polygons, item.badge_fill, item.badge_stroke,
        Math.max(1, item.stroke_width * 0.85));
    }
    for (const { color, paths } of labels.values()) {
      queueFill(commands, doc, name + ' · 数值', [], color, null, 1, paths);
    }
  }

  async function checkedBatch(commands) {
    const rows = await batch(commands);
    if (!Array.isArray(rows) || rows.length !== commands.length) throw Error('标注批处理返回不完整');
    for (const row of rows) {
      if (!row || row._obj === 'error' || row.message) throw Error(row?.message || '标注批处理失败');
    }
    return rows;
  }

  // Larger documents spend most of the write indexing newly added layers.
  // Group compatible paths more densely while keeping native type by default.
  const batchSize = count => count > 128 ? 16 : 8;

  async function createLayers(context, bounds, items, faces, start = 0, end = items.length) {
    const createdIds = [], textIds = [], fontChecks = [], seen = new Set();
    const step = batchSize(items.length);
    for (let offset = start; offset < end; offset += step) {
      if (context.isCancelled) throw Error('尺寸标注操作已取消');
      const commands = [], chunk = items.slice(offset, Math.min(end, offset + step));
      if (items.length > 64) queueVectorBatch(commands, bounds, chunk, offset);
      if (bounds.outlines) queueOutlines(commands, bounds, chunk, offset);
      else for (const item of chunk) {
        if (items.length <= 64) queueVectors(commands, bounds, item);
        queueLabel(commands, bounds, item, faces.get(item.font_ps));
      }
      const rows = await checkedBatch(commands);
      let itemIndex = 0;
      for (let i = 0; i < commands.length; ++i) {
        const command = commands[i];
        if (command._obj !== 'make') continue;
        // Some versions omit layerID for contentLayer. Read the active ID
        // immediately after that make, never after the rest of the batch.
        const text = command._target[0]._ref === 'textLayer';
        const id = text ? rows[i].layerID : rows[i + 1].layerID;
        if (!Number.isSafeInteger(id) || id <= 0 || seen.has(id) ||
            (!text && Number.isSafeInteger(rows[i].layerID) && rows[i].layerID !== id)) {
          throw Error('标注图层身份核验失败');
        }
        seen.add(id);
        createdIds.push(id);
        if (text) {
          textIds.push(id);
          const font = chunk[itemIndex++].font_ps;
          if (font) fontChecks.push({ id, font });
        }
      }
      if (bounds.outlines) {
        // A terminal layer per chunk serves as the local replacement anchor.
        for (let i = 0; i < chunk.length; ++i) textIds.push(createdIds[createdIds.length - 1]);
      } else if (itemIndex !== chunk.length) throw Error('标注文字数量核验失败');
      if (items.length > 8) context.reportProgress?.({
        value: 0.9 * (offset + chunk.length - start) / (end - start),
        commandName: '写入标注 ' + (offset + chunk.length - start) + ' / ' + (end - start)
      });
    }
    return { createdIds, textIds, fontChecks };
  }

  function layoutKeys(items) {
    // Above 64, vector names use chunk numbers. Badge names still use item.name.
    return items.map(({ text, name, ...rest }) =>
      JSON.stringify(rest.badge_polygon ? { ...rest, name } : rest));
  }

  async function matchingLayout(doc, groupId, history, children, items, compact) {
    const step = batchSize(items.length);
    const prior = lastLayout;
    if (!prior || prior.doc !== doc.id || prior.group !== groupId || prior.history !== history ||
        items.length <= 64 || prior.compact !== compact || batchSize(prior.textIds.length) !== step ||
        Math.ceil(prior.textIds.length / step) !== Math.ceil(items.length / step) ||
        children.length !== prior.createdIds.length ||
        children.some((id, i) => id !== prior.createdIds[children.length - 1 - i])) return null;
    const keys = layoutKeys(items);
    let change = -1, geometry = false;
    for (let i = 0; i < Math.max(keys.length, prior.keys.length); ++i) {
      const layoutChanged = keys[i] !== prior.keys[i];
      if (!layoutChanged && items[i].text === prior.labels[i]) continue;
      if (layoutChanged || compact) geometry = true;
      const chunk = Math.floor(i / step) * step;
      if (change === -1) change = chunk;
      if (change !== chunk) change = -2;
    }
    // Each batch ends with its last text layer. A local drag or a change to
    // the final partial batch only invalidates that batch's shared paths.
    let slice = null;
    if (geometry) {
      if (change < 0) return null;
      const end = Math.min(items.length, change + step);
      const first = change ? prior.createdIds.indexOf(prior.textIds[change - 1]) + 1 : 0;
      const last = prior.createdIds.indexOf(prior.textIds[Math.min(change + step, prior.textIds.length) - 1]) + 1;
      if ((change && !first) || last <= first) return null;
      slice = { start: change, end, first, last };
    }
    const source = await readLayerXmp(doc.id, prior.owner);
    return sourceToken(source) === prior.token ? { prior, slice } : null;
  }

  async function replaceSlice(context, bounds, items, faces, { prior, slice }) {
    const { start, end, first, last } = slice;
    const part = await createLayers(context, bounds, items, faces, start, end);
    const createdIds = prior.createdIds.slice(0, first).concat(part.createdIds, prior.createdIds.slice(last));
    const textIds = prior.textIds.slice(0, start).concat(part.textIds, prior.textIds.slice(start + batchSize(items.length)));
    if (new Set(createdIds).size !== createdIds.length || textIds.length !== items.length) {
      throw Error('局部更新标注图层身份不符，已取消写入');
    }
    return { createdIds, textIds, fontChecks: part.fontChecks };
  }

  async function updateLabels(context, bounds, items, faces, prior) {
    const { createdIds, textIds } = prior;
    const fontChecks = [];
    for (let i = 0; i < items.length; ++i) {
      const item = items[i];
      if (prior.labels[i] !== item.text) fontChecks.push({ id: textIds[i], font: item.font_ps, item });
    }
    for (let i = 0; i < fontChecks.length; i += 16) {
      if (context.isCancelled) throw Error('尺寸标注操作已取消');
      const chunk = fontChecks.slice(i, i + 16);
      await checkedBatch(chunk.map(({ id, item, font }) => {
        // The click point, warp and transform are already in place.
        const { textKey, textStyleRange, paragraphStyleRange } = textDescriptor(bounds, item, faces.get(font));
        return { _obj: 'set', _target: [{ _ref: 'textLayer', _id: id }],
          to: { _obj: 'textLayer', textKey, textStyleRange, paragraphStyleRange }, _options: silent };
      }));
      if (fontChecks.length > 16) context.reportProgress?.({
        value: 0.9 * (i + chunk.length) / fontChecks.length,
        commandName: '更新标注 ' + (i + chunk.length) + ' / ' + fontChecks.length
      });
    }
    return { createdIds: createdIds.slice(), textIds: textIds.slice(), fontChecks };
  }

  function selectionCommand(id, modifier) {
    return {
      _obj: 'select', _target: [{ _ref: 'layer', _id: id }],
      ...(modifier ? { selectionModifier: choice('selectionModifierType', modifier) } : {}),
      makeVisible: false, _options: { dialogOptions: 'dontDisplay' }
    };
  }

  async function selectLayerIds(ids, verifySingle = false) {
    if (!ids.length) return;
    if (ids.length === 1 && !verifySingle) {
      await checkedBatch([selectionCommand(ids[0])]);
      return;
    }
    const expected = new Set(ids);
    if (expected.size !== ids.length) throw Error('标注图层编号重复');
    const verify = async () => {
      const [chosen] = await batch([{
        _obj: 'get', _target: [{ _ref: 'property', _property: 'targetLayersIDs' },
          { _ref: 'document', _id: ps.app.activeDocument.id }], _options: silent
      }]);
      const refs = chosen?.targetLayersIDs;
      const current = Array.isArray(refs) ? refs.map(r => r._id) :
        Array.from(ps.app.activeDocument.activeLayers, layer => layer.id);
      return current.length === expected.size && new Set(current).size === expected.size &&
        current.every(id => expected.has(id));
    };
    if (ids.length > 8) {
      // A contiguous range usually covers the generated layers. Older hosts
      // and nested groups may select a different range. Never delete it.
      const result = await batch([selectionCommand(ids[0]),
        selectionCommand(ids[ids.length - 1], 'addToSelectionContinuous')]);
      if (result.length === 2 && result.every(r => r && !r.message && r._obj !== 'error') && await verify()) return;
    }
    for (let i = 0; i < ids.length; i += 64) {
      await checkedBatch(ids.slice(i, i + 64).map((id, j) => selectionCommand(id, i + j ? 'addToSelection' : '')));
    }
    if (!await verify()) throw Error('标注图层选区核验失败，已取消写入');
  }

  async function removeChildren(context, ids) {
    await selectLayerIds(ids, true);
    if (context.isCancelled) throw Error('尺寸标注操作已取消');
    await checkedBatch([{
      _obj: 'delete',
      _target: [{ _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }],
      _options: { dialogOptions: 'dontDisplay' }
    }]);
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

  function lockCommand(docId, layerId) {
    return { _obj: 'get', _target: [{ _ref: 'property', _property: 'layerLocking' },
      { _ref: 'layer', _id: layerId }, { _ref: 'document', _id: docId }],
      _options: { dialogOptions: 'dontDisplay' } };
  }

  async function getLayerLocking(docId, layerId) {
    if (!Number.isSafeInteger(layerId) || layerId <= 0) return null;
    try {
      const [res] = await batch([lockCommand(docId, layerId)]);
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

  // Photoshop can keep a surviving layer's latest XMP even after Undo.
  // Store each revision on a newly created top child, so undo/redo restores
  // the matching owner. Unmarked legacy child data still yields to the group.
  function isStep(xmp) {
    return !!xmp && /m15100:dimensionStep(?:="1"|>1<)/.test(xmp);
  }

  async function renewOwner(context, group, createdIds, textIds) {
    const id = createdIds[createdIds.length - 1];
    const top = group.layers[0];
    if (!top || top.id !== id) throw Error('标注源图层顺序已改变');
    await selectLayerIds([id], true);
    const [, row] = await checkedBatch([{
      _obj: 'duplicate', _target: [{ _ref: 'layer', _id: id }],
      name: top.name, _options: silent
    }, activeLayerIdCommand()]);
    const next = row.layerID;
    if (!Number.isSafeInteger(next) || next <= 0 || createdIds.includes(next) ||
        group.layers[0]?.id !== next || group.layers[1]?.id !== id) {
      throw Error('标注源图层身份核验失败');
    }
    await removeChildren(context, [id]);
    createdIds[createdIds.length - 1] = next;
    for (let i = 0; i < textIds.length; ++i) if (textIds[i] === id) textIds[i] = next;
  }

  async function writeXmpWithVerify(docId, layerId, xmp) {
    const token = sourceToken(xmp);
    if (!token) throw Error('无法识别待保存的尺寸标注源数据');
    await selectLayerIds([layerId], true);
    await checkedBatch([{
      _obj: 'set',
      _target: [
        { _ref: 'property', _property: 'XMPMetadataAsUTF8' },
        { _ref: 'layer', _enum: 'ordinal', _value: 'targetEnum' }
      ],
      to: { _obj: 'layer', XMPMetadataAsUTF8: xmp.replace('m15100:dimensionSource=', 'm15100:dimensionStep="1" m15100:dimensionSource=') },
      _options: silent
    }]);
    const back = await readLayerXmp(docId, layerId);
    if (!isStep(back) || sourceToken(back) !== token) throw Error('标注源写入后无法核验，已取消本次标注操作');
    return layerId;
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
    if (params.rendered.length > 512) throw Error('每组最多写入 512 条尺寸标注');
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
      // expires_at_ms governs admission. A verified modal transaction can run
      // past that deadline. Photoshop cancellation still rolls back all layers.
      if (context.isCancelled || Date.now() > request.expires_at_ms) throw Error('尺寸标注操作已取消');
      const history = await context.hostControl.suspendHistory({
        documentID: doc.id,
        name: `尺寸标注 · ${groupName}`
      });
      let commit = false;
      let nextLayout = null;
      try {
        // Track any temporarily unlocked ancestor groups (e.g. SIZE if user locked it) to restore afterward.
        const restoreLocks = [];
        let targetParentGroup = null;
        let createdInsideParent = false;

        const oldChildIds = [];
        let retained = null;
        if (reuseGroup) {
          // Unlock reuseGroup and any locked parent groups (e.g. SIZE) before modifying children or XMP
          const unlocked = await unlockAncestorChain(doc.id, reuseGroup);
          for (const entry of unlocked) {
            if (entry.id !== reuseGroup.id || !saved.sizeProofs.has(reuseGroup.id)) restoreLocks.push(entry);
          }
          const children = reuseGroup.layers ? Array.from(reuseGroup.layers) : [];
          for (const ch of children) oldChildIds.push(ch.id);
          retained = await matchingLayout(doc, reuseGroup.id, saved.history, oldChildIds, params.rendered, !!params.outlines);
          for (let i = 0; i < oldChildIds.length; i += 64) {
            if (context.isCancelled) throw Error('尺寸标注操作已取消');
            const ids = oldChildIds.slice(i, i + 64);
            const locks = await checkedBatch(ids.map(id => lockCommand(doc.id, id)));
            for (let j = 0; j < ids.length; ++j) {
              if (isLockingActive(locks[j].layerLocking)) {
                retained = null;
                await setLayerLocking(ids[j], { protectNone: true });
              }
            }
          }
          // Creating hundreds of text layers gets progressively slower as the
          // document grows. Keep one insertion anchor in the verified group.
          // Removal, creation and verification share the same suspended history.
          if (retained?.slice) {
            const { first, last } = retained.slice;
            oldChildIds.length = 0;
            oldChildIds.push(...retained.prior.createdIds.slice(first, last).reverse());
          } else if (!retained && oldChildIds.length > 96 && params.rendered.length > 64 &&
              Number.isSafeInteger(saved.history)) {
            await removeChildren(context, oldChildIds.slice(1));
            if (reuseGroup.layers.length !== 1 || reuseGroup.layers[0]?.id !== oldChildIds[0]) {
              throw Error('标注组定位层核验失败，已取消写入');
            }
            oldChildIds.length = 1;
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

        const bounds = { width: doc.width, height: doc.height, resolution: doc.resolution, outlines: params.outlines };
        const { createdIds, textIds, fontChecks } = !retained
          ? await createLayers(context, bounds, params.rendered, faces)
          : retained.slice ? await replaceSlice(context, bounds, params.rendered, faces, retained)
            : await updateLabels(context, bounds, params.rendered, faces, retained.prior);

        for (let cursor = 0; cursor < fontChecks.length; cursor += 64) {
          if (context.isCancelled) throw Error('尺寸标注操作已取消');
          const checks = fontChecks.slice(cursor, cursor + 64);
          const readback = await batch(checks.map(({ id }) => ({
            _obj: 'get', _target: [{ _ref: 'property', _property: 'textKey' },
              { _ref: 'layer', _id: id }, { _ref: 'document', _id: doc.id }]
          })));
          if (readback.length !== checks.length || checks.some(({ font, item }, i) => {
            if (item && readback[i]?.textKey?.textKey !== item.text) return true;
            const runs = readback[i]?.textKey?.textStyleRange;
            return !Array.isArray(runs) || !runs.length ||
              (font && runs.some(run => run.textStyle?.fontPostScriptName !== font));
          })) throw Error('标注字体读回不符或文字已改变，请确认字体可用');
        }
        if (context.isCancelled) throw Error('尺寸标注操作已取消');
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
          } else if (!retained || retained.slice) {
            await removeChildren(context, oldChildIds);
          }
          await batch([{
            _obj: 'set',
            _target: [{ _ref: 'layer', _id: reuseGroup.id }],
            to: { _obj: 'layer', name: groupName },
            _options: { dialogOptions: 'dontDisplay' }
          }]);
          if (retained && params.xmp && retained.prior.owner === createdIds[createdIds.length - 1]) {
            await renewOwner(context, reuseGroup, createdIds, textIds);
          }
          const refreshed = findGroupById(doc.layers, reuseGroup.id);
          if (!refreshed || !refreshed.layers || refreshed.layers.length !== createdIds.length ||
              (retained && Array.from(refreshed.layers, l => l.id).some((id, i) => id !== createdIds[createdIds.length - 1 - i]))) {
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
          ? await writeXmpWithVerify(doc.id, createdIds[createdIds.length - 1], params.xmp)
          : 0;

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

        if (context.isCancelled) throw Error('尺寸标注操作已取消');
        if (params.rendered.length > 64 && xmpLayerId) {
          nextLayout = { doc: doc.id, group: groupId, owner: xmpLayerId, token: sourceToken(params.xmp),
            createdIds: createdIds.slice(), textIds, compact: !!params.outlines, keys: layoutKeys(params.rendered),
            labels: params.rendered.map(item => item.text) };
        }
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
          compact_labels: !!params.outlines,
          xmp_layer_id: xmpLayerId,
          updated: !!reuseGroup
        };
      } finally {
        lastLayout = null;
        await context.hostControl.resumeHistory(history, commit);
        if (commit && nextLayout) {
          const current = await historyID(doc.id);
          if (Number.isSafeInteger(current)) lastLayout = { ...nextLayout, history: current };
        }
      }
    }, { commandName: `尺寸标注 · ${requestedGroupName}`, timeOut: 0 });
  }

  return { inspect, canvas, apply };
};
