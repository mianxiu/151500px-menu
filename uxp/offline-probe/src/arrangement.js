// Only transform new, individually identified copies. A managed group owns
// the untouched source layers and records exactly which outputs it can rebuild.
const {effectPayload,sameDescriptor}=require('./core.js');
module.exports = function createArrangement(ps, session, captureSelection, options={}) {
  const ns='https://15100px.menu/ns/arrangement/1.0/';
  const reference=options?.canvasReference||null;
  const ref=id=>({_ref:'layer',_id:id});
  const px=_value=>({_unit:'pixelsUnit',_value});
  const pct=_value=>({_unit:'percentUnit',_value});
  const validID=id=>Number.isSafeInteger(id)&&id>0;
  const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
  const ids=list=>Array.from(list,l=>l.id);
  const sameIDs=(a,b)=>same([...a].sort((x,y)=>x-y),[...b].sort((x,y)=>x-y));
  const targetMatches=(a,b)=>a?.session===session && b?.session===session &&
    a.document_id===b.document_id && a.active_layer_id===b.active_layer_id &&
    Array.isArray(a.layer_ids) && Array.isArray(b.layer_ids) && sameIDs(a.layer_ids,b.layer_ids);
  let snapshot=null, seq=0;
  async function play(command) {
    // Scope display options to this descriptor. Never alter PS preferences.
    const dialogOptions=command._obj==='get'?'dontDisplay':'silent';
    const [row]=await ps.action.batchPlay([{...command,_options:{dialogOptions}}],{});
    if(!row || row._obj==='error')throw Error(row?.message||'Photoshop 未返回结果');
    return row;
  }
  const select=id=>play({_obj:'select',_target:[ref(id)],makeVisible:false});
  async function history(){
    const {ID}=await play({_obj:'get',_target:[{_ref:'property',_property:'ID'},
      {_ref:'historyState',_enum:'ordinal',_value:'targetEnum'}]});
    if(!validID(ID))throw Error('无法确认历史记录');
    return ID;
  }
  const xmpProp={_ref:'property',_property:'XMPMetadataAsUTF8'};
  async function readGroup(id, optional=false) {
    const xmp=(await play({_obj:'get',_target:[xmpProp,ref(id)]})).XMPMetadataAsUTF8;
    if(optional && (typeof xmp!=='string' || !xmp.includes(ns)))return null;
    const value=typeof xmp==='string' && xmp.includes(ns) && (/arr:source="([^"]+)"/.exec(xmp) ||
      /<arr:source>([^<]+)<\/arr:source>/.exec(xmp));
    if(!value || value[1].length>32768)throw Error('请选择源图层或本工具创建的组');
    const meta=JSON.parse(decodeURIComponent(value[1]));
    if(meta?.v!==1 || !Array.isArray(meta.ids) || !meta.ids.every(validID) ||
       meta.ids.length<1 || meta.ids.length>16 || new Set(meta.ids).size!==meta.ids.length ||
       meta.ids.includes(id) || !meta.params || typeof meta.params!=='object')
      throw Error('组参数无效');
    if(meta.params.group_sources && (meta.owner!==id || !Array.isArray(meta.copies) ||
       !meta.copies.length || meta.copies.length>128 || !meta.copies.every(validID) ||
       new Set([...meta.ids,...meta.copies,id]).size!==meta.ids.length+meta.copies.length+1 ||
       typeof meta.key!=='string' || !/^A[0-9A-Z]+$/.test(meta.key)))
      throw Error('阵列组身份或副本记录无效，请选择原阵列组');
    return meta;
  }
  async function saveGroup(id,meta,updating=false) {
    const value=encodeURIComponent(JSON.stringify(meta));
    if(value.length>32768)throw Error('阵列参数过长');
    let xmp='<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'+
      '<rdf:Description rdf:about="" xmlns:arr="'+ns+'" arr:source="'+value+'"/></rdf:RDF></x:xmpmeta>';
    if(updating){
      const current=(await play({_obj:'get',_target:[xmpProp,ref(id)]})).XMPMetadataAsUTF8;
      if(!current?.includes(ns))throw Error('阵列记录已改变');
      xmp=current.replace(/arr:source="[^"]+"|<arr:source>[^<]+<\/arr:source>/,m=>
        m[0]==='<'?'<arr:source>'+value+'</arr:source>':'arr:source="'+value+'"');
    }
    await select(id);
    await play({_obj:'set',_target:[xmpProp,{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}],
      to:{_obj:'layer',XMPMetadataAsUTF8:xmp}});
    if(!same(await readGroup(id),meta))throw Error('阵列参数保存后读回不符');
  }
  function geometry(layer) {
    const {left,top,right,bottom}=layer.boundsNoEffects||layer.bounds;
    if(![left,top,right,bottom].every(Number.isFinite)||right<=left||bottom<=top)
      throw Error('不支持空图层或无效的图层边界');
    return {x:(left+right)/2,y:(top+bottom)/2,width:right-left,height:bottom-top};
  }
  async function describe(layer,gradients) {
    const isGroup=layer?.kind===ps.constants.LayerKind.GROUP;
    if(!layer || !validID(layer.id) ||
       layer.isBackgroundLayer || layer.locked || layer.allLocked || layer.positionLocked ||
       layer.pixelsLocked || layer.linkedLayers?.length || layer.isClippingMask)
      throw Error('请选择未锁定、未链接且未剪贴的图层或图层组');
    const row=await play({_obj:'get',_target:[ref(layer.id)]});
    if(row.layerID!==layer.id || (!isGroup && row.group) || row.background || Object.keys(row.layerLocking||{})
      .some(k=>k!=='protectNone' && row.layerLocking[k]===true))throw Error('源图层受保护或不可用');
    const fill=!isGroup && row.hasVectorMask && row.adjustment?.[0];
    if(gradients && fill?._obj==='gradientLayer')gradients.set(layer.id,fill);
    const c=fill?._obj==='solidColorLayer' && fill.color;
    const rgb=c?._obj==='RGBColor'?[c.red,c.grain??c.green,c.blue]:null;
    return {id:layer.id,...geometry(layer),opacity:layer.opacity,rgb,vector:!isGroup && row.hasVectorMask===true,
      shape:!!fill && row.vectorMaskEnabled!==false && row.vectorMaskLinked!==false};
  }
  function findSources(doc,wanted) {
    const found=new Map();
    let visited=0;
    function scan(list,locked) {
      for(const layer of Array.from(list)){
        if(++visited>10000)throw Error('文档图层过多');
        if(wanted.includes(layer.id)){
          if(locked)throw Error('源图层所在组已锁定');
          found.set(layer.id,layer);
        }
        if(found.size===wanted.length)return;
        if(layer.kind===ps.constants.LayerKind.GROUP)scan(layer.layers,locked||layer.locked||layer.allLocked);
        if(found.size===wanted.length)return;
      }
    }
    scan(doc.layers,false);
    if(found.size!==wanted.length)throw Error('阵列源图层已删除或不在当前文档');
    const layers=wanted.map(id=>found.get(id));
    if(!layers.every(l=>l.parent?.id===layers[0].parent?.id))throw Error('请选择同一组内的源图层');
    return layers;
  }
  async function readSources(doc,wanted,gradients) {
    const rows=[];
    for(const layer of findSources(doc,wanted))rows.push(await describe(layer,gradients));
    return rows;
  }
  // A vector fill may have no readable pixel plane. Sample the gradient without
  // baking in the source mask: the preview clips it to each intermediate path.
  // Photoshop still renders the original fill (including its colour method).
  function gradientImage(layer,fill,edge){
    const g=fill.gradient,colors=g?.colors,alpha=g?.transparency;
    const style=fill.type?._value??'linear';
    if(fill.align===false || !['linear','reflected','radial','angle','diamond'].includes(style) ||
       !Array.isArray(colors) || !colors.length || colors.length>64 || (alpha && (!Array.isArray(alpha)||alpha.length>64)))return;
    function ramp(list,channels){
      const stops=list.map(s=>({at:s.location,mid:(s.midpoint??50)/100,v:channels(s)})).sort((a,b)=>a.at-b.at);
      if(stops.some(s=>!Number.isFinite(s.at)||!Number.isFinite(s.mid)||!s.v?.every(Number.isFinite)))return;
      let j=0;
      return Array.from({length:1025},(_,i)=>{
        const t=i*4;
        while(j+1<stops.length && stops[j+1].at<=t)j++;
        const a=stops[j],b=stops[j+1];
        if(!b || t<=a.at)return a.v;
        const u=(t-a.at)/(b.at-a.at),w=u<a.mid ? 0.5*u/a.mid : 1-0.5*(1-u)/(1-a.mid);
        return a.v.map((v,k)=>v+(b.v[k]-v)*w);
      });
    }
    const rgb=ramp(colors,s=>{
      const c=s.color;
      if(c?._obj!=='RGBColor')return;
      return c.redFloat!==undefined?[c.redFloat*255,c.greenFloat*255,c.blueFloat*255]:[c.red,c.grain??c.green,c.blue];
    });
    const opacity=alpha?.length?ramp(alpha,s=>[s.opacity?._value*2.55]):null;
    if(!rgb || (alpha?.length && !opacity))return;
    const size=Math.min(96,edge),factor=size/Math.max(layer.width,layer.height);
    const width=Math.max(1,Math.round(layer.width*factor)),height=Math.max(1,Math.round(layer.height*factor));
    const angle=(fill.angle?._value??0)*Math.PI/180,cs=Math.cos(angle),sn=Math.sin(angle);
    const ox=(fill.offset?.horizontal?._value??0)/100,oy=(fill.offset?.vertical?._value??0)/100;
    const span=(Math.abs(cs)*width+Math.abs(sn)*height)*(fill.scale?._value??100)/100;
    if(![span,ox,oy].every(Number.isFinite)||span<=0)return;
    const pixels=[],byte=v=>Math.round(Math.min(255,Math.max(0,v)));
    for(let y=0;y<height;y++)for(let x=0;x<width;x++){
      const dx=x+.5-(.5+ox)*width,dy=(.5+oy)*height-y-.5;
      const u=(dx*cs+dy*sn)/span,v=(dy*cs-dx*sn)/span;
      let t=0.5+u;
      if(style==='reflected')t=2*Math.abs(u);
      if(style==='radial')t=2*Math.hypot(u,v);
      if(style==='diamond')t=2*(Math.abs(u)+Math.abs(v));
      if(style==='angle')t=(1+Math.atan2(v,u)/(2*Math.PI))%1;
      const k=Math.round(Math.min(1,Math.max(0,fill.reverse?1-t:t))*1024),c=rgb[k];
      pixels.push((byte(c[0])|byte(c[1])<<8|byte(c[2])<<16|byte(opacity?opacity[k][0]:255)<<24)>>>0);
    }
    return {id:layer.id,width,height,pixels};
  }
  async function sourceImages(doc,layers,gradients){
    const out=[];
    const edge=Math.min(160,Math.floor(Math.sqrt(48000/layers.length)));
    for(const layer of layers){
      if(layer.rgb)continue;
      let data;
      try{
        if(gradients.has(layer.id)){
          const image=gradientImage(layer,gradients.get(layer.id),edge);
          if(image){out.push(image);continue;}
        }
        if(!ps.imaging?.getPixels)continue;
        const targetSize=layer.width>=layer.height?{width:Math.min(edge,Math.ceil(layer.width))}:
          {height:Math.min(edge,Math.ceil(layer.height))};
        const result=await ps.imaging.getPixels({documentID:doc.id,layerID:layer.id,targetSize,
          componentSize:8,colorSpace:'RGB',colorProfile:'sRGB IEC61966-2.1',applyAlpha:false});
        data=result?.imageData;
        if(!data || data.componentSize!==8 || ![3,4].includes(data.components))continue;
        const {width,height,components:n}=data;
        if(width<1 || height<1 || width>edge || height>edge)continue;
        const raw=await data.getData({chunky:true});
        if(raw.length!==width*height*n)continue;
        const pixels=[];
        for(let j=0;j<raw.length;j+=n)
          pixels.push((raw[j]|raw[j+1]<<8|raw[j+2]<<16|(n===4?raw[j+3]:255)<<24)>>>0);
        out.push({id:layer.id,width,height,pixels});
      }catch(_){ /* A missing preview never grants another layer's pixels. */ }
      finally{if(data)data.dispose();}
    }
    return out;
  }
  function checkMembers(group,meta){
    if(group.locked || group.allLocked || group.positionLocked || group.isClippingMask ||
       !sameIDs(ids(group.layers),[...meta.ids,...meta.copies]))
      throw Error('阵列组已锁定或组内成员改变，为保护图层已停止更新');
    const byId=new Map(Array.from(group.layers,l=>[l.id,l]));
    return meta.copies.map(id=>{
      const l=byId.get(id);
      if(!l || l.locked || l.allLocked || l.positionLocked || l.linkedLayers?.length || l.isClippingMask)
        throw Error('阵列副本已锁定、链接或剪贴');
      return l;
    });
  }
  async function transferEffects(prior,copy){
    const read=async id=>{
      const row=await play({_obj:'get',_target:[ref(id)]});
      if(row.layerID!==id)throw Error('无法确认样式所属图层');
      // PS expands disabled, absent effect slots on write. Match the same
      // semantic payload used by the layer style editor, including hidden FX.
      return row.layerEffects && effectPayload(row.layerEffects);
    };
    const fx=await read(prior.id), existing=await read(copy.id);
    if(sameDescriptor(fx,existing))return;
    if(fx)await play({_obj:'set',_target:[{_ref:'property',_property:'layerEffects'},ref(copy.id)],
      to:JSON.parse(JSON.stringify(fx))});
    else {await select(copy.id);await play({_obj:'disableLayerStyle'});}
    const after=await read(copy.id);
    if(!sameDescriptor(fx,after)){
      const different=Object.keys({...fx,...after}).filter(k=>!sameDescriptor(fx?.[k],after?.[k]));
      throw Error('副本图层样式未能保留，已中止更新（'+different.slice(0,3).join('、')+'）');
    }
  }
  // Use the live stamp for stale-write checks. PSD/PSB stores each coordinate
  // as an 8.24 fraction of the canvas. PS 2024 truncates and PS 2025 rounds
  // on save. Store both so moving a file between versions also works.
  // Round decoded fractions back to integers to avoid floating drift.
  function contourStamp(paths,doc,quantize){
    let a=0,b=0;
    function add(n){a=(Math.imul(a,31)+n)|0;b=(Math.imul(b,65599)+n)|0;}
    const width=doc?.width,height=doc?.height;
    if(doc && !(width>0 && height>0))return '';
    function coordinate(v,span){
      if(!doc)return Math.round(v._value*1000);
      const px=v._unit==='pointsUnit'?v._value*(doc.resolution||72)/72:v._value;
      return quantize(px/span*16777216);
    }
    for(const component of paths){
      for(const c of component.shapeOperation?._value||'add')add(c.charCodeAt(0));
      for(const loop of component.subpathListKey){
        add(loop.closedSubpath===false?-1:1);add(loop.points.length);
        for(const p of loop.points){
          add(+!!p.smooth);
          for(const pt of [p.anchor,p.forward||p.anchor,p.backward||p.anchor]){
            add(coordinate(pt.horizontal,width));add(coordinate(pt.vertical,height));
          }
        }
      }
    }
    return (a>>>0).toString(36)+'-'+(b>>>0).toString(36);
  }
  function expandSources(roots,rows,keys){
    const expanded=[],at=[];
    roots.forEach((id,i)=>{
      expanded.push(id);at.push(i);
      for(const row of rows)if(Math.floor(row.at)===i && keys.includes(row.id)){
        expanded.push(row.id);at.push(row.at);
      }
    });
    return {expanded,at};
  }
  async function inspectKeys(doc,group,meta,choice){
    const roots=meta.ids, protectedIds=meta.keys??[];
    if(!Array.isArray(protectedIds) || new Set(protectedIds).size!==protectedIds.length ||
       protectedIds.some(id=>!meta.copies.includes(id)))throw Error('关键形状记录无效');
    const order=ids(group.layers), rows=[];
    // The first modifier version saved IDs, but no contour stamps. Its
    // original order lets the user explicitly promote any intermediate layer.
    const track=meta.track;
    if(track!==undefined && (!Array.isArray(track) || track.length!==meta.copies.length))
      throw Error('中间层记录无效');
    if(!track && (order[0]!==roots[0] || order[order.length-1]!==roots[roots.length-1] ||
        !same(order.filter(id=>roots.includes(id)),roots) || !same(order.filter(id=>!roots.includes(id)),meta.copies)))
      throw Error('旧阵列图层顺序已改变，请先恢复原有顺序');
    const stamps=[],decoded=[];
    for(const id of meta.copies){
      const path=await pathComponents(doc,id);
      stamps.push(contourStamp(path));
      decoded.push(contourStamp(path,doc,Math.round));
    }
    for(let i=0;i<meta.copies.length;i++){
      const id=meta.copies[i],entry=track?.[i];
      let at;
      if(!track){
        const j=order.indexOf(id),k=order.slice(0,j).filter(l=>roots.includes(l)).length-1;
        const left=order.indexOf(roots[k]),right=order.indexOf(roots[k+1]);
        at=k+(j-left)/(right-left);
      }else{
        if(!Array.isArray(entry)||entry.length<2||entry.length>4||
           entry.slice(1).some(stamp=>typeof stamp!=='string'))throw Error('中间层轮廓记录无效');
        at=entry[0];
      }
      if(!Number.isFinite(at)||Number.isInteger(at)||at<=0||at>=roots.length-1||(i && at<=rows[i-1].at))
        throw Error('中间层位置记录无效');
      const {x,y}=geometry(group.layers[order.indexOf(id)]);
      rows.push({id,at,x,y,changed:!!track && entry[1]!==stamps[i] &&
        !(decoded[i] && (entry[2]===decoded[i] || entry[3]===decoded[i]))});
    }
    const keys=choice?choice.keys:rows.filter(r=>r.changed || protectedIds.includes(r.id)).map(r=>r.id);
    if(!Array.isArray(keys) || new Set(keys).size!==keys.length || keys.some(id=>!meta.copies.includes(id)))
      throw Error('请选择当前阵列的中间层');
    if(roots.length+keys.length>16)throw Error('原图层和关键形状合计最多 16 层，手改路径未覆盖');
    const {expanded,at}=expandSources(roots,rows,keys);
    const stored=expandSources(roots,rows,protectedIds).expanded;
    return {expanded,at,stored,rows,keys,stamps};
  }
  async function inspect(choice) {
    const prior=snapshot;
    snapshot=null;
    const target=await captureSelection(), doc=ps.app.activeDocument;
    if(!doc || target.session!==session || doc.id!==target.document_id ||
        !target.layer_ids.length || target.layer_ids.length>16 || !sameIDs(ids(doc.activeLayers),target.layer_ids))
      throw Error('请选择 1 至 16 个源图层');
    const before=await history(), first=doc.activeLayers[0];
    const group=target.layer_ids.length===1 && first.kind===ps.constants.LayerKind.GROUP;
    const smart=target.layer_ids.length===1 && first.kind===ps.constants.LayerKind.SMARTOBJECT;
    const meta=group || smart?await readGroup(first.id,true):null;
    if(meta?.params.group_sources){
      if(!group)throw Error('请选择可编辑的原阵列组');
      checkMembers(first,meta);
    }
    // Re-open a generated smart object as a template. Never delete its edited contents.
    const editGroupId=meta && group?first.id:null;
    if(choice && (!prior?.timeline || prior.revision!==choice.revision || !same(prior.meta,meta) ||
        prior.before!==before || !targetMatches(prior.target,target)))throw Error('阵列已改变，请重新读取');
    const timeline=meta?.params.group_sources && meta.params.fit ?
      await inspectKeys(doc,first,meta,choice):null;
    const wanted=timeline?timeline.expanded:meta?meta.ids:ids(doc.activeLayers);
    const gradients=new Map();
    const layers=await readSources(doc,wanted,gradients);
    const vectors=layers.length>1 && layers.every(l=>l.vector);
    let fitted=null, fitError='';
    if(vectors && layers.every(l=>l.shape)){
      try{
        const paths=new Map(),pairs=new Map(),preview=[],guides=[],display=[];
        for(const layer of layers)paths.set(layer.id,await pathComponents(doc,layer.id));
        for(let i=1;i<layers.length;i++){
          const a=layers[i-1].id,b=layers[i].id;
          const pair=fitContours(paths.get(a),paths.get(b));
          pairs.set(a,pair.paths);
          preview.push(pair.preview);
          guides.push(pair.guides);
          display.push(pair.display);
        }
        fitted={paths,pairs,preview,guides,display};
      }catch(error){
        fitError='无法拟合：'+String(error.message||error).slice(0,100);
      }
    }
    const images=await sourceImages(doc,layers,fitted?gradients:new Map());
    if(before!==await history() || !targetMatches(target,await captureSelection()))throw Error('读取时目标已改变');
    const revision=session+'-arr-'+(++seq);
    const docSize=(Number.isFinite(doc.width) && doc.width>0 && Number.isFinite(doc.height) && doc.height>0)
      ?[doc.width,doc.height,Number.isFinite(doc.resolution) && doc.resolution>0?doc.resolution:72]:null;
    snapshot={before,target,wanted,layers,revision,editGroupId,document:docSize,fitted,meta,timeline};
    return {revision,target,layers,vector_sources:vectors,smart_output:true,
      modifier:true,images,...(meta?{modifier_name:String(first.name||'').slice(0,128),template:smart}:{}),
      ...(timeline?{relays:timeline.rows,keys:timeline.keys,knots:timeline.at,stored_ids:timeline.stored}:{}),
      ...(fitted?{fit_preview:fitted.preview,fit_guides:fitted.display}:fitError?{fit_error:fitError}:{}),
      saved:meta?.params||null,
      ...(editGroupId?{edit_group_id:editGroupId}:{}),
      ...(docSize?{document:docSize,canvas_history:before,canvas_reference_available:!!reference}:{})};
  }
  async function canvas(request, writePixels) {
    if(!reference)return {unavailable:true};
    const saved=snapshot, expected=request.arrangement_canvas;
    if(!saved || !saved.document || !expected || expected.revision!==saved.revision ||
       !Number.isSafeInteger(expected.history) || expected.history!==saved.before ||
       !targetMatches(saved.target,request.target))return {stale:true};
    const current=async()=>{
      if(!targetMatches(await captureSelection(),saved.target) || await history()!==expected.history)return false;
      const active=ps.app.activeDocument;
      return active && active.id===saved.target.document_id && active.width===saved.document[0] &&
        active.height===saved.document[1] && (active.resolution||72)===saved.document[2];
    };
    return reference.read({request,saved:{...saved,history:saved.before},expected,current,writePixels});
  }
  function validateItems(items,layers) {
    const inRange=(x,min,max)=>Number.isFinite(x)&&x>=min&&x<=max;
    if(!Array.isArray(items) || !items.length || items.length>128)throw Error('副本数量无效');
    for(const item of items) {
      const source=layers.find(l=>l.id===item?.source);
      if(!source || ![item.x,item.y].every(v=>inRange(v,-300000,300000)) ||
        ![item.width,item.height].every(v=>inRange(v,.01,300000)) ||
        !inRange(item.opacity,0,100) || !inRange(item.angle,-180,180) ||
        item.rgb!==null && (!source.rgb || !Array.isArray(item.rgb) || item.rgb.length!==3 ||
          !item.rgb.every(v=>inRange(v,0,255))))throw Error('无效的阵列副本参数');
    }
  }
  const vectorMask={_ref:'path',_enum:'path',_value:'vectorMask'};
  async function pathComponents(doc,id) {
    const value=await play({_obj:'get',_target:[{_ref:'property',_property:'pathContents'},
      vectorMask,ref(id),{_ref:'document',_id:doc.id}]});
    const paths=value.pathContents?.pathComponents;
    if(!Array.isArray(paths) || !paths.length)throw Error('无法读取形状路径');
    return paths;
  }
  function interpolate(a,b,t,verify=false,rotate=false) {
    const invalid=()=>{throw Error(verify?'矢量路径读回不符':'两个形状的路径结构或节点数量不一致');};
    let count=0;
    function pair(left,right,fn){
      if(!Array.isArray(left) || !left.length || !Array.isArray(right) || left.length!==right.length)invalid();
      return left.map((x,i)=>fn(x,right[i]));
    }
    function coord(x,y) {
      if(!['pixelsUnit','pointsUnit'].includes(x?._unit)||x._unit!==y?._unit||
         !Number.isFinite(x._value)||!Number.isFinite(y._value))invalid();
      if(verify && Math.abs(x._value-y._value)>.05)invalid();
      return {_unit:x._unit,_value:x._value+(y._value-x._value)*t};
    }
    function point(p,q) {
      if(++count>4096)throw Error('矢量变形最多支持 4096 个节点');
      const out={_obj:'pathPoint',smooth:!!p.smooth && !!q.smooth};
      for(const key of ['anchor','forward','backward']){
        const x=p[key]||p.anchor,y=q[key]||q.anchor;
        out[key]={_obj:'paint',horizontal:coord(x?.horizontal,y?.horizontal),vertical:coord(x?.vertical,y?.vertical)};
      }
      if(rotate && p.paired && q.paired){
        // Rotate relative handles instead of shrinking a turning tangent through zero.
        for(const k of ['forward','backward']){
          const dx=v=>v[k].horizontal._value-v.anchor.horizontal._value;
          const dy=v=>v[k].vertical._value-v.anchor.vertical._value;
          const x=dx(p),y=dy(p),u=dx(q),v=dy(q);
          const l=Math.hypot(x,y),r=Math.hypot(u,v);
          if(l<1e-8 || r<1e-8)continue;
          const angle=Math.atan2(y,x)+t*Math.atan2(x*v-y*u,x*u+y*v);
          out[k].horizontal._value=out.anchor.horizontal._value+Math.cos(angle)*(l+(r-l)*t);
          out[k].vertical._value=out.anchor.vertical._value+Math.sin(angle)*(l+(r-l)*t);
        }
        // Keep tangent handles coupled for later Pen edits only when their
        // actual directions agree. Never smooth a corner by changing geometry.
        const offset=k=>[out[k].horizontal._value-out.anchor.horizontal._value,
          out[k].vertical._value-out.anchor.vertical._value];
        const [x,y]=offset('forward'),[u,v]=offset('backward');
        const dot=x*u+y*v;
        out.smooth=dot < -1e-12 && Math.abs(x*v-y*u)<-dot*1e-7;
      }
      return out;
    }
    return pair(a,b,(u,v)=>{
      if(!u.shapeOperation?._value || u.shapeOperation._value!==v.shapeOperation?._value)invalid();
      return {_obj:'pathComponent',shapeOperation:u.shapeOperation,
        subpathListKey:pair(u.subpathListKey,v.subpathListKey,(p,q)=>{
          if(!!p.closedSubpath!==!!q.closedSubpath)invalid();
          return {_obj:'subpathListKey',closedSubpath:!!p.closedSubpath,points:pair(p.points,q.points,point)};
        })};
    });
  }
  async function morphPaths(doc,layers,items,params,fitted,keyed=false) {
    if(layers.length<2 || !layers.every(l=>l.vector))throw Error('请选择带矢量蒙版的形状');
    const paths=new Map();
    for(const layer of layers)paths.set(layer.id,await pathComponents(doc,layer.id));
    if(params.fit){
      if(!fitted)throw Error('形状未完成拟合，请重新读取图层');
      for(const [id,path] of paths)interpolate(fitted.paths.get(id),path,0,true);
      if(params.pins)bindPins(fitted,layers,params.pins);
    }else for(let i=1;i<layers.length;i++)interpolate(paths.get(layers[i-1].id),paths.get(layers[i].id),.5);
    let index=0,previous=0,needSource=!!params.include_sources;
    for(const item of items){
      const i=layers.findIndex(l=>l.id===item.source);
      if(params.fit){
        if(keyed && i>index){index=i;previous=0;}
        if(previous && i===index+1){index++;previous=0;needSource=!!params.include_sources;}
        if(i!==index || !!item.original!==needSource)throw Error('拟合形状顺序不符');
        if(needSource){needSource=false;continue;}
        if(item.fraction<=previous)throw Error('拟合进度无效');
        previous=item.fraction;
      }
      if(layers[i+1]?.id!==item.end || !paths.has(item.end) ||
        !Number.isFinite(item.fraction) || item.fraction<=0 || item.fraction>=1)throw Error('路径插值段无效');
    }
    if(params.fit && !keyed && (params.include_sources?index!==layers.length-1 || previous!==0:index!==layers.length-2 || !previous))
      throw Error('缺少相邻形状之间的过渡');
    return paths;
  }
  async function transform(doc,layer,source,item,paths,pair,rotate) {
    await select(layer.id);
    if(paths){
      const interpolated=interpolate(pair?pair[0]:paths.get(item.source),pair?pair[1]:paths.get(item.end),item.fraction,false,rotate);
      // Even a silent Set on a live shape prompts in PS 24. Replace only the
      // duplicate's mask with an ordinary path, without changing a Work Path.
      const saved=await play({_obj:'get',_target:[ref(layer.id)]});
      const density=layer.vectorMaskDensity,feather=layer.vectorMaskFeather;
      const checked=()=>ps.app.activeDocument?.id===doc.id && doc.activeLayers.length===1 &&
        doc.activeLayers[0].id===layer.id && !paths.has(layer.id);
      if(!checked() || saved.layerID!==layer.id || !saved.hasVectorMask ||
         saved.vectorMaskEnabled===false || saved.vectorMaskLinked===false)
        throw Error('副本矢量蒙版未启用、未链接或选择有变化');
      await play({_obj:'delete',_target:[vectorMask]});
      if(!checked())throw Error('重建蒙版时副本已改变');
      await play({_obj:'make',_target:[{_ref:'path'}],at:vectorMask,
        using:{_enum:'vectorMaskEnabled',_value:'revealAll'}});
      if(!checked())throw Error('重建路径时副本已改变');
      await play({_obj:'set',_target:[vectorMask],to:interpolated});
      interpolate(interpolated,await pathComponents(doc,layer.id),0,true);
      if(layer.vectorMaskDensity!==density)layer.vectorMaskDensity=density;
      if(layer.vectorMaskFeather!==feather)layer.vectorMaskFeather=feather;
      const stroke=saved.AGMStrokeStyleInfo;
      let after=await play({_obj:'get',_target:[ref(layer.id)]});
      if(stroke && !same(stroke,after.AGMStrokeStyleInfo) && checked()){
        await play({_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
          to:{_obj:'shapeStyle',strokeStyle:stroke}});
        after=await play({_obj:'get',_target:[ref(layer.id)]});
      }
      if(!checked() || after.layerID!==layer.id || !after.hasVectorMask ||
         !same(stroke,after.AGMStrokeStyleInfo) || layer.vectorMaskDensity!==density ||
         layer.vectorMaskFeather!==feather)throw Error('重建的描边或矢量蒙版属性读回不符');
    }
    if(item.rgb && !same(source.rgb,item.rgb)) {
      const [red,grain,blue]=item.rgb;
      await play({_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
        to:{_obj:'shapeStyle',fillContents:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red,grain,blue}}}});
    }
    const before=geometry(layer);
    if(item.angle || before.width!==item.width || before.height!==item.height) {
      await play({_obj:'transform',_target:[ref(layer.id)],
        freeTransformCenterState:{_enum:'quadCenterState',_value:'QCSAverage'},
        width:pct(100*item.width/before.width),height:pct(100*item.height/before.height),
        angle:{_unit:'angleUnit',_value:item.angle},linked:false});
    }
    const at=geometry(layer);
    if(at.x!==item.x || at.y!==item.y)await play({_obj:'move',_target:[ref(layer.id)],
      to:{_obj:'offset',horizontal:px(item.x-at.x),vertical:px(item.y-at.y)}});
    if(layer.opacity!==item.opacity)layer.opacity=item.opacity;
    const back=await describe(layer);
    if(Math.abs(back.x-item.x)>1 || Math.abs(back.y-item.y)>1 || Math.abs(back.opacity-item.opacity)>.4 ||
      !item.angle && (Math.abs(back.width-item.width)>2 || Math.abs(back.height-item.height)>2) ||
      item.rgb && (!back.rgb || item.rgb.some((v,i)=>Math.abs(back.rgb[i]-v)>1)))
      throw Error('副本位置、尺寸、颜色或透明度读回不符');
  }
  async function apply(request) {
    const saved=snapshot, payload=request.arrangement;
    if(!saved || !payload || saved.revision!==payload.revision || !targetMatches(saved.target,request.target))
      throw Error('阵列预览已过期，请重新读取选层');
    snapshot=null;
    const {target,wanted,before,layers,revision}=saved;
    const {items,params}=payload;
    if(!params || !['line','grid','radial','path','blend','repeat'].includes(params.mode))throw Error('阵列模式无效');
    validateItems(items,layers);
    const managed=params.group_sources===true,update=payload.replace_group===true;
    if(('group_sources' in params && typeof params.group_sources!=='boolean') ||
       managed && (params.smart_object || params.include_sources || saved.meta && !update) ||
       update && (!saved.editGroupId || !!saved.meta?.params.group_sources!==managed || params.smart_object))
      throw Error('阵列组与当前更新目标不一致');
    if(params.handles && (!['path','blend'].includes(params.mode) || !Array.isArray(params.path) ||
       !Array.isArray(params.handles) || params.handles.length!==params.path.length-1 ||
       !params.handles.length || params.handles.length>63 ||
       !params.handles.every(pair=>Array.isArray(pair) && pair.length===2 && pair.every(p=>
         Array.isArray(p) && p.length===2 && p.every(x=>Number.isFinite(x) && Math.abs(x)<=300000)))))
      throw Error('路径控制柄无效');
    if(params.mode==='repeat' && (layers.length!==2 || params.morph || params.path || params.spacing ||
        params.count!==items.length || items.some(item=>item.source!==layers[1].id)))
      throw Error('续排只能从第二个样本继续复制');
    if(['fit','morph','smart_object','include_sources','rotate_handles'].some(k=>k in params && typeof params[k]!=='boolean') ||
       ('pins' in params && (!params.fit || !Array.isArray(params.pins) || !params.pins.length || params.pins.length>32)) ||
       ('rotate_handles' in params && !params.pins) ||
       params.morph && params.mode!=='blend' || params.fit && !params.morph || params.include_sources && !params.fit ||
       items.some(i=>'original' in i && (!params.include_sources || i.original!==true)))
      throw Error('无效的轮廓拟合或输出方式');
    // Some hosts strip custom fields from errors crossing the modal boundary.
    let unresolved=false;
    try {return await ps.core.executeAsModal(async context=>{
      const doc=ps.app.activeDocument;
      let deadline=request.expires_at_ms;
      let nextProgress=0;
      function progress(done) {
        if(items.length<8 || typeof context.reportProgress!=='function')return;
        const now=Date.now();
        if(done && done<items.length && now<nextProgress)return;
        nextProgress=now+120;
        // The final step still needs grouping, source checks and a verified commit.
        context.reportProgress({value:done/(items.length+1),commandName:
          done===items.length?'核对结果组与源图层':('生成副本 '+done+' / '+items.length)});
      }
      function check(){
        if(!doc || ps.app.activeDocument?.id!==target.document_id || context.isCancelled ||
          !Number.isFinite(deadline) || Date.now()>deadline)throw Error('操作已取消、超时或切换文档');
      }
      async function original(){
        return ps.app.activeDocument?.id===target.document_id && await history()===before &&
          targetMatches(target,await captureSelection()) && same(await readSources(doc,wanted),layers);
      }
      check();
      if(!await original())throw Error('源图层、历史或选层已改变，请重新预览');
      const sources=findSources(doc,wanted);
      const reuse=managed && update?doc.activeLayers[0]:null;
      if(reuse && (reuse.id!==saved.editGroupId || !same(saved.meta,await readGroup(reuse.id))))
        throw Error('阵列组已改变，请重新打开');
      const timeline=saved.timeline, keys=timeline?.keys||[];
      if(keys.length && (!reuse || !params.fit))throw Error('保留关键形状需要在原组内使用轮廓拟合');
      const previous=reuse?checkMembers(reuse,saved.meta).filter(l=>!keys.includes(l.id)):[];
      if(reuse && timeline)for(let i=0;i<timeline.rows.length;i++){
        if(contourStamp(await pathComponents(doc,timeline.rows[i].id))!==timeline.stamps[i])
          throw Error('中间层路径已改变，请重新读取阵列');
      }
      const paths=params.morph?await morphPaths(doc,layers,items,params,saved.fitted,keys.length>0):null;
      check();
      // Only allow starting within the request lifetime. Bound work separately after entry.
      deadline=Date.now()+90000;
      progress(0);
      check();
      unresolved=true;
      const txn=await context.hostControl.suspendHistory({documentID:doc.id,name:params.mode==='blend'?'混合图层':'阵列复制'});
      const copies=[],created=new Set();
      let committing=false;
      try {
        for(const item of items) {
          check();
          const i=wanted.indexOf(item.source);
          const copy=await sources[i].duplicate();
          if(!validID(copy?.id) || wanted.includes(copy.id) || created.has(copy.id))throw Error('副本身份不符');
          created.add(copy.id);
          copies.push(copy);
          if(item.original){
            const original=await describe(copy);
            if(!same({...original,id:item.source},layers[i]))throw Error('源形状副本属性读回不符');
            interpolate(paths.get(item.source),await pathComponents(doc,copy.id),0,true);
          }else await transform(doc,copy,layers[i],item,paths,params.fit && saved.fitted.pairs.get(item.source),params.rotate_handles);
          if(previous.length>=copies.length)await transferEffects(previous[copies.length-1],copy);
          progress(copies.length);
        }
        check();
        const members=managed?[...wanted,...created]:[...created];
        const group=reuse || await doc.createLayerGroup({fromLayers:managed?[...sources,...copies]:copies});
        if(reuse){
          if(!sameIDs(ids(reuse.layers),[...members,...ids(previous)]))throw Error('阵列副本所在组已改变');
          for(const old of previous){check();await play({_obj:'delete',_target:[ref(old.id)]});}
        }
        if(!validID(group?.id) || wanted.includes(group.id) || !sameIDs(ids(group.layers),members))
          throw Error('生成的组与副本不符');
        if(managed && params.mode==='blend'){
          // Keep original endpoints in source order with transitions between them.
          const rows=new Map(Array.from(group.layers,l=>[l.id,l]));
          const order=[];
          for(const id of wanted){
            order.push(id);
            items.forEach((item,i)=>{if(item.source===id)order.push(copies[i].id);});
          }
          for(let i=order.length-2;i>=0;--i){
            check();await rows.get(order[i]).move(rows.get(order[i+1]),ps.constants.ElementPlacement.PLACEBEFORE);
          }
          if(!same(ids(group.layers),order))throw Error('阵列首尾顺序不符');
        }
        const key=reuse?saved.meta.key:'A'+Date.now().toString(36).toUpperCase()+group.id.toString(36).toUpperCase();
        if(!reuse)group.name=(params.fit?'轮廓拟合':params.mode==='blend'?'混合图层':'阵列复制')+' · '+key;
        let output=group;
        if(params.smart_object){
          await select(group.id);
          check();
          if(!sameIDs(ids(doc.activeLayers),[group.id]) || !sameIDs(ids(group.layers),[...created]))
            throw Error('待转换组已改变');
          await play({_obj:'newPlacedLayer'});
          check();
          output=doc.activeLayers[0];
          if(doc.activeLayers.length!==1 || !validID(output?.id) || wanted.includes(output.id) ||
             output.id===saved.editGroupId || created.has(output.id) || output.kind!==ps.constants.LayerKind.SMARTOBJECT)
            throw Error('无法确认生成的智能对象');
        }
        const meta={v:1,ids:wanted,params,key,...(managed?{owner:group.id,copies:[...created]}:{})};
        if(managed && params.fit){
          const roots=timeline?saved.meta.ids:wanted;
          const at=timeline?timeline.at:wanted.map((_,i)=>i);
          const slots=new Map(wanted.map((id,i)=>[id,at[i]]));
          items.forEach((item,i)=>{
            const start=slots.get(item.source),end=slots.get(item.end);
            slots.set(copies[i].id,start+(end-start)*item.fraction);
          });
          meta.ids=roots;
          meta.copies=ids(group.layers).filter(id=>!roots.includes(id));
          meta.keys=keys;
          meta.track=[];
          for(const id of meta.copies){
            check();
            const path=await pathComponents(doc,id);
            meta.track.push([slots.get(id),contourStamp(path),
              contourStamp(path,doc,Math.trunc),contourStamp(path,doc,Math.round)]);
          }
        }
        await saveGroup(output.id,meta,!!reuse);
        if(!reuse && update && validID(saved.editGroupId) && saved.editGroupId!==output.id && !wanted.includes(saved.editGroupId)){
          if(!same(saved.meta,await readGroup(saved.editGroupId)))throw Error('原阵列记录已改变');
          await play({_obj:'delete',_target:[ref(saved.editGroupId)]});
          await select(output.id);
        }
        if(!same(await readSources(doc,wanted),layers) || !sameIDs(ids(doc.activeLayers),[output.id]))
          throw Error('源图层或结果组发生变化');
        if(paths)for(const id of wanted)interpolate(paths.get(id),await pathComponents(doc,id),0,true);
        check();
        committing=true;
        await context.hostControl.resumeHistory(txn,true);
        if(await history()===before || !sameIDs(ids(doc.activeLayers),[output.id]) ||
          (params.smart_object?doc.activeLayers[0].kind!==ps.constants.LayerKind.SMARTOBJECT ||
           !same(await readGroup(output.id),meta):!sameIDs(ids(group.layers),members)))
          throw Error('历史记录或输出图层未确认');
        return {verified:true,revision,document_id:doc.id,group_id:output.id,count:created.size,
          smart_object:!!params.smart_object,fit:!!params.fit,group_sources:managed};
      } catch(error) {
        if(!committing){
          let restored=false;
          try {
            await context.hostControl.resumeHistory(txn,false);
            restored=await original();
          } catch(_){}
          if(restored){unresolved=false;throw error;}
        }
        throw error;
      }
    },{commandName:'混合与阵列'});} catch(error) {
      if(!unresolved)throw error;
      const unknown=Error('阵列写入或恢复结果未确认，不重发。'+String(error));
      unknown.resultUnknown=true;
      throw unknown;
    }
  }
  return {inspect,apply,canvas};
};

