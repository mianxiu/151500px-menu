const assert = require('node:assert/strict');
const create = require('../uxp/offline-probe/src/dimension.js');
const marker = 'https://15100px.menu/ns/dimension/1.0/';

function fixture({bg=false, legacy=false, partial=false, selected=43, change='', count=311, prepare=null}={}) {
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
  const roots=[outer];
  if(prepare)prepare(roots,outer,inner);
  roots.forEach(emit);
  if(bg){const l={id:9999,kind:'pixel'};roots.push(l);emit(l);}
  rows.reverse().forEach((row,i)=>row.itemIndex=i+1);
  const doc={id:8,width:4,height:3,resolution:72,historyStates:[{id:33}],activeHistoryState:{id:33},activeLayers:selected===null?[]:[roots.find(l=>l.id===selected)||inner.layers[selected-3]],
    get layers(){if(!legacy)throw Error('unexpected host tree walk');return roots;}};
  let history=33,hidden=false,disposed=0;
  const lookups=[],events=[],stored=new Map([[43,marker+'child']]);
  const target={session:'s',document_id:8,active_layer_id:selected,layer_ids:selected===null?[]:[selected]};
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
      assert.equal(hidden,doc.historyStates?.length===1);assert.equal(opts.historyStateID,undefined);
      return {sourceBounds:{left:1,top:1,right:3,bottom:2},imageData:{
        width:2,height:1,components:4,componentSize:8,getData:async()=>Uint8Array.of(3,4,5,0,6,7,8,127),
        dispose(){disposed++;}
      }};
    }}};
  const make=options=>create(ps,'s',async()=>structuredClone(target),options);
  return {api:make(),make,ps,stored,events,lookups,rows,roots,disposed:()=>disposed};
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

async function sizeDiscovery(){
  const configure=(roots,outer)=>{
    outer.name='  sIzE ';
    roots.push({id:820,kind:'pixel',name:'Product image'});
  };
  for(const legacy of [false,true])for(const selected of [820,null,1]){
    const f=fixture({prepare:configure,legacy,selected,count:45});
    const read=await f.api.inspect();
    assert.equal(read.read_metrics.route,legacy?'dom':'multiGet');
    assert.equal(read.existing_group_id,2);
    assert.equal(read.read_metrics.auto_size_group_id,2);
    assert.equal(read.existing_group_name,'Dimensions');
    assert.equal(read.xmp,marker+'child');
    assert.equal(read.target.active_layer_id,selected);
    assert.deepEqual(f.events,[]);
    assert.ok(f.lookups.length<=46);
    f.stored.clear();
    assert.equal((await f.api.inspect()).existing_group_id,0);
    f.stored.set(2,marker+'group');
    const found=await f.api.inspect();
    assert.equal(found.xmp,marker+'group');
    assert.equal(found.existing_group_id,2);
    await f.api.canvas({id:'size',target:found.target,dimension_canvas:{
      revision:found.revision,history:33,exclude_group_id:2}},async()=>{});
    assert.deepEqual(f.events,['suspend','hide','show','restore']);
  }
  for(const selected of [820,43]){
    const f=fixture({selected,count:45,prepare(roots,outer){
      configure(roots,outer);
      outer.layers.push({id:90,kind:'group',name:'Dimensions',layers:[],parent:outer});
    }});
    f.stored.set(90,marker+'other');
    const r=await f.api.inspect();
    assert.deepEqual(r.existing_groups.map(g=>g.id),[2,90]);
    assert.equal(r.existing_group_id,selected===820?0:2);
    assert.equal(r.read_metrics.auto_size_group_id,0);
  }
  const crowded=fixture({selected:820,count:45,prepare(roots,outer){
    configure(roots,outer);
    for(let i=0;i<80;i++)roots.unshift({id:400+i,kind:'group',name:'Other',layers:[]});
  }});
  assert.equal((await crowded.api.inspect()).existing_group_id,2);
  assert.ok(crowded.lookups.length<=256);
  const incomplete=fixture({selected:820,count:45,prepare(roots,outer){
    configure(roots,outer);
    for(let i=0;i<65;i++)outer.layers.push({id:400+i,kind:'group',name:'Other',layers:[],parent:outer});
  }});
  assert.equal((await incomplete.api.inspect()).existing_group_id,0);
  const explicit=fixture({selected:43,count:45,prepare(roots,outer){
    configure(roots,outer);
    for(let i=0;i<65;i++)outer.layers.unshift({id:400+i,kind:'group',name:'Other',layers:[],parent:outer});
  }});
  const picked=await explicit.api.inspect();
  assert.equal(picked.existing_group_id,2);
  assert.equal(picked.read_metrics.size_groups,1);
  assert.equal(picked.read_metrics.auto_size_group_id,0);
  const unrelated=fixture({selected:820,count:45,prepare(roots,outer){
    configure(roots,outer);outer.name='SIZE reference';
  }});
  unrelated.stored.set(2,marker+'other');
  assert.equal((await unrelated.api.inspect()).existing_group_id,0);
  for(const change of ['source','added','deleted','renamedContainer','missing','wrongId']){
    const f=fixture({selected:820,legacy:true,prepare:configure,count:45});
    const doc=f.ps.app.activeDocument, outer=doc.layers[0], inner=outer.layers[0];
    const r=await f.api.inspect();
    if(change==='source')f.stored.set(43,marker+'changed');
    if(change==='added')inner.layers.push({id:955,kind:'pixel',parent:inner});
    if(change==='deleted')inner.layers.pop();
    if(change==='renamedContainer')outer.name='Ordinary';
    if(change==='missing')outer.layers=[];
    await assert.rejects(()=>f.api.apply({target:r.target,expires_at_ms:Date.now()+5000,
      dimension:{revision:r.revision,existing_group_id:change==='wrongId'?1:2,rendered:[{}]}}),
      /标注组|身份不匹配/);
    assert.deepEqual(f.events,[]);
  }
}

