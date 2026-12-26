const assert = require('node:assert/strict');
const {createCapsActions} = require('../uxp/offline-probe/src/labels-sort.js');
const {clipboardLayerWritable} = require('../uxp/offline-probe/src/clipboard.js');

function fixture(fault = '', knownStyle = false) {
  const layer = id => ({id, itemIndex: id, kind: 'PIXEL', visible: true, allLocked: false, positionLocked: false,
    isBackgroundLayer: false, parent: null, effects: id === 3 ? {scale: 33} : null});
  const layers = [1, 2, 3, 4, 5].map(layer);
  if (['locked', 'pixelsLocked', 'transparentPixelsLocked'].includes(fault)) layers[3][fault] = true;
  if (fault === 'refusal rollback unknown') layers[3].pixelsLocked = true;
  let roots = layers;
  if (fault === 'locked ancestor' || fault === 'group') {
    const group = {...layer(9), kind: 'GROUP', allLocked: fault === 'locked ancestor', layers: layers.slice(1)};
    for (const child of group.layers) child.parent = group;
    roots = [layers[0], group];
  }
  const stats = {calls: [], modal: 0, writes: 0, captures: 0, selectionCaptures: 0, history: []};
  const doc = {id: 51, layers: roots, activeLayers: layers.slice()};
  let active = 4;
  const bound = {session: 's', document_id: 51, active_layer_id: active, layer_ids: [1, 2, 3, 4, 5]};
  const target = () => ({session: 's', document_id: doc.id, active_layer_id: active,
    layer_ids: doc.activeLayers.map(layer => layer.id).sort((a, b) => a-b)});
  const snapshot = () => layers.map(layer => [layer.visible, layer.itemIndex, structuredClone(layer.effects)]);
  let previous;
  const ctx = {isCancelled: false, hostControl: {
    async suspendHistory({documentID}) {
      assert.equal(documentID, 51);
      stats.history.push('suspend');
      previous = snapshot();
      if (fault === 'active after suspend') active = 3;
      if (fault === 'selection after suspend') doc.activeLayers = layers.slice(1);
      return 29;
    },
    async resumeHistory(id, commit) {
      assert.equal(id, 29);
      stats.history.push(commit ? 'commit' : 'rollback');
      if (commit && fault === 'commit unknown') throw Error('commit acknowledgement lost');
      if (!commit) {
        if (fault === 'refusal rollback unknown') throw Error('rollback acknowledgement lost');
        for (const [i, layer] of layers.entries()) [layer.visible, layer.itemIndex, layer.effects] = previous[i];
        if (fault === 'bad rollback') layers[1].effects = {unrestored: true};
      }
    }
  }};
  const ps = {app: {activeDocument: doc}, constants: {LayerKind: {GROUP: 'GROUP'}},
    core: {async executeAsModal(fn) {
      stats.modal++;
      try {return await fn(ctx);} catch (error) {throw Error(error.message);}
    }},
    action: {async batchPlay(commands) {
      const fields = Array.from(commands, command => command._obj === 'multiGet' ? 'multiGet' : command._target?.[0]._property || command._obj);
      stats.calls.push(fields);
      if (fields.includes('targetLayersIDs') && fault === 'legacy' && stats.calls.length === 1) {
        return commands.map(() => ({_obj: 'error'}));
      }
      const rows = commands.map(command => {
        if (command._obj === 'pasteEffects') {
          stats.writes++;
          if (fault === 'cancel') return {_obj: 'error', result: -128, message: 'cancelled'};
          for (const layer of doc.activeLayers) layer.effects = {dropShadow: {enabled: true}};
          if (fault === 'visibility' || fault === 'bad rollback') layers[1].visible = false;
          if (fault === 'order') [layers[1].itemIndex, layers[2].itemIndex] = [layers[2].itemIndex, layers[1].itemIndex];
          return {};
        }
        const property = command._target?.[0]?._property;
        if (property === 'numberOfLayers') return {numberOfLayers: roots.length === 2 ? 7 : 5};
        if (property === 'targetLayersIDs') return {targetLayersIDs: doc.activeLayers.map(l => ({_ref: 'layer', _id: l.id}))};
        if (property === 'layerID') return {layerID: active};
        assert.equal(command._obj, 'multiGet');
        assert.equal(command._target._ref[1]._id, 51);
        const l = layers.find(layer => layer.id === command._target._ref[0]._id);
        const row = {layerID: l.id, itemIndex: l.itemIndex, parentLayerID: l.parent?.id ?? -1,
          visible: l.visible, background: l.isBackgroundLayer,
          layerLocking: {protectAll: l.allLocked, protectPosition: l.positionLocked},
          ...(l.effects ? {layerEffects: structuredClone(l.effects)} : {})};
        return Object.fromEntries(command.extendedReference[0].filter(name => name in row).map(name => [name, row[name]]));
      });
      if (fields[0] === 'pasteEffects' && fields.length > 1) {
        if (fault === 'short readback') rows.pop();
        if (fault === 'bad readback') rows[2] = {_obj:'error', message:'get failed'};
        if (fault === 'changed active') rows[rows.length-1] = {layerID:1};
      }
      return rows;
    }}
  };
  const capture = async () => {stats.captures++; return target();};
  const captureSelection = async () => {
    stats.selectionCaptures++;
    const actual = target();
    return fault === 'captured other session' ? {...actual, session: 'other'} : actual;
  };
  const feedback = () => {
    if (knownStyle && !fault) throw Error('unexpected synchronous menu read');
    return target();
  };
  const caps = createCapsActions(ps, 's', capture, feedback, () => {throw Error('unneeded document-wide scan');}, captureSelection,
    false, clipboardLayerWritable);
  const paste = (target = bound) => caps.execute({command: 'pasteStyle', target, expires_at_ms: Date.now()+2000,
    ...(knownStyle ? {known_style_paste:true} : {})});
  return {paste, stats, snapshot, target, bound};
}

