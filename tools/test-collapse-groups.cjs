const assert=require('node:assert/strict');
const create=require('../uxp/offline-probe/labels.js');
const doc={id:90,mode:'RGB',bitsPerChannel:8,layers:[]};
function add(id,parent=null,kind='pixel'){
  const layer={id,parent,kind,layers:[],expanded:true};
  (parent||doc).layers.push(layer);
  return layer;
}
const outer=add(10,null,'group'),nested=add(11,outer,'group'),a=add(12,nested),b=add(13,nested);
const other=add(20,null,'group'),c=add(21,other,'text'),root=add(30),unrelated=add(40,null,'group');
const groups=[outer,nested,other,unrelated],writes=[],selects=[];
const byId=new Map([...groups,a,b,c,root].map(l=>[l.id,l]));
let fault='',cancel=false,batched=0;
const ps={app:{documents:[doc],activeDocument:doc},constants:{
  LayerKind:{GROUP:'group',NORMAL:'pixel',TEXT:'text'},DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8}},
  core:{executeAsModal:async f=>f({isCancelled:cancel})},
  action:{batchPlay:async list=>list.map(item=>{
    const [prop,ref]=item._target._ref || item._target;
    if(item._obj==='select'){
      if(item._target.length>2){
        assert.equal(item._target.at(-1)._id,doc.id);
        assert.equal(item.makeVisible,false);
        assert.equal(item.selectionModifier,undefined);
        const ordered=item._target.slice(0,-1).map(r=>byId.get(r._id)).sort((x,y)=>y.index-x.index);
        doc.activeLayers=ordered;
        batched++;
        return {};
      }
      assert.equal(ref._id,doc.id);
      assert.equal(item.makeVisible,false);
      const next=byId.get(prop._id);
      assert.ok(next);
      selects.push(next.id);
      if(fault==='select' && next===other || fault==='restore' && next===c)return {_obj:'error'};
      doc.activeLayers=[next,...(item.selectionModifier?doc.activeLayers:[])];
      return {};
    }
    if(item._obj==='multiGet'){
      const [layer,document]=item._target._ref;
      assert.equal(document._id,doc.id);
      const source=byId.get(layer._id);
      if(!source)return {_obj:'error'};
      if(item.extendedReference[0].includes('layerSectionExpanded') && !item.extendedReference[0].includes('parentLayerID')){
        if(fault==='missing-index')return {layerID:source.id,layerSectionExpanded:source.expanded};
        if(fault==='wrong-id')return {layerID:outer.id,layerSectionExpanded:false,itemIndex:source.index};
        return {layerID:source.id,layerSectionExpanded:source.expanded,itemIndex:source.index};
      }
      return {layerID:source.id,parentLayerID:source.parent?.id??-1,itemIndex:source.index,
        ...(item.extendedReference[0].includes('layerSectionExpanded') && fault!=='malformed'?{layerSectionExpanded:source.expanded}:{}),
        layerSection:{_value:source.kind==='group'?'layerSectionStart':'layerSectionContent'}};
    }
    if(prop._property==='documentID')return {documentID:doc.id};
    if(prop._property==='targetLayersIDs')return {targetLayersIDs:doc.activeLayers.map(l=>({_ref:'layer',_id:l.id}))};
    if(prop._property==='layerID')return {layerID:doc.activeLayers[0].id};
    assert.equal(prop._property,'layerSectionExpanded');
    const group=groups.find(g=>g.id===ref._id);
    assert.ok(group);
    if(item._obj==='get')return fault==='malformed'?{}:{layerSectionExpanded:group.expanded};
    assert.equal(item._obj,'set');
    writes.push([group.id,item.to]);
    if(fault==='reject' && group===other)return {_obj:'error'};
    group.expanded=item.to;
    if(fault==='lost')throw Error('No return');
    return {};
  })}};