// Model Photoshop's layerSection from selected siblings. New layers are
// inserted above the active layer, including when the anchor is a folder.
function makeSibling(list, parent, selected, id, cmd) {
  const kind=cmd._target[0]._ref;
  const node={id,parent,name:cmd.using.name,kind:kind==='layerSection'?'group':kind==='textLayer'?'text':'pixel'};
  const at=selected.length?list.findIndex(l=>selected.includes(l.id)):0;
  assert.ok(at>=0);
  if(node.kind==='group'){
    const parts=list.splice(at,selected.length);
    assert.deepEqual(parts.map(l=>l.id),selected.slice().reverse());
    node.layers=parts;
    for(const part of parts)part.parent=node;
  }
  list.splice(at,0,node);
  return [id];
}
async function updateSize({stale=false, auto=true, locked=false, fail=false, cascade=false,
                           large=false, stopAfterRemoval=false, failAfterRemoval=false, repeat=''}={}){
  const f=fixture({selected:820,legacy:true,count:large?102:5,prepare(roots,outer){
    outer.name='SIZE';roots.push({id:820,kind:'pixel',name:'Photo'});
  }});
  const group=f.roots[0].layers[0];
  f.ps.constants.ElementPlacement={PLACEBEFORE:'before'};
  const xml=token=>marker+' m15100:dimensionSource="'+token+'"';
  const step=(token,layers=group.layers)=>{
    const members=layers.slice().reverse().map(g=>[g.id,...g.layers.map(l=>l.id)].join(',')).join(';');
    return xml(token).replace('m15100:dimensionSource=', 'm15100:dimensionStep="1" m15100:dimensionParts="'+members+'" m15100:dimensionSource=');
  };
  f.stored.set(2,xml('YQ=='));
  const r=await f.api.inspect();
  assert.equal(r.existing_group_id,2);
  const before=f.ps.action.batchPlay;
  const locks=new Map([[2,{protectAll:true}],[820,{protectPosition:true}]]);
  if(locked)locks.set(1,{protectAll:true});
  const prior=group.layers.slice(),removed=[];
  let selected=[],id=1000, history=33;
  const updates=new Map();
  f.ps.action.batchPlay=async(commands,options)=>{
    if(commands.length>1){
      const rows=[];
      for(const command of commands)rows.push(...await f.ps.action.batchPlay([command],options));
      return rows;
    }
    const c=commands[0],p=c._target?.[0];
    if(c._obj==='get' && p._property==='ID')return [{ID:history}];
    if(c._obj==='get' && p._property==='textKey'){
      const value=updates.get(c._target[1]._id);
      return [{textKey:{textKey:repeat==='bad-read' && history>33?'stale':value,textStyleRange:[{}]}}];
    }
    if(c._obj==='get' && p._property==='layerID')return [{layerID:id}];
    if(c._obj==='get' && p._property==='targetLayersIDs')return [{targetLayersIDs:selected.map(_id=>({_id}))}];
    if(c._obj==='get' && p._property==='layerLocking')return [{layerLocking:locks.get(c._target[1]._id)||{}}];
    assert.notEqual(c._obj,'applyLocking','Photoshop propagates this action to all descendants');
    if(c._obj==='set' && c.to.layerLocking){
      assert.deepEqual(selected,[p._id]);
      if(c.to.layerLocking.protectNone)locks.delete(p._id);
      else if(!fail){
        locks.set(p._id,c.to.layerLocking);
        if(cascade)locks.set(2,c.to.layerLocking);
      }
      return [{}];
    }
    if(c._obj==='get')return before(commands,options);
    if(c._obj==='select'){
      selected=c.selectionModifier?[...selected,p._id]:[p._id];
      f.ps.app.activeDocument.activeLayers=selected.map(id=>({id}));
    }
    else if(c._obj==='make'){
      if(large && id===1000){
        assert.deepEqual(group.layers.map(l=>l.id),[3]);
        if(failAfterRemoval)return [{_obj:'error',message:'make failed'}];
      }
      selected=makeSibling(group.layers,group,selected,++id,c);
      if(history>33 && repeat==='inside' && p._ref==='layerSection'){
        const child=group.layers.shift(),anchor=group.layers[0];
        anchor.layers.unshift(child);
        child.parent=anchor;
        child.move=async (ref,where)=>{
          assert.equal(ref.id,anchor.id);
          assert.equal(where,'before');
          assert.equal(anchor.layers.shift(),child);
          group.layers.unshift(child);
          child.parent=group;
        };
      }
      if(p._ref==='textLayer')updates.set(id,c.using.textKey);
      return [{layerID:id}];
    }else if(c._obj==='delete'){
      if(removed.length>=2){
        assert.equal(selected.length,repeat==='history'?65:repeat==='trim'?2:1);
        assert.ok(selected.every(id=>group.layers.find(l=>l.id===id)?.kind==='group'));
      }else{
        const expected=large?(removed.length?[3]:prior.slice(1).map(l=>l.id)):[3,4,5];
        assert.deepEqual(selected,expected);
      }
      removed.push(selected.length);
      group.layers=group.layers.filter(l=>!selected.includes(l.id));
    }else if(c._obj==='set' && p._property==='XMPMetadataAsUTF8'){
      if(!stale)f.stored.set(selected[0],c.to.XMPMetadataAsUTF8);
    }else assert.equal(c._obj,'set');
    return [{}];
  };
  const commits=[];
  f.ps.core.executeAsModal=fn=>fn({get isCancelled(){return stopAfterRemoval && removed.length>0;},hostControl:{
    suspendHistory:async()=>17,
    resumeHistory:async(h,commit)=>{assert.equal(h,17);commits.push(commit);if(!commit)group.layers=prior.slice();else history++;}
  }});
  const item={name:'2D',color:[3,4,5],stroke_width:1,stroke_segments:[[[0,1],[4,1]]],
    font_pt:12,text:'123 mm',text_pos:[2,1],text_matrix:[1,0,0,1]};
  const apply=()=>f.api.apply({target:r.target,expires_at_ms:Date.now()+5000,dimension:{
    existing_group_id:r.existing_group_id,group_name:r.existing_group_name,revision:r.revision,
    lock_group:auto,xmp:xml('Yg=='),rendered:Array(large?(repeat==='trim'?66:65):1).fill(item)}});
  if(stopAfterRemoval || failAfterRemoval){
    await assert.rejects(apply,stopAfterRemoval?/已取消/:/make failed/);
    assert.deepEqual(commits,[false]);
    assert.deepEqual(removed,[99]);
    assert.deepEqual(group.layers,prior);
  }else if(stale || fail || cascade){
    await assert.rejects(apply,cascade?/子组仍被锁定/:fail?/父组锁定核验失败/:/标注源写入后无法核验/);
    assert.deepEqual(commits,[false]);
  }else{
    const result=await apply();
    if(large)assert.deepEqual(removed,[99,1]);
    assert.equal(result.group_id,2);assert.equal(result.parent_group_id,1);
    assert.equal(result.locked_parent_id,auto?1:0);
    assert.equal(Boolean(locks.get(1)?.protectAll),auto||locked);
    assert.equal(locks.has(2),false);
    assert.deepEqual(locks.get(820),{protectPosition:true});
    assert.equal(f.roots.length,2);assert.equal(f.roots[0].layers.length,1);
    assert.equal(f.roots[1].id,820);assert.equal(f.stored.get(2),xml('YQ=='));
    assert.equal(f.stored.get(group.layers[0].id),step('Yg=='));
    assert.deepEqual(commits,[true]);
    f.ps.app.activeDocument.activeLayers=[f.roots[1]];
    const original=group.layers.slice();
    assert.equal(original.length,large?(repeat==='trim'?66:65):1);
    assert.deepEqual(result.item_group_ids,original.map(g=>g.id).reverse());
    if(repeat==='history')history++;
    if(repeat==='order')[group.layers[1],group.layers[2]]=[group.layers[2],group.layers[1]];
    if(repeat==='foreign')group.layers[1].layers.unshift({id:5000,kind:'pixel'});
    if(repeat==='nested')group.layers[1].layers[0].kind='group';
    if(repeat==='leaf')f.ps.app.activeDocument.activeLayers=[group.layers[1].layers[0]];
    if(repeat==='xmp')f.stored.set(group.layers[0].id,step('Yw=='));
    if(repeat){
      const read=await f.api.inspect();
      const items=Array.from({length:65},(_,i)=>i===64?{...item,text:'9999 mm',name:'new'}:item);
      if(repeat==='geometry')items[0]={...item,text_pos:[1,2]};
      if(repeat==='local')items[64]={...item,text_pos:[2,3]};
      if(repeat==='append')items.push(item);
      if(repeat==='localFirst'){items[0]={...item,text_pos:[0,2]};items[64]=item;}
      const run=()=>f.api.apply({target:read.target,expires_at_ms:Date.now()+5000,dimension:{
        existing_group_id:2,group_name:read.existing_group_name,revision:read.revision,
        lock_group:auto,xmp:xml('ZA=='),rendered:items}});
      assert.equal(read.existing_group_id,2,repeat);
      assert.deepEqual(read.existing_groups.map(g=>g.id),[2]);
      if(['order','foreign','nested'].includes(repeat)){
        await assert.rejects(run,/尺寸子组|原标注/);
        assert.deepEqual(commits,[true]);
      }else if(repeat==='bad-read'){
        await assert.rejects(run,/读回不符/);
        assert.deepEqual(commits,[true,false]);
      }else{
        const again=await run();
        assert.deepEqual(again.item_group_ids.slice().reverse(),group.layers.map(l=>l.id));
        assert.equal(again.count,items.length);
        const keep=['geometry','localFirst'].includes(repeat)?1:0;
        const same=repeat==='history'?[]:result.item_group_ids.slice(keep,64);
        assert.deepEqual(again.item_group_ids.filter(id=>result.item_group_ids.includes(id)),same);
        assert.notEqual(again.xmp_layer_id,result.xmp_layer_id);
        assert.deepEqual(commits,[true,true]);
        const after=group.layers, oldToken=repeat==='xmp'?'Yw==':'Yg==';
        assert.equal(f.stored.get(again.xmp_layer_id),step('ZA=='));
        assert.equal(f.stored.get(result.xmp_layer_id),step(oldToken,original));
        f.ps.app.activeDocument.activeLayers=[group];
        group.layers=original;
        assert.equal((await f.api.inspect()).xmp,step(oldToken));
        group.layers=after;
        assert.equal((await f.api.inspect()).xmp,step('ZA=='));
      }
      return;
    }
    assert.equal((await f.api.inspect()).xmp,step('Yg=='));
  }
}


