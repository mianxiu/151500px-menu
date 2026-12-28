const assert = require('node:assert/strict');
const create = require('../uxp/offline-probe/src/dimension.js');
const marker = 'https://15100px.menu/ns/dimension/1.0/';

function fixture({bg=false, legacy=false, partial=false, selected=43, change='', count=311}={}) {
  const outer={id:1,kind:'group',name:'Reference',layers:[]};
  const inner={id:2,kind:'group',name:'  Dimensions  ',layers:[],parent:outer};
  outer.layers.push(inner);
  for(let id=3;id<=count;id++)inner.layers.push({id,kind:'pixel',parent:inner});
  const rows=[];
  function emit(l){
    const group=l.kind==='group';
    rows.push({layerID:l.id,parentLayerID:l.parent?.id??-1,name:l.name||'normal',
      layerSection:{_value:group?'layerSectionStart':'layerSectionContent'}});
    if(group){
      l.layers.forEach(emit);
      rows.push({layerSection:{_value:'layerSectionEnd'}});
    }
  }
  emit(outer);
  const roots=[outer];
  if(bg){const l={id:9999,kind:'pixel'};roots.push(l);emit(l);}
  rows.reverse().forEach((row,i)=>row.itemIndex=i+1);
  const doc={id:8,width:4,height:3,resolution:72,activeLayers:[inner.layers[selected-3]],
    get layers(){if(!legacy)throw Error('unexpected host tree walk');return roots;}};
  let history=33,hidden=false,disposed=0;
  const lookups=[],events=[],stored=new Map([[43,marker+'child']]);
  const target={session:'s',document_id:8,active_layer_id:selected,layer_ids:[selected]};
  const ps={app:{documents:[doc],activeDocument:doc},constants:{LayerKind:{GROUP:'group'}},
    action:{batchPlay:async(commands,options)=>{
      const c=commands[0],prop=c._target?.[0]?._property;
      if(prop==='ID')return [{ID:history}];
      if(prop==='numberOfLayers')return [{numberOfLayers:rows.length-Number(bg)},{hasBackgroundLayer:bg}];
      if(c._obj==='multiGet'){
        if(c._target._ref[0]._ref==='layer')return [{layerID:2,layerSection:{_value:'layerSectionStart'},visible:true}];
        assert.equal(c.extendedReference[1].index,bg?0:1);
        assert.equal(c.extendedReference[1].count,rows.length);
        return [{list:legacy?rows.slice(1):rows}];
      }
      if(prop==='XMPMetadataAsUTF8'){
        assert.ok(commands.length<=32);
        if(partial && commands.length>1)return [];
        if(change==='history')history++;
        if(change==='selection')Object.assign(target,{active_layer_id:7,layer_ids:[7]});
        return commands.map(cmd=>{
          assert.equal(cmd._target[2]._id,8);
          const id=cmd._target[1]._id;
          lookups.push(id);
          return {XMPMetadataAsUTF8:stored.get(id)||''};
        });
      }
      if(['hide','show'].includes(c._obj)){
        assert.equal(c._target[0]._id,2);
        events.push(c._obj); hidden=c._obj==='hide';return [{}];
      }
      throw Error('Unexpected host action');
    }},
    core:{executeAsModal:fn=>fn({hostControl:{
      suspendHistory:async()=>{events.push('suspend');return 14;},
      resumeHistory:async(id,commit)=>{assert.equal(id,14);assert.equal(commit,false);events.push('restore');}
    }})},
    imaging:{getPixels:async opts=>{
      assert.equal(hidden,true);assert.equal(opts.historyStateID,undefined);
      return {sourceBounds:{left:1,top:1,right:3,bottom:2},imageData:{
        width:2,height:1,components:4,componentSize:8,getData:async()=>Uint8Array.of(3,4,5,0,6,7,8,127),
        dispose(){disposed++;}
      }};
    }}};
  const make=options=>create(ps,'s',async()=>structuredClone(target),options);
  return {api:make(),make,ps,stored,events,lookups,disposed:()=>disposed};
}

