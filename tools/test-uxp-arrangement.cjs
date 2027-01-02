'use strict';
const assert=require('node:assert/strict');
const create=require('../uxp/offline-probe/src/arrangement.js');

function paths(x){
  const pt=_value=>({_unit:'pixelsUnit',_value});
  const at=x=>({_obj:'paint',horizontal:pt(x),vertical:pt(42)});
  return [{_obj:'pathComponent',shapeOperation:{_enum:'shapeOperation',_value:'add'},
    subpathListKey:[{closedSubpath:true,points:[x,x+6,x+10].map(n=>({
      anchor:at(n),forward:at(n+2),backward:at(n-2),smooth:true
    }))}]}];
}

function host(fault=''){
  let seq=1,history=5,groupId;
  const transactions=[],progress=[];
  const doc={id:11,layers:[],activeLayers:[]};
  const make=(x,rgb=null)=>{
    const layer={id:seq++,kind:'shape',opacity:100,rgb,paths:paths(x),
      bounds:{left:x,top:10,right:x+20,bottom:40},
      async duplicate(){
        const copy=make(x,this.rgb);
        doc.layers.push(copy);
        doc.activeLayers=[copy];
        return copy;
      }};
    return layer;
  };
  const original=make(10,[255,0,0]);
  doc.layers=[original];
  doc.activeLayers=[original];
  const sources=[original];
  if(fault.startsWith('path')){
    const second=make(40,[0,0,255]);
    sources.push(second);
    doc.layers=sources.slice();
    doc.activeLayers=sources.slice();
    if(fault==='path-count')second.paths[0].subpathListKey[0].points.pop();
    if(fault==='path-closed')second.paths[0].subpathListKey[0].closedSubpath=false;
    if(fault==='path-op')second.paths[0].shapeOperation._value='subtract';
    if(fault==='path-unit')second.paths[0].subpathListKey[0].points[0].anchor.horizontal._unit='unknown';
  }
  const target=async()=>({session:'s',document_id:doc.id,active_layer_id:doc.activeLayers[0].id,
    layer_ids:doc.activeLayers.map(l=>l.id)});
  const lookup=id=>doc.layers.find(l=>l.id===id);
  doc.createLayerGroup=async({fromLayers})=>{
    const group={id:seq++,kind:'group',layers:fromLayers.slice()};
    groupId=group.id;
    if(fault==='extra')group.layers.push(original);
    doc.layers=[group,...sources];
    doc.activeLayers=[group];
    return group;
  };
  const modal={reportProgress(step){
    progress.push(step);
    if(fault==='cancel-before' || fault==='cancel-last' && step.value>0)this.isCancelled=true;
  },hostControl:{
    async suspendHistory(){return 1;},
    async resumeHistory(id,commit){
      assert.equal(id,1);transactions.push(commit);
      if(fault==='commit' && commit || fault==='rollback' && !commit)throw Error('lost reply');
      if(commit)history++;
      else {doc.layers=sources.slice();doc.activeLayers=sources.slice();}
    }
  }};
  const ps={app:{activeDocument:doc},constants:{LayerKind:{GROUP:'group'}},core:{
    async executeAsModal(fn){try{return await fn(modal);}catch(e){throw Error(e.message);}}
  },action:{async batchPlay([op]){
    const row=op._target[0], cur=doc.activeLayers[0];
    if(row._property==='ID')return [{ID:history}];
    if(row._property==='pathContents')return [{pathContents:{pathComponents:lookup(op._target[2]._id).paths}}];
    if(row._ref==='path' && op._obj==='delete'){
      assert.ok(!sources.includes(cur));
      cur.paths=null;
      if(fault==='path-selection')doc.activeLayers=[original];
      return [{}];
    }
    if(row._ref==='path' && op._obj==='make'){
      assert.equal(cur.paths,null);
      assert.equal(op.at._value,'vectorMask');
      cur.paths=[];
      return [{}];
    }
    if(row._ref==='path' && op._obj==='set'){
      assert.equal(op._options.dialogOptions,'silent');
      assert.deepEqual(cur.paths,[]);
      assert.ok(!sources.includes(cur));
      cur.paths=structuredClone(op.to);
      if(fault==='path-drift')cur.paths[0].subpathListKey[0].points[0].forward.horizontal._value++;
      return [{}];
    }
    if(row._property==='XMPMetadataAsUTF8'){
      if(op._obj==='set')cur.xmp=fault==='xmp'?'':op.to.XMPMetadataAsUTF8;
      return [{XMPMetadataAsUTF8:cur.xmp}];
    }
    const src=lookup(row._id);
    if(op._obj==='get'){
      if(!src.rgb)return [{layerID:src.id,group:src.kind==='group',hasVectorMask:false}];
      const [red,grain,blue]=src.rgb;
      return [{layerID:src.id,hasVectorMask:true,adjustment:[{_obj:'solidColorLayer',
        color:{_obj:'RGBColor',red,grain,blue}}]}];
    }
    if(op._obj==='delete' && row._ref==='layer'){
      const idx=doc.layers.findIndex(l=>l.id===row._id);
      if(idx>=0)doc.layers.splice(idx,1);
      return [{}];
    }
    if(op._obj==='select'){doc.activeLayers=[src];return [{}];}
    assert.notEqual(cur.id,1);
    if(op._obj==='set'){
      const {red,grain,blue}=op.to.fillContents.color;
      cur.rgb=[red,grain,blue];return [{}];
    }
    if(op._obj==='move'){
      if(fault==='move'||fault==='rollback')return [{_obj:'error',message:'failed move'}];
      for(const side of ['left','right'])src.bounds[side]+=op.to.horizontal._value;
      for(const side of ['top','bottom'])src.bounds[side]+=op.to.vertical._value;
      return [{}];
    }
    throw Error('unexpected '+op._obj);
  }}};
  const tool=create(ps,'s',target);
  async function prepare(count=2){
    const {revision,target}=await tool.inspect();
    const items=Array.from({length:count},(_,i)=>({source:1,x:20+12*(i+1),y:31,width:20,height:30,
        opacity:70,angle:0,rgb:[0,255,0]}));
    return {arrangement:{revision,params:{mode:'line',count},items},expires_at_ms:Date.now()+8000,target:{...target}};
  }
  return {prepare,tool,doc,original,transactions,progress,modal,change(){history++;},group:()=>lookup(groupId)};
}
(async()=>{
  for(const n of [1,2,128]){
    const h=host(),cmd=await h.prepare(n);
    const result=await h.tool.apply(cmd);
    assert.equal(result.count,n);
    if(n<8)assert.deepEqual(h.progress,[]);
    else {
      assert.equal(h.progress[0].value,0);
      assert.equal(h.progress.at(-1).value,n/(n+1));
      assert.ok(h.progress.every((p,i)=>p.commandName && p.value<1 && (!i||p.value>h.progress[i-1].value)));
    }
    assert.deepEqual(h.transactions,[true]);
    assert.deepEqual(h.original.rgb,[255,0,0]);
    assert.equal(h.group().layers.length,n);
    assert.equal(h.group().layers[0].opacity,70);
    assert.deepEqual(h.group().layers[0].rgb,[0,255,0]);
    const read=await h.tool.inspect();
    assert.deepEqual(read.saved,cmd.arrangement.params);
    assert.equal(read.layers[0].id,1);
    await assert.rejects(h.tool.apply(cmd));
    assert.deepEqual(h.transactions,[true]);
  }
  for(const fault of ['cancel-before','cancel-last']){
    const h=host(fault),cmd=await h.prepare(16);
    await assert.rejects(h.tool.apply(cmd),/取消/);
    assert.deepEqual(h.transactions,fault==='cancel-before'?[]:[false]);
    assert.deepEqual(h.doc.layers,[h.original]);
    assert.deepEqual(h.doc.activeLayers,[h.original]);
    await assert.rejects(h.tool.apply(cmd),/过期/);
  }
  {
    const h=host(),cmd=await h.prepare(8);
    delete h.modal.reportProgress;
    assert.equal((await h.tool.apply(cmd)).count,8);
  }
  for(const edit of [
    (h,c)=>h.change(),(h,c)=>h.doc.id++,(h,c)=>h.original.locked=true,
    (h,c)=>h.original.bounds.right++,(h,c)=>c.target.session='old',
    (h,c)=>c.arrangement.revision='stale',(h,c)=>c.expires_at_ms=1,
    (h,c)=>c.arrangement.items[0].rgb=[0,1,256],(h,c)=>c.arrangement.items[1].source=2,
    (h,c)=>c.arrangement.items[0].y=NaN,(h,c)=>c.arrangement.items.length=129,
    (h,c)=>c.arrangement.items[0].opacity=-1,(h,c)=>h.doc.activeLayers=[]
  ]){
    const h=host(),cmd=await h.prepare();
    edit(h,cmd);
    await assert.rejects(h.tool.apply(cmd));
    assert.deepEqual(h.transactions,[]);
  }
  for(const fault of ['extra','move','xmp','commit','rollback']){
    const h=host(fault),cmd=await h.prepare(),uncertain=['commit','rollback'].includes(fault);
    await assert.rejects(h.tool.apply(cmd),error=>!!error.resultUnknown===uncertain);
    await assert.rejects(h.tool.apply(cmd));
    assert.deepEqual(h.transactions,[fault==='commit']);
    if(!uncertain)assert.deepEqual(h.doc.layers,[h.original]);
  }
  for(const fault of ['path','path-count','path-closed','path-op','path-unit','path-drift','path-end','path-selection']){
    const h=host(fault),cmd=await h.prepare(1);
    cmd.arrangement.params={mode:'blend',count:1,morph:true};
    Object.assign(cmd.arrangement.items[0],{end:fault==='path-end'?8:2,fraction:.5});
    if(fault==='path'){
      await h.tool.apply(cmd);
      const point=h.group().layers[0].paths[0].subpathListKey[0].points[0];
      assert.deepEqual(['anchor','forward','backward'].map(k=>point[k].horizontal._value),[25,27,23]);
      assert.deepEqual(h.transactions,[true]);
    }else{
      await assert.rejects(h.tool.apply(cmd));
      assert.deepEqual(h.transactions,['path-drift','path-selection'].includes(fault)?[false]:[]);
    }
    assert.deepEqual(h.original.paths,paths(10));
  }
  for(const fault of ['','source','count','path','morph','spacing','third']){
    const h=host(fault==='third'?'':'path'),cmd=await h.prepare(2);
    const params=cmd.arrangement.params={mode:'repeat',count:2,step:[12,6],scale:100,scale_y:100};
    for(const item of cmd.arrangement.items)item.source=fault==='source'||fault==='third'?1:2;
    if(fault==='count')params.count=3;
    if(fault==='path')params.path=[[1,1],[2,2]];
    if(fault==='morph')params.morph=true;
    if(fault==='spacing')params.spacing=2;
    if(fault){
      await assert.rejects(h.tool.apply(cmd),/第二个样本/);
      assert.deepEqual(h.transactions,[]);
    }else{
      const reply=await h.tool.apply(cmd);
      assert.equal(reply.count,2);
      assert.deepEqual(h.transactions,[true]);
      const reopened=await h.tool.inspect();
      assert.deepEqual(reopened.saved,params);
      assert.deepEqual(reopened.layers.map(x=>x.id),[1,2]);
    }
    assert.deepEqual(h.original.rgb,[255,0,0]);
  }
  // Ordinary Layer Group (without arr:source XMP) can be array-copied as a source, and replace_group updates an existing array group
  {
    const h=host();
    h.original.kind='group';h.original.rgb=null;h.original.layers=[];
    const inspected=await h.tool.inspect();
    assert.equal(inspected.saved,null);
    assert.equal(inspected.edit_group_id,undefined);
    assert.equal(inspected.layers.length,1);
    assert.equal(inspected.layers[0].id,h.original.id);
    assert.equal(inspected.layers[0].rgb,null);
    const items=[{source:h.original.id,x:60,y:25,width:20,height:30,opacity:100,angle:0,rgb:null}];
    const created=await h.tool.apply({expires_at_ms:Date.now()+10000,target:inspected.target,
      arrangement:{revision:inspected.revision,params:{mode:'line',count:1,step:[40,0]},items}});
    assert.equal(created.count,1);
    const oldGroupId=created.group_id;
    const reopened=await h.tool.inspect();
    assert.equal(reopened.edit_group_id,oldGroupId);
    assert.equal(reopened.layers[0].id,h.original.id);
    const items2=[{source:h.original.id,x:80,y:25,width:20,height:30,opacity:100,angle:0,rgb:null},
                  {source:h.original.id,x:140,y:25,width:20,height:30,opacity:100,angle:0,rgb:null}];
    const replaced=await h.tool.apply({expires_at_ms:Date.now()+10000,target:reopened.target,
      arrangement:{revision:reopened.revision,replace_group:true,params:{mode:'line',count:2,step:[60,0]},items:items2}});
    assert.equal(replaced.count,2);
    assert.notEqual(replaced.group_id,oldGroupId);
    assert.ok(!h.doc.layers.some(l=>l.id===oldGroupId),'old arrangement group must be deleted on replace_group');
    assert.ok(h.doc.layers.some(l=>l.id===h.original.id),'original source group must remain intact');
  }
  console.log('PASS arrangement: 1..128, group sources, replace_group, two-sample repeats, vector paths, XMP, identity, stale plan, rollback and lost exits');
})().catch(e=>{console.error(e);process.exitCode=1;});
