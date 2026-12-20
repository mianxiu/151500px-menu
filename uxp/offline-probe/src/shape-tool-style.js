const {sameDescriptor}=require('./core.js');

// Only U tool defaults are writable. Never target the selected content layer.
function validateStyle(value,toolPaint) {
  function color(v) {
    if(v===null)return true;
    if(Array.isArray(v))return v.length===3 && v.every(n=>Number.isInteger(n) && n>=0 && n<=255);
    if(!toolPaint || v?.enabled!==true || !['gradient','pattern'].includes(v.kind))return false;
    toolPaint.validate(v);
    return true;
  }
  if(!value || Object.keys(value).sort().join(',')!=='dash,fill,stroke,width' ||
     !color(value.fill) || !color(value.stroke) || !value.fill && !value.stroke ||
     !Number.isFinite(value.width) || value.width<.1 || value.width>1000 ||
     !['solid','dashed'].includes(value.dash))throw Error('无效的形状工具设置');
  return value;
}
function solid([red,grain,blue]) {
  return {_obj:'solidColorLayer',color:{_obj:'RGBColor',red,grain,blue}};
}
// PS 25.5 can report strokeEnabled even at 0 px. The panel represents
// this as no stroke, with 1 px ready if the user explicitly enables it.
function zeroStroke(options) {
  const stroke=options?.shapeStyle?.strokeStyle;
  const width=stroke?.strokeStyleLineWidth;
  return stroke?.fillEnabled && width?._unit==='pixelsUnit' && width._value===0?
    {enabled:stroke.strokeEnabled,content:stroke.strokeStyleContent}:null;
}
function readStyle(options,paint) {
  const shape=options?.shapeStyle,stroke=shape?.strokeStyle;
  if(typeof stroke?.fillEnabled!=='boolean' || typeof stroke.strokeEnabled!=='boolean' ||
     stroke.strokeStyleLineWidth?._unit!=='pixelsUnit')throw Error('未能读取形状工具设置');
  const hidden=zeroStroke(options);
  return validateStyle({
    fill:stroke.fillEnabled?paint.read(shape.fillContents):null,
    stroke:stroke.strokeEnabled && !hidden?paint.read(stroke.strokeStyleContent):null,
    width:hidden?1:stroke.strokeStyleLineWidth._value,
    dash:stroke.strokeStyleLineDashSet?.length?'dashed':'solid'
  },paint);
}
function optionsFor(style,old,paint) {
  const shape=old.shapeStyle,stroke=shape.strokeStyle;
  function descriptor(value,previous,visible) {
    if(!value)return previous || solid([0,0,0]);
    // Keep the exact existing paint when a different control was edited.
    if(visible && previous && sameDescriptor(paint.read(previous),value))return previous;
    return Array.isArray(value)?solid(value):paint.build(value);
  }
  const existing=stroke.strokeStyleLineDashSet;
  const dash=style.dash==='solid'?[]:existing?.length?existing:[4,2].map(_value=>({_unit:'noneUnit',_value}));
  const keepZero=!style.stroke && zeroStroke(old);
  return {_obj:'currentToolOptions',geometryToolMode:{_enum:'geometryToolMode',_value:'shape'},makeShapeLayers:true,
    shapeStyle:{...shape,fillContents:descriptor(style.fill,shape.fillContents,stroke.fillEnabled),
      strokeStyle:keepZero?{...stroke,strokeStyleLineDashSet:dash}:
        {...stroke,fillEnabled:!!style.fill,strokeEnabled:!!style.stroke,
          strokeStyleLineWidth:{_unit:'pixelsUnit',_value:style.width},strokeStyleLineDashSet:dash,
          strokeStyleContent:descriptor(style.stroke,stroke.strokeStyleContent,stroke.strokeEnabled && !zeroStroke(old))}}};
}
function matches(options,style,paint,expectedDash,hidden) {
  function color(raw,value) {
    if(!value)return true;
    return Array.isArray(value)?sameDescriptor(paint.read(raw),value):paint.matches(raw,value);
  }
  const multiple=v=>v?._unit==='noneUnit'?v._value:v;
  const shape=options?.shapeStyle,s=shape?.strokeStyle,dash=s?.strokeStyleLineDashSet || [];
  const keepZero=hidden && !style.stroke;
  return shapeMode(options) && s?.fillEnabled===!!style.fill &&
    (keepZero?sameDescriptor(zeroStroke(options),hidden):s.strokeEnabled===!!style.stroke) &&
    color(shape.fillContents,style.fill) && color(s.strokeStyleContent,style.stroke) &&
    s.strokeStyleLineWidth?._unit==='pixelsUnit' && Math.abs(s.strokeStyleLineWidth._value-(keepZero?0:style.width))<.01 &&
    sameDescriptor(dash.map(multiple),expectedDash.map(multiple));
}
function shapeMode(options){
  return options?.geometryToolMode?._value==='shape' && options.makeShapeLayers===true;
}
function uncertain() {
  const error=Error('形状工具设置或恢复结果待核对，请检查工具选项');
  error.resultUnknown=true;
  return error;
}
function createToolStyle(ps,paint,tools) {
  let snapshot=null;
  const active=()=>ps.app.currentTool?.id;
  async function action(descriptor) {
    const [result]=await ps.action.batchPlay([{...descriptor,_options:{dialogOptions:'dontDisplay'}}],{synchronousExecution:true});
    if(!result || result._obj==='error')throw Error('Photoshop 未确认形状工具设置');
    return result;
  }
  const read=async()=>(await action({_obj:'get',_target:[
    {_property:'tool'},{_ref:'application',_enum:'ordinal',_value:'targetEnum'}]})).currentToolOptions;
  const live=tool=>{if(active()!==tool)throw Error('形状工具已切换');};
  async function select(tool) {
    if(active()!==tool)await action({_obj:'select',_target:[{_ref:tool}]});
    live(tool);
  }
  // PS 24 shares the shape descriptor between the geometry tools and pen.
  // A direct Set on triangleTool can open Photoshop's program-error dialog.
  async function setShared(shared,to,owner) {
    // Keep the requested geometry tool selected. Always address the safe
    // rectangle descriptor for U tools, even when drawing a triangle.
    live(owner);
    await action({_obj:'set',_target:[{_ref:shared}],to});
    live(owner);
  }
  // Photoshop applies a tool's shapeStyle to selected vector layers, even
  // when the command explicitly targets a tool. Reselecting them also loads
  // their old paint back into the tool. Separate selection only on commit.
  async function containsShape(ids) {
    const rows=await ps.action.batchPlay(ids.map(_id=>({_obj:'get',_target:[
      {_ref:'property',_property:'layerKind'},{_ref:'layer',_id}],_options:{dialogOptions:'dontDisplay'}})),{synchronousExecution:true});
    if(rows.length!==ids.length || rows.some(row=>!Number.isInteger(row?.layerKind)))
      throw Error('无法确认图层类型，未设置绘制工具');
    return rows.some(row=>row.layerKind===4 || row.layerKind===11);
  }
  async function restoreSelection(target,check) {
    const ids=target.layer_ids.filter(id=>id!==target.active_layer_id).concat(target.active_layer_id);
    for(let i=0;i<ids.length;i++){
      const doc=ps.app.activeDocument;
      if(doc.id!==target.document_id || doc.activeLayers.length!==i ||
        Array.from(doc.activeLayers,l=>l.id).some(id=>!ids.slice(0,i).includes(id)))throw uncertain();
      await action({_obj:'select',_target:[{_ref:'layer',_id:ids[i]}],makeVisible:false,
        ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{})});
    }
    await check();
  }
  async function run(request,tool,check) {
    const entry=active();
    // Mode is shared by geometry tools, but the pen has an independent mode.
    const shared=tool==='penTool'?'penTool':'rectangleTool';
    const prepare=request.prepare_tool===true;
    const cancel=request.cancel_tool===true;
    const owner=prepare || cancel || (request.tool_style && snapshot?.prepared) ? tool : shared;
    const set=to=>setShared(shared,to,owner);
    const enableShape=()=>set({_obj:'currentToolOptions',
      geometryToolMode:{_enum:'geometryToolMode',_value:'shape'},makeShapeLayers:true});
    async function restore(original) {
      live(owner);
      if(sameDescriptor(await read(),original))return;
      await set(original);
      if(!sameDescriptor(await read(),original))throw uncertain();
    }
    if(!entry || !tools.includes(tool))throw Error('当前工具不可用');
    const style=request.tool_style;
    const inspect=request.inspect_tool===true;
    const target=request.target;
    const binding=[target.session,target.document_id,target.active_layer_id,target.layer_ids,tool];
    if((prepare && !inspect) || (cancel && (inspect || style)))throw Error('无效的形状工具请求');
    if(inspect){
      snapshot=null;
      let previous,retained=false;
      try{
        await select(owner);
        let options=await read();
        if(!shapeMode(options)){
          if(!options?.geometryToolMode)throw Error('无法读取当前绘制模式');
          await check();
          previous=options;
          await enableShape();
          options=await read();
          if(!shapeMode(options))throw Error('无法读取形状模式');
        }
        const value=readStyle(options,paint);
        await check();
        live(owner);
        snapshot={binding,id:request.id,value,hidden:zeroStroke(options)};
        if(prepare){
          const history=ps.app.activeDocument.activeHistoryState.id;
          if(!Number.isInteger(history))throw Error('无法确认形状设置的历史记录');
          snapshot.prepared={entry,previous,history};
          retained=true;
          return {tool_style:value,style_source:request.id,prepared:true,shape_mode:true};
        }
        return {tool_style:value,style_source:request.id,restored:true};
      }finally{
        if(!retained)try{
          if(previous)await restore(previous);
          if(active()!==entry){live(owner);await select(entry);}
        }catch(_){snapshot=null;throw uncertain();}
      }
    }
    if(!style && !cancel && tool!=='penTool'){
      await select(tool);
      return {};
    }
    if((style || cancel) && (!snapshot || (cancel && !snapshot.prepared) || snapshot.id!==request.style_source || !sameDescriptor(binding,snapshot.binding)))
      throw Error('形状面板已失效，请重新打开');
    const observed=(style || cancel)?snapshot:null;
    snapshot=null;
    const prepared=observed?.prepared;
    const prior=prepared?prepared.entry:entry;
    const unchanged=options=>shapeMode(options) && sameDescriptor(observed.value,readStyle(options,paint)) &&
      sameDescriptor(observed.hidden,zeroStroke(options));
    let original;
    if(prepared){
      // Never take ownership back from a tool or selection the user changed.
      live(tool);
      original=await read();
      if(ps.app.activeDocument.activeHistoryState.id!==prepared.history || !unchanged(original))
        throw Error('形状设置已改变，请重新打开');
      await check();
      live(tool);
      if(cancel){
        try{
          if(prepared.previous)await restore(prepared.previous);
          await select(prior);
        }catch(_){throw uncertain();}
        return {restored:true,style_source:request.style_source};
      }
    }
    let previous=prepared?.previous,wrote=false,detached=false,history;
    function verifyDocument() {
      const doc=ps.app.activeDocument;
      if(doc.id!==target.document_id || doc.activeHistoryState.id!==history ||
          ((detached || !target.layer_ids.length) && doc.activeLayers.length!==0))throw uncertain();
    }
    const verifyTarget=()=>check(detached?verifyDocument:undefined);
    try{
      if(style && [style.fill,style.stroke].some(v=>v?.kind==='pattern'))await paint.patterns();
      if(!prepared){
        await check();
        await select(owner);
        original=await read();
      }
      live(owner);
      if(!original?.geometryToolMode)throw Error('未能读取工具设置');
      if(!shapeMode(original)){
        await check();
        previous=original;
        await enableShape();
        original=await read();
        if(!shapeMode(original))throw Error('未能启用形状模式');
      }
      if(style && !prepared && (!sameDescriptor(observed.value,readStyle(original,paint)) ||
          !sameDescriptor(observed.hidden,zeroStroke(original))))throw Error('形状设置已改变，请重新打开');
      let dash=original.shapeStyle?.strokeStyle?.strokeStyleLineDashSet || [];
      if(style && !sameDescriptor(style,observed.value)){
        const next=optionsFor(style,original,paint);
        dash=next.shapeStyle.strokeStyle.strokeStyleLineDashSet;
        const separate=target.layer_ids.length>0 && await containsShape(target.layer_ids);
        await check();
        history=ps.app.activeDocument.activeHistoryState.id;
        if(!Number.isInteger(history))throw Error('无法核对当前历史记录');
        verifyDocument();
        if(separate){
          detached=true;
          await action({_obj:'selectNoLayers',_target:[{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}]});
          verifyDocument();
          // The unselected tool can have different defaults. Roll back to
          // those defaults on failure, never to an existing layer's paint.
          original=await read();
          if(!shapeMode(original))throw Error('无法读取新形状默认设置');
        }
        await verifyTarget();
        verifyDocument();
        wrote=true;
        await set(next);
        verifyDocument();
      }
      await select(tool);
      const actual=await read();
      live(tool);
      if(!shapeMode(actual) || style && !matches(actual,style,paint,dash,observed.hidden))throw Error('形状工具设置回读不一致');
      if(wrote)verifyDocument();
      else if(!target.layer_ids.length)await check();
      return {shape_mode:true,...(style?{style_verified:true}:{}),...(detached?{selection_cleared:true}:{})};
    }catch(error){
      try{
        if(active()!==owner && active()!==tool && active()!==entry)throw uncertain();
        if(wrote || previous){
          await verifyTarget();
          await select(owner);
          if(wrote){
            verifyDocument();
            await restore(original);
            verifyDocument();
          }
          if(previous)await restore(previous);
        }
        await select(prior);
        if(detached){
          verifyDocument();
          await restoreSelection(target,check);
        }
      }catch(_){throw uncertain();}
      throw error;
    }
  }
  return run;
}
module.exports={validateStyle,createToolStyle};
