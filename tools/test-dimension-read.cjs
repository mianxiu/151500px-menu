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
    rows.push({layerID:l.id,parentLayerID:l.parent?.id??-1,name:l.name||'normal',visible:true,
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
  return {api:make(),make,ps,stored,events,lookups,rows,disposed:()=>disposed};
}

async function pngReference(failure='',beta=false){
  const {ps,make,events}=fixture();
  delete ps.imaging;
  if(beta)ps.imaging_beta={getPixels:async()=>{throw Error('unavailable');}};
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
  {
    const {api,ps,events}=fixture({legacy:true});
    const s=await api.inspect(), made=[];
    ps.app.fonts={getByName:()=>({postScriptName:'ArialMT',family:'Arial',style:'Regular'})};
    ps.action.batchPlay=async cmds=>cmds.map(c=>{
      if(c._obj==='make'){
        made.push(c.using);
        return {layerID:500+made.length};
      }
      if(c._target?.[0]?._property==='textKey'){
        assert.equal(c._target[1]._id,503);
        return {textKey:{textStyleRange:[{textStyle:{fontPostScriptName:'Substituted'}}]}};
      }
      assert.ok(['selectNoLayers','set'].includes(c._obj),c._obj);
      return {};
    });
    const item={name:'2D',color:[3,4,5],arrow_color:[90,20,10],stroke_width:1,
      stroke_segments:[[[0,1],[4,1]]],arrow_segments:[[[0,1],[1,2]]],
      font_ps:'ArialMT',font_pt:12,text:'123 mm',text_pos:[2,1],text_matrix:[1,.1,.2,.9]};
    await assert.rejects(()=>api.apply({target:s.target,expires_at_ms:Date.now()+5000,
      dimension:{revision:s.revision,rendered:[item]}}),/标注字体读回不符/);
    assert.deepEqual(events.slice(-2),['suspend','restore']);
    assert.deepEqual(made.slice(0,2).map(c=>c.strokeStyle.strokeStyleContent.color.red),[3,90]);
    assert.equal(made[2].textStyleRange[0].textStyle.fontPostScriptName,'ArialMT');
    assert.equal(made[2].textKey,'123 mm');
    assert.deepEqual(made[2].transform,{_obj:'transform',xx:1,xy:.1,yx:.2,yy:.9,tx:0,ty:0});
  }
  {
    const {make,ps,events}=fixture({legacy:true});
    const api=make({readFonts:async refresh=>{
      assert.equal(refresh,true);
      return [['Arial','Regular','ArialMT']];
    }});
    const s=await api.inspect();
    const write=font_ps=>api.apply({target:s.target,expires_at_ms:Date.now()+5000,
      dimension:{revision:s.revision,rendered:[{font_ps}]}});
    await assert.rejects(()=>write('MissingPS'),/未找到所选标注字体/);
    assert.ok(!events.includes('suspend'));
    ps.core.executeAsModal=fn=>fn({hostControl:{suspendHistory:async()=>{throw Error('verified face');}}});
    await assert.rejects(()=>write('ArialMT'),/verified face/);
    ps.app.fonts={getByName:()=>({postScriptName:'ActivePS',family:'Source',style:'Regular'})};
    await assert.rejects(()=>write('ActivePS'),/verified face/);
  }
  {
    const {ps,api}=fixture(),doc=ps.app.activeDocument;
    Object.assign(doc,{width:1600,height:2000});
    ps.imaging.getPixels=async opts=>{
      assert.deepEqual(opts.targetSize,{width:800,height:1000});
      return {level:1,sourceBounds:{left:7,top:5,right:8,bottom:6},imageData:{
        width:1,height:1,components:4,componentSize:8,getData:async()=>Uint8Array.of(9,8,7,155),dispose(){}
      }};
    };
    const s=await api.inspect();
    let bytes;
    const result=await api.canvas({id:'cache',target:s.target,dimension_receipt:true,
      dimension_canvas:{revision:s.revision,history:s.canvas_history}},data=>{bytes=data;});
    assert.deepEqual([result.width,result.height],[800,1000]);
    const offset=(800*5+7)*4;
    assert.deepEqual([...bytes.slice(offset-4,offset+8)],[0,0,0,0,9,8,7,155,0,0,0,0]);
  }
  for(const failure of ['','identity','resize','encode'])await pngReference(failure);
  await pngReference('',true);
  for(const beta of [true,false])for(const comp of [3,4])for(const padded of [false,true]){
    const {ps,api,rows}=fixture(),doc=ps.app.activeDocument;
    const s=await api.inspect(),request={id:'pixels',dimension_receipt:true,target:s.target,
      dimension_canvas:{revision:s.revision,history:s.canvas_history}};
    let reads=0,released=0,writes=0;
    const raw=new Uint8Array(4*3*comp+(padded?2:0)).fill(123).subarray(padded?1:0,padded?-1:undefined);
    const getter=async opts=>{
      assert.equal(opts.historyStateID,undefined);
      return {sourceBounds:{left:0,top:0,right:4,bottom:3},imageData:{
        get width(){reads++;return 4;},height:3,components:comp,componentSize:8,
        getData:async()=>raw,dispose(){released++;}
      }};
    };
    if(beta){delete ps.imaging;ps.imaging_beta={getPixels:getter};}
    else ps.imaging.getPixels=getter;
    const out=await api.canvas(request,async (pixels,encoding)=>{
      writes++;
      assert.equal(encoding,comp===3 && !padded?'rgb':'rgba');
      if(!padded)assert.equal(pixels,raw);
      else{
        assert.equal(pixels.buffer.byteLength,48);
        assert.equal(pixels[47],comp===3?255:123);
      }
    });
    assert.equal(out.canvas_metrics.beta,Number(beta));
    assert.equal(reads,1);
    assert.equal(released,1);
    assert.equal(writes,1);
    assert.equal(out.reusable,true);
    const checked=await api.inspect();
    request.id='fresh';
    request.dimension_canvas.revision=checked.revision;
    request.dimension_canvas.reuse_frame_id='pixels';
    assert.equal((await api.canvas(request)).reuse_frame_id,'pixels');
    assert.equal(released,1);
    rows[1].visible=false;
    const changed=await api.inspect();
    request.dimension_canvas.revision=changed.revision;
    assert.equal((await api.canvas(request,async()=>{writes++;})).reuse_frame_id,undefined);
    assert.equal(writes,2);
    assert.equal(released,2);
    doc.width++;
    assert.deepEqual(await api.canvas(request),{stale:true});
  }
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