async function pngReference(failure=''){
  const {ps,make,events}=fixture();
  delete ps.imaging;
  const doc=ps.app.activeDocument;
  Object.assign(ps.constants,{DocumentMode:{RGB:3},BitsPerChannelType:{EIGHT:8},ResampleMethod:{BICUBIC:1}});
  Object.assign(doc,{width:6240,height:4160,mode:3,bitsPerChannel:8});
  doc.duplicate=async(name,merged)=>{
    assert.equal(merged,true);
    if(failure==='identity')return doc;
    const copy={id:9,width:doc.width,height:doc.height,resolution:72,
      async resizeImage(w,h){
        if(failure==='resize')throw Error('resize');
        this.width=w;this.height=h;
      },
      async closeWithoutSaving(){events.push('close');ps.app.documents.pop();ps.app.activeDocument=doc;}
    };
    ps.app.documents.push(copy);
    return ps.app.activeDocument=copy;
  };
  const api=make({saveProof:async(_,copy)=>{
    assert.equal(copy.id,9);
    assert.deepEqual([copy.width,copy.height],[1024,683]);
    if(failure==='encode')throw Error('encode');
  }});
  const s=await api.inspect();
  const grab=()=>api.canvas({id:'proof',target:s.target,dimension_canvas:{revision:s.revision,history:33,exclude_group_id:2}});
  if(failure)await assert.rejects(grab,failure==='identity'?/副本/:new RegExp(failure));
  else{
    const frame=await grab();
    assert.deepEqual([frame.encoding,frame.width,frame.height,frame.source_width,frame.source_height,frame.restored],
      ['png',1024,683,6240,4160,true]);
  }
  assert.deepEqual(events,['suspend','hide',...(failure==='identity'?[]:['close']),'show','restore']);
  assert.equal(ps.app.activeDocument,doc);
  assert.deepEqual(ps.app.documents,[doc]);
}

async function run(){
  for(const failure of ['','identity','resize','encode'])await pngReference(failure);
  for(const config of [{},{bg:true},{legacy:true},{partial:true}]){
    const f=fixture(config),s=await f.api.inspect();
    assert.equal(s.read_metrics.route,config.legacy?'dom':'multiGet');
    assert.equal(s.existing_group_id,2);
    assert.equal(s.xmp,marker+'child');
    assert.deepEqual(s.existing_group_names,['Reference','Dimensions']);
    assert.equal(new Set(f.lookups).size,f.lookups.length);
    assert.ok(s.read_metrics.xmp_batches<=5);
    f.stored.set(2,marker+'group');
    const fresh=await f.api.inspect();
    assert.equal(fresh.existing_groups[0].xmp,marker+'group');
    assert.equal(fresh.xmp,marker+'group');
    const request={id:'frame',target:fresh.target,dimension_canvas:{revision:fresh.revision,history:33,exclude_group_id:2}};
    for(const fields of [{history:34},{revision:s.revision},{exclude_group_id:1}]){
      const bad={...request,dimension_canvas:{...request.dimension_canvas,...fields}};
      assert.deepEqual(await f.api.canvas(bad),{stale:true});
    }
    assert.deepEqual(f.events,[]);
    let pixels;
    const frame=await f.api.canvas(request,p=>{pixels=p;});
    const expected=new Uint8Array(48);
    expected.set([3,4,5,0,6,7,8,127],20);
    assert.deepEqual(pixels,expected);
    assert.equal(frame.encoding,'rgba');
    assert.equal(f.disposed(),1);
    assert.deepEqual(f.events,['suspend','hide','show','restore']);
    await assert.rejects(f.api.canvas(request,async()=>{throw Error('output closed');}),/output closed/);
    assert.equal(f.disposed(),2);
    assert.deepEqual(f.events.slice(4),['suspend','hide','show','restore']);
  }
  for(const change of ['history','selection'])await assert.rejects(fixture({change}).api.inspect(),/已改变/);
  const empty=fixture({selected:8});
  empty.stored.clear();
  const read=await empty.api.inspect();
  assert.equal(read.existing_group_id,0);
  assert.equal(read.xmp,'');
  console.log('PASS dimension: bulk/DOM, background, nested XMP, active child 41, stale targets, RGBA, rollback');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
