const {implicitShapeStroke,readLayerEffects,layerEffectQueries,checkedLayerEffects,effectPayload,sameDescriptor}=require('./core.js');
const {nativeSelectionProperty}=require('./layer-context.js');

function createShapePaint(ps,session,capture,selectionContext,legacyPreview=false,hostVersion) {
  const batchMasks=createBatchMasks(ps,session,capture,selectionContext,legacyPreview);
  let cache=null,serial=0,catalog=[],catalogAt=0,catalogInfo={};
  const revisionByKey=new Map();
  function revisionFor(key,signature) {
    const existing=revisionByKey.get(key);
    if(existing && existing.signature===signature)return existing.revision;
    const next=session+':'+(++serial);
    if(revisionByKey.size>=64)revisionByKey.delete(revisionByKey.keys().next().value);
    revisionByKey.set(key,{signature,revision:next});
    return next;
  }
  const clone=value=>JSON.parse(JSON.stringify(value));
  // Native menu serialization sorts keys. Preserve exact protected values
  // and array order while ignoring object insertion order across IPC.
  const valueKey=value=>JSON.stringify(value,(_,v)=>v && !Array.isArray(v) && typeof v==='object'?
    Object.fromEntries(Object.keys(v).sort().map(k=>[k,v[k]])):v);
  const rgb=color=>{
    if(color?._obj!=='RGBColor')return null;
    // Converted fills can retain normalized, out-of-gamut RGB; clamp only the menu value, preserving the raw descriptor.
    const floating=['redFloat','greenFloat','blueFloat'].some(key=>Object.prototype.hasOwnProperty.call(color,key));
    const values=floating?[color.redFloat,color.greenFloat,color.blueFloat]:[color.red,color.grain??color.green,color.blue];
    return values.every(v=>typeof v==='number' && Number.isFinite(v) && (floating || v>=0 && v<=255))?
      values.map(v=>Math.round(Math.max(0,Math.min(255,floating?v*255:v)))):null;
  };
  const nativeModels={CMYKColorClass:['cmyk',['cyan','magenta','yellowColor','black'],[[0,100],[0,100],[0,100],[0,100]]],
    labColor:['lab',['luminance','a','b'],[[0,100],[-128,127],[-128,127]]],grayscale:['gray',['gray'],[[0,100]]]};
  function channels(color) {
    const value=rgb(color);if(value)return {rgb:value};
    const model=nativeModels[color?._obj];if(!model)return null;
    const values=model[1].map(k=>color[k]);
    return values.every((v,i)=>typeof v==='number' && Number.isFinite(v) && v>=model[2][i][0] && v<=model[2][i][1])?
      {native:{model:model[0],values}}:null;
  }
  function colorDescriptor(value) {
    if(!value.native)return {_obj:'RGBColor',red:value.rgb[0],grain:value.rgb[1],blue:value.rgb[2]};
    const [name,model]=Object.entries(nativeModels).find(([,v])=>v[0]===value.native.model);
    return {_obj:name,...Object.fromEntries(model[1].map((key,i)=>[key,value.native.values[i]]))};
  }
  function documentColor(doc) {
    let profile=null;try{profile=doc.colorProfileName ?? null;}catch(_){}
    return {mode:doc.mode,depth:doc.bitsPerChannel,profile};
  }
  function paint(raw) {
    if(raw?._obj==='solidColorLayer') {const c=channels(raw.color);return c?{kind:'solid',...c}:null;}
    if(raw?._obj==='gradientLayer') {
      const colors=raw.gradient?.colors;
      if(!Array.isArray(colors) || colors.length<1 || colors.length>32)return null;
      const stops=colors.map(v=>({...(channels(v.color) || {}),location:Math.round(v.location)}));
      const method=raw.gradientsInterpolationMethod?._value ?? 'classic';
      return stops.every(v=>v.rgb || v.native) && ['classic','linear','perceptual'].includes(method)?{kind:'gradient',stops,method}:null;
    }
    if(raw?._obj==='patternLayer' && typeof raw.pattern?.name==='string')return {kind:'pattern',name:raw.pattern.name};
    return null;
  }
  const gradientStyles=['linear','radial','angle','reflected','diamond'];
  const extendedGradient=value=>value?.kind==='gradient' && (value.options!==undefined || value.opacity_stops!==undefined || value.stops?.some(s=>s.midpoint!==undefined || s.source!==undefined || s.origin!==undefined));
  const extendedPaint=params=>extendedGradient(params.fill) || extendedGradient(params.stroke);
  function gradientDetail(value,raw) {
    if(value.kind!=='gradient')return value;
    const g=raw.gradient;
    return {...value,stops:value.stops.map((stop,i)=>({...stop,origin:i,midpoint:g.colors[i].midpoint ?? 50,source:g.colors[i].type?._value ?? 'userStop'})),
      opacity_stops:(g.transparency || [0,4096].map(location=>({location,opacity:{_value:100},midpoint:50}))).map(stop=>({location:stop.location,opacity:stop.opacity._value,midpoint:stop.midpoint ?? 50})),
      options:{style:raw.type?._value ?? 'linear',angle:raw.angle?._value ?? 0,scale:raw.scale?._value ?? 100,
        offset_x:raw.offset?.horizontal?._value ?? 0,offset_y:raw.offset?.vertical?._value ?? 0,
        reverse:raw.reverse===true,dither:raw.dither===true,align:raw.align!==false,smoothness:g.interfaceIconFrameDimmed ?? 4096}};
  }
  async function patterns() {
    if(Date.now()-catalogAt<30000)return catalog;
    try {
      const [v]=await ps.action.batchPlay([{_obj:'get',_target:[{_ref:'property',_property:'presetManager'},
        {_ref:'application',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'dontDisplay'}}],{});
      catalogInfo={keys:Object.keys(v),groups:(v.presetManager || []).map(x=>({kind:x._obj,keys:Object.keys(x),count:Array.isArray(x.name)?x.name.length:0}))};
      const group=v.presetManager?.find(x=>/pattern|PttR/i.test(x._obj || ''));
      catalog=Array.isArray(group?.name)?group.name.filter(v=>typeof v==='string' && v.length<=128).slice(0,128):[];
      catalogAt=Date.now();
    } catch(error) {catalogInfo={error:String(error)};}
    return catalog;
  }
  function coreReads(documentID,id) {
    return ['layerKind','hasVectorMask','adjustment','AGMStrokeStyleInfo'].map(key=>({
      _obj:'get',_target:[{_ref:'property',_property:key},{_ref:'layer',_id:id},{_ref:'document',_id:documentID}],
      _options:{dialogOptions:'dontDisplay'}}));
  }
  async function readCore(doc,id,checkpoint=null,withMask=true,readback=null,previewRead=false) {
    const descriptors=readback?null:coreReads(doc.id,id);
    const result=[];
    if(readback)result.push(...readback);
    else if(checkpoint){for(const descriptor of descriptors){await checkpoint(true);result.push(...await ps.action.batchPlay([descriptor],{}));}await checkpoint(true);}
    else result.push(...await ps.action.batchPlay(descriptors,previewRead?{synchronousExecution:true}:{}));
    const vector=result[1]?.hasVectorMask===true;
    const fill=result[2]?.adjustment?.[0],stroke=result[3]?.AGMStrokeStyleInfo;
    if(!paint(fill))return null;
    const defaultStroke={_obj:'strokeStyle',strokeStyleVersion:2,strokeEnabled:false,fillEnabled:true,
      strokeStyleLineWidth:{_unit:'pixelsUnit',_value:1},strokeStyleContent:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:0,grain:0,blue:0}}};
    const actualStroke=vector?(stroke || defaultStroke):defaultStroke;
    if(actualStroke.strokeStyleLineWidth && !['pixelsUnit','pointsUnit'].includes(actualStroke.strokeStyleLineWidth._unit))return null;
    if(!paint(actualStroke.strokeStyleContent))return null;
    const raw={fill,stroke:actualStroke,vector,strokeMissing:vector && !stroke};
    if(vector && withMask) {
      // Read only while enriching an eligible shape, never on the basic
      // snapshot path or ordinary fill layers. Unknown values stay unavailable.
      const layer=doc.activeLayers[0];
      if(!layer || layer.id!==id)return null;
      try {
        const feather=layer.vectorMaskFeather,density=layer.vectorMaskDensity;
        if(typeof feather==='number' && Number.isFinite(feather) && feather>=0 && feather<=1000 &&
           typeof density==='number' && Number.isFinite(density) && density>=0 && density<=100)
          raw.mask={feather,density};
      } catch(_) {}
    }
    return raw;
  }
  function decodePaint(doc,raw) {
    const fill={...paint(raw.fill),enabled:raw.stroke.fillEnabled!==false};
    const stroke={...paint(raw.stroke.strokeStyleContent),enabled:!!raw.stroke.strokeEnabled,
      width:Number(raw.stroke.strokeStyleLineWidth?._value ?? 1)*(raw.stroke.strokeStyleLineWidth?._unit==='pointsUnit'?doc.resolution/72:1)};
    return {fill,stroke};
  }
  async function observe(context,force=false,frozenCatalog=null,checkpoint=null,gradientDetails=false) {
    if(context.layer_ids?.length>1)return batchMasks.observe(context,checkpoint);
    if(context.kind!=='shape-fill' || context.layer_ids?.length!==1 || context.locked || !ps.app.documents.length)
      return {available:false};
    const doc=ps.app.activeDocument,id=context.layer_ids[0],key=doc.id+':'+id;
    if(context.document_id!==undefined && context.document_id!==doc.id)return {available:false};
    if(!force && !gradientDetails && cache?.key===key && Date.now()-cache.at<500)return cache.data;
    if(!['RGB','CMYK','LAB','GRAYSCALE'].some(key=>ps.constants.DocumentMode[key]!==undefined && doc.mode===ps.constants.DocumentMode[key]) || ![ps.constants.BitsPerChannelType.EIGHT,ps.constants.BitsPerChannelType.SIXTEEN].includes(doc.bitsPerChannel))
      return {available:false};
    if(checkpoint)await checkpoint();
    const raw=await readCore(doc,id,checkpoint);
    if(!raw) {cache={key,at:Date.now(),data:{available:false}};return cache.data;}
    const selected=doc.activeLayers;
    if(ps.app.activeDocument.id!==doc.id || selected.length!==1 || selected[0].id!==id)
      return {available:false};
    const signature=valueKey({raw,color:documentColor(doc)}),revision=revisionFor(key,signature);
    const {fill,stroke}=decodePaint(doc,raw);
    // A live transaction needs only the frozen editor catalog. Refreshing
    // application-wide presets mid-drag adds unrelated host work, and cannot
    // make a newly added pattern valid for the original frozen editor anyway.
    if(checkpoint)await checkpoint();
    const nativePaint=p=>!!p.native || p.stops?.some(s=>s.native);
    const live=doc.mode===ps.constants.DocumentMode.RGB && !nativePaint(fill) && !nativePaint(stroke);
    const data={available:true,vector:raw.vector,gradient_editor:true,native_model:({[ps.constants.DocumentMode.CMYK]:'cmyk',[ps.constants.DocumentMode.LAB]:'lab',[ps.constants.DocumentMode.GRAYSCALE]:'gray'})[doc.mode] || '',live_preview:live && (typeof ps.core.redrawDocument==='function' || legacyPreview),
      ...(live && legacyPreview && typeof ps.core.redrawDocument!=='function'?{preview_engine:'legacy-com'}:{}),revision,fill,stroke,
      patterns:frozenCatalog?frozenCatalog.patterns:await patterns(),
      pattern_catalog:frozenCatalog?frozenCatalog.pattern_catalog:catalogInfo};
    if(checkpoint)await checkpoint();
    if(raw.mask)data.mask=clone(raw.mask);
    cache={key,at:Date.now(),signature,raw,data};
    if(!gradientDetails)return data;
    const expanded={...data,fill:gradientDetail(fill,raw.fill),stroke:gradientDetail(stroke,raw.stroke.strokeStyleContent)};
    if(gradientDetails!=='inspect')return expanded;
    let documentPath='';try{if(typeof doc.path==='string')documentPath=doc.path;}catch(_){}
    return {...expanded,baseline:signature,document_path:documentPath,document_name:doc.name,layer_name:doc.activeLayers[0].name};
  }
  function validatePaint(value) {
    if(!value || !['solid','gradient','pattern'].includes(value.kind) || typeof value.enabled!=='boolean')throw Error('Invalid paint type');
    const color=v=>{
      if(Object.prototype.hasOwnProperty.call(v,'native')){const n=v.native,model=n && Object.values(nativeModels).find(m=>m[0]===n.model);return !v.rgb && model && Object.keys(n).sort().join(',')==='model,values' && Array.isArray(n.values) && n.values.length===model[1].length && n.values.every((x,i)=>typeof x==='number' && Number.isFinite(x) && x>=model[2][i][0] && x<=model[2][i][1]);}
      return Array.isArray(v.rgb) && v.rgb.length===3 && v.rgb.every(x=>typeof x==='number' && Number.isFinite(x) && x>=0 && x<=255);
    };
    if(value.kind==='solid' && !color(value))throw Error('Invalid paint color');
    if(value.kind==='gradient' && (!Array.isArray(value.stops) || value.stops.length<1 || value.stops.length>32 ||
      value.stops.some((s,i)=>!color(s) || !Number.isInteger(s.location) || s.location<0 || s.location>4096 || i && s.location<value.stops[i-1].location)))throw Error('Invalid gradient stops');
    if(value.kind==='pattern' && (typeof value.name!=='string' || !value.name || value.name.length>128))throw Error('Invalid pattern name');
    if(value.kind==='gradient' && value.method!==undefined && !['classic','linear','perceptual'].includes(value.method))throw Error('Invalid gradient interpolation');
    if(value.kind==='gradient') {
      const midpoint=x=>Number.isInteger(x) && x>=0 && x<=100;
      if(value.stops.some(s=>s.midpoint!==undefined && !midpoint(s.midpoint) || s.source!==undefined && !['userStop','foregroundColor','backgroundColor'].includes(s.source) ||
        s.origin!==undefined && (!Number.isInteger(s.origin) || s.origin<0 || s.origin>=32)))throw Error('Invalid gradient stop details');
      const opacity=value.opacity_stops;
      if(opacity!==undefined && (!Array.isArray(opacity) || opacity.length<1 || opacity.length>32 || opacity.some((s,i)=>!s || !Number.isInteger(s.location) ||
        s.location<0 || s.location>4096 || i && s.location<opacity[i-1].location || typeof s.opacity!=='number' || !Number.isFinite(s.opacity) || s.opacity<0 || s.opacity>100 ||
        s.midpoint!==undefined && !midpoint(s.midpoint))))throw Error('Invalid gradient opacity stops');
      const o=value.options;
      if(o!==undefined && (!o || typeof o!=='object' || Array.isArray(o) || Object.entries(o).some(([k,v])=>!(
        k==='style' && gradientStyles.includes(v) || ['reverse','dither','align'].includes(k) && typeof v==='boolean' ||
        typeof v==='number' && Number.isFinite(v) && (k==='angle' && Math.abs(v)<=360 || k==='scale' && v>=1 && v<=1000 ||
          ['offset_x','offset_y'].includes(k) && Math.abs(v)<=1000 ||
          k==='smoothness' && Number.isInteger(v) && v>=0 && v<=4096)))))throw Error('Invalid gradient options');
    }
  }
  // Layer styles clamp angles outside [-180,180] instead of wrapping like
  // gradient layers. Keep the original fill and stroke descriptors intact.
  function effectAngle(angle) {
    return angle > 180 ? angle-360 : angle < -180 ? angle+360 : angle;
  }
  function applyGradientOptions(next,options) {
    if(options.style!==undefined)next.type={_enum:'gradientType',_value:options.style};
    for(const [key,unit] of [['angle','angleUnit'],['scale','percentUnit']])if(options[key]!==undefined)next[key]={_unit:unit,_value:options[key]};
    for(const [key,axis] of [['offset_x','horizontal'],['offset_y','vertical']])if(options[key]!==undefined){
      next.offset={_obj:'paint',...next.offset,[axis]:{_unit:'percentUnit',_value:options[key]}};
    }
    for(const key of ['reverse','dither','align'])if(options[key]!==undefined)next[key]=options[key];
  }
  function gradientColors(stops,previous) {
    return stops.map((s,i)=>{
      const prior=previous?.[s.origin ?? i],color=s.native?{native:s.native}:{rgb:s.rgb};
      return {...prior,_obj:'colorStop',color:prior && sameDescriptor(channels(prior.color),color)?clone(prior.color):colorDescriptor(s),
        type:{_enum:'colorStopType',_value:s.source ?? 'userStop'},location:s.location,midpoint:s.midpoint ?? prior?.midpoint ?? 50};
    });
  }
  function gradientOpacity(s) {
    return {_obj:'transferSpec',opacity:{_unit:'percentUnit',_value:s.opacity},location:s.location,midpoint:s.midpoint ?? 50};
  }
  function build(value,previous) {
    if(value.kind==='solid')return {_obj:'solidColorLayer',color:colorDescriptor(value)};
    if(value.kind==='pattern') {
      if(!catalog.includes(value.name) && previous?.pattern?.name!==value.name)throw Error('图案预设已改变，请重新打开菜单');
      const next=previous?._obj==='patternLayer'?clone(previous):{_obj:'patternLayer'};
      next.pattern=previous?.pattern?.name===value.name?clone(previous.pattern):{_obj:'pattern',name:value.name};return next;
    }
    const next=previous?._obj==='gradientLayer'?clone(previous):{_obj:'gradientLayer',type:{_enum:'gradientType',_value:'linear'},
      angle:{_unit:'angleUnit',_value:0},scale:{_unit:'percentUnit',_value:100}};
    const old=next.gradient || {};
    const options=value.options || {};
    applyGradientOptions(next,options);
    if(value.method!==undefined)next.gradientsInterpolationMethod={_enum:'gradientInterpolationMethodType',_value:value.method};
    next.gradient={...old,_obj:'gradientClassEvent',name:old.name || 'Menu gradient',gradientForm:{_enum:'gradientForm',_value:'customStops'},
      interfaceIconFrameDimmed:options.smoothness ?? old.interfaceIconFrameDimmed ?? 4096,colors:gradientColors(value.stops,old.colors),
      transparency:value.opacity_stops?.map(gradientOpacity) || old.transparency ||
        [0,4096].map(location=>gradientOpacity({location,opacity:100}))};
    return next;
  }
  const optionNames={style:'渐变类型',angle:'角度',scale:'缩放',offset_x:'中心 X',offset_y:'中心 Y',
    reverse:'反向',dither:'仿色',align:'与图层对齐',smoothness:'平滑度'};
  function difference(field,wanted,read) {
    const show=v=>typeof v==='number'?String(+v.toFixed(6)):String(v);
    return field+'（'+show(wanted)+' → '+show(read)+'）';
  }
  function paintMismatch(actual,wanted) {
    if(!actual)return 'missing';
    if(actual.kind!==wanted.kind)return 'kind:'+actual.kind+'!='+wanted.kind;
    if(actual.enabled!==wanted.enabled)return 'enabled:'+actual.enabled+'!='+wanted.enabled;
    const close=(a,b)=>a.length===b.length && a.every((v,i)=>Math.abs(v-b[i])<=1);
    const sameColor=(a,b)=>a.native || b.native?a.native?.model===b.native?.model && !!a.native && !!b.native && a.native.values.length===b.native.values.length && a.native.values.every((v,i)=>Math.abs(v-b.native.values[i])<=.01):close(a.rgb,b.rgb);
    if(actual.kind==='solid')return sameColor(actual,wanted)?'':'solid.color';
    if(actual.kind==='pattern')return actual.name===wanted.name?'':'pattern.name';
    if(wanted.options){
      if(!actual.options)return 'options.missing';
      for(const [k,v] of Object.entries(wanted.options)){
        const read=actual.options[k];
        if(typeof v!=='number'){if(read!==v)return difference(optionNames[k] || k,v,read);}
        else if(typeof read!=='number' || !Number.isFinite(read))return (optionNames[k] || k)+'无效';
        else {
          const distance=Math.abs(read-v);
          if(k==='angle'?Math.min(distance%360,360-distance%360)>.0001:distance>.01)
            return difference(optionNames[k] || k,v,read);
        }
      }
    }
    if(wanted.opacity_stops){
      if(!actual.opacity_stops || actual.opacity_stops.length!==wanted.opacity_stops.length)return '不透明度色标数量';
      for(let i=0;i<actual.opacity_stops.length;i++){
        const s=actual.opacity_stops[i],other=wanted.opacity_stops[i],quantized=Math.round(other.opacity*255/100)*100/255;
        if(s.location!==other.location)return difference('第'+(i+1)+'个不透明度色标位置',other.location,s.location);
        if(Math.min(Math.abs(s.opacity-other.opacity),Math.abs(s.opacity-quantized))>.01)
          return difference('第'+(i+1)+'个色标不透明度',other.opacity,s.opacity);
        if(s.midpoint!==(other.midpoint ?? 50))return difference('第'+(i+1)+'个不透明度色标中点',other.midpoint ?? 50,s.midpoint);
      }
    }
    if(wanted.method!==undefined && actual.method!==wanted.method)return difference('插值方法',wanted.method,actual.method);
    if(actual.stops.length!==wanted.stops.length)return '颜色色标数量';
    for(let i=0;i<actual.stops.length;i++){
      const s=actual.stops[i],other=wanted.stops[i];
      if(s.location!==other.location)return difference('第'+(i+1)+'个颜色色标位置',other.location,s.location);
      if(!sameColor(s,other))return '第'+(i+1)+'个色标颜色';
      if(other.midpoint!==undefined && s.midpoint!==other.midpoint)
        return difference('第'+(i+1)+'个颜色色标中点',other.midpoint,s.midpoint);
      if(other.source!==undefined && s.source!==other.source)return '第'+(i+1)+'个色标来源';
    }
    return '';
  }
  function samePaint(actual,wanted) {
    return !paintMismatch(actual,wanted);
  }
  // Gradient Overlay owns its own gradient inside layerEffects. Only the
  // editable paint fields cross the editor boundary, never the style object.
  let effectRevision=0,effectObservation=null;
  const effectOptionKeys={style:'type',angle:'angle',scale:'scale',reverse:'reverse',
    dither:'dither',align:'align',offset_x:'offset',offset_y:'offset'};
  const effectStopKeys={colors:['color','type','location','midpoint'],transparency:['opacity','location','midpoint']};
  const hasUnit=(value,unit)=>value===undefined || value?._unit===unit && Number.isFinite(value._value);
  const effectClasses=['layer','layerEffects','null','gradientFill','gradientClassEvent','colorStop','transferSpec','paint',
    'RGBColor','CMYKColorClass','labColor','grayscale'];
  const effectUnits=['angleUnit','percentUnit','pixelsUnit','pointsUnit'];
  const effectChannels={red:[0,255],grain:[0,255],green:[0,255],blue:[0,255],
    redFloat:[],greenFloat:[],blueFloat:[],cyan:[0,100],magenta:[0,100],yellowColor:[0,100],black:[0,100],
    luminance:[0,100],a:[-128,127],b:[-128,127],gray:[0,100]};
  const effectValidationErrors={
    'Invalid paint type':'paint_type','Invalid gradient stops':'color_stops','Invalid gradient interpolation':'interpolation',
    'Invalid gradient stop details':'color_stop_details','Invalid gradient opacity stops':'opacity_stops',
    'Invalid gradient options':'gradient_options'
  };
  const shapeToken=(value,allowed)=>value===undefined?'missing':value===null?'null-value':allowed.includes(value)?value:'other';
  const shapeClass=value=>shapeToken(value?._obj,effectClasses);
  const shapeBoolean=value=>typeof value==='boolean'?value:null;
  function shapeNumber(value,min,max,integer=false) {
    if(value===undefined)return 'missing';
    if(!Number.isFinite(value))return 'invalid';
    if(value<min || value>max)return 'out-of-range';
    return integer&&!Number.isInteger(value)?'fractional':'valid';
  }
  function shapeUnit(value) {
    if(value===undefined)return {kind:'missing'};
    if(!value || typeof value!=='object')return {kind:shapeNumber(value)==='valid'?'number':'other'};
    return {kind:'descriptor',unit:shapeToken(value._unit,effectUnits),value:shapeNumber(value._value)};
  }
  function shapeList(value,item) {
    if(!Array.isArray(value))return {kind:value===undefined?'missing':'other'};
    return {count:value.length,items:value.slice(0,32).map(item)};
  }
  // PS 24 serializes the interpolation of an effect as the four-character
  // key gs99. The adjustment-layer key alone is silently ignored on set.
  function effectMethod(effect) {
    return effect?.$gs99 ?? effect?.gs99 ?? effect?.gradientsInterpolationMethod;
  }
  function setEffectMethod(effect,method) {
    const key=Object.hasOwnProperty.call(effect,'gs99')?'gs99':'$gs99';
    effect[key]=method;
    if('gradientsInterpolationMethod' in effect)effect.gradientsInterpolationMethod=method;
  }
  function effectStructure(effects) {
    const fill=effects?.gradientFill,gradient=fill?.gradient;
    return {
      class:shapeClass(effects),master_visible:shapeBoolean(effects?.masterFXSwitch),
      multi_present:effects!=null && Object.prototype.hasOwnProperty.call(effects,'gradientFillMulti'),
      fill_class:shapeClass(fill),enabled:shapeBoolean(fill?.enabled),present:shapeBoolean(fill?.present),
      gradient_class:shapeClass(gradient),form:shapeToken(gradient?.gradientForm?._value,['customStops','colorNoise']),
      interpolation:shapeToken(effectMethod(fill)?._value,['classic','linear','perceptual']),
      style:shapeToken(fill?.type?._value,gradientStyles),smoothness:shapeNumber(gradient?.interfaceIconFrameDimmed,0,4096,true),
      units:{angle:shapeUnit(fill?.angle),scale:shapeUnit(fill?.scale),
        horizontal_offset:shapeUnit(fill?.offset?.horizontal),vertical_offset:shapeUnit(fill?.offset?.vertical)},
      colors:shapeList(gradient?.colors,stop=>({
        class:shapeClass(stop),color_class:shapeClass(stop?.color),
        source:shapeToken(stop?.type?._value,['userStop','foregroundColor','backgroundColor']),
        location:shapeNumber(stop?.location,0,4096,true),midpoint:shapeNumber(stop?.midpoint,0,100,true),
        channels:Object.fromEntries(Object.entries(effectChannels)
          .filter(([key])=>stop?.color?.[key]!==undefined)
          .map(([key,[min,max]])=>[key,shapeNumber(stop.color[key],min,max)]))
      })),
      opacity:shapeList(gradient?.transparency,stop=>({
        class:shapeClass(stop),location:shapeNumber(stop?.location,0,4096,true),
        midpoint:shapeNumber(stop?.midpoint,0,100,true),opacity:shapeUnit(stop?.opacity)
      }))
    };
  }
  function overlayPaint(effects,diagnostic=null) {
    const reject=guard=>{if(diagnostic)diagnostic.guard=guard;return null;};
    const effect=effects?.gradientFill;
    // The bound layerEffects property from Photoshop 24.0.1 can omit its
    // class or use "null". The single Gradient Fill still has to pass every guard.
    if(effects===undefined)return reject('layer_effects_missing');
    if(!effects || typeof effects!=='object' || Array.isArray(effects) ||
      (Object.prototype.hasOwnProperty.call(effects,'_obj') && !['layerEffects','null'].includes(effects._obj)))
      return reject('layer_effects_class');
    if(effects.masterFXSwitch===false)return reject('effects_switched_off');
    if(Object.prototype.hasOwnProperty.call(effects,'gradientFillMulti'))return reject('multiple_gradient_effects');
    if(effect===undefined)return reject('gradient_fill_missing');
    if(effect?._obj!=='gradientFill')return reject('gradient_fill_class');
    if(effect.enabled!==true || effect.present===false)return reject('gradient_fill_inactive');
    if(effect.gradient?._obj!=='gradientClassEvent')return reject('gradient_class');
    const form=effect.gradient.gradientForm?._value;
    if(form!==undefined && form!=='customStops')return reject('gradient_form');
    let stage='units';
    try {
      if(!hasUnit(effect.angle,'angleUnit'))return reject('angle_unit');
      if(!hasUnit(effect.scale,'percentUnit'))return reject('scale_unit');
      if(!hasUnit(effect.offset?.horizontal,'percentUnit') || !hasUnit(effect.offset?.vertical,'percentUnit'))return reject('offset_unit');
      if((effect.gradient.transparency || []).some(stop=>!hasUnit(stop?.opacity,'percentUnit')))return reject('opacity_unit');
      stage='paint_decode';
      const raw={...effect,_obj:'gradientLayer',gradientsInterpolationMethod:effectMethod(effect)},basic=paint(raw);
      if(!basic){
        if(!diagnostic)return null;
        const colors=raw.gradient.colors;
        if(!Array.isArray(colors) || colors.length<1 || colors.length>32)return reject('color_stop_count');
        return reject(colors.some(stop=>!channels(stop?.color))?'color_channels':'interpolation');
      }
      stage='gradient_details';
      const result={...gradientDetail(basic,raw),enabled:true};
      stage='paint_validation';
      validatePaint(result);
      return result;
    } catch(error) {
      return reject(stage==='paint_validation' && Object.prototype.hasOwnProperty.call(effectValidationErrors,error?.message)?
        effectValidationErrors[error.message]:stage);
    }
  }
  function effectSelection(expected) {
    if(expected?.session!==session || expected.layer_ids?.length!==1 ||
      expected.layer_ids[0]!==expected.active_layer_id || !ps.app.documents.length)
      throw Error('叠加渐变目标已改变');
    const doc=ps.app.activeDocument,selected=doc.activeLayers,anchor=selected[0];
    if(doc.id!==expected.document_id || selected.length!==1 || anchor?.id!==expected.active_layer_id)
      throw Error('叠加渐变目标已改变');
    return {doc,anchor};
  }
  function effectTarget(expected) {
    const {doc,anchor}=effectSelection(expected);
    const ancestry=[],parent=anchor.parent;
    for(let layer=anchor;layer;layer=layer===anchor?parent:layer.parent) {
      const id=layer.id;
      if(ancestry.includes(id) || layer.locked || layer.allLocked || layer.pixelsLocked ||
        layer.positionLocked || layer.transparentPixelsLocked || layer.isBackgroundLayer)
        throw Error('请先解锁叠加渐变的目标及所属图层组');
      ancestry.push(id);
    }
    const order=Array.from((parent || doc).layers,layer=>layer.id);
    if(!order.includes(ancestry[0]))throw Error('叠加渐变目标图层位置不可读取');
    return {doc,anchor,identity:valueKey({ancestry,order,color:documentColor(doc)})};
  }
  function effectHistory(doc) {
    const id=doc.activeHistoryState?.id;
    if(!Number.isSafeInteger(id)||id<=0)throw Error('叠加渐变历史状态不可读取');
    return id;
  }
  function effectHistoryPath(doc) {
    const active=effectHistory(doc);
    const history=doc.historyStates,count=history?.length;
    if(!Number.isSafeInteger(count) || count<1)throw Error('叠加渐变历史顺序不可确认');
    let snapshots=0;
    const states=Array.from({length:count},(_,index)=>{
      const state=history[index];
      if(index===snapshots && state?.snapshot===true)snapshots++;
      return state?.id;
    });
    const index=states.indexOf(active);
    if(index<0 || states.some(id=>!Number.isSafeInteger(id) || id<=0) ||
      new Set(states).size!==count || history.length!==count || effectHistory(doc)!==active)
      throw Error('叠加渐变历史顺序不可确认');
    return {active,atTip:index===states.length-1,applied:states.slice(0,index+1),snapshots,states};
  }
  function oneEffectHistoryStep(before,after) {
    const previous=after.applied.slice(0,-1);
    const trimmed=before.applied.length-previous.length;
    // At the history limit Photoshop keeps the leading snapshots and drops
    // the oldest ordinary state. The immediate undo target must still match.
    return after.atTip && !before.applied.includes(after.active) && previous.at(-1)===before.active &&
      before.snapshots===after.snapshots && (trimmed===0 || trimmed===1) &&
      previous.every((id,index)=>id===before.applied[index+(index<before.snapshots?0:trimmed)]);
  }
  // Only after resumeHistory returned. Keep the original modal scope and never
  // repeat a set, commit or rollback while Photoshop refreshes its readback.
  async function verifyEffectHistory(expected,index,before,path,committed,context) {
    for(const delay of [0,40,120,240]){
      if(delay)await new Promise(resolve=>setTimeout(resolve,delay));
      if(committed && context.isCancelled)return false;
      try {
        const target=effectTarget(expected);
        if(target.identity!==before.identity)return false;
        if(!committed){
          const restored=await readEffect(expected,null,{index});
          const after=effectHistoryPath(target.doc);
          // Matching the active ID alone misses a replaced undo ancestor or
          // a lost redo branch. Re-read after resume, never issue another undo.
          if(restored.history===before.history && restored.signature===before.signature &&
             path.active===after.active && path.snapshots===after.snapshots &&
             path.states.length===after.states.length && path.states.every((id,i)=>id===after.states[i]))return true;
          continue;
        }
        const after=effectHistoryPath(target.doc);
        if(!oneEffectHistoryStep(path,after)){
          if(after.active!==path.active)return false;
          continue;
        }
        // The first check immediately follows the verified write. If history
        // lagged, also bind the newly visible step to the complete layer state.
        if(!delay)return true;
        const actual=await readEffect(expected,null,{index});
        return !context.isCancelled && actual.history===after.active && actual.signature===committed.signature;
      } catch(_) {} // A transient host read cannot prove either outcome.
    }
    return false;
  }
  function effectRowDiagnostic(row) {
    return {
      missing:['layerEffects','layerFXVisible'].filter(field=>row[field]===undefined),
      layer_fx_visible:shapeBoolean(row.layerFXVisible),
      effects:effectStructure(row.layerEffects)
    };
  }
  async function compareEffectProperties(doc,anchor,guard) {
    guard();
    const keys=['layerEffects','layerFXVisible'];
    let rows;
    try {
      rows=await ps.action.batchPlay(keys.map(key=>({_obj:'get',_target:[
        {_ref:'property',_property:key},{_ref:'layer',_id:anchor.id},{_ref:'document',_id:doc.id}],
        _options:{dialogOptions:'dontDisplay'}})),{});
    } catch(_) {}
    guard();
    if(rows===undefined)return {status:'get_exception'};
    if(!Array.isArray(rows) || rows.length!==keys.length)return {status:'incomplete'};
    if(rows.some(row=>row?.layerID!==undefined && row.layerID!==anchor.id))return {status:'target_mismatch'};
    const result={},status={};
    for(const [index,key] of keys.entries()){
      const row=rows[index];
      status[key]=!row || row._obj==='error'?'get_rejected':row[key]===undefined?'missing':'present';
      if(status[key]==='present')result[key]=row[key];
    }
    return {status:'returned',properties:status,...effectRowDiagnostic(result)};
  }
  // Keep the siblings and the position in the protected part of the
  // descriptor. Only the selected slot is projected as an editable fill.
  function effectSlot(fx,index) {
    if(!fx || !Object.prototype.hasOwnProperty.call(fx,'gradientFillMulti'))return index===0?fx:null;
    const {gradientFillMulti:list,...rest}=fx;
    if('gradientFill' in rest || '__siblings' in rest || !Array.isArray(list) || !list.length ||
       list.length>32 || !list[index] || !list.every(item=>item?._obj==='gradientFill'))return fx;
    return {...rest,gradientFill:list[index],__siblings:list.map((item,i)=>i===index?null:item)};
  }
  function unpackEffect(value,index) {
    if(!value.__siblings)return value;
    const {gradientFill,__siblings,...rest}=value;
    return {...rest,gradientFillMulti:__siblings.map((item,i)=>i===index?gradientFill:item)};
  }
  const effectFields=['adjustment','layerFXVisible','layerLocking','layerKind'];
  async function readEffect(expected,diagnostic=null,{compareProperties=true,index=0,previous=null,
      previewRead=false,readback=null,onRoute=null,boundIdentity=null,timing=null}={}) {
    // For a live overlay the original modal target is already fixed. Check
    // selection before the read-only query, then verify the full ancestry,
    // locks, sibling order and color against that binding before any write.
    const pairedAt=timing && readback?Date.now():null;
    const bound=previewRead && !readback && previous && previous.identity===boundIdentity;
    const target=bound?effectSelection(expected):effectTarget(expected);
    const {doc,anchor}=target,history=effectHistory(doc),identity=bound?boundIdentity:target.identity;
    const guard=()=>{
      if(effectTarget(expected).identity!==identity)throw Error('叠加渐变目标图层位置已改变');
      if(effectHistory(doc)!==history)throw Error('读取期间叠加渐变历史已改变');
    };
    let row;
    if(readback){
      // The preceding batch has already returned. The checks above bind
      // its fresh readback to the active document without a second dispatch.
      [row]=checkedLayerEffects(readback,[anchor.id]);
      diagnostic.route='multiGet';
      if(pairedAt!==null)timing.target_ms=Date.now()-pairedAt;
    }else{
      [row]=await readLayerEffects(ps,doc,[anchor.id],true,false,false,effectFields,
        diagnostic?route=>{diagnostic.route=route;}:onRoute,previewRead);
      guard();
    }
    const {layerEffects:raw,...layer}=row;
    if(raw && Object.prototype.hasOwnProperty.call(raw,'__siblings'))throw Error('叠加渐变描述符存在冲突字段');
    // The get-layer fallback may include unrelated transient data. Compare
    // the same explicit fields it would return through multiGet.
    const protectedLayer=Object.fromEntries(['adjustment','layerFXVisible','layerLocking','layerKind',
      'hasVectorMask','AGMStrokeStyleInfo'].map(k=>[k,layer[k]]));
    // Only reuse a verified parse after a new host read, both target guards
    // and exact descriptor equality. Property reordering takes the full path.
    const snapshot=JSON.stringify([protectedLayer,raw]);
    if(!diagnostic && previous && previous.index===index && previous.history===history &&
       previous.identity===identity && previous.snapshot===snapshot)return previous;
    const effects=effectSlot(raw,index);
    const fields=valueKey({identity,layer:protectedLayer});
    const hidden=row.layerFXVisible===false;
    const gradient=hidden?null:overlayPaint(effects,diagnostic);
    if(diagnostic && !gradient){
      if(hidden)diagnostic.guard='layer_fx_hidden';
      if(compareProperties) {
        diagnostic.row=effectRowDiagnostic(row);
        diagnostic.property_get=await compareEffectProperties(doc,anchor,guard);
      }
    }
    const {layerFXVisible:visible,...content}=protectedLayer;
    // Most preview readbacks will be matched byte-for-byte on the next read.
    // Canonicalize only if needed, always from the immutable readback (never
    // from objects which might subsequently be passed to Photoshop).
    let signature=previewRead?null:valueKey([fields,raw]);
    return {doc,anchor,effects,raw,fields,identity,history,gradient,index,snapshot,
      get signature(){
        if(signature===null)signature=valueKey([fields,JSON.parse(snapshot)[1]]);
        return signature;
      },
      visible,content:valueKey(content),fill:row.adjustment?.[0],stroke:row.AGMStrokeStyleInfo,
      locks:valueKey(row.layerLocking),kind:row.layerKind,vector:row.hasVectorMask===true,plain:row.hasVectorMask===false};
  }
  // Stable source indices refer to the immutable observation, even after
  // duplicates are edited independently, reordered or removed.
  const blendModes=new Set(['normal','dissolve','darken','multiply','colorBurn','linearBurn','darkerColor',
    'lighten','screen','colorDodge','linearDodge','lighterColor','overlay','softLight','hardLight',
    'vividLight','linearLight','pinLight','hardMix','difference','exclusion','subtract','divide',
    'hue','saturation','color','luminosity']);
  // The Action Manager silently falls back to Normal for the UI names
  // "subtract" and "divide". Keep existing draft names stable on disk.
  const hostMode=mode=>mode==='subtract'?'blendSubtraction':mode==='divide'?'blendDivide':mode;
  const draftMode=mode=>mode==='blendSubtraction'?'subtract':mode==='blendDivide'?'divide':mode;
  function stackInfo(raw,known=null) {
    if(!raw || raw.masterFXSwitch===false || ('gradientFill' in raw)===('gradientFillMulti' in raw))return null;
    const list=raw.gradientFillMulti || [raw.gradientFill];
    if(!Array.isArray(list) || !list.length || list.length>32)return null;
    const rows=[],fills=[];
    for(const [source,item] of list.entries()){
      if(typeof item?.enabled!=='boolean' || item.mode?._enum!=='blendMode' ||
         !blendModes.has(draftMode(item.mode._value)) || item.opacity?._unit!=='percentUnit' ||
         !Number.isFinite(item.opacity._value) || item.opacity._value<0 || item.opacity._value>100)return null;
      const match=known?.[source];
      const fill=match && sameDescriptor(item,match.observed || match.item)?match.fill:
        overlayPaint({gradientFill:{...item,enabled:true}});
      if(!fill)return null;
      fills.push(fill);
      rows.push({source,enabled:item.enabled,mode:draftMode(item.mode._value),opacity:item.opacity._value});
    }
    return {list,rows,fills};
  }
  // PS 24 stores unused effects as one disabled, absent item. A hidden
  // user effect (present:true) is never an empty slot.
  function placeholder(list) {
    return Array.isArray(list) && list.length===1 && list[0]?.enabled===false && list[0].present===false;
  }
  function withoutGradients(raw) {
    const {gradientFill,gradientFillMulti,...rest}=raw || {};
    return rest;
  }
  // Writing a gradient can make PS serialize the same linear contour
  // as two default endpoints, a localized preset, or its resource identifier.
  // Normalize the comparison only. Never rewrite the user's shadow descriptor.
  function retainedStyleKey(effects) {
    const view={...effects};
    const linear=(effect,field)=>{
      const spec=effect?.[field];
      if(spec?._obj!=='shapeCurveType' || Object.keys(spec).some(k=>!['_obj','name','curve'].includes(k)))return effect;
      const preset=['Linear','线性','$$$/Contours/Defaults/Linear=Linear','$$/Contours/Defaults/Linear=Linear'].includes(spec.name);
      if(spec.curve===undefined ? !preset :
          (!preset && !['Default','默认'].includes(spec.name)) ||
          !Array.isArray(spec.curve) || spec.curve.length!==2 ||
          !spec.curve.every((p,i)=>p?._obj==='curvePoint' && Object.keys(p).length===3 &&
            p.horizontal===255*i && p.vertical===255*i))return effect;
      return {...effect,[field]:{_obj:'shapeCurveType',name:'Linear'}};
    };
    if(view.bevelEmboss?._obj==='bevelEmboss'){
      for(const field of ['transferSpec','mappingShape'])view.bevelEmboss=linear(view.bevelEmboss,field);
    }
    for(const key of ['innerGlow','outerGlow','chromeFX']){
      if(view[key]?._obj===key)view[key]=linear(view[key],key==='chromeFX'?'mappingShape':'transferSpec');
    }
    for(const key of ['dropShadow','innerShadow']){
      if(key in view)view[key]=linear(view[key],'transferSpec');
      const multi=key+'Multi';
      if(Array.isArray(view[multi])){
        view[multi]=view[multi].map(item=>linear(item,'transferSpec'));
        // effectPayload leaves absent, disabled default slots to Photoshop.
        // PS may omit them or regenerate different defaults. Never collapse a
        // real effect, even a hidden one, or a custom contour.
        const slot=view[multi][0];
        if(placeholder(view[multi]) && slot._obj===key &&
           slot.transferSpec?.name==='Linear' && slot.transferSpec._obj==='shapeCurveType' &&
           Object.keys(slot.transferSpec).length===2)delete view[multi];
      }
    }
    for(const multi of ['solidFillMulti','frameFXMulti']){
      if(placeholder(view[multi]))delete view[multi];
    }
    return valueKey(view);
  }
  function noGradient(raw) {
    return !raw || !('gradientFill' in raw) && (!('gradientFillMulti' in raw) || placeholder(raw.gradientFillMulti));
  }
  function emptyStyle(raw) {
    if(raw===undefined)return true;
    return !!raw && typeof raw==='object' && !Array.isArray(raw) && Object.entries(raw).every(([key,v])=>
      key==='_obj'?['null','layerEffects'].includes(v):key==='scale'?hasUnit(v,'percentUnit') && v._value===100:
      ['dropShadowMulti','innerShadowMulti','solidFillMulti','gradientFillMulti','frameFXMulti'].includes(key) && placeholder(v));
  }
  // PS 24 reports layerFXVisible=false when the last enabled effect is
  // unchecked. Only infer this for an otherwise empty, intact gradient stack.
  function mutedGradients(raw,info) {
    return !!info && info.list.every(item=>item.enabled===false && item.present===true) &&
      emptyStyle(withoutGradients(raw));
  }
  function canCreate(state) {
    const {raw,doc,visible,kind}=state,c=ps.constants;
    if(!([1,2,3,4,5,7].includes(kind) || (state.vector || state.fill?._obj==='gradientLayer' || state.fill?._obj==='solidColorLayer') && [9,10,11].includes(kind)) || !c?.DocumentMode || doc.mode!==c.DocumentMode.RGB ||
       ![c.BitsPerChannelType.EIGHT,c.BitsPerChannelType.SIXTEEN].includes(doc.bitsPerChannel))return false;
    if(raw===undefined)return visible===false;
    return !!raw && typeof raw==='object' && !Array.isArray(raw) && noGradient(raw) &&
      (!('_obj' in raw) || ['null','layerEffects'].includes(raw._obj)) && raw.masterFXSwitch!==false &&
      (visible===true || visible===false && emptyStyle(raw));
  }
  function firstOverlay() {
    const fill=build({kind:'gradient',method:'classic',options:{angle:90,offset_x:0,offset_y:0,
      align:true,reverse:false,dither:false},stops:[{location:0,rgb:[0,0,0]},{location:4096,rgb:[255,255,255]}]});
    return {...fill,_obj:'gradientFill',enabled:true,present:true,showInDialog:true,
      mode:{_enum:'blendMode',_value:'normal'},opacity:{_unit:'percentUnit',_value:100}};
  }
  // PS 24 ignores a set that only changes gradient.name. When every visual
  // property already matches, stage a distinct opacity and its exact final
  // value in the same batch and suspended history, before the redraw.
  function renameBatch(current,payload,command) {
    const list=raw=>raw?.gradientFillMulti || [raw?.gradientFill];
    const prior=list(current),wanted=list(payload);
    if(prior.length!==wanted.length)return command;
    const index=wanted.findIndex((item,i)=>item?.gradient?.name!==prior[i]?.gradient?.name);
    if(index<0)return command;
    const old=stackInfo(current),next=stackInfo(payload);
    if(!old || !next || !next.list.every((item,i)=>item.enabled===old.list[i].enabled &&
        item.mode._value===old.list[i].mode._value && item.opacity._value===old.list[i].opacity._value &&
        samePaint(old.fills[i],next.fills[i])))return command;
    const staged=clone(command);
    const effect=staged.to.gradientFillMulti?.[index] || staged.to.gradientFill;
    effect.opacity._value+=effect.opacity._value>=50?-1:1;
    return [staged,command];
  }
  function stackSource(before,cached) {
    const {raw}=before,other=withoutGradients(raw);
    const otherKey=retainedStyleKey(other);
    const sameOthers=actual=>raw===undefined?emptyStyle(withoutGradients(actual)):
      otherKey===retainedStyleKey(withoutGradients(actual));
    const base=stackInfo(cached.creating?{gradientFill:cached.conversion?.overlay || firstOverlay()}:raw);
    return {other,sameOthers,base,checked:null};
  }
  function patchStack(before,rows,cached,commit,source) {
    const {raw}=before,{other,sameOthers,base}=source;
    if(Array.isArray(rows) && !rows.length){
      if(!(commit?cached.canClear:cached.creating))throw Error('未确认删除渐变叠加');
      source.checked=null;
      return {payload:other,verify:after=>noGradient(after.raw) && sameOthers(after.raw) &&
        (after.visible===before.visible || after.visible===false && emptyStyle(after.raw))};
    }
    if(!base || !Array.isArray(rows) || rows.length<1 || rows.length>32)throw Error('无效的渐变叠加列表');
    const known=[],previous=source.checked;
    const items=rows.map((row,pos)=>{
      const i=row?.source;
      if(!Number.isInteger(i) || !base.list[i] || typeof row.enabled!=='boolean' ||
         !blendModes.has(row.mode) || !Number.isFinite(row.opacity) || row.opacity<0 || row.opacity>100 ||
         Object.keys(row).some(k=>!['source','mode','opacity','enabled','gradient','name'].includes(k)))
        throw Error('渐变叠加属性无效');
      const original=base.list[i],prior=previous?.[pos];
      let item=original,patch;
      if(row.gradient!==undefined){
        const fill=row.gradient;
        if(fill?.kind!=='gradient' || fill.enabled!==true)throw Error('渐变叠加类型无效');
        validatePaint(fill);
        if(prior?.patch && prior.source===i && sameDescriptor(prior.fill,fill)){
          patch=prior.patch;
        }else{
          const slot={gradientFill:{...original,enabled:true}},patched=patchEffect(slot,fill,base.fills[i]);
          if(!samePaint(overlayPaint(patched),fill) || protectedEffect(patched)!==protectedEffect(slot))
            throw Error('渐变叠加含有无法保留的样式数据');
          patch={fill:clone(fill),item:patched.gradientFill};
        }
        item=patch.item;
      }
      // Reuse only a verified intent in the same slot of this suspended
      // history. Duplicated sources and removing a patch are distinct edits.
      if(prior && prior.source===i && prior.patch===patch && prior.name===row.name &&
          prior.item.enabled===row.enabled && prior.item.mode._value===hostMode(row.mode) &&
          prior.item.opacity._value===row.opacity){
        known.push(prior);
        return prior.item;
      }
      if(row.name!==undefined){
        if(!cached.names || typeof row.name!=='string' || !row.name.trim() || /[\u0000-\u001f\u007f]/.test(row.name) ||
           encodeURIComponent(row.name).replace(/%[0-9A-F]{2}/g,'x').length>192)throw Error('渐变叠加名称无效');
        item={...item,gradient:{...item.gradient,name:row.name}};
      }
      const result={...item,enabled:row.enabled,mode:{...item.mode,_value:hostMode(row.mode)},opacity:{...item.opacity,_value:row.opacity}};
      known.push({source:i,name:row.name,patch,item:result,fill:patch?.fill || base.fills[i]});
      return result;
    });
    const payload=items.length===1?{...other,gradientFill:items[0]}:{...other,gradientFillMulti:items};
    const repeated=previous?.length===known.length && known.every((item,i)=>item===previous[i]);
    return {payload,repeated,verify:after=>{
      const result=stackInfo(after.raw,known);
      const visible=cached.creating || before.visible || mutedGradients(raw,base)?true:before.visible;
      if(!result || result.list.length!==items.length ||
          after.visible!==visible && !(after.visible===false && mutedGradients(after.raw,result)))
        throw Error('渐变叠加数量或可见性读回不符');
      if(!sameOthers(after.raw)){
        const prior=JSON.parse(retainedStyleKey(other)),next=JSON.parse(retainedStyleKey(withoutGradients(after.raw)));
        const field=Object.keys({...prior,...next}).find(k=>valueKey(prior[k])!==valueKey(next[k]));
        throw Error('渐变叠加之外的保留样式读回不符'+(field?'（'+field.slice(0,40)+'）':''));
      }
      const valid=known.every(({item,fill},pos)=>{
        const got=result.list[pos],row=rows[pos];
        if(result.fills[pos]===fill)return !cached.creating || got.present===true && got.showInDialog===true;
        const mismatch=paintMismatch(result.fills[pos],fill);
        if(mismatch){
          const scope=cached.conversion?'填充转图层样式':'图层样式';
          const label=items.length===1?'渐变叠加':'第'+(pos+1)+'条渐变叠加';
          throw Error(scope+' · '+label+'读回不符（'+mismatch+'）');
        }
        // For a brand-new effect Photoshop supplies descriptor metadata.
        // Compare every requested style property, without requiring native
        // metadata to match a descriptor that has never existed in the file.
        if(row.name!==undefined && got.gradient.name!==row.name)throw Error('渐变叠加名称读回不符');
        if(got.enabled!==item.enabled)throw Error('第'+(pos+1)+'条渐变叠加开关读回不符');
        if(got.mode._value!==item.mode._value)throw Error('第'+(pos+1)+'条渐变叠加混合模式读回不符');
        if(Math.abs(got.opacity._value-item.opacity._value)>=.001)
          throw Error('第'+(pos+1)+'条渐变叠加不透明度读回不符（'+item.opacity._value+'% → '+got.opacity._value+'%）');
        if(cached.creating){
          if(got.present!==true || got.showInDialog!==true)return false;
        }else if(protectedEffect({gradientFill:item})!==protectedEffect({gradientFill:got}))
          throw Error('第'+(pos+1)+'条渐变叠加保留属性读回不符');
        // Photoshop can normalize angles and stops. Only an exact match to
        // this independently verified descriptor can skip decoding it again.
        if(!commit){
          const observed=clone(got);
          if(sameDescriptor(observed,got))known[pos].observed=observed;
        }
        return true;
      });
      if(valid && !commit)source.checked=known;
      return valid;
    }};
  }
  function gradientStyleEligible(context) {
    const doc=ps.app.activeDocument,c=ps.constants;
    return doc && doc.id===context.document_id && doc.mode===c.DocumentMode.RGB &&
      [c.BitsPerChannelType.EIGHT,c.BitsPerChannelType.SIXTEEN].includes(doc.bitsPerChannel);
  }
  async function gradientInvitation(context,shape,details=null) {
    if(!gradientStyleEligible(context) || !shape.available || shape.native_model)return '';
    const doc=ps.app.activeDocument,id=context.layer_ids[0];
    const [row]=await readLayerEffects(ps,doc,[id],false,false,false,['layerFXVisible']);
    if(row.layerID!==id || ps.app.activeDocument.id!==doc.id || doc.activeLayers.length!==1 || doc.activeLayers[0].id!==id)return '';
    const gradient=shape.fill.kind==='gradient' && shape.fill.enabled;
    if(noGradient(row.layerEffects))return gradient?'convert':'';
    const info=stackInfo(row.layerEffects);
    if(!info || row.layerFXVisible===false && !mutedGradients(row.layerEffects,info))return '';
    if(details)details.style_paint=info.fills[0];
    return gradient?'split':'style';
  }
  async function observeEffect(expected,allowStack=false,allowEmpty=false,allowNames=false,convertRevision) {
    const diagnostic={schema:1};
    const state=await readEffect(expected,diagnostic);
    const creating=allowStack && allowEmpty && canCreate(state) &&
      (state.raw!==undefined || diagnostic.property_get?.properties?.layerEffects==='missing' &&
       diagnostic.property_get.layer_fx_visible===false);
    let conversion=null;
    if(convertRevision!==undefined) {
      if(!creating || typeof convertRevision!=='string' || !convertRevision || cache?.data?.revision!==convertRevision ||
         cache.key!==state.doc.id+':'+state.anchor.id || !state.fill || valueKey(cache.raw.fill)!==valueKey(state.fill) ||
         !cache.data.fill.enabled || cache.data.fill.kind!=='gradient' || !state.fill.gradient ||
         state.fill.gradient.gradientForm?._value!=='customStops')throw Error('渐变填充或图层样式已改变，请重新打开菜单');
      const fill=gradientDetail(cache.data.fill,state.fill);
      validatePaint(fill);
      if(!fill.stops.every(stop=>stop.rgb))throw Error('仅支持 RGB 渐变填充转换');
      const overlay={...firstOverlay(),...clone(state.fill),_obj:'gradientFill',enabled:true,present:true,showInDialog:true};
      if(state.fill.angle===undefined || hasUnit(state.fill.angle,'angleUnit'))
        overlay.angle={_unit:'angleUnit',_value:effectAngle(fill.options.angle)};
      if(state.fill.gradientsInterpolationMethod)setEffectMethod(overlay,state.fill.gradientsInterpolationMethod);
      if(!samePaint(overlayPaint({gradientFill:overlay}),fill))throw Error('当前渐变无法无损转换为图层样式');
      if(!state.vector && !state.plain)throw Error('无法核对矢量蒙版，未转换');
      conversion={overlay,solid:{kind:'solid',enabled:true,rgb:fill.stops[0].rgb}};
    }
    const existing=allowStack && !creating?stackInfo(state.raw):null;
    const stack=creating?stackInfo({gradientFill:conversion?.overlay || firstOverlay()}):
      diagnostic.guard==='layer_fx_hidden' && !mutedGradients(state.raw,existing)?null:existing;
    const canClear=!!stack && allowEmpty && !creating;
    const names=!!stack && allowNames && stack.list.every(item=>{
      const name=item.gradient.name;
      return name===undefined || typeof name==='string' && name.length<=255 && !/[\u0000-\u001f\u007f]/.test(name);
    });
    const overlays=stack?stack.fills:state.effects?.__siblings && diagnostic.guard!=='layer_fx_hidden'?
      state.raw.gradientFillMulti.map((_,i)=>overlayPaint(effectSlot(state.raw,i))):null;
    const index=overlays?overlays.findIndex(Boolean):0;
    if(index<0 || !overlays && !state.gradient)return {available:false,diagnostic};
    const revision='effect-'+(++effectRevision);
    effectObservation={revision,history:state.history,signature:state.signature,target:valueKey(expected),stack:!!stack,creating,canClear,names,conversion};
    const nativePaint=p=>!!p?.native || p?.stops?.some(s=>s?.native);
    const livePreview=typeof ps.core.redrawDocument==='function' &&
      state.doc.mode===ps.constants.DocumentMode.RGB &&
      [ps.constants.BitsPerChannelType.EIGHT,ps.constants.BitsPerChannelType.SIXTEEN].includes(state.doc.bitsPerChannel) &&
      !(overlays?overlays.some(nativePaint):nativePaint(state.gradient));
    let documentPath='';try {if(typeof state.doc.path==='string')documentPath=state.doc.path;}catch(_){}
    return {available:true,revision,...(livePreview?{live_preview:true}:{}),...(conversion?{convert_fill_revision:convertRevision}:{}),gradient:overlays?overlays[index]:state.gradient,target:expected,
      ...(names?{overlay_names:stack.list.map(item=>item.gradient.name || '')}:{}),
      ...(stack?{stack:stack.rows,...(creating?{creating:true}:canClear?{can_clear:true}:{})}:{}),
      ...(overlays?{overlays,overlay_index:index,multi_edit:overlays.length>1,reorder:overlays.length>1 && overlays.every(Boolean)}:{}),
      color:documentColor(state.doc),
      document_path:documentPath,document_name:state.doc.name,layer_name:state.anchor.name};
  }
  function patchEffect(original,value,before) {
    // The observation is immutable and the host receives an independent copy.
    // A parameter drag should not rebuild either list of stops on every frame.
    const source=original.gradientFill,gradient={...source.gradient},effect={...source,gradient},changedOptions={};
    for(const [key,v] of Object.entries(value.options || {}))if(v!==before.options[key])changedOptions[key]=v;
    if(changedOptions.angle!==undefined)changedOptions.angle=effectAngle(changedOptions.angle);
    applyGradientOptions(effect,changedOptions);
    if(value.method!==undefined && value.method!==before.method)
      setEffectMethod(effect,{_enum:'gradientInterpolationMethodType',_value:value.method});
    if('smoothness' in changedOptions)gradient.interfaceIconFrameDimmed=changedOptions.smoothness;
    if(!sameDescriptor(value.stops,before.stops))gradient.colors=gradientColors(value.stops,source.gradient.colors);
    if(value.opacity_stops!==undefined && !sameDescriptor(value.opacity_stops,before.opacity_stops))
      gradient.transparency=value.opacity_stops.map((stop,i)=>({...source.gradient.transparency?.[i],...gradientOpacity(stop)}));
    return {...original,gradientFill:effect};
  }
  function protectedEffect(effects) {
    const source=effects.gradientFill,effect={...source,gradient:{...source.gradient}};
    const unowned={...effects,gradientFill:effect};
    for(const key of new Set(Object.values(effectOptionKeys)))if(key!=='offset')delete effect[key];
    if(effect.offset) {
      effect.offset={...effect.offset};
      delete effect.offset.horizontal;delete effect.offset.vertical;
      if(Object.keys(effect.offset).every(k=>k==='_obj'))delete effect.offset;
    }
    delete effect.gradientsInterpolationMethod;
    delete effect.$gs99;
    delete effect.gs99;
    delete effect.gradient.interfaceIconFrameDimmed;
    for(const [key,owned] of Object.entries(effectStopKeys)) {
      const extras=(effect.gradient[key] || []).map(stop=>Object.fromEntries(Object.entries(stop)
        .filter(([field])=>field!=='_obj' && !owned.includes(field))));
      delete effect.gradient[key];
      // Retain metadata on any host extension entries we do not own.
      if(extras.some(extra=>Object.keys(extra).length))effect.gradient[key]=extras;
    }
    return retainedStyleKey(unowned);
  }
  // Report fixed field names and structural difference kinds only. The
  // descriptors themselves can contain user data and stay inside the modal.
  function effectDifferences(expected,actual,keys,reportOther=false) {
    const differences=[];
    for(const field of keys) {
      const before=expected?.[field],after=actual?.[field];
      if(valueKey(before)!==valueKey(after))
        differences.push({field,change:before===undefined?'added':after===undefined?'removed':'changed'});
    }
    if(reportOther) {
      const other=row=>Object.fromEntries(Object.entries(row || {}).filter(([key])=>!keys.includes(key)));
      if(valueKey(other(expected))!==valueKey(other(actual)))differences.push({field:'other',change:'changed'});
    }
    return differences;
  }
  function effectStopDifferences(expected=[],actual=[],keys) {
    const items=[];
    for(let index=0;index<Math.min(expected.length,actual.length) && items.length<8;index++) {
      const fields=effectDifferences(expected[index],actual[index],keys);
      if(fields.length)items.push({index,fields});
    }
    return {count_changed:expected.length!==actual.length,items};
  }
  const shadowUnitFields=['_unit','_value'];
  const shadowDetailFields={
    mode:['_enum','_value'],
    color:['_obj',...Object.keys(effectChannels)],
    opacity:shadowUnitFields,localLightingAngle:shadowUnitFields,angle:shadowUnitFields,
    distance:shadowUnitFields,chokeMatte:shadowUnitFields,blur:shadowUnitFields,noise:shadowUnitFields,
    transferSpec:['_obj','name','curve']
  };
  const shadowFields=['_obj','enabled','present','showInDialog','useGlobalAngle','antiAlias','layerConceals',
    ...Object.keys(shadowDetailFields)];
  function shadowValueKind(value) {
    if(value===undefined)return 'missing';
    if(value===null)return 'null';
    if(Array.isArray(value))return 'list';
    if(typeof value==='number')return Number.isInteger(value)?'integer':'fractional';
    return typeof value;
  }
  function shadowValueChange(before,after,field) {
    const change={before_kind:shadowValueKind(before),after_kind:shadowValueKind(after)};
    const tokens=field==='_unit'?effectUnits:field==='_obj'?[
      ...effectClasses,'dropShadow','innerShadow','shapeCurveType'
    ]:null;
    if(tokens) {
      change.before_token=shapeToken(before,tokens);
      change.after_token=shapeToken(after,tokens);
    }
    if(Number.isFinite(before) && Number.isFinite(after)) {
      const distance=Math.abs(before-after);
      change.absolute_delta=distance<=1e-6?'at_most_1e-6':distance<=.01?'at_most_0.01':
        distance<=1?'at_most_1':'over_1';
    }
    return change;
  }
  function shadowDescriptorDiff(before,after) {
    if(shadowValueKind(before)!=='object' || shadowValueKind(after)!=='object')
      return shadowValueChange(before,after);
    const fields=effectDifferences(before,after,shadowFields,true).map(diff=>{
      if(diff.field==='other')return diff;
      const left=before[diff.field],right=after[diff.field],keys=shadowDetailFields[diff.field];
      if(keys && shadowValueKind(left)==='object' && shadowValueKind(right)==='object') {
        return {...diff,fields:effectDifferences(left,right,keys,true).map(detail=>detail.field==='other'?detail:
          {...detail,...shadowValueChange(left[detail.field],right[detail.field],detail.field)})};
      }
      return {...diff,...shadowValueChange(left,right,diff.field)};
    });
    return {fields};
  }
  function shadowListDiff(before,after) {
    if(!Array.isArray(before) || !Array.isArray(after))return shadowValueChange(before,after);
    const limit=8,size=Math.max(before.length,after.length),items=[];
    for(let index=0;index<Math.min(limit,size);index++) {
      if(valueKey(before[index])!==valueKey(after[index]))items.push({index,
        change:index>=before.length?'added':index>=after.length?'removed':'changed',
        ...shadowDescriptorDiff(before[index],after[index])});
    }
    return {count_changed:before.length!==after.length,truncated:size>limit,items};
  }
  function writeEffectDiagnostic(read,before,after,expectedPaint,expectedStyle,actualStyle,checks) {
    const diagnostic={schema:1,route:read.route,...checks};
    if(!checks.paint_matches) {
      const actual=after.gradient;
      diagnostic.paint=actual?{
        fields:effectDifferences(expectedPaint,actual,['kind','enabled','method']),
        options:effectDifferences(expectedPaint.options,actual.options,[...Object.keys(effectOptionKeys),'smoothness']),
        colors:effectStopDifferences(expectedPaint.stops,actual.stops,['rgb','native','location','midpoint','source']),
        opacity:effectStopDifferences(expectedPaint.opacity_stops,actual.opacity_stops,['opacity','location','midpoint'])
      }:{guard:read.guard};
    }
    if(!checks.layer_fields_match) {
      const expected=JSON.parse(before.fields),actual=JSON.parse(after.fields);
      diagnostic.layer_fields={
        identity_changed:expected.identity!==actual.identity,
        fields:effectDifferences(expected.layer,actual.layer,['adjustment','layerFXVisible','layerLocking',
          'layerKind','hasVectorMask','AGMStrokeStyleInfo'])
      };
    }
    if(checks.protected_effect_matches===false) {
      const expected=JSON.parse(expectedStyle),actual=JSON.parse(actualStyle);
      const {gradientFill:expectedFill,...expectedEffects}=expected;
      const {gradientFill:actualFill,...actualEffects}=actual;
      const {gradient:expectedGradient,...expectedOverlay}=expectedFill;
      const {gradient:actualGradient,...actualOverlay}=actualFill;
      const layerEffects=effectDifferences(expectedEffects,actualEffects,['_obj','masterFXSwitch','scale',
        'bevelEmboss','chromeFX','dropShadow','dropShadowMulti','frameFX','frameFXMulti','innerGlow',
        'innerShadow','innerShadowMulti','outerGlow','patternFill','solidFill','solidFillMulti'],true);
      const shadowDetails={};
      for(const {field} of layerEffects) {
        if(field==='dropShadow')
          shadowDetails.dropShadow=shadowDescriptorDiff(expectedEffects.dropShadow,actualEffects.dropShadow);
        if(field==='innerShadowMulti')
          shadowDetails.innerShadowMulti=shadowListDiff(expectedEffects.innerShadowMulti,actualEffects.innerShadowMulti);
      }
      diagnostic.protected_effect={
        layer_effects:layerEffects,
        ...(Object.keys(shadowDetails).length?{shadow_details:shadowDetails}:{}),
        gradient_fill:effectDifferences(expectedOverlay,actualOverlay,['_obj','enabled','present','showInDialog',
          'mode','opacity','offset'],true),
        gradient_definition:effectDifferences(expectedGradient,actualGradient,['_obj','name','gradientForm',
          'colors','transparency'],true)
      };
    }
    return diagnostic;
  }
  // A frame describes the entire change set against the original stack. This
  // also restores a sibling removed from the change set by reset or compare.
  function patchSiblings(before,index,changes) {
    const original=before.effects.__siblings;
    if(changes===undefined)return {effects:before.effects,verify:effects=>effects};
    if(!original || !Array.isArray(changes) || !changes.length || changes.length>=original.length)
      throw Error('叠加渐变数量无效');
    const siblings=original.slice(),checked=new Map();
    for(const change of changes){
      const i=change?.index,fill=change?.gradient;
      if(!Number.isInteger(i) || i===index || !original[i] || checked.has(i) ||
         fill?.kind!=='gradient' || fill.enabled!==true)throw Error('叠加渐变位置无效');
      validatePaint(fill);
      const slot=effectSlot(before.raw,i),base=overlayPaint(slot);
      if(!base)throw Error('不能修改未启用或不支持的渐变叠加');
      const next=patchEffect(slot,fill,base);
      if(!samePaint(overlayPaint(next),fill) || protectedEffect(next)!==protectedEffect(slot))
        throw Error('叠加渐变含有无法保留的样式数据');
      siblings[i]=next.gradientFill;
      checked.set(i,fill);
    }
    return {effects:{...before.effects,__siblings:siblings},verify:effects=>{
      if(!effects?.__siblings || effects.__siblings.length!==original.length)return null;
      const restored=effects.__siblings.slice();
      for(const [i,fill] of checked){
        // Check each edited fill with the normal Photoshop numeric tolerances.
        // Match its unowned fields exactly, then compare the untouched stack.
        const slot={gradientFill:restored[i]};
        if(!overlayPaint(slot) || !samePaint(overlayPaint(slot),fill) ||
           protectedEffect(slot)!==protectedEffect({gradientFill:original[i]}))return null;
        restored[i]=original[i];
      }
      return {...effects,__siblings:restored};
    }};
  }
  // Positions refer to original slots for the lifetime of this edit. Move the
  // complete descriptors only at the Photoshop boundary, including private data.
  function checkOrder(before,order) {
    if(order===undefined)return;
    const list=before.raw.gradientFillMulti;
    if(!Array.isArray(order) || !Array.isArray(list) || list.length<2 || order.length!==list.length ||
       new Set(order).size!==list.length || !order.every(i=>Number.isInteger(i) && i>=0 && i<list.length &&
         overlayPaint(effectSlot(before.raw,i))))throw Error('无效的渐变叠加顺序');
  }
  function originalSlots(after,index,order) {
    if(!order)return after.effects;
    const list=after.raw.gradientFillMulti;
    if(!Array.isArray(list) || list.length!==order.length)return null;
    const original=Array(order.length);
    order.forEach((id,pos)=>{original[id]=list[pos];});
    return effectSlot({...after.raw,gradientFillMulti:original},index);
  }
  async function applyEffect(request,reportWriteMismatch,io=null) {
    const preview=request.command==='shape.preview',expected=request.target;
    const redrawMode=preview && !request.gradient_view_v1 && typeof ps.core.redrawDocument==='function';
    const pulseMode=preview && request.gradient_view_v1===true && request.gradient_view_pulse_v1===true &&
      legacyPreview && io?.gradientViewPulse===true && typeof ps.core.redrawDocument!=='function';
    if(preview && (request.paint.mask || !io ||
       (!redrawMode && !pulseMode && (!legacyPreview || !io?.gradientView || request.gradient_view_v1!==true ||
        typeof ps.core.redrawDocument==='function'))))throw Error('叠加渐变预览能力未确认');
    const value=preview?{revision:request.paint.revision,gradient:request.paint.fill,index:request.effect_index}:request.effect_gradient;
    const index=value?.index===undefined?0:value.index;
    if(!Number.isInteger(index) || index<0 || index>=32)throw Error('叠加渐变位置无效');
    if(value?.gradient?.kind!=='gradient' || value.gradient.enabled!==true)throw Error('无效叠加渐变参数');
    validatePaint(value.gradient);
    let uncertain=false,writeDiagnostic=null;
    try {return await ps.core.executeAsModal(async context=>{
      const current=()=>!context.isCancelled && Date.now()<=request.expires_at_ms;
      if(!current())throw Error('叠加渐变请求已取消或过期');
      const cached=effectObservation,check=cached?.creating?{}:null;
      const before=await readEffect(expected,check,{index});
      if(check && (!canCreate(before) || before.raw===undefined &&
          (check.property_get?.properties?.layerEffects!=='missing' || check.property_get.layer_fx_visible!==false)))
        throw Error('未确认图层样式为空');
      const structural=preview?request.effect_stack_v1===true:value.stack!==undefined;
      if(structural && (!cached?.stack || index!==0 || request.reorder || request.multi_edit ||
          value.order!==undefined || value.changes!==undefined))throw Error('渐变叠加列表未确认');
      if((!before.gradient && !structural) || cached?.revision!==value.revision || cached.history!==before.history ||
        cached.signature!==before.signature || cached.target!==valueKey(expected))throw Error('叠加渐变已改变，请重新打开编辑器');
      if(!current())throw Error('叠加渐变请求已取消或过期');
      const identity={documentID:expected.document_id,layerID:expected.active_layer_id};
      let live=before;
      const refreshView=preview && !redrawMode?gradientView(identity,context,{
        useFilter:!pulseMode,
        verifyEffect:()=>{
          if(effectTarget(expected).identity!==before.identity)throw Error('Preview target changed during navigation');
          if(effectHistory(before.doc)!==live.history)throw Error('导航期间叠加渐变历史已改变');
        },
        extendedEnvelope:request.gradient_view_extended_v1===true && io?.gradientViewExtended===true
      }):null;
      if(refreshView)await refreshView();
      const beforePath=effectHistoryPath(before.doc);
      if(beforePath.active!==before.history)throw Error('叠加渐变历史已改变，请重新打开编辑器');
      if(!current())throw Error('叠加渐变请求已取消或过期');
      if(!preview)checkOrder(before,value.order);
      if(!preview && !structural && value.order===undefined && value.changes===undefined && samePaint(before.gradient,value.gradient))return {verified:true,count:0,placement_moves:0,target:expected};
      const source=structural?stackSource(before,cached):null;
      const initial=structural?(preview?null:patchStack(before,value.stack,cached,true,source)):patchSiblings(before,index,value.changes);
      if(structural && !preview && valueKey(initial.payload)===valueKey(before.raw))
        return {verified:true,count:0,placement_moves:0,target:expected};
      const history=await context.hostControl.suspendHistory({documentID:expected.document_id,name:'Gradient Overlay'});
      let historyOpen=true,stats,liveChanges;
      let pairRead=redrawMode && !cached.conversion;
      // Report only aggregate counts from the live frames. Snapshots are
      // already serialized for comparison and never leave the transaction.
      const reads={rows:0,paired:0,snapshot_chars:0};
      const checkRoute=route=>{if(route!=='multiGet')pairRead=false;};
      try {
        const frame=async (paint,nav,commit,timing)=>{
          if(context.isCancelled || !preview && (!current() || effectTarget(expected).identity!==before.identity))
            throw Error('叠加渐变目标已改变或请求已过期');
          if(preview){
            const actual=await readEffect(expected,null,{index,previous:live,previewRead:true,onRoute:checkRoute,
              boundIdentity:redrawMode?before.identity:null});
            if(context.isCancelled)throw Error('Photoshop cancelled preview');
            reads.rows++;
            reads.snapshot_chars+=actual.snapshot.length;
            if(actual.identity!==before.identity || actual.history!==live.history ||
                (actual!==live && actual.signature!==live.signature))throw Error('预览期间叠加渐变已改变');
            if(timing)timing.before_ms=Date.now()-timing.start;
          }
          if(paint.fill.kind!=='gradient' || paint.fill.enabled!==true)throw Error('叠加渐变类型已改变');
          if(preview && paint.effect_stack!==undefined && !structural)throw Error('未确认渐变叠加列表预览');
          if(structural && (paint.effect_order!==undefined || paint.effect_changes!==undefined))
            throw Error('渐变叠加编辑协议冲突');
          if(preview && paint.effect_changes!==undefined && request.multi_edit!==true)
            throw Error('未确认多条渐变叠加预览');
          const changes=preview?paint.effect_changes:value.changes;
          const order=preview?paint.effect_order:value.order;
          if(preview && order!==undefined){
            if(request.reorder!==true || request.multi_edit!==true)throw Error('未确认渐变叠加重排预览');
            checkOrder(before,order);
          }
          const changeKey=changes===undefined && order===undefined?undefined:valueKey([changes,order]);
          let stack,verified,expectedStyle,payload;
          if(structural){
            stack=preview?patchStack(before,paint.effect_stack,cached,commit,source):initial;
            payload=stack.payload;
            // readEffect above has checked the live state against the last
            // verified frame, even when the host normalized its descriptor.
            if(stack.repeated || sameDescriptor(payload,live.raw))return {changed:false};
          }else{
            if(changeKey===liveChanges && samePaint(live.gradient,paint.fill))return {changed:false};
            stack=preview?patchSiblings(before,index,changes):initial;
            const next=patchEffect(stack.effects,paint.fill,before.gradient);
            verified=overlayPaint(next);
            expectedStyle=protectedEffect({...before.effects,gradientFill:next.gradientFill});
            if(!samePaint(verified,paint.fill) || protectedEffect(before.effects)!==expectedStyle)
              throw Error('叠加渐变含有无法保留的样式数据');
            payload=unpackEffect(next,index);
            if(order)payload.gradientFillMulti=order.map(i=>payload.gradientFillMulti[i]);
          }
          const command={_obj:'set',_target:[{_ref:'property',_property:'layerEffects'},
            {_ref:'layer',_id:expected.active_layer_id},{_ref:'document',_id:expected.document_id}],
            // Hand the host an independent copy. A shallow copy aliases
            // untouched siblings, the source descriptors and the write proof.
            to:clone(effectPayload(payload)),_options:{dialogOptions:'dontDisplay'}};
          let receipt;
          let write=structural && cached.names?renameBatch(live.raw,payload,command):command;
          if(cached.conversion && noGradient(live.raw)!==noGradient(payload)){
            if(!structural || !cached.creating || !payload || commit && noGradient(payload))
              throw Error('转换渐变需要已确认的叠加列表');
            const solid=noGradient(payload)?clone(before.fill):build(cached.conversion.solid);
            const replace={_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
              to:{_obj:'shapeStyle',fillContents:solid},_options:{dialogOptions:'silent'}};
            if(before.vector)write=[replace].concat(write);
            else {
              // PS 24 ignores shapeStyle on plain fills. A reveal-all vector mask
              // enables it without replacing the layer or touching its pixel mask.
              // Only remove the mask created here, inside this suspended history.
              if(!before.plain || !live.plain)throw Error('原图层矢量蒙版状态未确认');
              const path={_ref:'path',_enum:'path',_value:'vectorMask'};
              const make={_obj:'make',_target:[{_ref:'path'}],at:path,
                using:{_enum:'vectorMaskEnabled',_value:'revealAll'},_options:{dialogOptions:'silent'}};
              const remove={_obj:'delete',_target:[path],_options:{dialogOptions:'silent'}};
              const results=await ps.action.batchPlay([make,replace,remove],{continueOnError:false});
              if(results?.length!==3 || results.some(r=>!r || r._obj==='error') || context.isCancelled ||
                 effectTarget(expected).identity!==before.identity || !preview && !current())
                throw Error('普通填充层转换失败，已请求回滚');
            }
          }
          let readback=null;
          if(refreshView)receipt=await refreshView(write,nav);
          else {
            const commands=Array.isArray(write)?write:[write];
            // A single preview setter can return its own fixed-ID readback.
            // Keep multi-step renames, conversions and direct commits separate.
            const paired=pairRead && !Array.isArray(write);
            const batch=paired?commands.concat(layerEffectQueries(before.doc,[identity.layerID],true,false,false,effectFields)):commands;
            const dispatched=timing?Date.now():0;
            if(timing)timing.prepare_ms=dispatched-timing.start-timing.before_ms;
            const replies=await ps.action.batchPlay(batch,redrawMode?{immediateRedraw:false}:{});
            if(timing)timing.batch_ms=Date.now()-dispatched;
            if(!Array.isArray(replies) || replies.length!==batch.length)throw Error('Photoshop 未确认叠加渐变写入');
            for(let i=0;i<commands.length;i++){
              const reply=replies[i];
              if(!reply || reply._obj==='error')throw Error(reply?.message || 'Photoshop 未确认叠加渐变写入');
            }
            if(paired){
              // Only an explicit read error after a confirmed setter permits
              // a separate fresh read. Never retry the modifying batch.
              if(replies[1]?._obj==='error')pairRead=false;
              else readback=replies.slice(1);
            }
          }
          const read={};
          const after=await readEffect(expected,read,{compareProperties:false,index:order?order.indexOf(index):index,
            previewRead:preview,readback,timing});
          if(timing)timing.after_ms=Date.now()-timing.start-timing.before_ms-timing.prepare_ms-timing.batch_ms;
          if(preview){
            if(after.history!==live.history)throw Error('预览写入期间叠加渐变历史已改变');
            reads.rows++;
            reads.snapshot_chars+=after.snapshot.length;
            if(readback)reads.paired++;
          }
          const cancelled=!!context.isCancelled,expired=!preview && !(Date.now()<=request.expires_at_ms);
          if(structural){
            const converted=cached.conversion && !noGradient(payload);
            const contentOK=converted?after.vector===before.vector && after.plain===before.plain && after.locks===before.locks &&
              after.fill?._obj==='solidColorLayer' && samePaint({kind:'solid',...channels(after.fill.color),enabled:true},cached.conversion.solid) &&
              (valueKey(after.stroke)===valueKey(before.stroke) || !before.stroke && implicitShapeStroke(after.stroke)):
              after.content===before.content;
            if(!contentOK || after.identity!==before.identity || converted && live!==before &&
                !noGradient(live.raw) && after.content!==live.content)
              throw Error('渐变叠加目标、填充或描边读回不符');
            if(cancelled || expired || !stack.verify(after))
              throw Error('渐变叠加的顺序、属性或保留样式读回不符');
            live=after;
            return {changed:true,receipt,fill:paint.fill,redrawLayer:readback?.[0].layerID};
          }
          const paintMatches=samePaint(after.gradient,verified),fieldsMatch=after.fields===before.fields;
          const checked=after.gradient?stack.verify(originalSlots(after,index,order)):null;
          const actualStyle=checked?protectedEffect(checked):null;
          const styleMatches=actualStyle===null?null:actualStyle===expectedStyle;
          if(cancelled || expired || !paintMatches || !fieldsMatch || !styleMatches) {
            const checks={cancelled,expired,paint_matches:paintMatches,layer_fields_match:fieldsMatch,
              protected_effect_matches:styleMatches};
            writeDiagnostic={schema:1,route:read.route,...checks};
            try {writeDiagnostic=writeEffectDiagnostic(read,before,after,verified,expectedStyle,actualStyle,checks);}
            catch(_) {} // A diagnostic formatting error cannot replace the primary failure.
            throw Error('叠加渐变或保留样式读回不符');
          }
          live=after;liveChanges=changeKey;
          return {changed:true,receipt,fill:live.gradient,redrawLayer:readback?.[0].layerID};
        };
        if(preview){
          // A history switch can leave the same document and layer active.
          // Both native redraw and progress publication may yield to the host.
          const checkHistory=()=>{
            if(effectHistory(before.doc)!==live.history)throw Error('预览重绘期间叠加渐变历史已改变');
          };
          stats=await previewMask(context,request,{revision:value.revision},before.doc,before.anchor,identity,
            {...io,refreshView,checkHistory:redrawMode?checkHistory:null},frame);
          stats.effect_reads=reads;
          const touched=live.signature!==before.signature;
          if(stats.cancelled || !touched){
            historyOpen=false;uncertain=true;
            await context.hostControl.resumeHistory(history,false);
            if(redrawMode && touched)await ps.core.redrawDocument({documentID:expected.document_id});
            if(!await verifyEffectHistory(expected,index,before,beforePath,null,context))throw Error('叠加渐变恢复未确认');
            uncertain=false;
            if(stats.rotation_exit && refreshView)await refreshView.handoff(context,stats);
            return {verified:true,cancelled:!!stats.cancelled,rollback_verified:true,count:0,placement_moves:0,target:expected,preview:stats};
          }
        }else await frame({fill:value.gradient});
        if(context.isCancelled || effectTarget(expected).identity!==before.identity || effectHistory(before.doc)!==live.history)
          throw Error('叠加渐变提交前目标或历史已改变，已请求回滚');
        uncertain=true;historyOpen=false;effectObservation=null;
        await context.hostControl.resumeHistory(history,true);
        if(redrawMode)await ps.core.redrawDocument({documentID:expected.document_id});
        if(!preview && !current() || !await verifyEffectHistory(expected,index,before,beforePath,live,context))
          throw Error('叠加渐变提交后无法确认一次撤销的历史状态');
        uncertain=false;
        return {verified:true,count:1,placement_moves:0,target:expected,...(preview?{preview:stats}:{})};
      } catch(error) {
        if(historyOpen) {
          uncertain=true;
          try {
            await context.hostControl.resumeHistory(history,false);
            if(redrawMode)await ps.core.redrawDocument({documentID:expected.document_id});
            uncertain=!await verifyEffectHistory(expected,index,before,beforePath,null,context);
          } catch(_) {} // Keep uncertainty if rollback or readback is unavailable.
        }
        throw error;
      }
    },{commandName:'Gradient Overlay',timeOut:0,...(preview?{interactive:true}:{})});}
    catch(error) {
      // Photoshop may rethrow a non-extensible native Error across the modal
      // boundary. Publish the request-scoped diagnostic independently of it.
      if(writeDiagnostic) {
        try {reportWriteMismatch?.(writeDiagnostic);} catch(_) {}
      }
      if(uncertain){const result=Error(String(error));result.resultUnknown=true;throw result;}
      throw error;
    }
  }
  function gradientPaste(member,wanted) {
    const value={...wanted.paint,enabled:true};
    validatePaint(value);
    const onStroke=wanted.channel==='stroke';
    const previous=onStroke?member.stroke?.strokeStyleContent:member.fill;
    const next=build(value,previous);
    if(!member.path)return next;
    if(onStroke) {
      if(!member.stroke)throw Error('所选形状缺少原生描边，请先设置描边；未修改');
      return {_obj:'shapeStyle',strokeStyle:{...member.stroke,strokeEnabled:true,strokeStyleContent:next}};
    }
    return {_obj:'shapeStyle',fillContents:next,
      ...(member.stroke?.fillEnabled===false?{strokeStyle:{...member.stroke,fillEnabled:true}}:{})};
  }
  function gradientPasted(before,after,wanted) {
    const onStroke=wanted.channel==='stroke';
    if(onStroke){
      if(!after.stroke || valueKey(before.fill)!==valueKey(after.fill))return false;
      const {strokeStyleContent,strokeEnabled,...rest}=after.stroke;
      const {strokeStyleContent:oldContent,strokeEnabled:oldEnabled,...original}=before.stroke;
      if(valueKey(rest)!==valueKey(original))return false;
    }else if(!before.stroke && after.stroke){
      // The shapeStyle setter can initialize Photoshop's previously implicit,
      // disabled stroke when writing the fill for the first time.
      if(!implicitShapeStroke(after.stroke))return false;
    }else if(valueKey(after.stroke)!==valueKey(before.stroke?.fillEnabled===false?
        {...before.stroke,fillEnabled:true}:before.stroke))return false;
    const raw=onStroke?after.stroke.strokeStyleContent:after.fill;
    const parsed=paint(raw);
    const enabled=onStroke?after.stroke.strokeEnabled===true:after.stroke?.fillEnabled!==false;
    return parsed?.kind==='gradient' && samePaint({...gradientDetail(parsed,raw),enabled},{...wanted.paint,enabled:true});
  }
  function validateParams(params) {
    if(!params || typeof params.revision!=='string' || params.revision.length>128)throw Error('Missing shape revision');
    validatePaint(params.fill);validatePaint(params.stroke);
    if(typeof params.stroke.width!=='number' || !Number.isFinite(params.stroke.width) || params.stroke.width<0 || params.stroke.width>1000)throw Error('Invalid stroke width');
    if(Object.prototype.hasOwnProperty.call(params,'mask') && (!params.mask || typeof params.mask!=='object' ||
      Object.keys(params.mask).sort().join(',')!=='density,feather' ||
      typeof params.mask.feather!=='number' || !Number.isFinite(params.mask.feather) || params.mask.feather<0 || params.mask.feather>1000 ||
      typeof params.mask.density!=='number' || !Number.isFinite(params.mask.density) || params.mask.density<0 || params.mask.density>100))throw Error('Invalid vector mask');
  }
  // The synchronous Actions descriptor is the receipt, not a queue acknowledgement.
  // A failed call unwinds the same modal transaction. Never replay a paint.
  function checkPreviewTarget(identity,context) {
    if(context?.isCancelled)throw Error('Photoshop cancelled preview');
    const doc=ps.app.activeDocument,selected=doc?.activeLayers;
    if(doc?.id!==identity.documentID || selected?.length!==1 ||
       selected[0]?.id!==identity.layerID || selected[0].allLocked)throw Error('Preview target changed');
  }
  function gradientView(identity,context,{useFilter=true,extendedEnvelope=false,verifyEffect}={}) {
    // PS 24.0.1: authenticate this exact native module/target once. Re-entering
    // the plugin on every frame makes Photoshop drain its event queue twice.
    const token=1+Math.floor(Math.random()*1000000000);
    const minZoom=extendedEnvelope?.005:.5,maxZoom=extendedEnvelope?128:4;
    const get=k=>({_obj:'get',_target:[{_property:k},{_ref:'document',_id:identity.documentID}]});
    const set=(k,to)=>({_obj:'set',_target:[{_ref:'property',_property:k},
      {_ref:'document',_enum:'ordinal',_value:'targetEnum'}],to,_options:{dialogOptions:'dontDisplay'}});
    const zoom=v=>set('zoom',{_obj:'zoom',zoom:{_unit:'percentUnit',_value:v}});
    let seq=0,baseline,lastView,ratio,gesture,unit;
    function matchesScale(m,z){
      if(m[0]===m[3] && Math.abs(m[0]*z-unit)<=1e-4)return true;
      // Fit rounds the displayed width and height independently to whole
      // pixels. Compare both axes to their exact projected dimensions.
      const doc=ps.app.activeDocument;
      return doc.id===identity.documentID && [[doc.width,m[0]],[doc.height,m[3]]].every(([size,k])=>{
        const rendered=size/k,expected=size*z/unit;
        return Number.isFinite(rendered) && rendered>=1 && Math.abs(rendered-Math.round(rendered))<1e-5 &&
          Math.abs(rendered-expected)<=.50001;
      });
    }
    const invalid=()=>{throw Error('渐变视口回执或变换校验失败');};
    // Keep the interactive modal history open during a real Rotate View
    // gesture. Only acknowledge the mouse route after reading back the tool.
    let previousTool=null;
    async function selectTool(id) {
      const [reply]=await ps.action.batchPlay([{_obj:'select',_target:[{_ref:id}],
        _options:{dialogOptions:'dontDisplay'}}],{});
      return !!reply && reply._obj!=='error' && ps.app.currentTool.id===id;
    }
    async function releaseRotation(){
      if(!previousTool)return;
      const tool=previousTool;
      previousTool=null;
      if(ps.app.currentTool.id==='rotateTool' && tool!=='rotateTool' && !await selectTool(tool))
        throw Error('无法恢复旋转前的工具');
    }
    const axes=m=>[Math.hypot(m[0],m[1]),0,0,Math.hypot(m[2],m[3])];
    const validAxes=m=>m[0]*m[3]-m[1]*m[2]>0 &&
      Math.abs(m[0]*m[2]+m[1]*m[3])<=1e-5;
    const initialAxes=([a,b,c,d])=>{
      if(b===0 && c===0 && a===d && [.5,1,2].includes(a))return true;
      const k=Math.hypot(a,b);
      return (b!==0 || a<0) && Math.abs(a-d)<1e-7 && Math.abs(b+c)<1e-7 && k>=.5-1e-7 && k<=2+1e-7;
    };
    // PS 24 can round the two physical extents independently after a rotated
    // fit. In that case the ROWS of the inverse transform stay orthogonal.
    // Only admit a whole-pixel projection of this document at the read zoom.
    function roundedScale([a,b,c,d],z){
      const doc=ps.app.activeDocument;
      // Fit-to-screen zoom also rounds the axes independently for small
      // documents. Validate both against this document's actual zoom.
      const upright=!b && a>0 && c===0;
      const large=Math.max(doc.width,doc.height)>2048;
      if(doc.id!==identity.documentID || doc.width*doc.height>2560*1920 ||
          (!b && !upright) || a*d-b*c<=0 || Math.abs(a*b+c*d)>=1e-7)return 0;
      const sx=Math.hypot(a,c),sy=Math.hypot(b,d),dpi=Math.round(sx*z);
      if((dpi!==1 && dpi!==2) || (unit!==undefined && Math.abs(dpi-unit)>1e-4) ||
         Math.min(sx,sy)<.5 || Math.max(sx,sy)>(large || upright?4:2) || Math.abs(sx-sy)>.005*Math.min(sx,sy))return 0;
      for(const [n,k] of [[doc.width,sx],[doc.height,sy]]){
        const pixels=n*dpi/k;
        if(!Number.isInteger(n) || n<1 || n>2560 || pixels<1 ||
           Math.abs(pixels-Math.round(pixels))>=1e-5 || Math.abs(pixels-n*z)>1)return 0;
      }
      return dpi;
    }
    // PS can round the origin by a fraction of a pixel when pulsing zoom
    // after a native rotation. Check each pulse AND cap total displacement
    // from the last gesture at one quarter of a logical display pixel.
    function unchangedView(m){
      const linTol=extendedEnvelope?1e-4:1e-6;
      if(m.slice(0,4).some((n,i)=>Math.abs(n-baseline[i])>linTol))return false;
      const dx=Math.abs(m[4]-baseline[4]),dy=Math.abs(m[5]-baseline[5]);
      if(!extendedEnvelope && baseline[1]===0 && baseline[0]>0)return Math.max(dx,dy)<=1e-6;
      const scale=Math.hypot(baseline[0],baseline[1]);
      return Math.hypot(m[4]-lastView[4],m[5]-lastView[5])<=(extendedEnvelope?Math.max(.01,.1*scale):.001) &&
        Math.hypot(dx,dy)<=(extendedEnvelope?Math.max(.01,.5*scale):.25*scale);
    }
    async function singleViewRotation(){
      if(ps.app.currentTool?.id!=='rotateTool')return false;
      const [toolState]=await ps.action.batchPlay([{_obj:'get',_target:[
        {_property:'tool'},{_ref:'application',_enum:'ordinal',_value:'targetEnum'}],
        _options:{dialogOptions:'dontDisplay'}}],{});
      return toolState?.currentToolOptions?.rotateAll===false && ps.app.currentTool?.id==='rotateTool';
    }
    async function refresh(command=null,nav=null,readback=null) {
      // Navigation may follow a no-op paint (and an await) or a queued write.
      // The viewport commands use targetEnum, so a stale tab must never receive them.
      if(nav && !command)checkPreviewTarget(identity,context);
      const started=Date.now(),first=!seq,ops=[];
      const expected={pxViewToken:token,pxViewSequence:++seq,pxViewDocument:identity.documentID,
        pxViewLayer:identity.layerID,pxViewPhase:0,pxViewSeconds:Math.floor(started/1000),pxViewMillis:started%1000};
      let wanted=ratio,rotation=nav?.rotate===true,ready=0;
      if(rotation){
        if(first || !Number.isSafeInteger(nav.gesture) || nav.gesture<=0 || nav.gesture>4294967295 ||
           nav.zoom!==false || nav.fit || nav.dx!==0 || nav.dy!==0 || typeof nav.end!=='boolean')invalid();
        if(nav.end)await releaseRotation();
        else {
          const tool=ps.app.currentTool?.id;
          if(!previousTool && typeof tool==='string' && /^[a-zA-Z][a-zA-Z0-9]{0,95}$/.test(tool)){
            previousTool=tool;
            if(tool!=='rotateTool')await selectTool('rotateTool');
          }
          // Photoshop 24 can ignore canvas drags while modal. Only authorize
          // the rotation field when changes are confined to this document.
          if(previousTool && ps.app.currentTool?.id==='rotateTool'){
            try {
              if(await singleViewRotation())ready=nav.gesture;
            } catch(_) { /* An unknown scope cannot authorize a drag. */ }
          }
        }
        if(!singleTarget(ps.app.activeDocument,ps.app.activeDocument.activeLayers[0],identity))invalid();
        verifyEffect?.();
      }
      if(first){
        if(useFilter)ops.push({_obj:'$MxPV',...expected,_options:{dialogOptions:'dontDisplay'}});
      }
      else {
        if(Array.isArray(command))ops.push(...command);
        else if(command)ops.push(command);
        if(nav && !rotation){
          if(!Number.isSafeInteger(nav.gesture) || nav.gesture<1 || typeof nav.zoom!=='boolean' ||
             ![nav.dx,nav.dy,nav.w,nav.h,nav.dpi].every(Number.isFinite) || nav.dpi<.5 || nav.dpi>8 ||
             Math.max(Math.abs(nav.dx),Math.abs(nav.dy),Math.abs(nav.w),Math.abs(nav.h))>65536)invalid();
          if(gesture?.id!==nav.gesture)gesture={id:nav.gesture,ratio};
          if(nav.fit===true){
            // Fit inside the current suspended history. Do not publish the
            // pending paint twice, even when the menu item is unavailable.
            const [,fitted]=await ps.action.batchPlay([
              {_obj:'select',_target:[{_ref:'menuItemClass',_enum:'menuItemType',_value:'fitLayersOnScreen'}],
               _options:{dialogOptions:'dontDisplay'}},get('zoom')],{continueOnError:true});
            // Fit ran in a separate batch. A tab switch or cancellation here
            // invalidates both the pending paint and the two zoom commands.
            checkPreviewTarget(identity,context);
            verifyEffect?.();
            if(fitted?.zoom && hasUnit(fitted.zoom,'percentUnit'))
              wanted=Math.max(minZoom,Math.min(maxZoom,fitted.zoom._value));
          }else if(nav.zoom){
            const factor=nav.end && Math.abs(nav.dx)<3?2:2**(nav.dx/(140*nav.dpi));
            wanted=Math.max(minZoom,Math.min(maxZoom,gesture.ratio*factor));
          }else{
            // PS center is a distance in the zoomed view, not a document pixel.
            // Samples are absolute offsets from mouse-down and may be coalesced.
            if(!gesture.center){
              const [reply]=await ps.action.batchPlay([get('center')],{});
              const {horizontal:x,vertical:y}=reply?.center || {};
              const doc=ps.app.activeDocument;
              if(!x || !y || !hasUnit(x,'distanceUnit') || !hasUnit(y,'distanceUnit') ||
                 !singleTarget(doc,doc.activeLayers[0],identity))invalid();
              verifyEffect?.();
              gesture.center={x:x._value,y:y._value};
            }
            const distance=n=>({_unit:'distanceUnit',_value:n});
            ops.push(set('center',{_obj:'center',horizontal:distance(gesture.center.x-nav.dx/nav.dpi),
              vertical:distance(gesture.center.y-nav.dy/nav.dpi)}));
          }
        }
        // Both zoom writes and their readbacks run in the same PS batch.
        // No pending refresh or second plugin entry on release/commit.
        if(!rotation || command){
          // At 90.91% on PS 23, a 0.0001 zoom pulse can leave BOTH rounded
          // canvas dimensions unchanged. The write then reads back correctly
          // while the screen stays stale. Cross one projected pixel on the
          // longer axis and restore the exact zoom within this batch.
          const doc=ps.app.activeDocument;
          const span=Math.max(doc.width,doc.height);
          const step=baseline[1]===0 && baseline[2]===0 && span>=1 && Number.isFinite(span)?
            Math.max(.0001,Math.min(extendedEnvelope?wanted*.01:1,1.01/span)):
            (extendedEnvelope?Math.max(.0001,wanted*.001):.0001);
          ops.push(zoom(wanted+(wanted+step>maxZoom?-step:step)),zoom(wanted));
        }
      }
      // Keep the write, view pulse and fresh layer properties in one host
      // dispatch. No property from an earlier frame can verify this write.
      const readStart=ops.length;
      if(readback)ops.push(...coreReads(identity.documentID,identity.layerID));
      ops.push(get('viewTransform'),get('zoom'));
      if(context.isCancelled)throw Error('Photoshop cancelled preview');
      const reply=await ps.action.batchPlay(ops,first?{}:{immediateRedraw:true,continueOnError:!Array.isArray(command)});
      if(reply.length!==ops.length || reply.some(r=>!r || r._obj==='error'))invalid();
      const ack=reply[0],matrix=reply[reply.length-2].viewTransform,z=reply[reply.length-1].zoom;
      if(first && useFilter && (ack.pxViewVersion!==1 || ack.pxViewReceipt!==seq || !Object.keys(expected).every(k=>ack[k]===expected[k])))invalid();
      if(!Array.isArray(matrix) || matrix.length!==6 || !matrix.every(Number.isFinite) ||
         !z || !hasUnit(z,'percentUnit') || z._value<minZoom || z._value>maxZoom)invalid();
      let rounded=0;
      if(extendedEnvelope){
        if(matrix[0]*matrix[3]-matrix[1]*matrix[2]<=0)invalid();
      }else{
        const standard=validAxes(matrix) && (first?initialAxes(matrix):matchesScale(axes(matrix),z._value));
        rounded=standard?0:roundedScale(matrix,z._value);
        if(!standard && !rounded)invalid();
      }
      const zoomTol=extendedEnvelope?Math.max(1e-5,wanted*1e-5):1e-6;
      if(!first && (Math.abs(z._value-wanted)>zoomTol ||
          !rotation &&
          (Math.abs(matrix[2]*baseline[0]-matrix[0]*baseline[2])>(extendedEnvelope?1e-3:1e-5) || matrix[0]*baseline[0]+matrix[2]*baseline[2]<=0) ||
          !nav && !unchangedView(matrix)))invalid();
      if(readback)readback.push(...reply.slice(readStart,-2));
      if(first)unit=rounded || Math.hypot(matrix[0],matrix[1])*z._value;
      if(first || nav)baseline=matrix;
      lastView=matrix;
      ratio=z._value;
      return {redraw_method:useFilter?'8li.MxPV':'uxp.zoomPulse',refresh_path:'batch',redraw_ms:Date.now()-started,view_sequence:seq,matrix,
        ...(ready?{rotate_ready:ready}:{})};
    }
    refresh.releaseRotation=releaseRotation;
    // Only after the original history and layer have been verified. Avoid
    // reconnecting through COM between rollback and the physical mouse-down.
    refresh.handoff=async (context,stats)=>{
      const exit=stats.rotation_exit;
      delete stats.rotation_exit;
      const current=()=>!context.isCancelled &&
        singleTarget(ps.app.activeDocument,ps.app.activeDocument.activeLayers[0],identity);
      if(!exit || !Number.isInteger(exit.gesture) || exit.gesture<=0 || exit.gesture>4294967295 ||
         typeof exit.tool!=='string' || !/^[a-zA-Z][a-zA-Z0-9]{0,95}$/.test(exit.tool) ||
         !current() || ps.app.currentTool?.id!==exit.tool)return;
      previousTool=exit.tool;
      try {
        if((previousTool==='rotateTool' || await selectTool('rotateTool')) &&
           await singleViewRotation() && current()){
          stats.native_rotate_ready=exit.gesture;
          previousTool=null;
        }
      } catch(_) { /* No gesture authorization without a verified scope. */ }
      finally { await releaseRotation(); }
    };
    return refresh;
  }
  async function redrawPreview(identity,io,context,redrawLayer) {
    if(io?.refreshView)return io.refreshView();
    // Nested JSX refresh under PS24.0 can remain blocked after cancellation.
    const started=Date.now();
    // Only the verified, fixed-document read paired with this exact setter
    // supplies redrawLayer. Other paths still need the separate host read.
    if(redrawLayer===undefined){
      if(io?.stage)await io.stage('redraw-target');
      const [value]=await ps.action.batchPlay([{_obj:'get',_target:[
        {_ref:'property',_property:'layerID'},{_ref:'layer',_id:identity.layerID},
        {_ref:'document',_id:identity.documentID}],_options:{dialogOptions:'silent'}}],{synchronousExecution:true});
      if(value?._obj!=='error')redrawLayer=value?.layerID;
    }
    if(redrawLayer!==identity.layerID)throw Error('Photoshop 预览刷新目标校验失败');
    if(typeof ps.core.redrawDocument!=='function')throw Error('当前会话缺少可用的画布重绘接口，无法实时预览，已保留本地草稿');
    const progressAt=io?.checkHistory?Date.now():null;
    if(io?.stage)await io.stage('redraw-native');
    const progressMs=progressAt===null?0:Date.now()-progressAt;
    // Reporting progress yields to Photoshop. Bind the redraw after the last await.
    checkPreviewTarget(identity,context);
    io?.checkHistory?.();
    const nativeStarted=Date.now();
    await ps.core.redrawDocument({documentID:identity.documentID});
    const finished=Date.now();
    return {redraw_method:'core.redrawDocument',redraw_ms:finished-started,
      ...(io?.checkHistory?{native_redraw_ms:finished-nativeStarted,redraw_progress_ms:progressMs}:{})};
  }
  function singleTarget(doc,anchor,identity){
    if(ps.app.activeDocument.id!==identity.documentID)return false;
    const layers=doc.activeLayers;
    return layers.length===1 && layers[0].id===identity.layerID && !anchor.allLocked;
  }
  async function previewMask(context,request,before,doc,anchor,identity,io,applyPaint) {
    if(!io || typeof io.read!=='function')throw Error('Missing preview mailbox');
    const gradient=request.paint.fill?.kind==='gradient' || request.paint.stroke?.kind==='gradient';
    let navigation=0,lastView=null,nextIdleCheck=0,lastFrameAt=-Infinity,lastControl=null;
    let controlReads=0,controlMs=0;
    // Stay responsive through brief pauses, then back off after one lease.
    const repeatDelay=now=>{
      const idle=now-lastFrameAt;
      return io.refreshView?(idle<120?3:6):idle<120?4:idle<4000?16:40;
    };
    let seq=0,lease=Date.now()+4000,applied=before.mask?clone(before.mask):undefined,updates=0,maxWriteMs=0;
    const close=(a,b)=>!a&&!b || !!a&&!!b&&Math.abs(a.feather-b.feather)<=.01 && Math.abs(a.density-b.density)<=100/255+.001;
    const read=()=>({feather:anchor.vectorMaskFeather,density:anchor.vectorMaskDensity});
    const target=()=>singleTarget(doc,anchor,identity);
    try {
    while(true) {
      let frameMs=null;
      if(context.isCancelled)throw Error('Photoshop cancelled preview');
      if(io.stage)await io.stage('read-control',seq);
      const controlAt=io.checkHistory?Date.now():null;
      const packet=await io.read(),now=Date.now();
      if(controlAt!==null){controlReads++;controlMs+=now-controlAt;}
      if(context.isCancelled)throw Error('Photoshop cancelled preview');
      if(packet) {
        if(packet.id!==request.id || packet.session!==request.session || packet.token!==request.token ||
          !Number.isSafeInteger(packet.seq) || packet.seq<1 || packet.seq<seq ||
          !Number.isFinite(packet.lease_until_ms) || packet.lease_until_ms>now+5000 ||
          !['preview','commit','cancel'].includes(packet.phase))throw Error('Invalid preview identity or lease');
        lease=packet.lease_until_ms;
        if(lease<now)return {cancelled:true,updates,max_write_ms:maxWriteMs,reason:'lease-expired'};
        // The modern reader returns the same object only for byte-identical
        // controls. Check the first repeat and sample the target while held.
        // Fresh controls, mask changes and terminal packets take the full path.
        if(packet.seq===seq && packet.phase==='preview' && (io.refreshView || packet===lastControl)){
          if(now>=nextIdleCheck){
            if(!target())throw Error('Preview target changed');
            nextIdleCheck=now+(io.refreshView?120:80);
          }
          await new Promise(resolve=>setTimeout(resolve,repeatDelay(now)));continue;
        }
        nextIdleCheck=0;
        if(!target())throw Error('Preview target changed');
        if(packet.phase==='cancel')return {cancelled:true,updates,max_write_ms:maxWriteMs,reason:'cancel',
          ...(io.refreshView && packet.rotation_exit?{rotation_exit:packet.rotation_exit}:{})};
        validateParams(packet.paint);
        if(packet.paint.revision!==before.revision || !!packet.paint.mask!==!!request.paint.mask)throw Error('Preview revision changed');
        if(packet.prepare_only===true){
          // An editor entering a clean view may authenticate the view early.
          // Never pass this packet to a paint or mask setter.
          if(!io.refreshView || seq || packet.seq!==1 || packet.phase!=='preview' || packet.navigation ||
             valueKey(packet.paint)!==valueKey(request.paint))throw Error('Invalid preview preparation');
          seq=packet.seq;
          await io.applied({seq,prepared:true,updates,redraw_completed:false});
          continue;
        }
        if(applied && !close(read(),applied))throw Error('Vector mask changed outside preview');
        if(packet.seq>seq || packet.phase==='commit') {
          const validateAt=io.checkHistory?Date.now():null;
          if(io.stage)await io.stage('validate-frame',packet.seq);
          const wanted=packet.paint.mask || before.mask,started=Date.now();
          const maskChanged=!close(applied,wanted);
          const nav=io.refreshView && packet.phase==='preview' && packet.navigation?.serial>navigation?packet.navigation:null;
          if(nav && (!Number.isSafeInteger(nav.serial) || nav.serial>packet.seq))throw Error('Invalid navigation sequence');
          const measured=io.checkHistory && packet.phase==='preview'?{start:started}:null;
          const {changed:colorChanged,receipt,redrawLayer,...colors}=await applyPaint(packet.paint,nav,packet.phase==='commit',measured);
          if(nav){
            lastView=receipt || await io.refreshView(null,nav);
            navigation=nav.serial;
          }
          if(packet.phase==='commit')return {paint:packet.paint,updates,max_write_ms:Math.max(maxWriteMs,Date.now()-started)};
          if(wanted && maskChanged) {
            // Same properties/units as Adobe's DOM setters, with an async
            // modifying batch so PS24.0 can flush the final combined frame.
            const to={_obj:'layer'};
            if(wanted.feather!==applied.feather)to.vectorMaskFeather={_unit:'pixelsUnit',_value:wanted.feather};
            if(wanted.density!==applied.density)to.vectorMaskDensity={_unit:'percentUnit',_value:wanted.density};
            // Photoshop's layer setter processes these mask properties one at
            // a time. Keep both descriptors in one batch and redraw once.
            const descriptors=Object.entries(to).filter(([key])=>key!=='_obj').map(([key,value])=>({
              _obj:'set',_target:[{_ref:'layer',_id:identity.layerID},{_ref:'document',_id:identity.documentID}],
              to:{_obj:'layer',[key]:value},_options:{dialogOptions:'silent'}}));
            if(io.stage)await io.stage('write-mask');
            checkPreviewTarget(identity,context);
            const responses=await ps.action.batchPlay(descriptors,{});
            for(const response of responses)if(response?._obj==='error')throw Error(response.message || 'Photoshop 拒绝蒙版预览');
            if(io.stage)await io.stage('read-mask');
            applied=read();
          }
          if(!target() || !close(applied,wanted))throw Error('Preview mask readback mismatch');
          const redrawCompleted=!!(colorChanged || maskChanged || nav);
          const verifiedAt=redrawLayer===undefined?null:Date.now();
          const redraw=maskChanged?await redrawPreview(identity,io,context):receipt ||
            (nav?lastView:colorChanged?await redrawPreview(identity,io,context,redrawLayer):{});
          if((!receipt || maskChanged) && !target())throw Error('Preview target changed during redraw');
          io.checkHistory?.();
          if(context.isCancelled)throw Error('Photoshop cancelled preview');
          updates++;maxWriteMs=Math.max(maxWriteMs,Date.now()-started);seq=packet.seq;
          if(io.stage){
            await io.stage('publish-frame');
            // A progress write may yield while the user switches tabs. The
            // receipt must not acknowledge this frame against a new target.
            if(context.isCancelled)throw Error('Photoshop cancelled preview');
            if(!target())throw Error('Preview target changed before frame receipt');
            io.checkHistory?.();
          }
          if(io.applied){
            // Keep timings in the existing receipt. No extra disk write, layer
            // query, or document content is needed to locate a slow frame.
            const timing=verifiedAt===null?{}:{frame_timing:{
              read_at_ms:now,validate_ms:started-now,paint_ms:verifiedAt-started,
              // Includes duplicate reads since the last frame, but not idle
              // sleeps. Only the last read necessarily carried this edit.
              control_reads:controlReads,control_ms:controlMs,control_last_ms:now-controlAt,
              validate_progress_ms:started-validateAt,redraw_progress_ms:redraw.redraw_progress_ms,
              before_ms:measured.before_ms,batch_ms:measured.batch_ms,native_ms:redraw.native_redraw_ms,
              prepare_ms:measured.prepare_ms,after_ms:measured.after_ms,
              target_ms:measured.target_ms,
              verify_ms:verifiedAt-started-measured.before_ms-measured.prepare_ms-measured.batch_ms-measured.after_ms,
              ready_ms:Date.now()-verifiedAt-redraw.redraw_ms}};
            await io.applied({seq,...colors,...(navigation?{navigation,matrix:lastView.matrix}:{}),
              ...(applied?{mask:applied}:{}),updates,max_write_ms:maxWriteMs,redraw_completed:redrawCompleted,...redraw,...timing});
          }
          frameMs=Date.now()-started;
          controlReads=0;controlMs=0;
          if(gradient)lastFrameAt=Date.now();
        }
        // A fresh lease for the same frame also went through the checks
        // above. Remember it without resetting the time of the last edit.
        if(gradient && !request.paint.mask && !io.refreshView)lastControl=packet;
      }
      // A slow Photoshop redraw may outlast the previously read lease. Read
      // the current mailbox before expiring a still-renewed live session.
      if(!packet && Date.now()>lease)return {cancelled:true,updates,max_write_ms:maxWriteMs,reason:'lease-expired'};
      // Check for an already queued edit immediately after a verified
      // gradient frame. The mailbox read itself yields to UXP. Back off on
      // duplicates and resume the normal idle interval once the drag stops.
      if(gradient && frameMs!==null)continue;
      const delay=packet && packet===lastControl?repeatDelay(Date.now()):
        Date.now()-lastFrameAt<120?4:io.refreshView?(frameMs===null?10:1):frameMs===null?40:Math.max(8,20-frameMs);
      await new Promise(resolve=>setTimeout(resolve,delay));
    }
    } finally {
      if(io.refreshView?.releaseRotation)await io.refreshView.releaseRotation();
    }
  }
  async function rollbackGeometry(doc,id,vector) {
    const scope=[{_ref:'layer',_id:id},{_ref:'document',_id:doc.id}];
    const keys=['hasUserMask','userMaskFeather','userMaskDensity'];
    const commands=keys.map(key=>({_obj:'get',_target:[{_ref:'property',_property:key},...scope],_options:{dialogOptions:'dontDisplay'}}));
    if(vector)commands.push({_obj:'get',_target:[{_ref:'property',_property:'pathContents'},
      {_ref:'path',_enum:'path',_value:'vectorMask'},...scope],_options:{dialogOptions:'dontDisplay'}});
    const values=await ps.action.batchPlay(commands,{});
    const exists=values[0]?.hasUserMask;
    if(values.length!==commands.length || typeof exists!=='boolean' ||
       exists && (values[1]?.userMaskFeather==null || values[2]?.userMaskDensity==null) ||
       vector && !values[3]?.pathContents)return null;
    return valueKey({exists,feather:exists?values[1].userMaskFeather:null,density:exists?values[2].userMaskDensity:null,
      path:vector?values[3].pathContents:null});
  }
  function sameDescriptorNumbers(a,b) {
    if(a===b)return true;
    if(typeof a==='number' && typeof b==='number')return Number.isFinite(a) && Number.isFinite(b) && Math.abs(a-b)<=.000001;
    if(!a || !b || typeof a!=='object' || typeof b!=='object' || Array.isArray(a)!==Array.isArray(b))return false;
    const keys=Object.keys(a);
    return keys.length===Object.keys(b).length && keys.every(key=>Object.prototype.hasOwnProperty.call(b,key) &&
      sameDescriptorNumbers(a[key],b[key]));
  }
  async function apply(request,previewIO=null) {
    if(request.paint?.mask_batch)return batchMasks.apply(request,previewIO);
    if(request.effect_index!==undefined || request.paint?.revision?.startsWith('effect-')){
      if(request.command!=='shape.preview' || !Number.isInteger(request.effect_index))throw Error('叠加渐变预览身份无效');
      return applyEffect(request,previewIO?.reportEffectWriteMismatch,previewIO);
    }
    let params=request.paint;validateParams(params);
    const preview=request.command==='shape.preview';
    const paints=[params.fill,params.stroke];
    const gradientPreview=preview && paints.some(p=>p.kind==='gradient');
    const solidView=request.shape_view_v1===true && !params.mask_batch &&
      paints.every(v=>['none','solid'].includes(v.kind) && !v.native) &&
      paints.some(v=>v.kind==='solid' && Array.isArray(v.rgb));
    const pulseView=preview && legacyPreview && request.gradient_view_v1===true &&
      request.gradient_view_pulse_v1===true && previewIO?.gradientViewPulse===true &&
      typeof ps.core.redrawDocument!=='function' && (solidView || paints.some(v=>v.kind==='gradient'));
    const syncView=pulseView || (preview && legacyPreview && previewIO?.gradientView===true && request.gradient_view_v1===true &&
      typeof ps.core.redrawDocument!=='function' && (solidView || paints.some(v=>v.kind==='gradient')));
    if(preview && !syncView && typeof ps.core.redrawDocument!=='function')
      throw Error('当前会话缺少可用的画布重绘接口，无法实时预览，已保留本地草稿');
    const stage=async name=>{if(previewIO?.stage)await previewIO.stage(name);};
    await stage('enter-modal');
    // Photoshop may recreate thrown errors across the native modal boundary,
    // dropping custom fields. Keep uncertainty outside that boundary.
    let uncertain=false,modalEntered=false;
    try {return await ps.core.executeAsModal(async context=>{
      modalEntered=true;
      await stage('capture-target');
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      const actual=await capture(),expected=request.target;
      if(expected?.session!==session || actual.document_id!==expected.document_id || actual.active_layer_id!==expected.active_layer_id || actual.layer_ids.join(',')!==expected.layer_ids?.join(','))throw Error('Document or layer target changed');
      await stage('read-initial-paint');
      // Reuse only the pattern list for this unchanged editor. Always read
      // the live layer, masks, lock state, color signature and revision.
      const catalogSnapshot=syncView && cache?.data?.revision===params.revision ? cache.data : null;
      const details=extendedPaint(params),eligibility=selectionContext(true),before=await observe(eligibility,true,catalogSnapshot,null,details);
      if(!before.available || before.revision!==params.revision)throw Error('填充／描边已改变，请重新打开菜单；本次未修改');
      if(preview && !before.live_preview)throw Error('原生颜色通道使用本地草稿，确认后写入');
      if(params.mask && (!before.vector || !before.mask))throw Error('当前图层不支持矢量蒙版羽化／密度；本次未修改');
      if(!before.vector && params.fill.kind!==before.fill.kind)throw Error('普通填充层保持PS原生类型；本次未修改');
      if(!before.vector && (!params.fill.enabled || valueKey(params.stroke)!==valueKey(before.stroke)))
        throw Error('普通填充层不支持形状描边或禁用填充；本次未修改');
      const original=cache.raw,originalSignature=cache.signature,doc=ps.app.activeDocument,anchor=doc.activeLayers[0];
      // A first shapeStyle write can materialize PS's previously absent, disabled stroke in the document model.
      const strokeMatches=value=>samePaint(value,params.stroke) || original.strokeMissing &&
        valueKey(params.stroke)===valueKey(before.stroke) && value?.enabled===false && Math.abs(value.width-before.stroke.width)<=.01;
      const originalColor=valueKey(documentColor(doc));
      const identity={documentID:doc.id,layerID:anchor.id};
      const target=()=>singleTarget(doc,anchor,identity);
      const parent=anchor.parent,parentId=parent?.id ?? null,order=Array.from(parent?parent.layers:doc.layers,l=>l.id);
      let originalGeometry=null;
      if(preview)try{originalGeometry=await rollbackGeometry(doc,anchor.id,before.vector);}catch(_){}
      let appliedPaint=before,liveColors=before,appliedRaw=original,paintTouched=false;
      const rawKey=raw=>valueKey([raw.fill,raw.stroke,raw.vector,raw.strokeMissing]);
      let appliedRawKey=rawKey(original);
      const preparePaint=()=>{
        const key=valueKey;
        // Both UXP setters truncate vector fill angles on 23.3.1. Normalize
        // before writing, so preview and commit can require exact readback.
        const requested=params.fill.kind==='gradient' && params.fill.options?.angle;
        if(hostVersion==='23.3.1' && before.vector && Number.isFinite(requested) && !Number.isInteger(requested)){
          const angle=Math.sign(requested)*Math.round(Math.abs(requested));
          params={...params,fill:{...params.fill,options:{...params.fill.options,angle}}};
        }
        const fillChanged=key(params.fill)!==key(appliedPaint.fill),strokeChanged=key(params.stroke)!==key(appliedPaint.stroke);
        const paintChanged=fillChanged || strokeChanged;
        // A direct contentLayer update preserves fractional angles on existing
        // gradients, but Photoshop rejects it when converting a solid/pattern
        // shape. Use the last verified frame, not the opening layer type.
        const angle=params.fill.kind==='gradient' && params.fill.options?.angle;
        const direct=before.vector && fillChanged && appliedPaint.fill.kind==='gradient' &&
          Number.isFinite(angle) && !Number.isInteger(angle);
        const to=before.vector?{_obj:'shapeStyle'}:build(params.fill,original.fill);
        if(before.vector) {
          if(fillChanged && !direct)to.fillContents=build(params.fill,original.fill);
          if(strokeChanged || params.fill.enabled!==appliedPaint.fill.enabled) {
            to.strokeStyle={...clone(appliedRaw.stroke),strokeStyleVersion:2,fillEnabled:params.fill.enabled};
            if(strokeChanged)Object.assign(to.strokeStyle,{strokeEnabled:params.stroke.enabled,
              strokeStyleContent:build(params.stroke,original.stroke.strokeStyleContent)});
            if(params.stroke.width!==appliedPaint.stroke.width)
              to.strokeStyle.strokeStyleLineWidth={_unit:'pixelsUnit',_value:params.stroke.width};
          }
        }
        const write=content=>({_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
          to:content,_options:{dialogOptions:'silent'}});
        const commands=direct && !to.strokeStyle?[]:[write(to)];
        if(direct)commands.push(write(build(params.fill,original.fill)));
        return {paintChanged,commands,direct};
      };
      const writePaint=async (commands,message)=>{
        const replies=await ps.action.batchPlay(commands,{continueOnError:false});
        if(replies?.length!==commands.length)throw Error(message);
        for(const response of replies)if(!response || response._obj==='error')throw Error(response?.message || message);
      };
      let prepared=preparePaint();
      const applyPreviewPaint=async (value,nav)=>{
        let receipt;
        // previewMask already checked the active layer immediately before
        // this frame. Check again at the actual mutation boundary below.
        params=value;
        if(!before.vector && (params.fill.kind!==before.fill.kind || !params.fill.enabled ||
          params.stroke.kind!==before.stroke.kind || params.stroke.enabled!==before.stroke.enabled ||
          params.stroke.width!==before.stroke.width || JSON.stringify(params.stroke.rgb)!==JSON.stringify(before.stroke.rgb)))
          throw Error('普通填充层保持PS原生类型与描边');
        const next=preparePaint();
        // Mask-only updates retain the cheap DOM path. Colors use four targeted
        // properties, never a document tree or per-frame pattern enumeration.
        if(next.paintChanged || paintTouched) {
          await stage('read-color-before');
          const raw=await readCore(doc,identity.layerID,null,false,null,gradientPreview);
          if(!raw || rawKey(raw)!==appliedRawKey){
            const field=['fill','stroke','vector','strokeMissing'].find(k=>valueKey(raw?.[k])!==valueKey(appliedRaw[k]));
            const part=raw && ['fill','stroke'].includes(field) && Object.keys({...raw[field],...appliedRaw[field]})
              .find(k=>valueKey(raw[field]?.[k])!==valueKey(appliedRaw[field]?.[k]));
            throw Error('Fill or stroke changed outside preview ('+(field || 'descriptor')+(part?'.'+part:'')+')');
          }
        }
        if(!next.paintChanged && !target())throw Error('Preview target changed during read');
        if(next.paintChanged) {
          await stage('write-color');
          checkPreviewTarget(identity,context);
          // PS24 contentLayer setters require the current content reference.
          // ID references can reject or silently do nothing. The frozen target
          // is checked immediately above, with no intervening await, and the
          // actual color/identity is checked again after the write.
          // Absent strokes and ordinary fills may reject the optional
          // stroke getter. Retain their independent post-write observation.
          // The same-batch adjustment returned by PS 23 for a direct
          // gradient setter can still be transient. Observe the settled
          // descriptor after the batch before accepting it as the next base.
          const readback=syncView && before.vector && !next.direct && !appliedRaw.strokeMissing && !nav?[]:null;
          if(syncView)receipt=await previewIO.refreshView(next.commands.length===1?next.commands[0]:next.commands,nav,readback);
          else await writePaint(next.commands,'Photoshop 拒绝颜色预览');
          await stage('read-color-after');
          // Paint validation needs fresh identity/type/ancestor locks, not
          // sibling adjacency and sort capabilities on every color frame.
          const selection=selectionContext(true);
          // A compact Caps request can become a full gradient edit after
          // opening. Validate the fields supplied by this particular frame.
          const frameDetails=details || extendedPaint(params);
          let actual,observedRaw;
          if(readback){
            // The setter batch already returned fresh descriptors. Decode just
            // the frame here. previewMask verifies the mask independently.
            // Do not build or publish a menu snapshot for a transient value.
            if(selection.kind!=='shape-fill' || selection.locked || selection.layer_ids?.length!==1 ||
               selection.layer_ids[0]!==identity.layerID ||
               (selection.document_id!==undefined && selection.document_id!==identity.documentID) ||
               valueKey(documentColor(doc))!==originalColor)
              throw Error('Fill or stroke preview target changed');
            observedRaw=await readCore(doc,identity.layerID,null,false,readback,gradientPreview);
            if(!observedRaw || observedRaw.strokeMissing)throw Error('Fill or stroke preview readback mismatch (missing descriptor)');
            const {fill,stroke}=decodePaint(doc,observedRaw);
            actual={available:true,vector:observedRaw.vector,
              fill:frameDetails?gradientDetail(fill,observedRaw.fill):fill,
              stroke:frameDetails?gradientDetail(stroke,observedRaw.stroke.strokeStyleContent):stroke};
          }else{
            actual=await observe(selection,true,before,null,frameDetails);
            observedRaw=cache?.raw;
          }
          if(!target() || !actual.available || actual.vector!==before.vector)throw Error('形状预览目标或矢量属性读回不符');
          if(!samePaint(actual.fill,params.fill))throw Error('填充预览颜色或参数读回不符（'+paintMismatch(actual.fill,params.fill)+'）');
          if(!strokeMatches(actual.stroke))throw Error('描边预览颜色或参数读回不符（'+paintMismatch(actual.stroke,params.stroke)+'）');
          if(Math.abs(actual.stroke.width-params.stroke.width)>.01)throw Error('描边预览宽度读回不符');
          appliedPaint=clone(params);liveColors=actual;appliedRaw=observedRaw;appliedRawKey=rawKey(appliedRaw);paintTouched=true;
        }
        return {fill:liveColors.fill,stroke:liveColors.stroke,changed:next.paintChanged,receipt};
      };
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      if(syncView){
        const refreshView=gradientView(identity,context,{
          useFilter:!pulseView,
          extendedEnvelope:request.gradient_view_extended_v1===true && previewIO?.gradientViewExtended===true
        });
        await refreshView();
        if(context.isCancelled || !target() || Date.now()>request.expires_at_ms)throw Error('Preview target changed');
        previewIO={...previewIO,refreshView};
      }
      await stage('suspend-history');
      const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'Menu shape paint'});
      let historyOpen=true,committed=false;
      const verifyRollback=async()=>{
        const after=await observe(selectionContext(true),true,before,null,details);
        const restored=cache;
        const structure=()=>target() && (anchor.parent?.id ?? null)===parentId &&
          Array.from(parent?parent.layers:doc.layers,l=>l.id).join(',')===order.join(',');
        if(!after.available || !restored || !structure())return false;
        if(originalGeometry!==null && (await rollbackGeometry(doc,anchor.id,before.vector))!==originalGeometry)return false;
        if(!structure())return false;
        if(restored.signature===originalSignature)return true;
        if(originalGeometry===null || valueKey(documentColor(doc))!==originalColor ||
           restored.raw.vector!==original.vector || restored.raw.strokeMissing!==original.strokeMissing ||
           !sameDescriptorNumbers(restored.raw.fill,original.fill) || !sameDescriptorNumbers(restored.raw.stroke,original.stroke) ||
           !samePaint(after.fill,before.fill) || !samePaint(after.stroke,before.stroke) ||
           Math.abs(after.stroke.width-before.stroke.width)>.01)return false;
        return !before.mask&&!after.mask || !!before.mask&&!!after.mask &&
          Math.abs(before.mask.feather-after.mask.feather)<=.01 && Math.abs(before.mask.density-after.mask.density)<=100/255+.001;
      };
      try {
        let previewStats=null;
        if(preview) {
          previewStats=await previewMask(context,request,before,doc,anchor,identity,previewIO,applyPreviewPaint);
          if(previewStats.cancelled) {
            await stage('rollback-history');
            historyOpen=false;uncertain=true;
            await context.hostControl.resumeHistory(history,false);cache=null;
            if(!syncView)await redrawPreview(identity,previewIO);
            await stage('verify-rollback');
            if(!await verifyRollback())
              {const error=Error('预览回滚结果待核对');error.resultUnknown=true;throw error;}
            uncertain=false;
            if(previewStats.rotation_exit)await previewIO.refreshView.handoff(context,previewStats);
            return {cancelled:true,verified:true,rollback_verified:true,preview:previewStats,selection_context:selectionContext()};
          }
          if(syncView)previewStats.redraw_method=pulseView?'uxp.zoomPulse':'8li.MxPV';
          params=previewStats.paint;
          prepared=preparePaint();
        }
        const {paintChanged,commands}=prepared;
        if(context.isCancelled || !preview && Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
        if(!target())throw Error('Paint target changed before final write');

        if(paintChanged)await writePaint(commands,'Photoshop 拒绝修改形状颜色');
        if(params.mask) {
          if(paintChanged)checkPreviewTarget(identity,context);
          if(params.mask.feather!==anchor.vectorMaskFeather)anchor.vectorMaskFeather=params.mask.feather;
          if(params.mask.density!==anchor.vectorMaskDensity)anchor.vectorMaskDensity=params.mask.density;
        }
        await stage('verify-final');
        const after=await observe(selectionContext(true),true,preview?before:null,null,details || extendedPaint(params));
        const wantedMask=params.mask || before.mask;
        if(wantedMask && (!after.mask || Math.abs(after.mask.feather-wantedMask.feather)>.01 ||
          Math.abs(after.mask.density-wantedMask.density)>100/255+.001))throw Error('矢量蒙版羽化／密度读回不符，已回滚');
        if(valueKey(documentColor(doc))!==originalColor || !after.available || after.vector!==before.vector || !samePaint(after.fill,params.fill) || !strokeMatches(after.stroke) || Math.abs(after.stroke.width-params.stroke.width)>.01 ||
          doc.activeLayers.length!==1 || doc.activeLayers[0].id!==anchor.id || (anchor.parent?.id ?? null)!==parentId ||
          Array.from(parent?parent.layers:doc.layers,l=>l.id).join(',')!==order.join(','))throw Error('形状颜色／图层身份读回不符，已回滚');
        await stage('commit-history');
        if(context.isCancelled || !target())throw Error('Paint target changed before history commit');
        historyOpen=false;uncertain=true;
        await context.hostControl.resumeHistory(history,true);committed=true;uncertain=false;
        if(!syncView && typeof ps.core.redrawDocument==='function') {
          try { await ps.core.redrawDocument({documentID:doc.id}); } catch(_) {}
        }
        return {count:1,verified:true,placement_moves:0,fill_kind:after.fill.kind,stroke_kind:after.stroke.kind,
          ...(after.mask?{mask:after.mask}:{}),...(previewStats?{preview:previewStats}:{}),selection_context:selectionContext()};
      } catch(error) {
        await stage('rollback-error');
        uncertain=uncertain || !!error.resultUnknown || committed;
        if(historyOpen) {
          try {
            historyOpen=false;
            await context.hostControl.resumeHistory(history,false);cache=null;
            if(!syncView && paintTouched && typeof ps.core.redrawDocument==='function') {
              try { await ps.core.redrawDocument({documentID:doc.id}); } catch(_) {}
            }
            await stage('verify-error-rollback');
            if(!await verifyRollback())uncertain=true;
          } catch(_) {uncertain=true;}
        }
        throw error;
      }
    },{commandName:preview?'Menu paint preview':'Menu shape paint',timeOut:0,...(preview?{interactive:true}:{})});
    } catch(error) {
      if(uncertain) {
        const result=Error(String(error));result.resultUnknown=true;throw result;
      }
      if(!modalEntered) {
        const text=String(error);
        const result=/modal/i.test(text)?Error('Photoshop 当前处于原生编辑或弹窗状态，请先按 Esc/Enter 退出后再调色'):error;
        try { result.notExecuted=true; } catch(_) {}
        throw result;
      }
      throw error;
    }
  }
  async function prepareLegacy(request) {
    if(!legacyPreview || typeof ps.core.redrawDocument==='function')throw Error('Legacy preview channel unavailable');
    if(request.paint?.mask_batch)return batchMasks.prepareLegacy(request);
    validateParams(request.paint);
    const actual=await capture(),expected=request.target;
    if(Date.now()>request.expires_at_ms || expected?.session!==session || actual.document_id!==expected.document_id ||
      actual.active_layer_id!==expected.active_layer_id || actual.layer_ids.join(',')!==expected.layer_ids?.join(','))throw Error('Legacy preview target changed');
    const before=await observe(selectionContext(true),true,null,null,extendedPaint(request.paint));
    if(!before.available || before.revision!==request.paint.revision)throw Error('填充／描边已改变，请重新打开菜单；本次未修改');
    if(!before.live_preview)throw Error('原生颜色通道使用本地草稿，确认后写入');
    if(request.paint.mask && (!before.vector || !before.mask))throw Error('Vector mask unavailable');
    if(!before.vector && (request.paint.fill.kind!==before.fill.kind || !request.paint.fill.enabled ||
      valueKey(request.paint.stroke)!==valueKey(before.stroke)))throw Error('Ordinary fill type must remain unchanged');
    const doc=ps.app.activeDocument,anchor=doc.activeLayers[0];
    if(doc.id!==actual.document_id || doc.activeLayers.length!==1 || anchor?.id!==actual.active_layer_id)throw Error('Legacy prepare selection changed');
    return {before:clone(before),raw:clone(cache.raw),parent_id:anchor.parent?.id??null,
      order:Array.from(anchor.parent?anchor.parent.layers:doc.layers,l=>l.id)};
  }
  async function finishLegacy(request,prepared,response) {
    if(request.paint?.mask_batch)return batchMasks.finishLegacy(request,prepared,response);
    if(response.phase!=='completed') {const error=Error(response.error || 'Legacy preview failed');error.resultUnknown=response.result_unknown===true;throw error;}
    let uncertain=true;
    try {
      const result=response.result;
      if(!result || result.verified!==true || typeof result.cancelled!=='undefined' && typeof result.cancelled!=='boolean')throw Error('Invalid native preview result');
      const wanted=result.cancelled?prepared.before:result.paint;
      validateParams(wanted);
      if(wanted.revision!==request.paint.revision || result.preview?.engine!=='standalone-extendscript' || !Number.isInteger(result.preview.last_seq) || result.preview.last_seq<0 ||
        !result.cancelled && (result.placement_moves!==0 || ![0,1].includes(result.count)) || result.cancelled && result.rollback_verified!==true)throw Error('Native preview proof incomplete');
      // The native transaction read back its target, paint, vector path, pixel
      // mask and sibling order BEFORE publishing this authenticated terminal.
      // Do not reinterpret a later user selection as an unknown old write, or
      // add a duplicate paint query. Fresh selection feedback is separate.
      cache=null;
      uncertain=false;
      const {paint,...summary}=result;
      try {summary.selection_context=selectionContext();}catch(_){}
      return summary;
    } catch(error) {if(uncertain)error.resultUnknown=true;throw error;}
  }
  const toolPaint={patterns,validate:validatePaint,build:value=>build(value,null),read(raw){
    const decoded=paint(raw);
    if(!decoded)throw Error('无法识别形状工具颜色');
    if(decoded.kind==='solid'){
      if(!decoded.rgb)throw Error('当前工具颜色无法用 RGB 表示');
      return decoded.rgb;
    }
    const value={...gradientDetail(decoded,raw),enabled:true};
    if(value.stops?.some(v=>!v.rgb))throw Error('当前工具渐变无法用 RGB 表示');
    validatePaint(value);
    return value;
  },matches(raw,wanted){
    const actual=paint(raw);
    return !!actual && samePaint({...gradientDetail(actual,raw),enabled:true},wanted);
  }};
  return {toolPaint,observe,apply,prepareLegacy,finishLegacy,documentColor,gradientPaste,gradientPasted,gradientInvitation,gradientStyleEligible,observeEffect,applyEffect};
}