// Match each pinned interval independently. The client supplies only progress
// ticks, never Photoshop coordinates or a path to write. Use the verified
// curves from inspect, with the same subdivision as the native preview.
function bindPins(fitted,layers,pins){
  const turn=1000000,groups=new Map();
  const fail=()=>{throw Error('锚点配对无效，请沿两个轮廓按相同顺序配对');};
  for(const pin of pins){
    if(!Array.isArray(pin) || pin.length!==4 || !pin.every(n=>Number.isInteger(n)&&n>=0&&n<turn))fail();
    const [i,j,x,y]=pin;
    const guide=fitted.guides[i]?.[j];
    if(!guide)fail();
    if(!groups.has(guide))groups.set(guide,{i,j,links:[]});
    groups.get(guide).links.push([x,y]);
  }
  function cut(side,start,end){
    const mid=(start+end)*.5;
    let k=side.length-1;
    while(k>0 && side[k][0]>mid%turn)k--;
    if(mid%turn<side[0][0])k=side.length-1;
    const p=side[k],q=side[(k+1)%side.length];
    const base=p[0]+turn*Math.floor((mid-p[0])/turn),span=(q[0]-p[0]+turn)%turn;
    const a=(start-base)/span,b=(end-base)/span;
    const line=p[1]===p[3] && p[2]===p[4] && q[1]===q[5] && q[2]===q[6];
    function handle(t,step){
      return [1,2].map(z=>{
        const x=p[z],y=p[z+2],u=q[z+4],v=q[z],s=1-t;
        if(line)return x+(v-x)*(t+step/3);
        return x*s*s*s+3*y*s*s*t+3*u*s*t*t+v*t*t*t+
          step*(s*s*(y-x)+2*s*t*(u-y)+t*t*(v-u));
      });
    }
    return [handle(a,0),handle(a,b-a),handle(b,a-b)];
  }
  for(const [guide,{i,j,links}] of groups){
    links.sort((a,b)=>a[0]-b[0]);
    const curves=[[],[]];
    let wraps=0;
    links.forEach((p,k)=>{
      const next=links[(k+1)%links.length];
      if(next[1]<=p[1])wraps++;
      const gap=p.map((v,s)=>next[s]-v+(next[s]<=v?turn:0));
      if(links.length>1 && gap.some(d=>d===turn || d<50))fail();
      const keys=[0,1];
      guide.forEach((side,s)=>{
        for(const [key] of side){
          const delta=(key-p[s]+turn)%turn;
          if(delta>0 && delta<gap[s])keys.push(delta/gap[s]);
        }
      });
      keys.sort((a,b)=>a-b);
      for(let m=1;m<keys.length;m++){
        if(keys[m]-keys[m-1]<1e-12)continue;
        guide.forEach((side,s)=>curves[s].push(cut(side,p[s]+keys[m-1]*gap[s],p[s]+keys[m]*gap[s])));
      }
    });
    if(wraps!==1)fail();
    fitted.pairs.get(layers[i].id).forEach((path,s)=>{
      const loop=path.flatMap(component=>component.subpathListKey)[j];
      const unit=loop.points[0].anchor.horizontal._unit;
      const paint=([x,y])=>({_obj:'paint',horizontal:{_unit:unit,_value:x},vertical:{_unit:unit,_value:y}});
      const pieces=curves[s];
      loop.points=pieces.map(([a,f],k)=>({_obj:'pathPoint',paired:true,anchor:paint(a),forward:paint(f),
        backward:paint(pieces[(k+pieces.length-1)%pieces.length][2])}));
    });
  }
  for(const pair of fitted.pairs.values()){
    const count=pair[0].reduce((n,c)=>n+c.subpathListKey.reduce((m,sp)=>m+sp.points.length,0),0);
    if(count>4096)throw Error('配对后轮廓超过 4096 个节点，请简化路径');
  }
}

