const assert=require('node:assert/strict');
const create=require(process.argv[2] || '../uxp/offline-probe/labels.js');
async function main(){
 const layers=[1,2,3].map(id=>({id,kind:'pixel',parent:null,allLocked:false,positionLocked:false}));
 const original={_obj:'layerEffects',scale:{_unit:'percentUnit',_value:100},dropShadow:{enabled:true,distance:{_unit:'pixelsUnit',_value:7}}};
 let selected=[1],active=1,fault='',full=0,narrow=0,writes=0,rollbacks=0,commits=0,clipboard=structuredClone(original),saved,rollbackFault=false,commitFault=false;
 let treeReads=0,total=6,positions=new Map([[1,[6,-1]],[2,[5,-1]],[3,[4,-1]]]);
 layers.push({id:4,kind:'group',get layers(){treeReads++;return [{id:5,kind:'pixel'}];}});
 const styles=new Map([[1,structuredClone(original)]]);
 const doc={id:10,layers,mode:'RGB',bitsPerChannel:8,get activeLayers(){return layers.filter(l=>selected.includes(l.id));}};
 const ps={app:{documents:[doc],activeDocument:doc},constants:{LayerKind:{NORMAL:'pixel',GROUP:'group'},DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8}},
 core:{async executeAsModal(fn){try{return await fn({isCancelled:false,hostControl:{async suspendHistory(){saved=structuredClone({styles,positions,total,selected,active});return 1;},async resumeHistory(id,commit){
  if(commit){commits++;if(commitFault)throw Error('Commit unconfirmed');return;}
  rollbacks++;if(rollbackFault)throw Error('Rollback unavailable');styles.clear();for(const [key,value] of saved.styles)styles.set(key,value);
  ({positions,total,selected,active}=saved);
 }}});}catch(error){throw Error(error.message);}}},
 action:{async batchPlay(commands){return commands.map(command=>{
  if(command._obj==='multiGet'){
   narrow++;const indexed=command.extendedReference[0].includes('itemIndex');
   assert.deepEqual(command.extendedReference,[['layerID','layerEffects',...(indexed?['itemIndex','parentLayerID','layerLocking','background','visible']:[])]]);
   assert.equal(command.options.failOnMissingProperty,false);assert.equal(command.options.failOnMissingElement,true);
   assert.equal(command._target._ref[1]._id,10);
   if(fault==='unsupported' || fault==='both')return {_obj:'error',result:-1};
   if(fault==='throw')throw Error('Unsupported narrow read');
   if(fault==='malformed')return {};
   if(fault==='invalid-style')return {layerID:command._target._ref[0]._id,layerEffects:'invalid'};
   const id=command._target._ref[0]._id;
   const [itemIndex,parentLayerID]=positions.get(id);
   if(fault==='before-copy-target')selected=[2];
   return {layerID:fault==='identity'?999:id,...(styles.has(id)?{layerEffects:structuredClone(styles.get(id))}:{}),
    ...(indexed && fault!=='legacy-position'?{itemIndex,parentLayerID,layerLocking:{protectAll:false,protectPosition:false},background:false,visible:true}:{})};
  }
  if(command._obj==='get'){
   if(command._target[0]._property==='targetLayersIDs')return {targetLayersIDs:selected.map(_id=>({_ref:'layer',_id}))};
   if(command._target[0]._property==='layerID')return {layerID:active};
   if(command._target[0]._property==='numberOfLayers')return {numberOfLayers:total};
   if(command._target[0]._property==='hasBackgroundLayer')return {hasBackgroundLayer:false};
   full++;const id=command._target[0]._id;assert.equal(command._target[1]._id,10);
   if(fault==='both')return {_obj:'error',result:-1};
   return {layerID:id,...(styles.has(id)?{layerEffects:structuredClone(styles.get(id))}:{}),unrelated:'not needed'};
  }
  writes++;
  if(command._obj==='copyEffects'){clipboard=structuredClone(styles.get(active));return {};}
  if(command._obj==='pasteEffects'){
   for(const id of selected)styles.set(id,structuredClone(clipboard));
   if(fault==='post-write')styles.set(selected[0],'invalid');
   if(fault==='post-count')total++;
   if(fault==='post-position')positions.set(selected[0],[1,-1]);
   if(fault==='post-parent')positions.set(selected[0],[5,4]);
   if(fault==='post-selection')active=selected[0];
   return {};
  }
  assert.equal(command._obj,'set');assert.equal(command._options.dialogOptions,'display');
  assert.deepEqual(command.to,styles.get(active)||{_obj:'layerEffects',scale:{_unit:'percentUnit',_value:100}});return {};
 });}}};
 const api=create(ps,'session');
 const run=async command=>api.setLabel({command,target:await api.capture(),expires_at_ms:Date.now()+10000});
 await run('copyStyle');assert.equal(full,0);assert.equal(narrow,1);assert.deepEqual(clipboard,original);assert.equal(treeReads,0);
 await run('editStyle');assert.equal(full,0);assert.deepEqual(styles.get(1),original);
 selected=[2];active=2;await assert.rejects(run('copyStyle'),/没有可复制/);await run('editStyle');assert.equal(styles.has(2),false);
 selected=[2,3];active=3;treeReads=0;await run('pasteStyle');assert.deepEqual(styles.get(2),original);assert.deepEqual(styles.get(3),original);assert.equal(full,0);
 assert.equal(treeReads,0,'Multi-layer style paste checks only target positions and document count');assert.equal(commits,1);
 fault='legacy-position';await run('pasteStyle');assert.equal(treeReads,2,'Absent positions retain the full, before-and-after order check');
 selected=[1];active=1;
 for(const error of ['unsupported','throw']){fault=error;const before=full;await run('copyStyle');assert.equal(full,before+1);assert.deepEqual(clipboard,original);}
 for(const error of ['identity','malformed','invalid-style']){fault=error;const before=writes,reads=full;await assert.rejects(run('copyStyle'),/readback unavailable|target changed/);assert.equal(writes,before);assert.equal(full,reads,'Corrupt identities must not fall back');}
 fault='both';{const before=writes;await assert.rejects(run('copyStyle'),/readback unavailable/);assert.equal(writes,before);}
 fault='before-copy-target';{const before=writes;await assert.rejects(run('copyStyle'),/target changed/);assert.equal(writes,before);}
 selected=[2,3];active=3;
 for(const change of ['post-write','post-count','post-position','post-parent','post-selection']){
  fault=change;const before=rollbacks;
  const expected={'post-write':/图层状态读回不完整/,'post-count':/读回核验/,'post-position':/读回核验/,
   'post-parent':/target parent changed/,'post-selection':/target changed/};
  await assert.rejects(run('pasteStyle'),error=>!error.resultUnknown && expected[change].test(error.message));
  assert.equal(rollbacks,before+1);assert.deepEqual(styles.get(2),original);assert.equal(commits,2);
 }
 fault='post-write';
 rollbackFault=true;await assert.rejects(run('pasteStyle'),error=>error.resultUnknown===true);
 // A fresh, known fixture is required after an unverified rollback.
 styles.clear();for(const [key,value] of saved.styles)styles.set(key,structuredClone(value));
 ({positions,total,selected,active}=saved);
 fault='';rollbackFault=false;commitFault=true;
 const before=rollbacks;
 await assert.rejects(run('pasteStyle'),error=>error.resultUnknown===true && error.message==='Commit unconfirmed');
 assert.equal(rollbacks,before,'An unconfirmed commit cannot safely start a rollback or a new write');
 console.log('PASS style-only reads: absent effects, intact style dialog, multi-paste, read-only compatibility fallback, identity/corruption rejection, rollback and unknown');
}
main().catch(error=>{console.error(error);process.exitCode=1;});
