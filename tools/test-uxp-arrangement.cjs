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
      async move(other,placement){
        assert.equal(placement,'before');assert.equal(this.parent,other.parent);
        const list=this.parent.layers;
        list.splice(list.indexOf(this),1);list.splice(list.indexOf(other),0,this);
      },
      async duplicate(){
        const copy=make(x,this.rgb);
        copy.paths=structuredClone(this.paths);
        if(this.parent)copy.parent=this.parent;
        (this.parent||doc).layers.push(copy);
        doc.activeLayers=[copy];
        return copy;
      }};
    return layer;
  };
  const original=make(10,[255,0,0]);
  doc.layers=[original];
  doc.activeLayers=[original];
  const sources=[original];
  if(fault.startsWith('fit')){
    const path=(cx,count,reverse=false)=>{
      const out=paths(cx),pt=_value=>({_unit:'pixelsUnit',_value});
      const xy=(x,y)=>({_obj:'paint',horizontal:pt(x),vertical:pt(y)});
      out[0].subpathListKey[0].points=Array.from({length:count},(_,i)=>{
        const angle=2*Math.PI*(reverse?1-i:i)/count;
        const r=count===10 && i%2 ? 5 : 10;
        const x=cx+r*Math.cos(angle),y=25+r*Math.sin(angle);
        const tangent=count===4?(reverse?-5.522847:5.522847):0;
        const dx=-tangent*Math.sin(angle),dy=tangent*Math.cos(angle);
        return {anchor:xy(x,y),forward:xy(x+dx,y+dy),backward:xy(x-dx,y-dy),smooth:count===4};
      });
      return out;
    };
    original.paths=path(20,4);
    const second=make(40,[0,255,0]),third=make(70,[0,0,255]);
    second.paths=path(50,10,true);third.paths=path(80,3);
    if(fault==='fit-reverse')second.paths=path(50,4,true);
    if(fault==='fit-seam'){
      original.paths=path(20,10);
      second.paths=path(50,10);
      const points=second.paths[0].subpathListKey[0].points;
      points.push(points.shift());points.reverse();points.push(points.shift());
    }
    if(fault==='fit-open')second.paths[0].subpathListKey[0].closedSubpath=false;
    if(fault==='fit-stray'){
      const extra=structuredClone(original.paths[0]);
      delete extra.subpathListKey[0].closedSubpath;
      extra.subpathListKey[0].points.length=1;
      original.paths.push(extra);
      second.paths[0].subpathListKey.push(structuredClone(extra.subpathListKey[0]));
    }
    sources.push(second,third);
    doc.layers=sources.slice();doc.activeLayers=sources.slice();
  }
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
  const lookup=id=>doc.layers.flatMap(l=>[l,...(l.layers||[])]).find(l=>l.id===id);
  doc.createLayerGroup=async({fromLayers})=>{
    const group={id:seq++,kind:'group',layers:fromLayers.slice()};
    groupId=group.id;
    if(fault==='extra')group.layers.push(original);
    doc.layers=[group,...doc.layers.filter(l=>!fromLayers.includes(l))];
    for(const layer of fromLayers)Object.defineProperty(layer,'parent',{value:group,configurable:true,writable:true});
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
  const ps={app:{activeDocument:doc},constants:{LayerKind:{GROUP:'group',SMARTOBJECT:'smart'},ElementPlacement:{PLACEBEFORE:'before'}},core:{
    async executeAsModal(fn){try{return await fn(modal);}catch(e){throw Error(e.message);}}
  },action:{async batchPlay([op]){
    const row=op._target?.[0], cur=doc.activeLayers[0];
    if(op._obj==='newPlacedLayer'){
      assert.equal(cur.kind,'group');
      assert.ok(!cur.layers.some(layer=>sources.includes(layer)));
      if(fault==='fit-conversion')return [{_obj:'error',message:'conversion failed'}];
      const obj={id:seq++,kind:fault==='fit-type'?'shape':'smart',contents:cur.layers};
      doc.layers=[obj,...sources];doc.activeLayers=[obj];
      return [{}];
    }
    if(row._property==='ID')return [{ID:history}];
    if(row._property==='pathContents')return [{pathContents:{pathComponents:structuredClone(lookup(op._target[2]._id).paths)}}];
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
      return [{XMPMetadataAsUTF8:(lookup(op._target[1]._id)||cur).xmp}];
    }
    if(row._property==='layerEffects'){
      lookup(op._target[1]._id).fx=structuredClone(op.to);
      return [{}];
    }
    const src=lookup(row._id);
    if(op._obj==='get'){
      if(src.gradient)return [{layerID:src.id,hasVectorMask:true,adjustment:[src.gradient]}];
      if(!src.rgb)return [{layerID:src.id,group:src.kind==='group',hasVectorMask:false}];
      const [red,grain,blue]=src.rgb;
      return [{layerID:src.id,layerEffects:src.fx,hasVectorMask:true,adjustment:[{_obj:'solidColorLayer',
        color:{_obj:'RGBColor',red,grain,blue}}]}];
    }
    if(op._obj==='delete' && row._ref==='layer'){
      const list=(src.parent||doc).layers;
      const idx=list.findIndex(l=>l.id===row._id);
      if(idx>=0)list.splice(idx,1);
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
  for(const quantize of [Math.trunc,Math.round]){
    const h=host('fit');
    Object.assign(h.doc,{width:2400,height:1600,resolution:72});
    const cmd=await h.prepare();
    const item=(source,end,x)=>({source,end,x,y:25,opacity:100,width:20,height:30,angle:0,rgb:null,fraction:.5});
    const params={mode:'blend',count:1,fit:true,morph:true,group_sources:true};
    const initial=[item(1,2,35),item(2,3,65)];
    Object.assign(cmd.arrangement,{params,items:initial});
    await h.tool.apply(cmd);
    const group=h.group(),mid=group.layers[1];
    mid.paths[0].subpathListKey[0].points[0].forward.horizontal._value+=2.00051;
    const edited=structuredClone(mid.paths),r=await h.tool.inspect();
    assert.deepEqual(r.keys,[mid.id]);
    assert.deepEqual(r.knots,[0,.5,1,2]);
    await h.tool.apply({...cmd,target:r.target,arrangement:{revision:r.revision,params,replace_group:true,
      items:[item(1,mid.id,27),item(mid.id,2,42),item(2,3,65)]}});
    assert.equal(group.layers[2],mid);
    assert.deepEqual(mid.paths,edited);
    // Round-trip all relay handles through the file's 8.24 coordinate format.
    for(const layer of group.layers)if(layer.id>3){
      for(const p of layer.paths[0].subpathListKey[0].points){
        for(const v of [p.anchor,p.forward,p.backward]){
          for(const [axis,extent] of [['horizontal',2400],['vertical',1600]]){
            const c=v[axis];
            c._value=quantize(c._value/extent*2**24)*extent/2**24;
          }
        }
      }
    }
    assert.notDeepEqual(mid.paths,edited);
    const reopened=await h.tool.inspect();
    assert.deepEqual(reopened.keys,[mid.id]);assert.ok(!reopened.relays.some(l=>l.changed));
    const release=await h.tool.inspect({revision:reopened.revision,keys:[]});
    assert.deepEqual(release.keys,[]);
    assert.ok(group.layers.includes(mid));
    await h.tool.apply({...cmd,target:release.target,arrangement:{revision:release.revision,params,replace_group:true,items:initial}});
    assert.ok(!group.layers.includes(mid));
    assert.deepEqual((await h.tool.inspect()).keys,[]);
    await assert.rejects(h.tool.inspect({revision:r.revision,keys:[mid.id]}),/改变/);
    // A second edit after preview cannot be discarded by an older update.
    const snapshot=await h.tool.inspect(),both=[group.layers[1],group.layers[3]];
    for(const relay of both)relay.paths[0].subpathListKey[0].points[1].anchor.vertical._value+=1;
    const members=group.layers.map(l=>l.id),changes=h.transactions.length;
    await assert.rejects(h.tool.apply({...cmd,target:snapshot.target,arrangement:{
      revision:snapshot.revision,params,replace_group:true,items:initial
    }}),/中间层路径已改变/);
    assert.equal(h.transactions.length,changes);
    assert.deepEqual(group.layers.map(l=>l.id),members);
    const refreshed=await h.tool.inspect();
    assert.deepEqual(refreshed.keys,both.map(l=>l.id));
    const partial=await h.tool.inspect({revision:refreshed.revision,keys:[both[1].id]});
    assert.deepEqual(partial.knots,[0,1,1.5,2]);
    assert.deepEqual(partial.keys,[both[1].id]);
  }
  {
    const h=host('fit');
    const gradient={_obj:'gradientLayer',gradient:{
      colors:[0,4096].map(location=>({location,color:{_obj:'RGBColor',red:location?255:0,grain:50,blue:0}})),
      transparency:[0,4096].map(location=>({location,opacity:{_value:location?100:0}}))}};
    h.doc.layers[0].gradient=gradient;
    const [image]=(await h.tool.inspect()).images;
    assert.equal(image.id,h.doc.layers[0].id);
    assert.equal(image.pixels.length,image.width*image.height);
    const left=image.pixels[0],right=image.pixels[image.width-1];
    assert.ok((left&255)<5 && (right&255)>250 && left>>>24<5 && right>>>24>250);
    gradient.reverse=true;
    assert.equal((await h.tool.inspect()).images[0].pixels[0],right);
    gradient.gradient.colors[1].color._obj='unknown';
    assert.deepEqual((await h.tool.inspect()).images,[]);
  }
  for(const fault of ['fit','fit-reverse','fit-seam','fit-smart','fit-open','fit-changed','fit-order','fit-conversion','fit-type','fit-only','fit-hole','fit-stray','fit-pin','fit-cross','fit-absent']){
    const h=host(fault),cmd=await h.prepare(1);
    if(fault==='fit-hole')for(const layer of h.doc.layers){
      const hole=structuredClone(layer.paths[0]);
      hole.shapeOperation._value='subtract';
      for(const pt of hole.subpathListKey[0].points)for(const k of ['anchor','forward','backward']){
        const cx=layer.bounds.left+10;
        pt[k].horizontal._value=cx+(pt[k].horizontal._value-cx)*.25;
        pt[k].vertical._value=25+(pt[k].vertical._value-25)*.25;
      }
      layer.paths.push(hole);
    }
    const read=await h.tool.inspect();
    assert.equal(read.smart_output,true);
    if(fault==='fit-open')assert.ok(!read.fit_preview && read.fit_error);
    else assert.equal(read.fit_preview.length,2);
    const smart=['fit-smart','fit-conversion','fit-type'].includes(fault);
    const {arrangement:a}=cmd;
    a.revision=read.revision;
    a.params={mode:'blend',morph:true,fit:true,smart_object:smart,include_sources:true,count:1};
    if(fault==='fit-pin'){
      assert.deepEqual(read.fit_guides.map(loops=>loops[0].map(side=>side.length)),[[4,10],[10,3]]);
      a.params.pins=[[0,0,0,200000],[0,0,500000,700000],[1,0,125000,950000]];
      a.params.rotate_handles=true;
    }
    if(fault==='fit-cross')a.params.pins=[[0,0,0,0],[0,0,250000,800000],[0,0,500000,200000]];
    if(fault==='fit-absent')a.params.pins=[[0,1,0,0]];
    if(fault==='fit-hole')a.params.pins=[[0,1,50000,50000]];
    a.items=[];
    for(let i=1;i<=3;i++){
      const item={source:i,x:20+(i-1)*30,y:25,opacity:100,width:20,height:30,angle:0,rgb:null};
      a.items.push({...item,original:true});
      if(i<3)a.items.push({...item,x:item.x+15,end:i+1,fraction:.5});
    }
    if(fault==='fit-order')a.items[2].source=1;
    if(fault==='fit-only'){a.params.include_sources=false;a.items=a.items.filter(row=>!row.original);}
    if(fault==='fit-changed')h.original.paths[0].subpathListKey[0].points[0].anchor.horizontal._value+=1;
    const before=structuredClone(h.doc.layers.map(l=>l.paths));
    if(['fit-open','fit-changed','fit-order','fit-conversion','fit-type','fit-cross','fit-absent'].includes(fault)){
      await assert.rejects(h.tool.apply(cmd),undefined,fault);
      assert.deepEqual(h.transactions,smart?[false]:[]);
    }else{
      const proof=await h.tool.apply(cmd);
      assert.equal(proof.smart_object,smart);assert.equal(proof.fit,true);
      const result=h.doc.activeLayers[0],copies=smart?result.contents:result.layers;
      assert.equal(copies.length,fault==='fit-only'?2:5);
      if(fault!=='fit-only')assert.deepEqual(copies.filter((l,i)=>i%2===0).map(l=>l.paths),before);
      if(fault==='fit-hole')assert.equal(copies[1].paths[1].shapeOperation._value,'subtract');
      if(fault==='fit-stray'){
        assert.equal(copies[1].paths.length,1);
        assert.equal(copies[1].paths[0].subpathListKey.length,1);
        assert.equal(copies[0].paths.length,2);
      }
      const pts=copies[fault==='fit-only'?0:1].paths[0].subpathListKey[0].points;
      if(fault==='fit-pin'){
        const first=pts[0].anchor;
        assert.ok(Number.isFinite(first.horizontal._value) && Number.isFinite(first.vertical._value));
        assert.ok(Math.abs(first.vertical._value-25)>2);
        assert.ok(pts.every(p=>!('paired' in p)));
      }else if(fault==='fit-seam'){
        assert.equal(pts.length,10);
        assert.ok(read.fit_preview[0][0].every(([x,y,u,v])=>x===u && y===v));
        for(const [i,p] of pts.entries()){
          const a=before[0][0].subpathListKey[0].points[i].anchor;
          assert.ok(Math.abs(p.anchor.horizontal._value-a.horizontal._value-15)<1e-6);
          assert.ok(Math.abs(p.anchor.vertical._value-a.vertical._value)<1e-6);
        }
      }else if(fault==='fit-reverse'){
        assert.equal(pts.length,4);
        assert.ok(Math.abs(pts[0].anchor.horizontal._value-45)<.001);
        assert.ok(Math.abs(pts[0].forward.vertical._value-30.522847)<.001);
      }else assert.ok(pts.length>=10 && pts.length<=14);
      assert.deepEqual(h.transactions,[true]);
      const reopened=await h.tool.inspect();
      assert.deepEqual(reopened.saved,a.params);
      assert.equal(!!reopened.edit_group_id,!smart);
    }
    assert.deepEqual(h.doc.layers.slice(-3).map(l=>l.paths),before);
  }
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
  {
    const h=host(),cmd=await h.prepare();
    cmd.arrangement.params.group_sources=true;
    const first=await h.tool.apply(cmd),group=h.group(),name=group.name;
    assert.match(name,/ · A[0-9A-Z]+$/);
    assert.equal(group.layers.length,3);assert.equal(group.layers[0],h.original);
    group.layers[1].fx={_obj:'layerEffects',dropShadow:{enabled:true},
      innerShadowMulti:[{enabled:false,present:false,transferSpec:{_obj:'shapeCurveType',name:'Linear'}}],
      solidFillMulti:[{enabled:false,present:true,opacity:{_value:30}}]};
    const read=await h.tool.inspect();
    const next=await h.tool.apply({...cmd,target:read.target,arrangement:{...cmd.arrangement,
      revision:read.revision,replace_group:true}});
    assert.equal(next.group_id,first.group_id);assert.equal(group.name,name);
    assert.equal(group.layers.length,3);assert.equal(group.layers[0],h.original);
    assert.equal(group.layers[1].fx.dropShadow.enabled,true);
    assert.equal(group.layers[1].fx.innerShadowMulti,undefined);
    assert.equal(group.layers[1].fx.solidFillMulti[0].opacity._value,30);
    group.layers.push({id:500});
    await assert.rejects(h.tool.inspect(),/成员/);
  }
  console.log('PASS arrangement: modifier, group identity, effects, 1..128, groups, smart objects, fitted paths, holes, winding, repeats, XMP, stale plan, rollback and lost exits');
})().catch(e=>{console.error(e);process.exitCode=1;});