// Match closed contours by arc length. Only the correspondence is sampled.
// Both ends are subdivided at the union of their anchors, keeping exact cubic
// segments, including every corner and handle, for the actual Photoshop masks.
function fitContours(left,right) {
  const invalid=()=>{throw Error('请选择闭合形状，复合路径的子路径和布尔运算须对应');};
  // The pen tool may leave a single, open move-to beside a finished shape.
  // Ignore just that zero-segment subpath when fitting. Keep the original
  // descriptors intact for source checks, exact copies and legacy pairing.
  function contours(paths){
    return paths.flatMap(component=>{
      const subs=component?.subpathListKey;
      if(!Array.isArray(subs) || !subs.length)invalid();
      const loops=subs.filter(sub=>sub?.closedSubpath || !Array.isArray(sub?.points) ||
        sub.points.length!==1 || !sub.points[0]?.anchor);
      return loops.length?[{...component,subpathListKey:loops}]:[];
    });
  }
  left=contours(left);
  right=contours(right);
  const limit=()=>{throw Error('轮廓过于复杂，请简化路径后重试');};
  const wrap=t=>t-Math.floor(t);
  const lerp=(a,b,t)=>a.map((x,i)=>x+t*(b[i]-x));
  const point=(c,t)=>lerp(lerp(lerp(c[0],c[1],t),lerp(c[1],c[2],t),t),
                          lerp(lerp(c[1],c[2],t),lerp(c[2],c[3],t),t),t);
  function handle(c,t,step){
    const p=point(c,t),u=1-t;
    return p.map((x,i)=>x+step*(u*u*(c[1][i]-c[0][i])+2*u*t*(c[2][i]-c[1][i])+t*t*(c[3][i]-c[2][i])));
  }
  let unit,anchors=0,samples=0;
  function xy(p){
    return [p?.horizontal,p?.vertical].map(v=>{
      if(!unit)unit=v?._unit;
      if(!['pointsUnit','pixelsUnit'].includes(unit) || v?._unit!==unit ||
          !Number.isFinite(v._value) || Math.abs(v._value)>1e7)invalid();
      return v._value;
    });
  }
  const paint=p=>({_obj:'paint',horizontal:{_unit:unit,_value:p[0]},vertical:{_unit:unit,_value:p[1]}});
  function measure(sub){
    if(!sub?.closedSubpath || !Array.isArray(sub.points) || sub.points.length<2)invalid();
    if(sub.points.length>4096)limit();
    const edges=[],steps=24;
    let length=0;
    sub.points.forEach((p,i)=>{
      const q=sub.points[(i+1)%sub.points.length];
      const c=[xy(p.anchor),xy(p.forward||p.anchor),xy(q.backward||q.anchor),xy(q.anchor)];
      const start=length,dist=[0];
      let last=c[0];
      for(let j=1;j<=steps;j++){
        const next=point(c,j/steps);
        length+=Math.hypot(next[0]-last[0],next[1]-last[1]);
        dist.push(length-start);last=next;
      }
      if(length>start)edges.push({c,start,dist});
    });
    if(!Number.isFinite(length) || length<1e-6 || edges.length<2)invalid();
    const knots=edges.map(e=>e.start/length);
    function edgeAt(t){
      let low=0,high=knots.length;
      while(low+1<high){
        const mid=(low+high)>>1;
        if(knots[mid]<=t)low=mid;else high=mid;
      }
      return edges[low];
    }
    function parameter(e,t){
      const d=t*length-e.start;
      if(d<=1e-8)return 0;
      if(d>=e.dist[steps]-1e-8)return 1;
      let j=1;
      while(j<steps && e.dist[j]<d)j++;
      return (j-1+(d-e.dist[j-1])/(e.dist[j]-e.dist[j-1]))/steps;
    }
    function at(t){
      t=wrap(t);
      const e=edgeAt(t);
      return point(e.c,parameter(e,t));
    }
    function cut(a,b){
      const turn=Math.floor((a+b)/2);
      const edge=edgeAt((a+b)/2-turn),c=edge.c;
      const start=parameter(edge,a-turn),end=parameter(edge,b-turn);
      return [point(c,start),handle(c,start,end-start),handle(c,end,start-end),point(c,end)];
    }
    const ring=Array.from({length:64},(_,i)=>at(i/64));
    const mean=ring.reduce((sum,p)=>[sum[0]+p[0]/64,sum[1]+p[1]/64],[0,0]);
    const norm=ring.map(p=>p.map((v,i)=>(v-mean[i])/length));
    const area=norm.reduce((sum,p,i)=>{
      const q=norm[(i+1)%64];return sum+p[0]*q[1]-p[1]*q[0];
    },0);
    if(Math.abs(area)<1e-7)invalid();
    const center=edges.reduce((sum,e)=>[sum[0]+e.c[0][0]/edges.length,sum[1]+e.c[0][1]/edges.length],[0,0]);
    const vertices=edges.map(e=>e.c[0].map((v,i)=>(v-center[i])/length));
    // A common circular coordinate for both editors. Only real source vertices
    // become snap targets. Each row is progress, anchor, outgoing, incoming.
    function guide(phase,dir){
      const rows=edges.map((e,i)=>{
        const prev=edges[(i+edges.length-1)%edges.length].c;
        const key=Math.round(wrap((knots[i]-phase)*dir)*1000000)%1000000;
        return [key,...e.c[0],...(dir===1?e.c[1]:prev[2]),...(dir===1?prev[2]:e.c[1])];
      }).sort((x,y)=>x[0]-y[0]);
      return rows;
    }
    return {cut,knots,norm,area,length,at,vertices,guide};
  }
  function paired(a,b){
    const direction=a.area*b.area<0?-1:1;
    let cost=Infinity,offset=0;
    for(let j=0;j<64;j++){
      let score=0;
      for(let i=0;i<64;i++){
        const p=a.norm[i],q=b.norm[(64+j+direction*i)%64];
        score+=(p[0]-q[0])**2+(p[1]-q[1])**2;
      }
      if(score<cost){cost=score;offset=j/64;}
    }
    // A coarse phase alone rounds off star tips when the first vertex is
    // shifted by e.g. 1/10 of a turn. Check nearby exact seams and refine
    // between them. Remove translation again for each newly sampled phase.
    function mismatch(phase){
      let sum=0,dx=0,dy=0;
      const anchor=b.at(phase);
      for(let i=0;i<64;i++){
        const p=a.norm[i],q=b.at(phase+direction*i/64);
        const x=p[0]-(q[0]-anchor[0])/b.length,y=p[1]-(q[1]-anchor[1])/b.length;
        sum+=x*x+y*y;dx+=x;dy+=y;
      }
      return Math.max(0,sum-(dx*dx+dy*dy)/64);
    }
    const closest=b.knots.filter(t=>Math.abs(wrap(t-offset+.5)-.5)<=1/64);
    const distance=t=>Math.abs(wrap(t-offset+.5)-.5);
    closest.sort((x,y)=>distance(x)-distance(y));
    function consider(phase){
      const score=mismatch(phase);
      if(score+1e-12<cost){cost=score;offset=wrap(phase);}
    }
    if(a.vertices.length===b.vertices.length){
      // The uniform samples can alias a finely toothed outline. An exact
      // cyclic reordering of the same shape must preserve every vertex.
      const [x,y]=a.vertices[0];
      let best=Infinity,vertex=0;
      b.vertices.forEach(([u,v],i)=>{
        const score=(x-u)**2+(y-v)**2;
        if(score<best){best=score;vertex=i;}
      });
      consider(b.knots[vertex]);
    }
    for(const t of closest.slice(0,4))consider(t);
    for(let step=1/128;cost>1e-12 && step>=1/8192;step/=2){
      const middle=offset;
      consider(middle-step);consider(middle+step);
    }
    const all=a.knots.concat(b.knots.map(t=>wrap((t-offset)*direction))).sort((x,y)=>x-y);
    const knots=all.filter((v,i)=>!i || v-all[i-1]>1e-9 && v<1-1e-9);
    if((anchors+=knots.length)>4096)limit();
    const sides=[[],[]],loop=[],steps=Math.max(1,Math.ceil(72/knots.length));
    if((samples+=knots.length*steps)>2048)limit();
    const scale=Math.max(a.length,b.length);
    knots.forEach((start,i)=>{
      const end=knots[i+1]??1;
      const c=a.cut(start,end),d=b.cut(offset+direction*start,offset+direction*end);
      sides[0].push(c);sides[1].push(d);
      for(let k=0;k<steps;k++){
        const p=point(c,k/steps),q=point(d,k/steps);
        loop.push([p[0],p[1],q[0],q[1]]);
      }
    });
    function subpath(curves){
      return {_obj:'subpathListKey',closedSubpath:true,points:curves.map((c,i)=>{
        const prev=curves[(i+curves.length-1)%curves.length];
        return {_obj:'pathPoint',smooth:false,anchor:paint(c[0]),forward:paint(c[1]),backward:paint(prev[2])};
      })};
    }
    const guides=[a.guide(0,1),b.guide(offset,direction)];
    const usable=guides.every(side=>side.length<=256 && side.every((row,i)=>!i || row[0]>side[i-1][0]));
    return {loops:sides.map(subpath),loop,scale,guides:usable?guides:null};
  }
  if(!Array.isArray(left) || !left.length || left.length!==right?.length)invalid();
  const paths=[[],[]],rings=[];
  left.forEach((a,i)=>{
    const b=right[i];
    const op=a.shapeOperation?._value,other=b?.shapeOperation?._value;
    const single=left.length===1 && a.subpathListKey?.length===1;
    if(!op || (op!==other && !(single && [op,other].every(v=>v==='add' || v==='xor'))) ||
        !a.subpathListKey?.length || a.subpathListKey.length!==b.subpathListKey?.length)invalid();
    for(const path of paths)path.push({_obj:'pathComponent',shapeOperation:a.shapeOperation,subpathListKey:[]});
    a.subpathListKey.forEach((sub,j)=>{
      const pair=paired(measure(sub),measure(b.subpathListKey[j]));
      for(let k=0;k<2;k++)paths[k][i].subpathListKey.push(pair.loops[k]);
      rings.push(pair);
    });
  });
  // Share a single scale across the whole pair so holes stay registered.
  const origin=rings[0].loop[0];
  const scale=Math.max(...rings.map(r=>r.scale),...rings.map(r=>
    Math.max(...r.loop[0].map((v,i)=>Math.abs(v-origin[i])))));
  const preview=rings.map(r=>r.loop.map(p=>p.map((v,i)=>Math.round((v-origin[i])/scale*1e6)/1e6)));
  const guides=rings.map(r=>r.guides);
  const display=guides.map(pair=>pair && pair.map(side=>side.map(([tick,...coords])=>
    [tick,...coords.map((v,k)=>(v-origin[k%2])/scale)])));
  return {paths,preview,guides,display};
}