const api=create(ps,'session');
async function prepare(...layers){
  doc.activeLayers=layers;
  const snapshot=api.selectionContext();
  return {command:'collapseGroups',expires_at_ms:Date.now()+5000,
    target:{...await api.capture(),collapse_group_ids:snapshot.collapse_group_ids}};
}
async function main(){
  const one=await prepare(a);
  assert.deepEqual(one.target.collapse_group_ids,[11]);
  assert.equal((await api.setLabel(one)).count,1);
  assert.deepEqual(writes,[[11,false]]);
  assert.ok(outer.expanded && unrelated.expanded);
  assert.equal((await api.setLabel(await prepare(nested))).count,0);
  assert.equal(writes.length,1);
  nested.expanded=true;other.allLocked=true;
  const multi=await prepare(c,a,root,b);
  assert.deepEqual(multi.target.collapse_group_ids,[11,20]);
  assert.equal((await api.setLabel(multi)).count,2);
  assert.deepEqual(writes.slice(1),[[11,false],[20,false]]);
  assert.deepEqual(doc.activeLayers.map(l=>l.id),[21,12,30,13]);
  assert.ok(outer.expanded && unrelated.expanded);
  assert.equal((await prepare(root)).target.collapse_group_ids,undefined);
  await assert.rejects(api.setLabel(await prepare(root)),/请选择/);
  nested.expanded=other.expanded=true;
  const stale=await prepare(a);
  a.parent=other;
  await assert.rejects(api.setLabel(stale),/所在组已改变/);
  a.parent=nested;doc.activeLayers=[b];
  await assert.rejects(api.setLabel(stale),/目标已改变/);
  await assert.rejects(api.setLabel({...await prepare(a),expires_at_ms:1}),/expired/);
  cancel=true;await assert.rejects(api.setLabel(await prepare(a)),/Cancelled/);cancel=false;
  fault='malformed';await assert.rejects(api.setLabel(await prepare(a)),/无法核对/);
  assert.equal(writes.length,3);
  fault='reject';await assert.rejects(api.setLabel(await prepare(a,c)),/已核对原展开状态/);
  assert.deepEqual(writes.slice(3),[[11,false],[20,false],[11,true]]);
  assert.ok(groups.every(g=>g.expanded));
  fault='lost';await assert.rejects(api.setLabel(await prepare(other)),e=>e.resultUnknown===true);
  assert.deepEqual(writes.slice(6),[[20,false]]);
  assert.equal(selects.length,0,'panel keeps layer selection');
  fault='';other.expanded=true;
  const direct={command:'collapseGroups',capture_current:true,capture_session:'session',expires_at_ms:Date.now()+5000};
  const press=async()=>api.setLabel({...direct,target:await api.captureGroupTarget()});
  const originalPlay=ps.action.batchPlay;
  let calls=0;
  doc.activeLayers=[a,c,b,root];
  let bind;
  ps.action.batchPlay=(list,options)=>{bind={list,options};return originalPlay(list,options);};
  await api.captureKnownStyleTarget();
  assert.equal(bind.options.synchronousExecution,undefined,'unchanged clipboard scheduling');
  await api.captureGroupTarget();
  assert.equal(bind.options.synchronousExecution,undefined,'unknown selection remains asynchronous');
  await api.captureGroupTarget(true);
  assert.equal(bind.options.synchronousExecution,true);
  assert.deepEqual(bind.list.map(x=>x._target[0]._property),
    ['documentID','targetLayersIDs','layerID','targetLayersIDs','documentID']);
  const previous={session:'session',document_id:doc.id,layer_ids:[12,13,21,30]};
  assert.equal(await api.groupSelectionUnchanged(previous),true);
  assert.deepEqual(bind.list.map(x=>x._target[0]._property),['documentID','targetLayersIDs']);
  assert.equal(await api.groupSelectionUnchanged({...previous,session:'expired'}),false);
  assert.equal(await api.groupSelectionUnchanged({...previous,document_id:91}),false);
  doc.activeLayers=[a,b,c,a];
  assert.equal(await api.groupSelectionUnchanged(previous),false);
  doc.activeLayers=[a,c,b,other];
  assert.equal(await api.groupSelectionUnchanged(previous),false);
  doc.activeLayers=[a,c,b,root];
  ps.action.batchPlay=(list,options)=>{calls++;return originalPlay(list,options);};
  const result=await press();
  assert.equal(calls,4,'capture, parent, group state, and verified fold');
  calls=0;
  assert.deepEqual(result.group_ids,[11,20]);
  assert.equal(result.count,2);
  assert.deepEqual(writes.slice(7),[[11,false],[20,false]]);
  assert.deepEqual(selects,[20,11]);
  assert.deepEqual(doc.activeLayers.map(l=>l.id),[11,20]);
  assert.equal(result.expanded,false);
  assert.equal(result.selected_groups,true);
  let readSize=0;
  ps.action.batchPlay=(list,options)=>{
    calls++;
    if(list.some(v=>v._obj==='multiGet') && list.every(v=>v._obj==='get'||v._obj==='multiGet'))readSize=list.length;
    return originalPlay(list,options);
  };
  const reopened=await press();
  assert.equal(readSize,3+2+4,'group states travel with their membership');
  assert.equal(calls,3,'capture, membership, and verified expansion with original selection');
  ps.action.batchPlay=originalPlay;
  assert.equal(reopened.expanded,true);
  assert.equal(reopened.restored_layers,4);
  assert.deepEqual(doc.activeLayers.map(l=>l.id),[12,30,21,13],'active layer first, includes loose layer');
  assert.deepEqual(writes.slice(9),[[11,true],[20,true]]);
  assert.deepEqual(selects,[20,11,13,21,30,12],'second press restores all layers with primary last');
  doc.activeLayers=[nested,other];
  other.expanded=false;
  assert.equal((await press()).expanded,false);
  assert.deepEqual(writes.slice(11),[[11,false]],'mixed selection folds open groups only');
  assert.equal((await press()).expanded,true);
  doc.activeLayers=[b];
  assert.equal((await press()).expanded,false);
  assert.deepEqual(doc.activeLayers,[nested]);
  assert.equal((await press()).expanded,true);
  assert.deepEqual(doc.activeLayers,[b]);
  assert.ok(outer.expanded && unrelated.expanded);
  doc.activeLayers=[b,a];
  assert.equal((await press()).count,1);
  assert.deepEqual(doc.activeLayers,[nested]);
  assert.equal((await press()).count,1);
  assert.deepEqual(doc.activeLayers,[b,a]);
  doc.activeLayers=[root,a,c];
  await press();
  assert.equal((await press()).restored_layers,3);
  assert.deepEqual(doc.activeLayers,[root,c,a]);
  doc.activeLayers=[a,c];
  await press();
  a.parent=other;
  assert.equal((await press()).restored_layers,0);
  assert.deepEqual(doc.activeLayers,[nested,other],'moved layer cancels entire restore');
  a.parent=nested;
  doc.activeLayers=[b];
  await press();
  byId.delete(b.id);
  assert.equal((await press()).restored_layers,0);
  assert.deepEqual(doc.activeLayers,[nested]);
  byId.set(b.id,b);
  for(const invalidate of [
    ()=>api.groupEvent('select',{_target:[{_ref:'document'}]}),
    ()=>api.groupEvent('select',{_target:[{_ref:'layer',_id:c.id}]}),
    ()=>api.observeGroups({document_id:doc.id,layer_ids:[c.id]}),
    ()=>{doc.activeLayers=[other];api.observeGroups(null,api.selectionMatches);doc.activeLayers=[nested];},
    ()=>api.observeGroups(null,()=>{throw Error('Host busy');}),
    ()=>api.groupEvent('close'),
  ]){
    doc.activeLayers=[a];await press();invalidate();
    assert.equal((await press()).restored_layers,0);
    assert.deepEqual(doc.activeLayers,[nested]);
  }
  doc.activeLayers=[a,c];await press();
  doc.activeLayers=[other,nested];
  assert.equal((await press()).restored_layers,0,'active group changed');
  assert.deepEqual(doc.activeLayers,[other,nested]);
  doc.activeLayers=[a,c];await press();
  fault='restore';
  await assert.rejects(press(),/已核对原展开状态/);
  assert.deepEqual(doc.activeLayers,[nested,other]);
  assert.ok(!nested.expanded&&!other.expanded);
  fault='';
  assert.equal((await press()).restored_layers,0,'failed recovery cannot survive to another press');
  doc.activeLayers=[c,a];
  fault='select';
  await assert.rejects(press(),/已核对原展开状态和选择/);
  assert.deepEqual(doc.activeLayers,[c,a]);
  assert.ok(groups.every(g=>g.expanded));
  fault='reject';
  await assert.rejects(press(),/已核对原展开状态和选择/);
  assert.deepEqual(doc.activeLayers,[c,a]);
  assert.ok(groups.every(g=>g.expanded));
  fault='';
  a.index=6;b.index=7;c.index=10;root.index=2;
  doc.activeLayers=[c,a,b,root];await press();await press();
  assert.equal(batched,1);
  assert.deepEqual(doc.activeLayers,[c,b,a,root]);
  doc.activeLayers=[a,b,c];await press();await press();
  assert.equal(batched,1,'non-topmost primary requires ordered selection');
  assert.deepEqual(doc.activeLayers,[a,c,b]);
  const many=Array.from({length:32},(_,i)=>add(100+i,nested));
  many.forEach(layer=>byId.set(layer.id,layer));
  const play=ps.action.batchPlay;
  let reads=0;
  ps.action.batchPlay=(commands,options)=>{
    assert.notEqual(options?.synchronousExecution,true,'large selection keeps asynchronous scheduling');
    if(commands[0]._obj==='get')reads++;
    return play(commands);
  };
  const siblings=nested.layers,all=doc.layers;
  const forbidden={get(){throw Error('Shortcut must not scan siblings or the document');}};
  Object.defineProperty(nested,'layers',{...forbidden,configurable:true});
  Object.defineProperty(doc,'layers',{...forbidden,configurable:true});
  doc.activeLayers=many;
  await press();
  assert.deepEqual(doc.activeLayers,[nested]);
  api.observeGroups({document_id:doc.id,layer_ids:[nested.id]});
  api.observeGroups(null,api.selectionMatches);
  assert.equal((await press()).restored_layers,32);
  assert.equal(doc.activeLayers[0],many[0]);
  assert.deepEqual(new Set(doc.activeLayers),new Set(many));
  assert.ok(reads<=8,'one active ID read for the multi-selection and at most seven modal read batches');
  Object.defineProperty(nested,'layers',{value:siblings,configurable:true});
  Object.defineProperty(doc,'layers',{value:all,configurable:true});
  ps.action.batchPlay=play;
  doc.activeLayers=[a,c];
  api.observeGroups({session:'session',document_id:doc.id,layer_ids:[a.id,c.id],collapse_group_ids:[nested.id,other.id]});
  calls=0;
  ps.action.batchPlay=(list,options)=>{calls++;return originalPlay(list,options);};
  assert.equal((await press()).count,2);
  assert.equal(calls,3,'read parent membership and verified group states together');
  assert.equal((await press()).restored_layers,2);
  nested.index=8;other.index=11;
  const start=batched;
  await press();
  assert.equal(batched,start,'non-topmost parent must preserve activation order');
  assert.equal(doc.activeLayers[0],nested);
  await press();
  doc.activeLayers=[c,a];calls=0;
  await press();
  assert.equal(batched,start+1,'select topmost active group and siblings together');
  assert.equal(calls,3);
  assert.equal(doc.activeLayers[0],other);
  assert.equal((await press()).restored_layers,2);
  for(const issue of ['missing-index','wrong-id']){
    const count=batched;fault=issue;calls=0;
    await press();
    assert.equal(batched,count,'untrusted positions cannot select groups together');
    assert.equal(calls,issue==='wrong-id'?4:3);
    fault='';await press();
  }
  doc.activeLayers=[a,c];
  calls=0;
  a.parent=other;
  assert.deepEqual((await press()).group_ids,[other.id],'old parent hint cannot authorize a write');
  assert.equal(calls,4,'fresh group state needed when parent changed');
  assert.equal((await press()).restored_layers,2);
  assert.equal(nested.expanded,true,'unrelated group stays open');
  a.parent=nested;
  doc.activeLayers=[a];
  api.observeGroups({session:'session',document_id:doc.id,layer_ids:[a.id],collapse_group_ids:[unrelated.id]});
  ps.action.batchPlay=(list,options)=>originalPlay(list,options).then(rows=>rows.map((row,i)=>
    list[i]._obj==='get' && list[i]._target[1]._id===unrelated.id?{_obj:'error'}:row));
  assert.deepEqual((await press()).group_ids,[nested.id],'disappeared hint does not poison the parent read');
  assert.equal((await press()).restored_layers,1);
  ps.action.batchPlay=play;
  const total=writes.length;
  ps.action.batchPlay=async commands=>{
    const rows=await play(commands);
    rows[4]={documentID:doc.id+1};
    return rows;
  };
  await assert.rejects(press(),/图层组目标已改变/);
  ps.action.batchPlay=play;
  doc.activeLayers=[root];
  await assert.rejects(api.setLabel({...direct,target:await api.capture()}),/请选择/);
  assert.equal(writes.length,total);
  console.log('PASS menu collapse, shortcut select & toggle, mixed, locked, stale, rollback and unknown receipt');
}
main().catch(e=>{console.error(e);process.exitCode=1;});