async function largeGroup(n, fault='', mixed=false, compact=false) {
  const layerCount=n*(mixed?5:3);
  const values=new Map();
  let paths=0,texts=0,strokes=0,arrows=0,badges=0;
  const {api,ps,stored}=fixture({legacy:true});
  const saved=await api.inspect();
  const commits=[],progress=[];
  let selected=[],next=2000,calls=0,cancel=false,ran=0;
  const now=Date.now;
  let tick=now();
  const doc=ps.app.activeDocument;
  const request={target:saved.target,expires_at_ms:tick+5000,dimension:{
    revision:saved.revision,group_name:'qa',lock_group:false,
    xmp:marker+' m15100:dimensionSource="YQ=="',
    rendered:Array.from({length:n},(_,i)=>({name:'line'+i,color:[6,7,8],
      stroke_width:1,stroke_segments:[[[0,0],[10,10]]],fill_polygons:[[[0,0],[0,1],[1,0]]],
      text:String(i),font_pt:12,text_pos:[5,5],text_matrix:[1,0,0,1]}))
  }};
  if(compact){
    request.dimension.outlines=Object.fromEntries(Array.from('0123456789',c=>
      ['r'+c,[.5,[[[0,0],[.5,0],[.5,-.7,.5,-.2,.5,-.45],[0,-.7],[0,0]]]]]));
  }
  if(mixed){
    for(const [i,entry] of request.dimension.rendered.entries()){
      Object.assign(entry,{line_style:i%2?'solid':'dashed',stroke_width:i%2?1:2,
        arrow_color:[99,7,9],arrow_segments:[[[10,10],[8,7]]],
        badge_polygon:[[0,0],[5,1],[0,1]],badge_fill:[41,9,3]});
    }
  }
  ps.core.executeAsModal=fn=>fn({
    get isCancelled(){return cancel;},
    reportProgress:({value})=>{progress.push(value);if(fault==='cancel')cancel=true;},
    hostControl:{suspendHistory:async()=>7,resumeHistory:async(id,ok)=>{assert.equal(id,7);commits.push(ok);}}
  });
  ps.action.batchPlay=async commands=>{
    ++calls;
    assert.ok(commands.length<=120);
    if(commands.some(c=>c.using?._obj==='textLayer'||c.using?.name?.endsWith('数值'))){tick+=6000;ran++;}
    return commands.map(c=>{
      const p=c._target?.[0];
      if(c._obj==='selectNoLayers')return {};
      if(c._obj==='select'){
        if(c.selectionModifier?._value==='addToSelectionContinuous'){
          selected=fault==='range'||fault==='selection'?[1]:doc.layers.slice(0,n).map(g=>g.id).reverse();
        }else selected=c.selectionModifier?[...selected,p._id]:[p._id];
        return {};
      }
      if(c._obj==='make'){
        selected=makeSibling(doc.layers,null,selected,++next,c);
        if(p._ref==='textLayer'){
          assert.equal(c.using.textKey,String(texts++));
          values.set(next,c.using.textKey);
        }
        if(mixed && p._ref==='contentLayer'){
          const style=c.using.strokeStyle;
          if(c.using.name.endsWith('底框')){
            ++badges;
            assert.equal(c.using.type.color.red,41);
          }else if(c.using.name.endsWith('箭头')){
            ++arrows;
            assert.equal(c.using.type.color.red,99);
          }else{
            ++strokes;
            assert.equal(c.using.type.color.red,6);
            if(!c.using.name.endsWith('箭头'))assert.equal(style.strokeStyleLineDashSet.length,style.strokeStyleLineWidth._value===1?0:2);
          }
        }
        if(fault==='partial' && next===2031)return {_obj:'error',message:'shape failed'};
        return p._ref==='contentLayer'?{}:{layerID:next};
      }
      if(c._obj==='get'){
        if(p._property==='layerID')return {layerID:fault==='wrong-id'?2001:next};
        if(p._property==='textKey')return {textKey:{textKey:values.get(c._target[1]._id),textStyleRange:[{}]}};
        if(p._property==='numberOfLayers')return {};
        if(p._property==='targetLayersIDs')return {targetLayersIDs:(fault==='selection'?[1]:selected).map(_id=>({_id}))};
        if(p._property==='XMPMetadataAsUTF8')return {XMPMetadataAsUTF8:stored.get(c._target[1]._id)};
      }
      assert.equal(c._obj,'set');
      if(p._property==='workPath')paths+=c.to[0].subpathListKey.length;
      if(p._property==='XMPMetadataAsUTF8')stored.set(selected[0],c.to.XMPMetadataAsUTF8);
      return {};
    });
  };
  if(fault==='expired')tick+=5001;
  try{
    Date.now=()=>tick;
    const apply=()=>api.apply(request);
    if(n>512||fault==='expired'){
      await assert.rejects(apply,n>512?/512/:/已取消/);
      assert.equal(calls,0);assert.deepEqual(commits,[]);
    }else if(fault && fault!=='range'){
      const error={cancel:/已取消/,partial:/shape failed/,'wrong-id':/身份核验/,selection:/选区核验/};
      await assert.rejects(apply,error[fault]);
      assert.deepEqual(commits,[false]);
      if(fault==='cancel')assert.equal(ran,1);
    }else{
      const result=await apply();
      assert.equal(result.count,n);
      assert.equal(new Set(result.layer_ids).size,layerCount);
      assert.equal(result.compact_labels,compact);
      assert.equal(texts,compact?0:n);
      assert.equal(paths,n*(mixed?4:2)+(compact?request.dimension.rendered.reduce((v,it)=>v+it.text.length,0):0));
      const folders=doc.layers[0].layers.slice().reverse();
      assert.deepEqual(folders.map(g=>g.id),result.item_group_ids);
      assert.equal(folders.length,n);
      folders.forEach((g,i)=>{
        assert.equal(g.name,'尺寸 '+(i+1)+' · '+i);
        assert.equal(g.layers.length,mixed?5:3);
        assert.ok(g.layers.every(l=>l.kind!=='group'));
        assert.ok(g.layers.slice(1).every(l=>l.name.startsWith('line'+i+' · ')));
      });
      if(mixed)assert.deepEqual([badges,strokes,arrows],[n,n,n*2]);
      assert.equal(ran,Math.ceil(n/8));
      if(n>8)assert.ok(Math.abs(progress.at(-1)-.9)<1e-10);
      assert.deepEqual(commits,[true]);
      if(n===512)assert.ok(calls<160,'excess round trips '+calls);
    }
  }finally{Date.now=now;}
}