// Selected vector masks only. No selection changes, paint setters or per-frame history.
function createBatchMasks(ps,session,capture,selectionContext,legacyPreview) {
  const clone=v=>JSON.parse(JSON.stringify(v)),same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
  let cache=null,serial=0;
  const contentKeys=['layerKind','adjustment','AGMStrokeStyleInfo','hasVectorMask','hasUserMask','userMaskFeather','userMaskDensity'];
  const close=(a,b)=>Math.abs(a.feather-b.feather)<.01 && Math.abs(a.density-b.density)<=100/255+.001;
  function validate(p) {
    if(!p || p.mask_batch!==true || Object.keys(p).sort().join(',')!=='mask,mask_batch,revision' || typeof p.revision!=='string' || !p.revision || p.revision.length>128 ||
        !p.mask || !Object.keys(p.mask).length || Object.keys(p.mask).some(k=>!['feather','density'].includes(k) || typeof p.mask[k]!=='number' || !Number.isFinite(p.mask[k]) || p.mask[k]<0 || p.mask[k]>(k==='feather'?1000:100)))throw Error('Invalid batch mask parameters');
  }
  function locked(layer) {for(let p=layer;p;p=p.parent)if(p.locked || p.allLocked || p.pixelsLocked || p.positionLocked || p.transparentPixelsLocked || p.isBackgroundLayer)return true;return false;}
  function targetSame(a,b) {return a.session===b?.session && a.document_id===b.document_id && a.active_layer_id===b.active_layer_id && same(a.layer_ids,b.layer_ids);}
  async function snapshot(expected=null,checkpoint=null) {
    const identity=await capture();if(expected && !targetSame(identity,expected))throw Error('批量蒙版选择已改变');
    const doc=ps.app.activeDocument,layers=Array.from(doc.activeLayers).sort((a,b)=>a.id-b.id);
    async function checkLocks(){for(let i=0;i<layers.length;i++){if(checkpoint && i%4===0)await checkpoint();if(locked(layers[i]))return false;}return true;}
    if(layers.length<2 || layers.length>128 || !await checkLocks())throw Error('请选择2至128个未锁定的矢量蒙版图层');
    async function read(descriptors){
      if(!checkpoint)return ps.action.batchPlay(descriptors,{});
      const values=[];for(let i=0;i<descriptors.length;i+=4){await checkpoint(true);values.push(...await ps.action.batchPlay(descriptors.slice(i,i+4),{}));}await checkpoint(true);return values;
    }
    const descriptors=await read(layers.map(l=>({_obj:'get',_target:[{_ref:'layer',_id:l.id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}})));
    if(descriptors.length!==layers.length || descriptors.some((v,i)=>v?._obj==='error' || v?.layerID!==layers[i].id || v.hasVectorMask!==true))throw Error('所有选中图层都必须有矢量蒙版');
    const paths=await read(layers.map(l=>({_obj:'get',_target:[{_ref:'property',_property:'pathContents'},
      {_ref:'path',_enum:'path',_value:'vectorMask'},{_ref:'layer',_id:l.id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}})));
    const parents=new Map();
    const members=[];for(let i=0;i<layers.length;i++){
      if(checkpoint && i%4===0)await checkpoint();
      const l=layers[i];
      const mask={feather:l.vectorMaskFeather,density:l.vectorMaskDensity},parent=l.parent?.id??null;
      if(!Number.isFinite(mask.feather)||mask.feather<0||mask.feather>1000||!Number.isFinite(mask.density)||mask.density<0||mask.density>100 || !paths[i]?.pathContents)throw Error('矢量蒙版读回不可用');
      if(!parents.has(parent)){
        const siblings=l.parent?l.parent.layers:doc.layers;
        if(!checkpoint)parents.set(parent,Array.from(siblings,x=>x.id));
        else {const order=[],count=siblings.length;for(let j=0;j<count;j++){if(j%8===0)await checkpoint();order.push(siblings[j].id);}parents.set(parent,order);}
      }
      members.push({id:l.id,mask,content:Object.fromEntries(contentKeys.map(k=>[k,descriptors[i][k]??null])),path:paths[i].pathContents,parent_id:parent,order:parents.get(parent)});
    }
    if(!targetSame(await capture(),identity) || !await checkLocks())throw Error('批量蒙版读取期间选择已改变');
    return {identity,members};
  }
  async function observe(context,checkpoint=null) {
    try {
      if(context.locked || context.background || !Array.isArray(context.layer_ids) || context.layer_ids.length<2 || context.layer_ids.length>128)return {available:false};
      if(checkpoint)await checkpoint();
      const snap=await snapshot(null,checkpoint);
      if(snap.identity.document_id!==context.document_id || !same(snap.identity.layer_ids,context.layer_ids))return {available:false};
      const signature=JSON.stringify(snap);if(signature.length>524288)throw Error('所选矢量路径过于复杂，请减少批量图层');
      const revision=cache?.signature===signature?cache.data.revision:session+':batch:'+ ++serial;
      const mask=clone(snap.members[0].mask),mixed=Object.fromEntries(['feather','density'].map(k=>[k,snap.members.some(v=>Math.abs(v.mask[k]-mask[k])>(k==='feather'?.01:100/255+.001))]));
      const data={available:true,mask_batch:true,vector:true,revision,mask,mixed,layer_ids:snap.identity.layer_ids,active_layer_id:snap.identity.active_layer_id,
        live_preview:typeof ps.core.redrawDocument==='function'||legacyPreview,...(legacyPreview && typeof ps.core.redrawDocument!=='function'?{preview_engine:'legacy-com'}:{})};
      cache={signature,data,snap};return data;
    } catch(error) {if(error.menuReadInterrupted)throw error;return {available:false,reason:String(error).slice(0,200)};}
  }
  async function prepare(request) {
    validate(request.paint);
    if(Date.now()>request.expires_at_ms)throw Error('Batch request expired');
    const before=await observe(selectionContext(true));
    if(!before.available || before.revision!==request.paint.revision || !targetSame(cache.snap.identity,request.target))throw Error('批量蒙版或选择已改变，请重新打开菜单');
    return {before:clone(before),members:clone(cache.snap.members),identity:clone(cache.snap.identity)};
  }
  async function prepareLegacy(request) {
    // Older backends do not promise the exact native baseline check. Keep
    // their original complete preparation, including after a plugin-only update.
    if(request.native_batch_validation!==2)return prepare(request);
    validate(request.paint);
    const observed=cache;
    if(Date.now()>request.expires_at_ms || !observed || observed.data.revision!==request.paint.revision ||
        !targetSame(observed.snap.identity,request.target))throw Error('批量蒙版预览已失效，请重新打开菜单');
    // The observed snapshot supplies the expected values, never authority to
    // write. The standalone executor rereads every member/content/path/order
    // and checks exact original masks before opening history or mutating PS.
    // Do not duplicate that complete host read here or start a second modal.
    if(!targetSame(await capture(),request.target) || Date.now()>request.expires_at_ms)throw Error('批量蒙版选择已改变');
    // Preserve the observed double without decimal parsing in ExtendScript.
    // Its number-to-string/parser precision differs from the UXP runtime.
    const doubleHex=value=>{const view=new DataView(new ArrayBuffer(8));view.setFloat64(0,value,false);
      return Array.from({length:8},(_,i)=>view.getUint8(i).toString(16).padStart(2,'0')).join('');};
    const members=clone(observed.snap.members).map(m=>({...m,mask_exact:{feather:doubleHex(m.mask.feather),density:Math.round(m.mask.density*255/100)}}));
    return {before:clone(observed.data),members,identity:clone(observed.snap.identity),native_batch_validation:2};
  }
  function check(actual,baseline,masks) {
    if(!targetSame(actual.identity,baseline.identity) || actual.members.length!==baseline.members.length)throw Error('Batch identity changed');
    for(let i=0;i<actual.members.length;i++){
      const {mask:a,...rest}=actual.members[i],{mask:b,...base}=baseline.members[i];
      if(!same(rest,base) || !close(a,masks[i]))throw Error('Batch mask/content/path/order readback mismatch');
    }
  }
  async function finishLegacy(request,prepared,response) {
    if(response.phase!=='completed'){const e=Error(response.error||'Batch native preview failed');e.resultUnknown=response.result_unknown===true;throw e;}
    try {
      const v=response.result;validate(v.paint);
      if(v.verified!==true || v.mask_batch!==true || !same(v.layer_ids,request.target.layer_ids) || !Number.isInteger(v.count) || v.count<0 || v.count>prepared.members.length || v.placement_moves!==0 ||
          v.paint.revision!==request.paint.revision || v.preview?.engine!=='standalone-extendscript' || !Number.isInteger(v.preview.last_seq) ||
          v.cancelled && v.rollback_verified!==true || !Array.isArray(v.masks) || v.masks.length!==prepared.members.length)throw Error('Incomplete batch proof');
      for(let i=0;i<v.masks.length;i++)if(v.masks[i].id!==prepared.members[i].id || !close(v.masks[i].mask,{...prepared.members[i].mask,...(v.cancelled?{}:v.paint.mask)}))throw Error('Batch final mask mismatch');
      cache=null;const {paint,...result}=v;try{result.selection_context=selectionContext();}catch(_){}return result;
    } catch(error){error.resultUnknown=true;throw error;}
  }
  async function apply(request,io) {
    validate(request.paint);const preview=request.command==='shape.preview';
    if(preview && (typeof ps.core.redrawDocument!=='function' || !io))throw Error('Batch live preview unavailable');
    let progressFrame=0;const progress=async(stage,done=0,total=0)=>{if(io?.progress)await io.progress(stage,done,total,progressFrame);};
    let uncertain=false,modalEntered=false;
    try {return await ps.core.executeAsModal(async context=>{
      modalEntered=true;
      await progress('read');const prepared=await prepare(request),baseline={identity:prepared.identity,members:prepared.members};
      let applied=baseline.members.map(v=>clone(v.mask)),params=request.paint,seq=0,updates=0,changed=false,cancelled=false;
      let historyOpen=false,committed=false,history;const touched=new Set();
      const verify=async masks=>{await progress('verify');check(await snapshot(baseline.identity),baseline,masks);await progress('verify',masks.length,masks.length);};
      async function restoreSelection() {
        const actual=await capture();if(actual.document_id!==baseline.identity.document_id)throw Error('Batch document changed during rollback');
        if(targetSame(actual,baseline.identity))return;
        const ids=baseline.identity.layer_ids.filter(id=>id!==baseline.identity.active_layer_id).concat(baseline.identity.active_layer_id);
        const results=await ps.action.batchPlay(ids.map((id,i)=>({_obj:'select',_target:[{_ref:'layer',_id:id},{_ref:'document',_id:baseline.identity.document_id}],
          makeVisible:false,...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),_options:{dialogOptions:'dontDisplay'}})),{});
        if(results.some(v=>v?._obj==='error'))throw Error('Batch selection restoration failed');
      }
      async function frame(p) {
        validate(p);if(p.revision!==prepared.before.revision)throw Error('Batch revision changed');
        if(context.isCancelled)throw Error('Cancelled');
        await verify(applied);const wanted=baseline.members.map(v=>({...v.mask,...p.mask})),commands=[];
        for(let i=0;i<wanted.length;i++)for(const k of ['feather','density'])if(Math.abs(wanted[i][k]-applied[i][k])>(k==='feather'?.00001:100/255+.001)){
          commands.push({_obj:'set',_target:[{_ref:'layer',_id:baseline.members[i].id},{_ref:'document',_id:baseline.identity.document_id}],
            to:{_obj:'layer',[k==='feather'?'vectorMaskFeather':'vectorMaskDensity']:{_unit:k==='feather'?'pixelsUnit':'percentUnit',_value:wanted[i][k]}},_options:{dialogOptions:'silent'}});touched.add(baseline.members[i].id);
        }
        if(commands.length){await progress('write');changed=true;const results=await ps.action.batchPlay(commands,{});if(results.length!==commands.length || results.some(v=>v?._obj==='error'))throw Error('Batch mask setter failed');await progress('write',wanted.length,wanted.length);}
        await verify(wanted);applied=wanted;params=p;updates++;
        if(preview && commands.length){await progress('redraw');await ps.core.redrawDocument({documentID:baseline.identity.document_id});await verify(applied);}await progress('ready',wanted.length,wanted.length);
      }
      try {
        history=await context.hostControl.suspendHistory({documentID:baseline.identity.document_id,name:'批量羽化／密度'});historyOpen=true;
        if(!preview)await frame(params);
        else {
          let lease=Date.now()+4000;
          while(true){
            let frameMs=null;
            if(context.isCancelled)throw Error('Cancelled');
            const packet=await io.read(),now=Date.now();
            if(packet){
              if(packet.id!==request.id||packet.session!==request.session||packet.token!==request.token||!Number.isSafeInteger(packet.seq)||packet.seq<seq||!Number.isFinite(packet.lease_until_ms)||packet.lease_until_ms>now+5000||!['preview','commit','cancel'].includes(packet.phase))throw Error('Invalid batch mailbox');
              lease=packet.lease_until_ms;if(lease<now || packet.phase==='cancel'){cancelled=true;break;}
              validate(packet.paint);if(packet.paint.revision!==prepared.before.revision || packet.seq===seq && !same(packet.paint,params))throw Error('Batch sequence payload changed');
              if(packet.seq>seq){
                const started=Date.now();progressFrame=packet.seq;await frame(packet.paint);seq=packet.seq;
                if(io.applied)await io.applied({seq,updates,count:baseline.members.length,mask_batch:true,redraw_completed:true});
                frameMs=Date.now()-started;
              }
              if(packet.phase==='commit')break;
            } else if(now>lease){cancelled=true;break;}
            await new Promise(resolve=>setTimeout(resolve,io.refreshView?(frameMs===null?10:1):frameMs===null?40:Math.max(8,20-frameMs)));
          }
        }
        await verify(applied);await progress(cancelled?'restore':'commit');historyOpen=false;uncertain=true;await context.hostControl.resumeHistory(history,!cancelled);committed=!cancelled;uncertain=false;
        if(cancelled){await restoreSelection();await verify(baseline.members.map(v=>v.mask));if(changed){await progress('restore-redraw');await ps.core.redrawDocument({documentID:baseline.identity.document_id});}await verify(baseline.members.map(v=>v.mask));}
        cache=null;return {verified:true,mask_batch:true,count:cancelled?0:touched.size,placement_moves:0,layer_ids:baseline.identity.layer_ids,
          ...(cancelled?{cancelled:true,rollback_verified:true}:{}),preview:{updates,last_seq:seq},selection_context:selectionContext()};
      } catch(error){
        uncertain=uncertain||committed||!!error.resultUnknown;
        if(historyOpen){historyOpen=false;try{await progress('restore');await context.hostControl.resumeHistory(history,false);await restoreSelection();await verify(baseline.members.map(v=>v.mask));if(preview&&changed){await progress('restore-redraw');await ps.core.redrawDocument({documentID:baseline.identity.document_id});}await verify(baseline.members.map(v=>v.mask));}catch(_){uncertain=true;}}
        cache=null;throw error;
      }
    },{commandName:'批量羽化／密度',timeOut:0,...(preview?{interactive:true}:{})});}
    catch(error){if(uncertain){const e=Error(String(error));e.resultUnknown=true;throw e;}throw error;}
  }
  return {observe,apply,prepare,prepareLegacy,finishLegacy};
}

module.exports=createShapePaint;

// Pure Gradient Map model. No mailbox action routes through it directly.
createShapePaint.gradientMap=(()=>{
  const VERSION = 3;
  const CLASSIC_INTERPOLATION = 0x47636c73; // Gcls
  const HEADER_BYTES = 12;
  const COLOR_BYTES = 20;
  const OPACITY_BYTES = 10;
  const EXPANSION_BYTES = 40;
  const MAX_BLOCK_BYTES = 16384;
  const MAX_STOPS = 32;
  const END = 4096;
  const RGB_FACTOR = 257;

  function bytesView(data) {
    if (data instanceof Uint8Array && data.buffer instanceof ArrayBuffer) return data;
    if (data instanceof ArrayBuffer) return new Uint8Array(data);
    throw new TypeError('Gradient Map data requires a byte array or ArrayBuffer');
  }

  function stopPosition(view, offset, previous) {
    const location = view.getUint32(offset);
    const midpoint = view.getUint32(offset + 4);
    if (location < previous || location > END || midpoint > 100)
      throw new RangeError('Invalid Gradient Map stop position or midpoint');
    return {location, midpoint};
  }

  function layout(data) {
    const bytes = bytesView(data);
    if (bytes.length < HEADER_BYTES + EXPANSION_BYTES || bytes.length > MAX_BLOCK_BYTES)
      throw new RangeError('Invalid Gradient Map block size');
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (view.getUint16(0) !== VERSION || view.getUint32(4) !== CLASSIC_INTERPOLATION)
      throw new Error('Unsupported Gradient Map version or interpolation method');
    if (view.getUint8(2) > 1 || view.getUint8(3) > 1)
      throw new Error('Unsupported Gradient Map flags');

    // The Photoshop 24.0.1 v3 buffer counts the final UTF-16BE NUL in the name.
    const nameUnits = view.getUint32(8);
    const nameEnd = HEADER_BYTES + nameUnits * 2;
    if (!nameUnits || nameEnd + 2 > bytes.length || view.getUint16(nameEnd - 2) !== 0)
      throw new RangeError('Invalid Gradient Map name extent');
    let name = '';
    for (let at = HEADER_BYTES; at < nameEnd - 2; at += 2) {
      const unit = view.getUint16(at);
      if (!unit) throw new RangeError('Invalid Gradient Map name terminator');
      name += String.fromCharCode(unit);
    }

    const colorCount = view.getUint16(nameEnd);
    const colorStart = nameEnd + 2;
    const colorEnd = colorStart + colorCount * COLOR_BYTES;
    if (!colorCount || colorCount > MAX_STOPS || colorEnd + 2 > bytes.length)
      throw new RangeError('Invalid Gradient Map color stop count');
    const opacityCount = view.getUint16(colorEnd);
    const opacityStart = colorEnd + 2;
    const expansion = opacityStart + opacityCount * OPACITY_BYTES;
    if (!opacityCount || opacityCount > MAX_STOPS || expansion + EXPANSION_BYTES !== bytes.length)
      throw new RangeError('Invalid Gradient Map opacity or expansion extent');
    // Match the framing of the observed custom block. Keep the entire expansion
    // opaque except for its framing, custom-vs-noise mode and RGB model.
    if (view.getUint16(expansion) !== 2 || view.getUint16(expansion + 4) !== 32 ||
        view.getUint16(expansion + 6) !== 0)
      throw new Error('Unsupported Gradient Map expansion or noise gradient');
    if (view.getUint16(expansion + 20) !== 3)
      throw new Error('Unsupported Gradient Map color model');

    const stops = [];
    for (let index = 0; index < colorCount; index++) {
      const at = colorStart + index * COLOR_BYTES;
      const position = stopPosition(view, at, stops[index - 1]?.location ?? 0);
      // Adobe color space 0 has three unsigned 16-bit RGB channels. The last
      // word is an additional zero field in the observed v3 color record.
      if (view.getUint16(at + 8) !== 0 || view.getUint16(at + 16) !== 0 || view.getUint16(at + 18) !== 0)
        throw new Error('Unsupported Gradient Map color space or color stop type');
      const rgb = [10, 12, 14].map(offset => view.getUint16(at + offset) / RGB_FACTOR);
      stops.push({...position, rgb, source: 'userStop'});
    }
    const opacity_stops = [];
    for (let index = 0; index < opacityCount; index++) {
      const at = opacityStart + index * OPACITY_BYTES;
      const position = stopPosition(view, at, opacity_stops[index - 1]?.location ?? 0);
      const opacityByte = view.getUint16(at + 8);
      if (opacityByte > 255) throw new RangeError('Invalid Gradient Map opacity value');
      opacity_stops.push({...position, opacity: opacityByte * 100 / 255});
    }
    return {bytes, view, colorStart, expansion, decoded: {
      name, method: 'classic', reverse: Boolean(view.getUint8(2)), dither: Boolean(view.getUint8(3)), stops, opacity_stops
    }};
  }

  function readGradientMapData(data) {
    return layout(data).decoded;
  }

  function patchGradientMapData(data, stops) {
    const {bytes, colorStart, decoded} = layout(data);
    if (!Array.isArray(stops) || stops.length !== decoded.stops.length)
      throw new RangeError('Gradient Map patches must preserve the color stop count');

    const output = new Uint8Array(bytes);
    const view = new DataView(output.buffer);
    for (let index = 0; index < stops.length; index++) {
      const stop = stops[index];
      const original = decoded.stops[index];
      if (!stop || typeof stop !== 'object' || Array.isArray(stop) ||
          Object.keys(stop).some(key => !['location', 'rgb', 'midpoint', 'source'].includes(key)) ||
          ('midpoint' in stop && stop.midpoint !== original.midpoint) ||
          ('source' in stop && stop.source !== original.source) ||
          !Number.isInteger(stop.location) || stop.location < 0 || stop.location > END ||
          (index && stop.location < stops[index - 1].location) ||
          !Array.isArray(stop.rgb) || stop.rgb.length !== 3 ||
          [...stop.rgb].some(channel => !Number.isFinite(channel) || channel < 0 || channel > 255))
        throw new RangeError('Gradient Map patches may only change RGB values and ordered locations');
      const at = colorStart + index * COLOR_BYTES;
      view.setUint32(at, stop.location);
      for (let channel = 0; channel < 3; channel++)
        view.setUint16(at + 10 + channel * 2, Math.round(stop.rgb[channel] * RGB_FACTOR));
    }
    return output;
  }

  const states=new WeakMap(),plans=new WeakMap();
  const opaqueExtension=[2,4096,32,0,null,null,0,0,0,2048,3,0,0,0,0,0x8000,0x8000,0x8000,0x8000,0];
  const id=value=>Number.isSafeInteger(value) && value>0;
  const ownKeys=(value,expected)=>value && typeof value==='object' && !Array.isArray(value) &&
    Object.keys(value).sort().join(',')===expected;
  const sameTarget=(a,b)=>a.session===b.session && a.document_id===b.document_id && a.active_layer_id===b.active_layer_id;

  function singleTarget(target) {
    return ownKeys(target,'active_layer_id,document_id,layer_ids,session') &&
      typeof target.session==='string' && target.session.length>0 && target.session.length<=128 &&
      id(target.active_layer_id) && id(target.document_id) && Array.isArray(target.layer_ids) &&
      target.layer_ids.length===1 && target.layer_ids[0]===target.active_layer_id;
  }
  function sameGradient(a,b) {
    if(!a || !b || !ownKeys(a,'enabled,kind,method,opacity_stops,options,stops') ||
        a.kind!==b.kind || a.enabled!==b.enabled || a.method!==b.method ||
        !ownKeys(a.options,'dither,reverse,smoothness') ||
        !['dither','reverse','smoothness'].every(key=>a.options[key]===b.options[key]) ||
        !Array.isArray(a.opacity_stops) || a.opacity_stops.length!==b.opacity_stops.length ||
        !Array.isArray(a.stops) || a.stops.length!==b.stops.length)return false;
    return Array.from(a.opacity_stops).every((stop,i)=>ownKeys(stop,'location,midpoint,opacity') &&
        ['location','midpoint','opacity'].every(key=>stop[key]===b.opacity_stops[i][key])) &&
      Array.from(a.stops).every((stop,i)=>ownKeys(stop,'location,midpoint,rgb,source') &&
        ['location','midpoint','source'].every(key=>stop[key]===b.stops[i][key]) &&
        Array.isArray(stop.rgb) && stop.rgb.length===3 && [0,1,2].every(k=>stop.rgb[k]===b.stops[i].rgb[k]));
  }

  function editableMap(data) {
    const {decoded,expansion,view}=data,seed=view.getUint32(expansion+8);
    return decoded.name.length>0 && decoded.name.length<=256 && !decoded.reverse && !decoded.dither &&
      id(seed) && seed<=0x7fffffff && opaqueExtension.every((word,i)=>word===null || view.getUint16(expansion+i*2)===word) &&
      decoded.stops.length===2 && decoded.opacity_stops.length===2 &&
      decoded.stops.every((stop,i)=>stop.location===i*END && stop.midpoint===50 &&
        stop.rgb.every(rgb=>{const code=Math.round(rgb*RGB_FACTOR),canonical=Math.round(rgb)*RGB_FACTOR;
          return code===canonical || code===canonical-1;})) &&
      decoded.opacity_stops.every((stop,i)=>stop.location===i*END && stop.midpoint===50 && stop.opacity===100);
  }

  function capture(layer,target,history) {
    if(!singleTarget(target) || !id(history) || layer?.layerID!==target.active_layer_id ||
        !Array.isArray(layer.adjustment) || layer.adjustment.length!==1 ||
        !ownKeys(layer.adjustment[0],'_obj,legacyContentData') || layer.adjustment[0]._obj!=='gradientMapClass')
      throw Error('Unsupported or changed Gradient Map adjustment');
    const data=layout(new Uint8Array(bytesView(layer.adjustment[0].legacyContentData))),decoded=data.decoded;
    const smoothness=data.view.getUint16(data.expansion+2);
    if(smoothness>4096)throw Error('Unsupported Gradient Map interpolation amount');
    const gradient=Object.freeze({kind:'gradient',enabled:true,method:decoded.method,
      options:Object.freeze({reverse:decoded.reverse,dither:decoded.dither,smoothness}),
      stops:Object.freeze(decoded.stops.map(stop=>Object.freeze({...stop,rgb:Object.freeze(stop.rgb)}))),
      opacity_stops:Object.freeze(decoded.opacity_stops.map(stop=>Object.freeze(stop)))});
    const snapshot=Object.freeze({target:Object.freeze({...target,layer_ids:Object.freeze([...target.layer_ids])}),
      history_id:history,gradient,editable:editableMap(data)});
    states.set(snapshot,data);
    return snapshot;
  }

  function requireState(snapshot) {
    const data=states.get(snapshot);
    if(!data)throw Error('Gradient Map snapshot is not owned by this plugin session');
    return data;
  }
  function sameSnapshot(left,right) {
    const first=requireState(left).bytes,second=requireState(right).bytes;
    return sameTarget(left.target,right.target) && left.history_id===right.history_id &&
      first.length===second.length && first.every((byte,i)=>byte===second[i]);
  }

  function plan(snapshot,draft) {
    const data=requireState(snapshot),baseline=snapshot.gradient;
    if(!snapshot.editable || !ownKeys(draft,'enabled,kind,method,opacity_stops,options,stops') ||
        !Array.isArray(draft.stops) || draft.stops.length!==baseline.stops.length)
      throw Error('Gradient Map painting is not supported for this model');
    const projected={...draft,stops:Array.from(draft.stops,(stop,i)=>ownKeys(stop,'location,midpoint,rgb,source')?
      {...stop,rgb:baseline.stops[i].rgb}:stop)};
    if(!sameGradient(projected,baseline))throw Error('Only Gradient Map RGB values may change');
    const edits=[];
    const colors=Array.from(draft.stops,(stop,index)=>{
      if(!Array.isArray(stop.rgb) || stop.rgb.length!==3)throw Error('Invalid Gradient Map RGB channels');
      return Array.from(stop.rgb,(value,channel)=>{
        const original=baseline.stops[index].rgb[channel],nominal=Math.round(original);
        if(value===original || value===nominal)return nominal;
        if(!Number.isInteger(value) || value<0 || value>255)throw Error('Changed Gradient Map RGB values must be 8-bit');
        const offset=data.colorStart+index*COLOR_BYTES+10+channel*2;
        edits.push({offset,canonical:value*RGB_FACTOR});
        return value;
      });
    });
    if(!edits.length)return null;
    const handle=Object.freeze({target:snapshot.target});
    plans.set(handle,{snapshot,data,colors,edits});
    return handle;
  }

  function requirePlan(handle) {
    const pending=plans.get(handle);
    if(!pending)throw Error('Gradient Map plan was not built from the actual captured adjustment');
    return pending;
  }
  function descriptor(handle) {
    const {snapshot,data,colors}=requirePlan(handle),gradient=snapshot.gradient;
    return {_obj:'set',_target:[{_ref:'adjustmentLayer',_enum:'ordinal',_value:'targetEnum'}],
      to:{_obj:'gradientMapClass',reverse:gradient.options.reverse,dither:gradient.options.dither,
        gradient:{_obj:'gradientClassEvent',name:data.decoded.name,gradientForm:{_enum:'gradientForm',_value:'customStops'},
          randomSeed:data.view.getUint32(data.expansion+8),interfaceIconFrameDimmed:gradient.options.smoothness,
          colors:gradient.stops.map(({location,midpoint},index)=>({_obj:'colorStop',location,midpoint,
            type:{_enum:'colorStopType',_value:'userStop'},
            color:{_obj:'RGBColor',red:colors[index][0],grain:colors[index][1],blue:colors[index][2]}})),
          transparency:gradient.opacity_stops.map(({location,midpoint,opacity})=>
            ({_obj:'transferSpec',location,midpoint,opacity:{_unit:'percentUnit',_value:opacity}}))}},
      _options:{dialogOptions:'dontDisplay'}};
  }

  function verified(handle,after) {
    const {snapshot,data,edits}=requirePlan(handle),actual=requireState(after);
    if(!sameTarget(snapshot.target,after.target) || data.bytes.length!==actual.bytes.length)return false;
    const protectedBytes=new Uint8Array(actual.bytes);
    for(const {offset,canonical} of edits){
      // Photoshop emitted an adjacent lower 16-bit code for some 8-bit inputs
      // (the verified 220 red occupies 0xdcdb rather than 0xdcdc).
      const code=actual.view.getUint16(offset);
      if(code!==canonical && code!==canonical-1)return false;
      protectedBytes.set(data.bytes.subarray(offset,offset+2),offset);
    }
    return protectedBytes.every((byte,i)=>byte===data.bytes[i]);
  }

  function create(ps,session,hostVersion) {
    const recent=new Map(),maxRecent=8;
    const revisionPattern=/^map-[0-9a-f]{32}$/;
    function accepts(request) {
      if(!request || request.session!==session)return false;
      if(request.operation==='inspect')return ownKeys(request,'expires_at_ms,gradient_map_target,id,operation,session,token') &&
        singleTarget(request.gradient_map_target) && request.gradient_map_target.session===session;
      const value=request.gradient_map;
      return request.operation==='set_label' && request.command==='gradient.map' &&
        ownKeys(request,'command,expires_at_ms,gradient_map,id,operation,session,target,token') &&
        singleTarget(request.target) && request.target.session===session &&
        ownKeys(value,'baseline,gradient,history_id,revision') && id(value.history_id) &&
        typeof value.revision==='string' && revisionPattern.test(value.revision);
    }
    function scope(target) {
      const doc=ps.app.activeDocument,anchor=doc?.activeLayers?.[0],constants=ps.constants;
      if(!singleTarget(target) || target.session!==session || doc?.id!==target.document_id ||
          doc.activeLayers.length!==1 || anchor.id!==target.active_layer_id || constants.LayerKind.GRADIENTMAP===undefined ||
          anchor.kind!==constants.LayerKind.GRADIENTMAP || doc.mode!==constants.DocumentMode.RGB ||
          doc.bitsPerChannel!==constants.BitsPerChannelType.EIGHT || !id(doc.activeHistoryState?.id))
        throw Error('Gradient Map editable target changed');
      const ancestry=[];
      for(let layer=anchor;layer;layer=layer.parent) {
        if(!id(layer.id) || ancestry.includes(layer.id) || ancestry.length>=64 || layer.locked || layer.allLocked ||
            layer.positionLocked || layer.pixelsLocked || layer.transparentPixelsLocked || layer.isBackgroundLayer)
          throw Error('Gradient Map or its parent is locked or unavailable');
        ancestry.push(layer.id);
      }
      let profile=null;try {profile=doc.colorProfileName ?? null;}catch(_){}
      return {doc,anchor,history:doc.activeHistoryState.id,identity:JSON.stringify([ancestry,doc.mode,doc.bitsPerChannel,profile]),
        color:{mode:doc.mode,depth:doc.bitsPerChannel,profile}};
    }
    async function read(target,withHistory=false) {
      const before=scope(target);
      const rows=await ps.action.batchPlay([{_obj:'get',_target:[{_ref:'layer',_id:target.active_layer_id},
        {_ref:'document',_id:target.document_id}],_options:{dialogOptions:'dontDisplay'}}],{});
      const after=scope(target);
      if(before.history!==after.history || before.identity!==after.identity || !Array.isArray(rows) || rows.length!==1 ||
          !rows[0] || rows[0]._obj==='error')throw Error('Gradient Map changed during fixed-ID read');
      const snapshot=capture(rows[0],target,after.history);
      if(!withHistory)return {...after,snapshot};
      const states=after.doc.historyStates,count=states.length;
      if(!id(count) || states[count-1]?.id!==after.history || (count>1 && !id(states[count-2]?.id)))
        throw Error('Gradient Map active history is not a verified branch tip');
      return {...after,snapshot,count,previous:count>1?states[count-2].id:null};
    }
    async function fence(target,expected) {
      const rows=await ps.action.batchPlay([nativeSelectionProperty('documentID'),nativeSelectionProperty('targetLayersIDs'),
        nativeSelectionProperty('layerID',true)],{}),selected=rows?.[1]?.targetLayersIDs;
      if(!Array.isArray(rows) || rows.length!==3 || rows.some(row=>!row || row._obj==='error') ||
          rows[0].documentID!==target.document_id || rows[2].layerID!==target.active_layer_id || !Array.isArray(selected) ||
          selected.length!==1 || selected[0]?._ref!=='layer' || selected[0]._id!==target.active_layer_id)
        throw Error('Native Gradient Map document or selection changed');
      const current=scope(target);
      if(current.history!==expected.history || current.identity!==expected.identity)throw Error('Gradient Map history or group changed');
    }
    async function observe(target) {
      try {
        if(typeof ps.action?.batchPlay!=='function' || typeof ps.core?.executeAsModal!=='function')return {available:false};
        const state=await read(target);
        if(!state.snapshot.editable)return {available:false};
        let revision;
        do {revision='map-'+Array.from({length:4},()=>Math.floor(Math.random()*0x100000000).toString(16).padStart(8,'0')).join('');}
        while(recent.has(revision));
        recent.set(revision,{snapshot:state.snapshot,identity:state.identity});
        if(recent.size>maxRecent)recent.delete(recent.keys().next().value);
        let documentPath='';try{if(typeof state.doc.path==='string')documentPath=state.doc.path;}catch(_){}
        return {available:true,target:state.snapshot.target,revision,history_id:state.history,gradient:state.snapshot.gradient,
          color:state.color,document_path:documentPath,document_name:state.doc.name,layer_name:state.anchor.name};
      }catch(_) {return {available:false};}
    }
    async function apply(request) {
      let attempted=false,uncertain=false;
      try {
        if(!accepts(request))throw Error('Invalid Gradient Map write request');
        const {target,gradient_map:value}=request,cached=recent.get(value.revision);
        if(!cached || !sameTarget(cached.snapshot.target,target) || cached.snapshot.history_id!==value.history_id ||
            !sameGradient(value.baseline,cached.snapshot.gradient))throw Error('Gradient Map draft baseline or revision expired');
        recent.delete(value.revision);
        const change=plan(cached.snapshot,value.gradient);
        if(!change)throw Error('Gradient Map has no RGB edits');
        return await ps.core.executeAsModal(async context=>{
          const current=()=>!context.isCancelled && Date.now()<=request.expires_at_ms;
          if(!current())throw Error('Gradient Map request expired before writing');
          const before=await read(target,true);
          if(before.identity!==cached.identity || !sameSnapshot(cached.snapshot,before.snapshot) || !current())
            throw Error('Gradient Map was changed since editing began');
          const details={verified:true,target,revision:value.revision,before_history:before.history,before_count:before.count};
          uncertain=true;
          const history=await context.hostControl.suspendHistory({documentID:target.document_id,name:'Gradient Map'});
          let open=true;
          try {
            const live=await read(target);
            if(live.identity!==before.identity || !sameSnapshot(before.snapshot,live.snapshot) || !current())
              throw Error('Gradient Map changed before Set');
            await fence(target,before);
            if(!current())throw Error('Gradient Map request expired before Set');
            attempted=true;
            const result=await ps.action.batchPlay([descriptor(change)],{});
            if(!Array.isArray(result) || result.length!==1 || !result[0] || result[0]._obj==='error')
              throw Error('Photoshop refused the active Gradient Map Set');
            const applied=await read(target);
            if(applied.identity!==before.identity || !verified(change,applied.snapshot) || !current())
              throw Error('Gradient Map RGB or preserved data readback differs');
            open=false;
            await context.hostControl.resumeHistory(history,true);
            const after=await read(target,true);
            if(after.identity!==before.identity || !verified(change,after.snapshot) || after.history===before.history ||
                after.count!==before.count+1 || after.previous!==before.history)
              throw Error('One committed Gradient Map history entry could not be verified');
            return {...details,gradient:after.snapshot.gradient,after_history:after.history,after_count:after.count,
              previous_history:after.previous};
          }catch(error){
            if(!open)throw error;
            await context.hostControl.resumeHistory(history,false);
            const restored=await read(target,true);
            if(restored.identity!==before.identity || !sameSnapshot(before.snapshot,restored.snapshot) ||
                restored.count!==before.count || restored.previous!==before.previous)throw error;
            // Return from the modal even for rollback. Failure to exit keeps the original outcome unknown.
            return {...details,rollback_verified:true,gradient:restored.snapshot.gradient,after_history:restored.history,
                    after_count:restored.count};
          }
        },{commandName:'Gradient Map',timeOut:0});
      }catch(error) {
        const result=Error(String(error));
        if(uncertain || attempted)result.resultUnknown=true;
        else result.notExecuted=true;
        throw result;
      }
    }
    return {accepts,observe,apply};
  }
  return Object.freeze({capture,sameSnapshot,sameGradient,singleTarget,plan,descriptor,verified,readGradientMapData,patchGradientMapData,create});
})();