(async () => {
  const native = fixture();
  const result = await native.paste();
  assert.equal(result.count, 5);
  assert.equal(result.verified, true);
  assert.equal(result.style_snapshot_scope, 'native');
  assert.deepEqual(native.stats.history, ['suspend', 'commit']);
  assert.equal(native.stats.writes, 1);
  assert.equal(native.stats.modal, 1);
  assert.equal(native.stats.captures, 0);
  assert.equal(native.stats.selectionCaptures, 1);
  const snapshot = ['numberOfLayers', ...Array(5).fill('multiGet'), 'targetLayersIDs', 'layerID'];
  assert.deepEqual(native.stats.calls, [snapshot, ['pasteEffects'], snapshot]);
  assert.deepEqual(native.target(), native.bound);

  for (const mode of ['legacy', 'group']) {
    const f = fixture(mode);
    const pasted = await f.paste();
    assert.equal(pasted.verified, true);
    assert.equal(pasted.style_snapshot_scope, mode === 'legacy' ? 'legacy' : 'native');
    assert.equal(f.stats.calls.filter(call => call.includes('targetLayersIDs')).length, mode === 'legacy' ? 1 : 2);
    assert.equal(f.stats.writes, 1);
    assert.deepEqual(f.stats.history, ['suspend', 'commit']);
  }
  for (const mode of ['active after suspend', 'selection after suspend', 'locked ancestor']) {
    const f = fixture(mode);
    await assert.rejects(f.paste(), /target changed|请先解锁/);
    assert.equal(f.stats.writes, 0);
    assert.deepEqual(f.stats.history, ['suspend', 'rollback']);
  }
  const refused = fixture();
  await assert.rejects(refused.paste({...refused.bound, session: 'another'}), /session/);
  assert.equal(refused.stats.modal, 0);
  for (const [mismatch, capturedFault] of [
    [{active_layer_id: 3}, ''], [{layer_ids: [1, 2, 3, 4]}, ''], [{document_id: 50}, ''], [{}, 'captured other session']
  ]) {
    const changedBeforeHistory = fixture(capturedFault);
    await assert.rejects(changedBeforeHistory.paste({...changedBeforeHistory.bound, ...mismatch}), /target changed/);
    assert.deepEqual(changedBeforeHistory.stats.history, []);
    assert.deepEqual(changedBeforeHistory.stats.calls, []);
    assert.equal(changedBeforeHistory.stats.writes, 0);
  }

  for (const mode of ['visibility', 'order']) {
    const restore = fixture(mode), original = restore.snapshot();
    await assert.rejects(restore.paste(), error => /读回核验/.test(error.message) && !error.resultUnknown);
    assert.deepEqual(restore.snapshot(), original);
    assert.deepEqual(restore.stats.history, ['suspend', 'rollback']);
    assert.deepEqual(restore.stats.calls, [snapshot, ['pasteEffects'], snapshot, snapshot]);
  }

  for (const mode of ['bad rollback', 'commit unknown']) {
    const f = fixture(mode);
    await assert.rejects(f.paste(), error => error.resultUnknown === true);
    assert.equal(f.stats.writes, 1);
    assert.equal(f.stats.modal, 1);
  }
  const cancelled = fixture('cancel');
  assert.equal((await cancelled.paste()).cancelled, true);
  assert.deepEqual(cancelled.stats.history, ['suspend', 'rollback']);
  const known = fixture('', true);
  const knownResult = await known.paste();
  assert.ok(Number.isFinite(knownResult.style_timings_ms.before_snapshot_ms));
  assert.equal(known.stats.selectionCaptures, 0);
  assert.equal(knownResult.selection_context, null);
  assert.ok(Number.isFinite(knownResult.style_timings_ms.write_and_read_ms));
  assert.deepEqual(known.stats.calls, [snapshot, ['pasteEffects', ...snapshot]]);
  for (const mode of ['short readback', 'bad readback', 'changed active', 'visibility', 'order', 'bad rollback']) {
    const f = fixture(mode, true), original = f.snapshot();
    await assert.rejects(f.paste(), e => !!e.resultUnknown === (mode === 'bad rollback'));
    assert.equal(f.stats.writes, 1);
    assert.deepEqual(f.stats.history, ['suspend','rollback']);
    if (mode !== 'bad rollback') assert.deepEqual(f.snapshot(), original);
  }
  const nested = fixture('group', true); // Members selected, not their parent.
  assert.equal((await nested.paste()).verified, true);
  assert.deepEqual(nested.stats.calls, [snapshot, ['pasteEffects', ...snapshot]]);
  const legacy = fixture('legacy', true);
  assert.equal((await legacy.paste()).verified, true);
  assert.ok(legacy.stats.calls.some(row => row.length === 1 && row[0] === 'pasteEffects'));
  for (const mode of ['locked', 'pixelsLocked', 'transparentPixelsLocked', 'locked ancestor']) {
    const blocked = fixture(mode, true);
    const result = await blocked.paste();
    assert.equal(result.not_executed, true);
    assert.equal(result.count, 0);
    assert.equal(blocked.stats.writes, 0);
    assert.deepEqual(blocked.stats.history, ['suspend', 'rollback']);
  }
  const changed = fixture('active after suspend', true);
  await assert.rejects(changed.paste(), error => error.notExecuted === true && !error.resultUnknown);
  assert.equal(changed.stats.writes, 0);
  const lost = fixture('refusal rollback unknown', true);
  await assert.rejects(lost.paste(), error => error.resultUnknown === true && !error.notExecuted);
  assert.equal(lost.stats.writes, 0);
  console.log('PASS style paste: 2 batches for known styles, 3 for direct paste, exact selection, visibility, legacy, one history and rollback');
})().catch(error => {console.error(error); process.exitCode = 1;});