async function run(){
  {
    const {ps,api}=fixture({legacy:true});
    const doc=ps.app.activeDocument;
    doc.name='First.psb';
    assert.equal((await api.inspect()).document_name,'First.psb');
    doc.name='Second.psb';
    assert.equal((await api.inspect()).document_name,'Second.psb');
  }
  for(const n of [1,8,9,32,33,64,65,127,128,129,256,511,512,513])await largeGroup(n);
  await largeGroup(128,'',true);
  for(const n of [129,256,511,512])await largeGroup(n,'',false,true);
  for(const fault of ['cancel','partial','wrong-id'])await largeGroup(512,fault,false,true);
  for(const fault of ['expired','cancel','partial','wrong-id','selection','range'])await largeGroup(33,fault);
  console.log('PASS dimension: batch boundaries through 512, expiry, cancellation, partial batch, wrong IDs, selection fallback');
  await sizeDiscovery();
  await updateSize();
  await updateSize({locked:true});
  await updateSize({auto:false});
  await updateSize({auto:false,locked:true});
  await updateSize({fail:true});
  await updateSize({cascade:true});
  await updateSize({stale:true});
  await updateSize({large:true,locked:true});
  await updateSize({large:true,stopAfterRemoval:true});
  await updateSize({large:true,failAfterRemoval:true});
  for(const repeat of ['label','bad-read','geometry','history','order','xmp','local','append','trim','localFirst','foreign','nested','leaf','inside'])
    await updateSize({large:true,locked:true,repeat});
  {
    const {api,ps,events}=fixture({legacy:true});
    const s=await api.inspect(), made=[];
    ps.app.fonts={getByName:()=>({postScriptName:'ArialMT',family:'Arial',style:'Regular'})};
    ps.action.batchPlay=async cmds=>cmds.map(c=>{
      if(c._target?.[0]?._property==='layerID')return {layerID:500+made.length};
      if(c._obj==='make'){
        made.push(c.using);
        return {layerID:500+made.length};
      }
      if(c._target?.[0]?._property==='textKey'){
        assert.equal(c._target[1]._id,503);
        return {textKey:{textKey:'123 mm',textStyleRange:[{textStyle:{fontPostScriptName:'Substituted'}}]}};
      }
      assert.ok(['selectNoLayers','select','set'].includes(c._obj),c._obj);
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
    for(const states of [[{id:33},{id:34}],undefined]){
      f.ps.app.activeDocument.historyStates=states;
      const result=await f.api.canvas(request,p=>assert.deepEqual(p,expected));
      assert.equal(result.encoding,'rgba');
      assert.equal(f.events.length,8,'reading a redo branch must not touch history or visibility');
    }
  }
  for(const change of ['history','selection'])await assert.rejects(fixture({change}).api.inspect(),/已改变/);
  const empty=fixture({selected:8});
  empty.stored.clear();
  const read=await empty.api.inspect();
  assert.equal(read.existing_group_id,0);
  assert.equal(read.xmp,'');
  console.log('PASS dimension: SIZE auto discovery, group reuse and stale XMP, bulk/DOM, background, nested XMP, active child 41, stale targets, RGBA, rollback');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
