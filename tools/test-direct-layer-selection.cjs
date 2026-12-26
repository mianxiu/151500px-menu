// Exercise the same ExtendScript as the native selection worker.
const assert = require('node:assert/strict');
const vm = require('node:vm');
const source = require('node:fs').readFileSync('native/SelectAdjacent.jsx.inc','utf8')
  .trim().slice('R"JSX('.length,-')JSX"'.length);

function run(opt={}) {
  let active=3, ids=opt.multi?[2,3]:[3], calls=0, reads=0;
  const doc={id:5};
  class Ref {
    putProperty(_,key){this.key=key;}
    putEnumerated(_,k,ordinal){this.ordinal=ordinal;}
    putIndex(_,index){this.index=index;}
    putIdentifier(_,id){this.id=id;}
  }
  class Desc {
    putReference(_,r){this.ref=r;}
    putBoolean(k,b){assert.equal(k,'makeVisible');assert.equal(b,false);}
    putEnumerated(k,t,v){this.add=v==='addToSelection';}
  }
  function get(r) {
    if(r.key==='targetLayersIDs'){
      if(++reads===2 && opt.retarget)ids=[1,3];
      return {getList:()=>({count:ids.length,getReference:i=>({getIdentifier:()=>ids[i]})})};
    }
    if(r.key==='numberOfLayers')return {getInteger:()=>opt.large?5000:5};
    assert.equal(r.key,'layerID');
    return {getInteger:()=>r.index?(opt.changed && calls && r.index===1?6:r.index):active};
  }
  function dispatch(type,d) {
    assert.equal(type,'select');
    calls++;
    if(d.ref.ordinal && opt.reject)throw Error('rejected');
    if(d.ref.id && opt.failedRestore && calls>2)throw Error('restore');
    active=d.ref.id||active+(d.ref.ordinal==='forwardEnum'?1:-1);
    ids=d.add?[...new Set(ids.concat(active))]:[active];
  }
  const result=vm.runInNewContext(source,{stringIDToTypeID:x=>x,ActionDescriptor:Desc,
    ActionReference:Ref,app:{documents:[doc],activeDocument:doc},DialogModes:{NO:0},
    executeActionGet:get, executeAction:dispatch,__UP__:!!opt.up,__EXTEND__:!!opt.extend,
    __DEADLINE__:opt.expired?0:Date.now()+500});
  return [result.split('|')[0],ids.sort().join(),active,calls];
}
assert.deepEqual(run(),['verified','2',2,1]);
assert.deepEqual(run({up:true}),['verified','4',4,1]);
assert.deepEqual(run({multi:true,up:true}),['verified','4',4,2]);
assert.deepEqual(run({multi:true,up:true,extend:true}),['verified','2,3,4',4,1]);
assert.deepEqual(run({extend:true}),['verified','2,3',2,1]);
assert.deepEqual(run({expired:true}),['expired','3',3,0]);
assert.deepEqual(run({large:true}),['legacy','3',3,0]);
assert.deepEqual(run({retarget:true}),['expired','1,3',3,0]);
assert.deepEqual(run({multi:true,reject:true}),['restored','2,3',3,4]);
assert.equal(run({multi:true,reject:true,failedRestore:true})[0],'unknown');
assert.equal(run({changed:true})[0],'unknown');
console.log('Native adjacent selection and recovery OK');
