// Exercise the exact JSX embedded in the Win32 style worker.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const script = fs.readFileSync('native/PasteStyle.jsx.inc','utf8').trim()
  .slice('R"JSX('.length, -')JSX"'.length);

function simulate(options = {}) {
  let attempts = 0, history = 1, reads = 0, now = 1000;
  const doc = {id: 6, activeLayer: {id: 3},
    get activeHistoryState() { return history; },
    set activeHistoryState(n) { if (!options.failRestore) history = n; }};
  class Ref {
    putProperty(_, k) { this.key = k; }
    putEnumerated() {}
    putIdentifier(_, n) { this.id = n; }
  }
  function read(r) {
    if (r.key === 'numberOfLayers') return {getInteger: () => 210};
    if (r.key === 'targetLayersIDs') {
      reads++;
      if (reads === options.delayedRead) now += options.delay;
      return {getList: () => ({count: 2, getReference: i => ({
        getIdentifier: () => i ? (options.changed && reads > 1 ? 9 : 7) : 3})})};
    }
    assert.ok([3,7,25].includes(r.id), 'must not enumerate other layers');
    return {
      getObjectValue: key => key === 'layerLocking' ? {
        getBoolean: k => options.locked === r.id && k === 'protectAll'
      } : {isEqual: () => true},
      getInteger: key => ({layerID: r.id, parentLayerID: r.id === 25 ? -1 : 25, itemIndex:r.id})[key],
      getBoolean: () => true,
      hasKey: key => key === 'layerEffects' && history > 1 && !(options.partial && r.id === 7),
      getEnumerationValue: () => r.id === 25 || options.group ? 'layerSectionStart' : 'layerSectionContent'
    };
  }
  const code = script.replace('__DEADLINE__', options.expired ? '0' : '1500');
  const result = vm.runInNewContext(code, {
    Date:class { getTime() { return now; } },
    app:{activeDocument:doc, documents:[doc]}, ActionReference:Ref, ActionDescriptor:class {},
    DialogModes:{NO:0}, stringIDToTypeID:k=>k, executeActionGet:read,
    executeAction(cmd, descriptor, mode) {
      assert.equal(cmd,'pasteEffects'); assert.equal(mode,0);
      attempts++; history++;
      if (options.threw) throw Error('PS error');
    }
  });
  return [result.split('|')[0], attempts, history];
}
assert.deepEqual(simulate(),['verified',1,2]);
for (const locked of [7,25]) assert.deepEqual(simulate({locked}),['locked',0,1]);
assert.deepEqual(simulate({group:true}),['legacy',0,1]);
assert.deepEqual(simulate({changed:true}),['changed',0,1]);
assert.deepEqual(simulate({expired:true}),['expired',0,1]);
// Delays in selection, snapshot and final target recheck all consume the
// same 500 ms budget. Verification must still finish after an on-time paste.
for (const delayedRead of [1,2,3]) {
  for (const delay of [499,500]) {
    assert.deepEqual(simulate({delayedRead,delay}),['verified',1,2]);
  }
  for (const delay of [501,516,2000]) {
    assert.deepEqual(simulate({delayedRead,delay}),['expired',0,1], 'read '+delayedRead+' delayed '+delay);
  }
}
assert.deepEqual(simulate({delayedRead:4,delay:2000}),['verified',1,2]);
assert.deepEqual(simulate({threw:true}),['restored',1,1]);
assert.deepEqual(simulate({partial:true}),['restored',1,1]);
assert.deepEqual(simulate({partial:true,failRestore:true}),['unknown',1,2]);
console.log('PASS native paste: target, locks, group, expiry, single write, rollback and unknown');
