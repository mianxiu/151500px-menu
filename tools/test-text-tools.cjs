const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const createTextTools=require('../uxp/offline-probe/src/text.js');
const clone=value=>JSON.parse(JSON.stringify(value));
{
 const renderer=fs.readFileSync('jsx/text_object.jsx','utf8');
 const part=(begin,end)=>renderer.slice(renderer.indexOf(`    function ${begin}(`),renderer.indexOf(`    function ${end}(`));
 const check=vm.runInNewContext(`${part('encode','name')}${part('signature','checkSourceFonts')}${part('near','embeddedId')}checkText`);
 const sparse={textKey:'AB',textStyleRange:[{from:0,to:3,textStyle:{fontPostScriptName:'MyriadPro-Regular'}}],
  paragraphStyleRange:[{from:0,to:3,paragraphStyle:{textComposerEngine:{_enum:'textComposerEngine',_value:'textOptycaComposer'},
   directionType:{_enum:'directionType',_value:'dirLeftToRight'}}}]};
 const expanded=clone(sparse),paragraph=expanded.paragraphStyleRange[0].paragraphStyle;
 Object.assign(paragraph,{align:{_enum:'alignmentType',_value:'left'},autoLeadingPercentage:Math.fround(1.2),
  textEveryLineComposer:true,hyphenate:false,justificationWordMaximum:Math.fround(1.33)});
 assert.doesNotThrow(()=>check(expanded,sparse));
 paragraph.hyphenateWordSize=8;
 assert.doesNotThrow(()=>check(expanded,sparse));
 paragraph.hyphenate=true;
 const enabled=clone(sparse);enabled.paragraphStyleRange[0].paragraphStyle.hyphenate=true;
 assert.throws(()=>check(expanded,enabled),/hyphenateWordSize/);
 delete paragraph.hyphenateWordSize;
 paragraph.hyphenate=false;
 paragraph.textEveryLineComposer=false;
 assert.throws(()=>check(expanded,sparse),/style readback mismatch/);
 paragraph.textEveryLineComposer=true;
 expanded.textStyleRange[0].textStyle.fontPostScriptName='Wrong';
 assert.throws(()=>check(expanded,sparse),/style readback mismatch/);
 const wanted=clone(sparse);wanted.textKey='A猫';
 const native=clone(wanted);native.textStyleRange=[
  {from:0,to:1,textStyle:{fontPostScriptName:'MyriadPro-Regular'}},
  {from:1,to:3,textStyle:{fontPostScriptName:'AdobeHeitiStd-Regular',fontAvailable:true}}];
 const origins=[0,1,2];
 assert.equal(JSON.stringify(check(native,wanted,sparse,{origins})),JSON.stringify([[1,2,'AdobeHeitiStd-Regular']]));
 assert.throws(()=>check(native,wanted,sparse,{origins,typography:{fontPostScriptName:'MyriadPro-Regular',range:[1,2]}}),/style readback mismatch/);
 assert.throws(()=>check(native,wanted,wanted,{origins}),/style readback mismatch/);
 assert.equal(JSON.stringify(check(native,wanted,wanted,{origins,previous_fallbacks:[[1,2,'AdobeHeitiStd-Regular']]})),JSON.stringify([[1,2,'AdobeHeitiStd-Regular']]));
 native.textStyleRange[1].textStyle.tracking=99;
 assert.throws(()=>check(native,wanted,sparse,{origins}),/style readback mismatch/);
}
{
 const renderer=fs.readFileSync('jsx/text_object.jsx','utf8');
 const part=(a,b)=>renderer.slice(renderer.indexOf('    function '+a+'('),renderer.indexOf('    function '+b+'('));
 function runSplit(fault){
  const doc={id:1,typename:'Document',layers:[]};
  const anchor={id:9,parent:doc,content:'original',remove(){doc.layers.splice(doc.layers.indexOf(anchor),1);}};
  doc.layers=[{id:3},anchor,{id:14}];doc.activeLayer=anchor;
  const parts=[{source:{},xmp:'first',source_sha256:'a',lockedSize:100},{source:{},xmp:'second',source_sha256:'b',lockedSize:101}];
  let selected,final;
  const env={doc,anchor,splitSources:parts,splitFinal:[],prepared:{},request:{},splitIndex:-1,near:(a,b)=>JSON.stringify(a)===JSON.stringify(b),
   app:{activeDocument:doc},sourceLayerState(inventoryOnly){
    assert.equal(inventoryOnly,true);return doc.layers.map(l=>({id:l.id,parent:doc.id}));
   },
   renderFile:()=>({exists:true,length:parts[env.splitIndex].lockedSize}),embeddedId:l=>l.content,
   target:()=>assert.equal(doc.activeLayer.id,anchor.id),
   withCanvasSelection:()=>{
    const i=env.splitIndex,layer={id:10+i,content:fault==='linked'?'original':'independent-'+i};
    if(fault==='lost')throw Error('host failure');
    doc.layers.splice(fault==='ordering'?0:doc.layers.indexOf(anchor),0,layer);doc.activeLayer=layer;
    env.result={layer_id:layer.id};env.splitFinal.push({id:layer.id,xmp:parts[i].xmp});
   },s:k=>k,c:k=>k,DialogModes:{NO:0},
   ActionReference:function(){this.putIdentifier=(_,id)=>{selected=id;};},
   ActionDescriptor:function(){this.putBoolean=this.putReference=()=>{};},
   executeAction:()=>{doc.activeLayer=doc.layers.find(l=>l.id===selected);},
   publishFinal:v=>{final=clone(v);}
  };
  vm.runInNewContext(part('layerInventory','prepareSplitPdfs')+part('placeSplit','replaceContents')+
   'splitInventory=layerInventory();placeSplit()',env);
  assert.deepEqual(clone(env.result),{verified:true,count:2,layer_id:10,layer_ids:[10,11],engine:'native-pdf-vector'});
  assert.deepEqual(doc.layers.map(l=>l.id),[3,10,11,14]);assert.equal(doc.activeLayer.id,10);
  assert.deepEqual(final.groups,[{id:10,xmp:'first'},{id:11,xmp:'second'}]);
 }
 runSplit();assert.throws(()=>runSplit('linked'),/独立内容/);
 assert.throws(()=>runSplit('ordering'),/顺序/);assert.throws(()=>runSplit('lost'),/host failure/);
}
const original={layerID:11,name:'mixed',layerKind:3,layerLocking:{protectAll:false},textKey:{_obj:'textLayer',textKey:'A猫😀\rBC猫',
 textStyleRange:[{_obj:'textStyleRange',from:0,to:2,textStyle:{fontPostScriptName:'Alpha',size:12,color:{red:1}}},{_obj:'textStyleRange',from:2,to:5,textStyle:{fontPostScriptName:'Beta',size:16}},{_obj:'textStyleRange',from:5,to:9,textStyle:{fontPostScriptName:'Gamma',size:20}}],
 paragraphStyleRange:[{_obj:'paragraphStyleRange',from:0,to:5,paragraphStyle:{align:'left'}},{_obj:'paragraphStyleRange',from:5,to:9,paragraphStyle:{align:'center'}}],
 antiAlias:{_value:'antiAliasCrisp'},textClickPoint:{x:1,y:2},orientation:'horizontal',textShape:[{char:{_value:'paint'},transform:{xx:1,yy:1}}],warp:{style:'none'},kerningRange:[]}};
let mergeTerminal=false;
let row=clone(original),target={session:'s',document_id:1,active_layer_id:11,layer_ids:[11]},before,history=0,commits=0,writes=0,failWrite=false,wrongStyle=false,rollbackFail=false,materializeParagraphs=false,wrongXmp=false,fallbackGlyph=false;
let sceneHistory=72, savedProof=null, proofSaveError=false, normalizeFontTags=false, changeSmartHistory=false, commitAckLost=false;
let scopedMeasurement=false, probeText=null;
const ps={app:{activeDocument:{resolution:72}},core:{getActiveTool:async()=>({classID:"moveTool",isModal:false}),executeAsModal:async fn=>fn({isCancelled:false,hostControl:{suspendHistory:async()=>{history++;before=clone(row);return 'h';},resumeHistory:async(_,commit)=>{if(commit){commits++;if(commitAckLost)throw Error('commit acknowledgement lost');}else{if(rollbackFail)throw Error('rollback');row=before;}}}})},action:{batchPlay:async commands=>commands.map(c=>{
 assert.equal(c._options.dialogOptions,'silent');
 if(c._obj==='get'&&c._target[0]._ref==='historyState')return {ID:sceneHistory};
 if(scopedMeasurement){
  if(c._obj==='make'&&c._target[0]._ref==='textLayer'){
   target.active_layer_id=77;target.layer_ids=[77];return {layerID:77};
  }
  if(c._obj==='delete'&&c._target[0]._id===77){probeText=null;return {};}
  if(c._obj==='select'&&c._target[0]._id===11){target.active_layer_id=11;target.layer_ids=[11];return {};}
  if(c._obj==='set'&&c._target[0]._id===77&&c.to._obj==='layer')return {};
  if(c._obj==='set'&&target.active_layer_id===77){probeText=c.to.textKey;return {};}
  if(c._obj==='get'&&c._target[1]?._id===77)
   return {textKey:{boundingBox:{right:{_unit:'pixelsUnit',_value:probeText.length*5}}}};
 }
 if(c._obj==='hide'||c._obj==='show'){
  const id=c._target[0]._id,roots=ps.app.activeDocument.layers;
  const layer=[...roots,...roots[0].layers].find(l=>l.id===id);
  assert.ok(layer);
  layer.visible=c._obj==='show';
  return {};
 }
 if(c._obj==='multiGet')return clone(row);
 if(c._obj==='get'&&c._target[0]._property==='XMPMetadataAsUTF8')return {XMPMetadataAsUTF8:row.XMPMetadataAsUTF8||''};
 if(c._obj==='get'&&c._target[0]._property==='smartObject'){
  if(changeSmartHistory)sceneHistory++;
  return {smartObject:row.smartObject};
 }
 if(c._obj==='get'&&c._target[0]._property==='smartObjectMore')return {smartObjectMore:row.smartObjectMore};
 if(c._obj==='set'&&c.to?._obj==='layer'){assert.equal(c._target[0]._property,'XMPMetadataAsUTF8');if(!wrongXmp)row.XMPMetadataAsUTF8=c.to.XMPMetadataAsUTF8;return {};}
 if(c._obj==='set'){
  assert.equal(c._target.length,1);assert.equal(c._target[0]._ref,'textLayer');assert.equal(c._target[0]._value,'targetEnum');
  writes++;if(failWrite)return {_obj:'error'};
  row.textKey={...row.textKey,antiAlias:{_value:'antiAliasSharp'},...clone(c.to)};
  if(c.to.kerningRange)row.textKey.kerningRange.sort((a,b)=>a.from-b.from);
  if(!c.to.paragraphStyleRange)row.textKey.paragraphStyleRange=[{...clone(row.textKey.paragraphStyleRange[0]),from:0,to:row.textKey.textKey.length+1}];
  if(mergeTerminal){
    const spans=row.textKey.textStyleRange;
    assert.equal(spans.at(-1).from,row.textKey.textKey.length);
    if(mergeTerminal==='bad')spans.at(-1).textStyle.fontPostScriptName='Unrequested';
    else {const tail=spans.pop();spans.at(-1).to=tail.to;}
  }
  if(materializeParagraphs && c.to.paragraphStyleRange)for(const range of row.textKey.paragraphStyleRange)range.paragraphStyle={align:'left',hyphenate:false,...range.paragraphStyle};
  if(normalizeFontTags)for(const {textStyle} of row.textKey.textStyleRange)if(textStyle.fontPostScriptName==='Sarasa-Gothic-SC-Regular'){
   textStyle.fontScript=25;textStyle.fontTechnology=2;
  }
  if(wrongStyle)row.textKey.textStyleRange[0].textStyle.fontPostScriptName='Wrong';
  if(fallbackGlyph){const run=row.textKey.textStyleRange[0];row.textKey.textStyleRange=[{...clone(run),to:1,textStyle:{...run.textStyle,fontPostScriptName:'AvailableFallback',fontScript:25,fontTechnology:2,fontAvailable:true}},...row.textKey.textStyleRange.map((r,i)=>i===0?{...r,from:1}:r)];}
  return {};
 }
 throw Error(c._obj);
})}};
const context={ps,session:'s',capture:async()=>clone(target),options:{
 hostVersion:'24.0.1',saveProof:async({id},doc)=>{
  if(proofSaveError)throw Error('save failed');
  savedProof={id,doc:doc.id,row:clone(row),layers:clone(doc.layers||[])};
 }
}};
const tools=createTextTools(context.ps,context.session,context.capture,null,context.options);
async function request(find,replacement){const read=await tools.read();return {target:read.target,text:{revision:read.revision,find,replacement},expires_at_ms:Date.now()+5000};}
(async()=>{
 ps.constants={DocumentMode:{RGB:'rgb'},BitsPerChannelType:{EIGHT:8}};
 Object.assign(ps.app.activeDocument,{width:600,height:400,mode:'rgb',bitsPerChannel:8,colorProfileName:'sRGB IEC61966-2.1'});
 // A host without Generator can read the original composite, with independent history and target checks.
 {
  const doc=ps.app.activeDocument,prior={width:doc.width,height:doc.height,id:doc.id};
  Object.assign(doc,{width:8,height:4,id:1});
  let disposed=0,saved,drift=false;
  ps.imaging={getPixels:async options=>{
   assert.equal(options.documentID,target.document_id);assert.equal(options.historyStateID,sceneHistory);
   return {level:1,sourceBounds:{left:1,top:0,right:3,bottom:2},imageData:{width:2,height:1,
    components:3,componentSize:8,getData:async()=>{if(drift)++sceneHistory;return Uint8Array.from([12,34,56,78,90,12]);},dispose(){++disposed;}}};
  }};
  const read=await tools.read(true),req={id:'e'.repeat(32),target:read.target,text_canvas:{revision:read.revision,history:sceneHistory}};
  assert.equal(read.canvas_reference_available,true);
  const frame=await tools.canvas(req,async bytes=>{saved=Array.from(bytes);});
  assert.equal(frame.width,8);assert.equal(saved.length,8*4*4);
  assert.deepEqual(saved.slice(0,12),[0,0,0,0,0,0,0,0,12,34,56,255]);
  drift=true;assert.equal((await tools.canvas(req,()=>assert.fail('stale pixels published'))).stale,true);
  assert.equal(disposed,2);--sceneHistory;delete ps.imaging;Object.assign(doc,prior);
 }
 const metadata='<x:xmpmeta xmlns:source="https://15100px.menu/ns/text-object/1.0/" />';
 const smart={...target,kind:'smart',locked:false};
 row={layerID:11,layerKind:5,name:'embedded PDF',XMPMetadataAsUTF8:metadata,
  smartObject:{placed:{_value:'vectorData'},linked:false},smartObjectMore:{transform:[0,0,600,0,600,400,0,400]}};
 assert.equal(await tools.menuSource(smart),metadata);
 assert.equal(await tools.menuSource({...smart,layer_ids:[12]}),null);
 row.smartObject.linked=true;
 assert.equal(await tools.menuSource(smart),null);
 row.smartObject.linked=false;
 changeSmartHistory=true;
 assert.equal(await tools.menuSource(smart),null);
 changeSmartHistory=false;
 ps.app.activeDocument.width=6000;
 ps.app.activeDocument.height=4000;
 const largeObject=await tools.read(true);
 assert.equal(largeObject.object_proof,undefined);
 assert.deepEqual(clone(largeObject.object_canvas_size),[6000,4000]);
 Object.assign(ps.app.activeDocument,{width:600,height:400});
 row=clone(original);
 // A canvas table uses the selected layer only as its insertion point.
 row={layerID:11,layerKind:1,name:'Pixels',XMPMetadataAsUTF8:'',layerLocking:{protectAll:true}};
 const anchor=await tools.read(true,null,true);
 assert.equal(anchor.table_only,true);assert.equal(anchor.canvas_history,sceneHistory);
 const create={target:anchor.target,expires_at_ms:Date.now()+5000},args={revision:anchor.revision,cells:[['A']]};
 const placed=await tools.prepareObject(create,args);
 assert.equal(placed.kind,'new-table');assert.equal(placed.anchor_history,sceneHistory);
 assert.equal(placed.before_text,undefined);assert.equal(placed.text_update,undefined);
 await assert.rejects(tools.prepareObject(create,{...args,text_edit:{revision:anchor.revision}}));
 sceneHistory++;await assert.rejects(tools.prepareObject(create,args),/改变/);sceneHistory--;
 ps.app.foregroundColor={rgb:{red:23.5,green:147,blue:202}};
 const empty=await tools.read(true,null,false,true);
 assert.deepEqual(clone(empty.object_text_frame.color),[24,147,202]);
 assert(empty.advanced_typography&&empty.extended_typography&&empty.opentype_supported&&empty.kerning_supported);
 assert(empty.paragraph_alignment_supported&&!empty.paragraph_indents_supported);
 ps.app.foregroundColor={rgb:{red:255,green:255,blue:255}};
 const pointRequest={target:empty.target,expires_at_ms:Date.now()+5000};
 const draft={revision:empty.revision,new_text:true,value:'中文 A',origins:[0,0,0,0,0],count:1,position:[.2,.3]};
 const modal=ps.core.executeAsModal;
 ps.core.executeAsModal=async()=>{throw Error('Preparing new point text must leave Photoshop untouched');};
 try {
  const result=await tools.prepareObject(pointRequest,draft),raw=result.source.layer.text;
  assert.equal(result.kind,'new-text');assert.equal(result.anchor_history,sceneHistory);
  assert.equal(raw.textKey,draft.value);assert.equal(raw.textClickPoint.horizontal._value,20);
  assert.equal(raw.textStyleRange[0].textStyle.size._unit,'pixelsUnit');
  assert.equal(raw.textStyleRange[0].textStyle.fontPostScriptName,'MicrosoftYaHei');
  assert.deepEqual(clone(raw.textStyleRange[0].textStyle.color),{_obj:'RGBColor',red:23.5,grain:147,blue:202});
  const framed=await tools.prepareObject(pointRequest,{...draft,box_size:[100,30]});
  const shape=framed.source.layer.text.textShape[0];
  assert.equal(shape.char._value,'box');assert.equal(shape.bounds.right,100);assert.equal(shape.bounds.bottom,30);
  assert.equal(raw.textShape[0].char._value,'paint');
  sceneHistory++;await assert.rejects(tools.prepareObject(pointRequest,draft),/改变/);sceneHistory--;
 } finally { ps.core.executeAsModal=modal; }
 const pixelAnchor=clone(row),originalResolution=ps.app.activeDocument.resolution;
 const fonts=[{postScriptName:'Example-Bold',family:'Example',style:'Bold'},
  {postScriptName:'Example-Regular',family:'Example',style:'Regular'},
  {postScriptName:'MicrosoftYaHei',family:'Microsoft YaHei',style:'Regular'}];
 fonts.getByName=id=>fonts.find(face=>face.postScriptName===id);
 ps.app.fonts=fonts;ps.app.activeDocument.resolution=144;
 try{
  const pref={font:'Example-Bold',family:'Example',size:18.25};
  const reopened=await tools.read(true,null,false,true,pref);
  assert.equal(reopened.style_source.textStyleRange[0].textStyle.fontPostScriptName,pref.font);
  assert.equal(reopened.style_source.textStyleRange[0].textStyle.size._value,36.5);
  assert.equal(reopened.object_text_frame.em,36.5/ps.app.activeDocument.height);
  const req={target:reopened.target,expires_at_ms:Date.now()+5000};
  const prepared=await tools.prepareObject(req,{...draft,revision:reopened.revision,
   typography_runs:[{range:[1,2],fontPostScriptName:'MicrosoftYaHei',size:11}]});
  const ranges=prepared.source.layer.text.textStyleRange;
  assert.equal(ranges[0].textStyle.fontPostScriptName,pref.font);
  assert.equal(ranges[0].textStyle.size._value,36.5);
  assert.equal(ranges[1].textStyle.fontPostScriptName,'MicrosoftYaHei');
  row={layerID:24,layerKind:5,XMPMetadataAsUTF8:metadata,smartObject:{placed:{_value:'vectorData'},linked:false}};
  target={...target,active_layer_id:24,layer_ids:[24]};
  const receipt={phase:'completed',result:{verified:true,layer_id:24,engine:'native-pdf-vector'}};
  await assert.rejects(tools.finishObject(req,prepared,receipt,{xmp:'incorrect'}),/源读回不一致/);
  const written=await tools.finishObject(req,prepared,receipt,{xmp:metadata});
  assert.deepEqual(clone(written.new_text_style),pref);
  target=clone(reopened.target);row=clone(pixelAnchor);
  const declined={phase:'failed',error:'no certified legacy layout',result_unknown:false,
    not_executed:true,legacy_list_route:'legacy-list-v1-not-executed'};
  await assert.rejects(tools.finishObject(req,prepared,declined,{}),
    error=>error.notExecuted===true && error.legacyListRoute==='legacy-list-v1-not-executed' && !error.resultUnknown);
  await assert.rejects(tools.finishObject(req,prepared,{...declined,result_unknown:true},{}),
    error=>error.resultUnknown===true && error.notExecuted===undefined && error.legacyListRoute===undefined);
  fonts.shift();
  const fallback=await tools.read(true,null,false,true,pref);
  assert.equal(fallback.style_source.textStyleRange[0].textStyle.fontPostScriptName,'Example-Regular');
  fonts.shift();
  const missing=await tools.read(true,null,false,true,pref);
  assert.equal(missing.style_source.textStyleRange[0].textStyle.fontPostScriptName,'MicrosoftYaHei');
  assert.equal(missing.style_source.textStyleRange[0].textStyle.size._value,36.5);
 }finally{delete ps.app.fonts;ps.app.activeDocument.resolution=originalResolution;}
 row=clone(original);
 let preparedRequest=await request('猫','XY');
 const cells=[['项目','数量'],['Alpha','12']];
 const table=await tools.prepareObject(preparedRequest,{revision:preparedRequest.text.revision,cells});
 assert.equal(table.kind,'new-table');assert.deepEqual(clone(table.source.table),cells);
 assert.equal(table.source.canvas.width,220);assert.equal(table.source.canvas.height,64);
 await assert.rejects(tools.prepareObject(preparedRequest,{revision:preparedRequest.text.revision,cells:[['a'],[]]}),/单元格/);
 const styled={...preparedRequest,text:{revision:preparedRequest.text.revision,value:original.textKey.textKey,
   origins:Array.from({length:original.textKey.textKey.length+1},(_,i)=>i),count:0,typography:{tracking:-15,size:18,leading:24,spaceAfter:6}}};
 const together=await tools.prepareObject(styled,{revision:styled.text.revision,cells,text_edit:styled.text});
 assert.equal(together.kind,'new-table');
 assert.deepEqual(clone(together.source.table),cells);
 assert.deepEqual(clone(together.before_text),original.textKey);
 assert.ok(together.text_update.text.textStyleRange.every(r=>r.textStyle.tracking===-15));
 const combinedEdit=await tools.prepareObject(preparedRequest,{revision:preparedRequest.text.revision,cells,text_edit:preparedRequest.text});
 assert.equal(combinedEdit.text_update.text.textKey,original.textKey.textKey.split('猫').join('XY'));
 await assert.rejects(tools.prepareObject(styled,{revision:styled.text.revision,cells,text_edit:{...styled.text,revision:'old'}}),/合并目标/);
 const styledSource=(await tools.prepareObject(styled,styled.text)).source.layer.text;
 assert.ok(styledSource.textStyleRange.every(r=>r.textStyle.tracking===-15&&r.textStyle.size._value===18&&r.textStyle.autoLeading===false));
 assert.deepEqual(Array.from(styledSource.textStyleRange,r=>r.textStyle.fontPostScriptName),['Alpha','Beta','Gamma']);
 assert.ok(styledSource.paragraphStyleRange.every(r=>r.paragraphStyle.spaceAfter._value===6));
 row.textKey.orientation={_value:'horizontal'};
 const extended=await request('猫','XY');
 const extendedPlan={...styled.text,revision:extended.text.revision,typography:{range:[0,2],align:'center',
   leading:'auto',baselineShift:-2,horizontalScale:85,verticalScale:110}};
 const extendedSource=(await tools.prepareObject(extended,extendedPlan)).source.layer.text;
 assert.equal(extendedSource.textStyleRange[0].textStyle.autoLeading,true);
 assert.equal(extendedSource.textStyleRange[0].textStyle.baselineShift._value,-2);
 assert.equal(extendedSource.textStyleRange[0].textStyle.horizontalScale,Math.fround(.85)*100);
 assert.equal(extendedSource.textStyleRange[0].textStyle.verticalScale,Math.fround(1.1)*100);
 assert.equal(extendedSource.paragraphStyleRange[0].paragraphStyle.align._value,'center');
 assert.equal(extendedSource.paragraphStyleRange.at(-1).paragraphStyle.align,'center');
 row.textKey.orientation=original.textKey.orientation;
 row.textKey.textStyleRange[0].textStyle.impliedFontSize={_unit:'pixelsUnit',_value:12};
 ps.app.activeDocument.resolution=300;
 const highDpi=await request('猫','XY');
 const selected={...styled.text,revision:highDpi.text.revision,typography:{range:[2,4],tracking:35,spaceAfter:6}};
 const selection=(await tools.prepareObject(highDpi,selected)).source.layer.text;
 assert.deepEqual(Array.from(selection.textStyleRange,r=>[r.from,r.to,r.textStyle.tracking??null]),[[0,2,null],[2,4,35],[4,5,null],[5,9,null]]);
 assert.ok(selection.paragraphStyleRange[0].paragraphStyle.spaceAfter);
 assert.equal(selection.paragraphStyleRange[1].paragraphStyle.spaceAfter,undefined);
 await assert.rejects(tools.prepareObject(highDpi,{...selected,typography:{range:[3,4],tracking:35}}),/选区/);
 const legacyParagraphs=clone(row.textKey.paragraphStyleRange);
 row.textKey.paragraphStyleRange=[{from:0,to:9,paragraphStyle:{align:'left'}}];
 const rangeRead=await request('猫','XY');
 const ranged={revision:rangeRead.text.revision,value:row.textKey.textKey,origins:[0,1,2,3,4,5,6,7,8],count:0,
  typography_runs:[{range:[0,1],fontPostScriptName:'First'},{range:[5,7],fontPostScriptName:'Second'},{range:[6,7],spaceAfter:9}]};
 const rangedText=(await tools.prepareObject(rangeRead,ranged)).source.layer.text;
 assert.deepEqual(Array.from(rangedText.textStyleRange,run=>[run.from,run.to,run.textStyle.fontPostScriptName]),
   [[0,1,'First'],[1,2,'Alpha'],[2,5,'Beta'],[5,7,'Second'],[7,9,'Gamma']]);
 assert.deepEqual(Array.from(rangedText.paragraphStyleRange,run=>[run.from,run.to,run.paragraphStyle.spaceAfter?._value??null]),
   [[0,5,null],[5,9,37.5]]);
 await assert.rejects(tools.prepareObject(rangeRead,{...ranged,typography:{size:12}}),/多范围/);
 row.textKey.paragraphStyleRange=legacyParagraphs;
 const restoredRead=await request('猫','XY');
 const highDpiSource=(await tools.prepareObject(restoredRead,{...styled.text,revision:restoredRead.text.revision})).source.layer.text;
 assert.equal(highDpiSource.textStyleRange[0].textStyle.impliedFontSize,undefined);
 assert.deepEqual(clone(highDpiSource.textStyleRange[0].textStyle.leading),{_unit:'pixelsUnit',_value:100});
 assert.equal(highDpiSource.paragraphStyleRange[0].paragraphStyle.spaceAfter._value,25);
 delete row.textKey.textStyleRange[0].textStyle.impliedFontSize;
 ps.app.activeDocument.resolution=72;
 preparedRequest=await request('猫','XY');
 await assert.rejects(tools.prepareObject(preparedRequest,{...styled.text,revision:preparedRequest.text.revision,typography:{tracking:1001}}),/字距/);
 const nativeSource=await tools.prepareObject(preparedRequest,preparedRequest.text);
 assert.equal(nativeSource.source.schema,1);assert.equal(nativeSource.source.renderer,undefined);
 assert.equal(nativeSource.source.layer.text.textKey,'AXY😀\rBCXY');
 assert.equal(nativeSource.source.layer.text.textStyleRange[1].textStyle.fontPostScriptName,'Beta');
 assert.deepEqual(clone(nativeSource.source.layer.text.textShape),original.textKey.textShape);assert.equal(writes,0);
 await assert.rejects(tools.prepareObject(preparedRequest,{...preparedRequest.text,list_xmp:'new list options'}),/矢量列表缺少排版数据/);
 row=clone(original);
 row.textKey.orientation={_value:'horizontal'};row.textKey.warp={warpStyle:{_value:'warpNone'}};
 row.textKey.textShape=[{_obj:'textShape',char:{_value:'box'},bounds:{_obj:'rectangle',left:0,top:0,right:320,bottom:240}}];
 row.textKey.textClickPoint={horizontal:{_unit:'percentUnit',_value:10},vertical:{_unit:'percentUnit',_value:20}};
 let editable=await tools.read();assert.deepEqual(clone(editable.box_size),[320,240]);
 const resized={revision:editable.revision,value:editable.text,origins:Array.from({length:editable.text.length+1},(_,i)=>i),count:0,box_size:[175.5,144]};
 const resizedSource=(await tools.prepareObject({target:editable.target,expires_at_ms:Date.now()+5000},resized)).source.layer.text;
 assert.deepEqual(clone(resizedSource.textShape[0].bounds),{_obj:'rectangle',left:0,top:0,right:175.5,bottom:144});
 assert.equal(row.textKey.textShape[0].bounds.right,320);
 const shift=320-175.5;
 const shiftedBox=(await tools.prepareObject({target:editable.target,expires_at_ms:Date.now()+5000},{...resized,box_shift_x:shift})).source.layer.text;
 assert.equal(shiftedBox.textClickPoint.horizontal._value,Math.fround(row.textKey.textClickPoint.horizontal._value+100*shift/ps.app.activeDocument.width));
 assert.equal(shiftedBox.textShape[0].bounds.right+shift,320);
 await assert.rejects(tools.prepareObject({target:editable.target,expires_at_ms:Date.now()+5000},{...resized,box_shift_x:100001}),/无法移动左边缘/);
 await assert.rejects(tools.prepareObject({target:editable.target,expires_at_ms:Date.now()+5000},{...resized,box_size:[0,144]}),/无法调整尺寸/);
 assert.equal(writes,0);
 row.XMPMetadataAsUTF8='saved list options';preparedRequest=await request('猫','XY');
 assert.equal((await tools.prepareObject(preparedRequest,{...preparedRequest.text,list_xmp:'saved list options'})).source.schema,1);
 row.layerKind=5;row.smartObjectMore={transform:[0,0,600,0,600,400,0,400]};
 row.smartObject={placed:{_value:'vectorData'},linked:false};
 let objectRead=await tools.read();
 const objectParams={revision:objectRead.revision,find:'猫',replacement:'XY',object_render:'a'.repeat(64),object_source:{schema:1,canvas:nativeSource.source.canvas,layer:{text:clone(original.textKey),xmp:''}}};
 assert.equal((await tools.prepareObject({target,expires_at_ms:Date.now()+5000},objectParams)).source.schema,1);
 objectParams.object_source.schema=2;objectParams.object_source.renderer='list-v1';
 const legacySource=(await tools.prepareObject({target,expires_at_ms:Date.now()+5000},objectParams)).source;
 assert.equal(legacySource.schema,1);assert.equal(legacySource.renderer,undefined);
 assert.equal(objectParams.object_source.schema,2);assert.equal(objectParams.object_source.renderer,'list-v1');
 assert.deepEqual(clone(legacySource.layer.text),clone(nativeSource.source.layer.text));assert.equal(writes,0);
 for(const dpi of [72,300]){
  const directory='tools/fixtures/list-v1-mixed/'+dpi+'/';
  const model=JSON.parse(fs.readFileSync(directory+'source.json','utf8'));
  const expected=JSON.parse(fs.readFileSync(directory+'expected.json','utf8')).layer.text;
  const digest=require('node:crypto').createHash('sha256').update(fs.readFileSync(directory+'embedded.pdf')).digest('hex');
  const origins=Array.from({length:expected.textKey.length+1},(_,i)=>i<3?i:i<14?3:i-7);
  const start=expected.textKey.indexOf('A');
  const params={revision:objectRead.revision,object_source:model,object_render:digest,value:expected.textKey,origins,count:1,
    typography_runs:[{range:[start,start+1],size:23,color:[42,121,84],leading:24}]};
  const request={target,expires_at_ms:Date.now()+5000};
  await assert.rejects(tools.prepareObject(request,params),/历史文字对象/);
  const trial={...request,list_v1_mixed_fixture:true};
  await assert.rejects(tools.prepareObject(trial,{...params,object_render:'f'.repeat(64)}),/历史文字对象/);
  const actual=(await tools.prepareObject(trial,params)).source.layer.text;
  assert.equal(actual.textKey,expected.textKey);
  assert.deepEqual(clone(actual.textStyleRange).map(x=>[x.from,x.to,x.textStyle.fontPostScriptName]),
    expected.textStyleRange.map(x=>[x.from,x.to,x.textStyle.fontPostScriptName]));
  const style=actual.textStyleRange.find(x=>x.from===start).textStyle;
  assert.equal(style.size._value,23);assert.equal(style.leading._value,24*dpi/72);
  assert.deepEqual([style.color.red,style.color.grain,style.color.blue],[42,121,84].map(n=>Math.fround(n/255)*255));
 }
 row=clone(original);
 let req=await request('猫','XY');assert.equal(writes,0);
 const result=await tools.replace(req);assert.equal(result.count,2);assert.equal(row.textKey.textKey,'AXY😀\rBCXY');assert.equal(history,1);assert.equal(commits,1);
 assert.deepEqual(row.textKey.textStyleRange.map(r=>[r.from,r.to,r.textStyle.fontPostScriptName]),[[0,3,'Alpha'],[3,6,'Beta'],[6,11,'Gamma']]);
 assert.deepEqual(row.textKey.paragraphStyleRange.map(r=>[r.from,r.to]),[[0,6],[6,11]]);
 assert.deepEqual(row.textKey.antiAlias,original.textKey.antiAlias);
 await assert.rejects(tools.replace(req),/已过期/);
 row=clone(original);row.textKey.textStyleRange.splice(1,0,clone(row.textKey.textStyleRange[0]));req=await request('猫','x');await tools.replace(req);assert.equal(row.textKey.textKey,'Ax😀\rBCx');
 row=clone(original);row.textKey.textStyleRange.splice(1,0,{...clone(row.textKey.textStyleRange[0]),textStyle:{fontPostScriptName:'Wrong',size:12}});await assert.rejects(tools.read(),/样式范围/);
 row=clone(original);row.textKey.textStyleRange[0].textStyle.styleSheetHasParent=true;const differentParent=clone(row.textKey.textStyleRange[0]);differentParent.textStyle.styleSheetHasParent=false;row.textKey.textStyleRange.splice(1,0,differentParent);await assert.rejects(tools.read(),/样式范围/);
 row=clone(original);materializeParagraphs=true;for(const range of row.textKey.paragraphStyleRange)range.paragraphStyle={styleSheetHasParent:true,textComposerEngine:{_value:'textOptycaComposer'}};
 req=await request('猫','x');await tools.replace(req);assert.ok(row.textKey.paragraphStyleRange.every(r=>!('align' in r.paragraphStyle)));materializeParagraphs=false;
 row=clone(original);req=await request('A猫😀','');await tools.replace(req);assert.equal(row.textKey.textKey,'\rBC猫');assert.equal(row.textKey.textStyleRange[0].textStyle.fontPostScriptName,'Beta');
 row=clone(original);req=await request('\n',' ');await tools.replace(req);assert.equal(row.textKey.paragraphStyleRange.length,1);assert.equal(row.textKey.paragraphStyleRange[0].paragraphStyle.align,'left');
 row=clone(original);req=await request('BC猫','尾');await tools.replace(req);assert.equal(row.textKey.textStyleRange.at(-1).textStyle.fontPostScriptName,'Gamma');
 row=clone(original);req=await request('x','y');const oldHistory=history;await tools.replace(req);assert.equal(history,oldHistory);
 req=await request('猫','猫');await tools.replace(req);assert.equal(history,oldHistory);
 req=await request('猫','猫');row.textKey.textStyleRange[0].textStyle.size=32;
 await assert.rejects(tools.replace(req),/样式已改变/);assert.equal(history,oldHistory);row=clone(original);
 req=await request('猫','x');row.textKey.textStyleRange[0].textStyle.size=50;const oldWrites=writes;await assert.rejects(tools.replace(req),/样式已改变/);assert.equal(writes,oldWrites);
 row=clone(original);req=await request('猫','x');target.layer_ids=[22];await assert.rejects(tools.replace(req),/单选|改变/);target.layer_ids=[11];
 row=clone(original);req=await request('猫','x');failWrite=true;await assert.rejects(tools.replace(req),/写入失败/);assert.deepEqual(row,original);failWrite=false;
 row=clone(original);req=await request('猫','x');wrongStyle=true;await assert.rejects(tools.replace(req),/读回不一致/);assert.deepEqual(row,original);wrongStyle=false;
 req=await request('猫','x');failWrite=true;rollbackFail=true;await assert.rejects(tools.replace(req),error=>error.resultUnknown===true);failWrite=false;rollbackFail=false;
 row=clone(original);req=await request('猫','x');commitAckLost=true;
 await assert.rejects(tools.replace(req),error=>error.resultUnknown===true);
 assert.equal(row.textKey.textKey,'Ax😀\rBCx');commitAckLost=false;
 row=clone(original);row.textKey.textStyleRange[0].textStyle.fontAvailable=false;await assert.rejects(tools.read(),/缺失字体/);
 row=clone(original);row.textKey.kerningRange=[{from:0,to:1}];await assert.rejects(tools.read(),/字偶样式范围/);
 row=clone(original);row.textKey.textStyleRange[1].from=3;await assert.rejects(tools.read(),/样式范围/);
 row=clone(original);req=await request('猫','x');req.expires_at_ms=0;await assert.rejects(tools.replace(req),/已取消/);
 row=clone(original);let read=await tools.read();
 normalizeFontTags=true;
 const fontChange={target:read.target,expires_at_ms:Date.now()+5000,text:{revision:read.revision,
   value:row.textKey.textKey,origins:Array.from({length:row.textKey.textKey.length+1},(_,i)=>i),count:0,
   typography:{fontPostScriptName:'Sarasa-Gothic-SC-Regular',range:[1,2]}}};
 await tools.replace(fontChange);
 assert.deepEqual(row.textKey.textStyleRange.slice(0,2).map(r=>[r.from,r.to,r.textStyle.fontPostScriptName,r.textStyle.size]),
   [[0,1,'Alpha',12],[1,2,'Sarasa-Gothic-SC-Regular',12]]);
 row=clone(original);read=await tools.read();fontChange.text.revision=read.revision;wrongStyle=true;
 await assert.rejects(tools.replace(fontChange),/读回不一致/);assert.deepEqual(row,original);
 wrongStyle=normalizeFontTags=false;read=await tools.read();
 let mapped={target:read.target,text:{revision:read.revision,value:'X猫😀\rBC猫',origins:[0,1,2,3,4,5,6,7,8],count:1},expires_at_ms:Date.now()+5000};
 await tools.replace(mapped);assert.equal(row.textKey.textKey,'X猫😀\rBC猫');assert.equal(row.textKey.textStyleRange[1].textStyle.fontPostScriptName,'Beta');
 row=clone(original);read=await tools.read();mapped.text.revision=read.revision;mapped.text.origins=[1,0,2,3,4,5,6,7,8];const pre=writes;await assert.rejects(tools.replace(mapped),/计划无效/);assert.equal(writes,pre);
 row=clone(original);row.XMPMetadataAsUTF8='foreign';read=await tools.read();assert.equal(read.list_xmp,'foreign');
 const tagged={target:read.target,text:{revision:read.revision,value:row.textKey.textKey,origins:Array.from({length:row.textKey.textKey.length+1},(_,i)=>i),count:0,list_xmp:'foreign + list options'},expires_at_ms:Date.now()+5000};
 const taggedHistory=history;await tools.replace(tagged);assert.equal(history,taggedHistory+1);assert.equal(row.XMPMetadataAsUTF8,'foreign + list options');assert.equal(row.textKey.textKey,original.textKey.textKey);
 row=clone(original);read=await tools.read();fallbackGlyph=true;
 const bullet={target:read.target,text:{revision:read.revision,value:'◦ '+original.textKey.textKey,origins:[0,0,...Array.from({length:original.textKey.textKey.length+1},(_,i)=>i)],count:1},expires_at_ms:Date.now()+5000};
 await tools.replace(bullet);assert.equal(row.textKey.textStyleRange[0].textStyle.fontPostScriptName,'AvailableFallback');
 row=clone(original);read=await tools.read();bullet.text.revision=read.revision;wrongStyle=true;await assert.rejects(tools.replace(bullet),/读回不一致/);assert.deepEqual(row,original);wrongStyle=false;fallbackGlyph=false;
 row=clone(original);row.XMPMetadataAsUTF8='foreign + list options';read=await tools.read();tagged.text.revision=read.revision;
 read=await tools.read();tagged.text.revision=read.revision;tagged.text.list_xmp='new';row.XMPMetadataAsUTF8='externally changed';const staleWrites=writes;await assert.rejects(tools.replace(tagged),/样式已改变/);assert.equal(writes,staleWrites);
 read=await tools.read();tagged.text.revision=read.revision;wrongXmp=true;const prior=clone(row);await assert.rejects(tools.replace(tagged),/列表标记读回/);assert.deepEqual(row,prior);wrongXmp=false;
 read=await tools.read();tagged.text.revision=read.revision;tagged.text.list_xmp='x'.repeat(131073);await assert.rejects(tools.replace(tagged),/标记数据无效/);
 row=clone(original);req=await request('猫','x');let nativeCommits=0;
 ps.core.getActiveTool=async()=>({classId:'typeCreateOrEditTool',isModal:nativeCommits===0});
 ps.core.endModalToolState=async commit=>{assert.equal(commit,true);nativeCommits++;};
 await tools.replace(req);assert.equal(nativeCommits,1);assert.equal(row.textKey.textKey,'Ax😀\rBCx');
 row=clone(original);req=await request('猫','x');nativeCommits=0;
 ps.core.getActiveTool=async()=>({classID:'moveTool',isModal:true});const protectedWrites=writes;
 await assert.rejects(tools.replace(req),/结束当前PS工具/);assert.equal(nativeCommits,0);assert.equal(writes,protectedWrites);
 ps.core.getActiveTool=async()=>({classID:'typeVerticalCreateOrEditTool',isModal:nativeCommits===0});
 row=clone(original);req=await request('猫','x');row.textKey.textStyleRange[0].textStyle.size=30;
 await assert.rejects(tools.replace(req),/样式已改变/);assert.equal(nativeCommits,0);
 row=clone(original);req=await request('猫','x');ps.core.endModalToolState=async()=>{nativeCommits++;row.name='latest native edit';};
 await assert.rejects(tools.replace(req),/最新内容已保留/);assert.equal(row.name,'latest native edit');assert.equal(writes,protectedWrites);
 row=clone(original);req=await request('猫','x');nativeCommits=0;let toolReads=0;ps.core.getActiveTool=async()=>({classID:++toolReads===1?'typeCreateOrEditTool':'moveTool',isModal:true});await assert.rejects(tools.replace(req),/状态已改变/);assert.equal(nativeCommits,0);ps.core.getActiveTool=async()=>({classID:'typeVerticalCreateOrEditTool',isModal:true});
 row=clone(original);req=await request('猫','x');nativeCommits=0;ps.core.endModalToolState=async()=>{throw Error('unconfirmed');};
 await assert.rejects(tools.replace(req),error=>error.resultUnknown===true);assert.equal(writes,protectedWrites);
 row=clone(original);
 Object.assign(ps.app.activeDocument,{id:1,saved:true,historyStates:[{id:sceneHistory}],saveAs:{png(){throw Error('saveProof must own PNG writes');}}});
 ps.app.documents=[ps.app.activeDocument];
 ps.core.getActiveTool=async()=>({classID:'moveTool',isModal:false});
 req=await request('猫','XY');
 const proof={...req,command:'text.proof',id:'frame'};
 const priorCommits=commits;
 const resultProof=await tools.replace(proof);
 assert.equal(resultProof.restored,true);
 assert.equal(resultProof.history,sceneHistory);
 assert.equal(savedProof.id,'frame');
 assert.equal(savedProof.doc,1);
 assert.deepEqual(row,original);
 assert.equal(commits,priorCommits);
 ps.constants.LayerKind={GROUP:'group'};
 ps.app.activeDocument.layers=[{id:7,visible:true,kind:'group',layers:[{id:11,visible:true},{id:19,visible:true}]},
   {id:23,visible:true},{id:24,visible:false}];
 const initialVisibility=clone(ps.app.activeDocument.layers);
 const isolated={...proof,proof_isolated:true};
 assert.equal((await tools.replace(isolated)).isolated,true);
 assert.deepEqual(savedProof.layers.map(l=>l.visible),[true,false,false]);
 assert.deepEqual(savedProof.layers[0].layers.map(l=>l.visible),[true,false]);
 assert.deepEqual(ps.app.activeDocument.layers,initialVisibility);
 assert.deepEqual(row,original);
 proofSaveError=true;
 await assert.rejects(tools.replace(isolated),/save failed/);
 proofSaveError=false;
 assert.deepEqual(row,original);
 assert.deepEqual(ps.app.activeDocument.layers,initialVisibility);
 sceneHistory++;
 await assert.rejects(tools.replace({...req,proof_history:resultProof.history}),/画布自预览后已改变/);
 assert.equal(commits,priorCommits);
 sceneHistory--;
 await tools.replace({...req,proof_history:resultProof.history});
 assert.deepEqual(row,savedProof.row);
 assert.equal(commits,priorCommits+1);
 row=clone(original);
 row.textKey.textShape[0].char._value='box';
 row.textKey.orientation={_value:'horizontal'};
 row.textKey.warp={warpStyle:{_value:'warpNone'}};
 {
  const priorStyles=clone(row);
  for(const range of row.textKey.paragraphStyleRange)
   range.paragraphStyle.align={_enum:'alignmentType',_value:range.paragraphStyle.align};
  const pristine=clone(row);
  const scopedRead=await tools.read();
  assert.equal(scopedRead.scoped_list_supported,true);
  const body=pristine.textKey.textKey;
  const origins=Array.from({length:body.length+1},(_,i)=>i);
  const prefix='1.\t';
  const apply={target:scopedRead.target,id:'scoped-list-proof',command:'text.proof',expires_at_ms:Date.now()+5000,text:{
   revision:scopedRead.revision,value:prefix+body,origins:[0,0,0,...origins],count:1,list_xmp:'scoped-list-xmp',
   list_layout:{scoped:true,enabled:true,paragraphs:[
    {from:0,to:8,prefix:3,start:0,first:0,apply:true},
    {from:8,to:12,prefix:8,start:7,first:2,apply:false}]}}};
  const priorCommit=commits;
  scopedMeasurement=true;
  const checked=await tools.replace(apply);
  assert.equal(checked.restored,true);
  assert.deepEqual(row,pristine);
  assert.deepEqual(savedProof.row.textKey.paragraphStyleRange[1].paragraphStyle,pristine.textKey.paragraphStyleRange[1].paragraphStyle);
  assert.equal(savedProof.row.textKey.paragraphStyleRange[0].paragraphStyle.firstLineIndent._value,-15);
  await tools.replace({...apply,command:'text.replace',proof_history:checked.history});
  assert.equal(commits,priorCommit+1);
  assert.deepEqual(row,savedProof.row);
  const reopened=await tools.read();
  assert.equal(reopened.list_xmp,'scoped-list-xmp');
  const remove={target:reopened.target,expires_at_ms:Date.now()+5000,text:{
   revision:reopened.revision,value:body,origins:origins.map(i=>i+3),count:1,list_xmp:'cleared-list-xmp',
   list_layout:{scoped:true,enabled:false,paragraphs:[
    {from:0,to:5,prefix:0,start:0,first:0,apply:true},
    {from:5,to:9,prefix:5,start:7,first:2,apply:false}]}}};
  await tools.replace(remove);
  assert.equal(commits,priorCommit+2);
  assert.equal(row.textKey.textKey,body);
  assert.deepEqual(row.textKey.paragraphStyleRange[1],pristine.textKey.paragraphStyleRange[1]);
  assert.equal(row.textKey.paragraphStyleRange[0].paragraphStyle.startIndent._value,0);
  assert.equal(row.XMPMetadataAsUTF8,'cleared-list-xmp');
  scopedMeasurement=false;
  row=priorStyles;
 }
 const indentOriginal=clone(row);
 ps.app.activeDocument.resolution=300;
 read=await tools.read();
 assert.equal(read.paragraph_indents_supported,true);
 assert.equal(read.east_asian_paragraph_supported,true);
 const indent={target:read.target,command:'text.proof',id:'indent-frame',expires_at_ms:Date.now()+5000,
  text:{revision:read.revision,value:row.textKey.textKey,origins:Array.from({length:9},(_,i)=>i),count:0,
   typography:{range:[2,4],startIndent:12,endIndent:6,firstLineIndent:-3}}};
 const vectorIndent=await tools.prepareObject(indent,indent.text);
 assert.equal(vectorIndent.source.layer.text.paragraphStyleRange[0].paragraphStyle.firstLineIndent._value,-12.5);
 const composition={...indent.text};
 delete composition.typography;
 composition.typography_runs=[{range:[5,6],textEveryLineComposer:false,hangingRoman:true,
   hyphenateWordSize:8,justifyWord:[80,100,125],justifyLetter:[-5,0,10],justifyGlyph:[95,100,105],
   kinsokuSetName:'Soft',mojiKumiName:'Photoshop6MojiKumiNone',burasagari:'burasagariStandard',preferredKinsokuOrder:'pushOutFirst'}];
 const compositionSource=(await tools.prepareObject(indent,composition)).source.layer.text;
 assert.equal(compositionSource.paragraphStyleRange[0].paragraphStyle.textEveryLineComposer,undefined);
 const composedParagraph=compositionSource.paragraphStyleRange[1].paragraphStyle;
 assert.equal(composedParagraph.textEveryLineComposer,false);
 assert.equal(composedParagraph.justificationWordMaximum,1.25);
 assert.equal(composedParagraph.hyphenateWordSize,8);
 assert.equal(compositionSource.paragraphStyleRange[0].paragraphStyle.kinsokuSetName,undefined);
 for(const key of ['kinsokuSetName','mojiKumiName','burasagari','preferredKinsokuOrder']){
   assert.equal(composedParagraph[key]._enum,key);
   assert.equal(composedParagraph[key]._value,composition.typography_runs[0][key]);
 }
 await assert.rejects(tools.prepareObject(indent,{...composition,typography_runs:[{kinsokuSetName:'loose'}]}),/样式无效/);
 await tools.replace(indent);
 assert.deepEqual(row,indentOriginal);
 const projected=savedProof.row.textKey;
 assert.deepEqual(projected.textStyleRange,indentOriginal.textKey.textStyleRange);
 assert.deepEqual(projected.paragraphStyleRange[0].paragraphStyle,
  {align:'left',startIndent:{_unit:'pixelsUnit',_value:50},endIndent:{_unit:'pixelsUnit',_value:25},firstLineIndent:{_unit:'pixelsUnit',_value:-12.5}});
 assert.deepEqual(projected.paragraphStyleRange[1],indentOriginal.textKey.paragraphStyleRange[1]);
 await tools.replace({...indent,command:'text.replace',proof_history:sceneHistory});
 assert.deepEqual(row,savedProof.row);
 read=await tools.read(true);
 assert.equal(read.canvas_history,sceneHistory);
 assert.equal(read.fonts_available,true);
 const advanced={...indent,text:{...indent.text,revision:read.revision,typography:{
   range:[2,4],align:'justifyRight',hyphenate:true,autoKern:'opticalKern',
   color:[38,121,209],fontCaps:'smallCaps',ligature:true,underline:'underlineOnLeftInVertical'
 }}};
 const sourcePlan=(await tools.prepareObject(advanced,advanced.text)).source.layer.text;
 assert.equal(sourcePlan.textStyleRange.find(run=>run.from===2).textStyle.autoKern._value,'opticalKern');
 assert.equal(sourcePlan.paragraphStyleRange[0].paragraphStyle.align._value,'justifyRight');
 assert.equal(sourcePlan.paragraphStyleRange[0].paragraphStyle.hyphenate,true);
 const afterIndent=clone(row);
 await tools.replace(advanced);
 assert.deepEqual(row,afterIndent);
 assert.deepEqual(savedProof.row.textKey.textStyleRange,clone(sourcePlan.textStyleRange));
 assert.deepEqual(savedProof.row.textKey.paragraphStyleRange[1],afterIndent.textKey.paragraphStyleRange[1]);
 read=await tools.read(true);
 const kern={...indent,command:'text.replace',text:{...indent.text,revision:read.revision,
   typography:{contextualLigatures:true,figureStyle:'tabularOldStyle',fractions:true},kerning:[[1,0],[2,-85]]}};
 await tools.replace(kern);
 assert.deepEqual(row.textKey.kerningRange.map(span=>[span.from,span.to,span.kerning]),[[0,1,0],[1,2,-85]]);
 assert.equal(row.textKey.textStyleRange[0].textStyle.autoKern._value,'manual');
 read=await tools.read(true);
 assert.equal(read.kerning_supported,true);
 const originalWithKerns=clone(row);
 const shifted={...kern,command:'text.proof',text:{revision:read.revision,value:'X'+row.textKey.textKey,
   origins:[0,0,1,2,3,4,5,6,7,8],count:1,kerning:[[2,null]]}};
 await tools.replace(shifted);
 assert.deepEqual(row,originalWithKerns);
 assert.deepEqual(savedProof.row.textKey.kerningRange.map(span=>[span.from,span.to,span.kerning]),[[2,3,-85]]);
 assert.equal(savedProof.row.textKey.textStyleRange[0].textStyle.autoKern._value,'metricsKern');
 for(const mode of ['bad','merged']){
   row=clone(original);
   const snapshot=await tools.read(),value=snapshot.text;
   const last={target,command:'text.replace',expires_at_ms:Date.now()+5000,text:{
     revision:snapshot.revision,value,count:1,origins:Array.from({length:value.length+1},(_,i)=>i),
     typography_runs:[{range:[value.length-1,value.length],fontPostScriptName:'LastFont'}]}};
   mergeTerminal=mode;
   if(mode==='bad'){await assert.rejects(tools.replace(last),/读回不一致/);assert.deepEqual(row,original);}
   else{await tools.replace(last);assert.equal(row.textKey.textStyleRange.at(-1).textStyle.fontPostScriptName,'LastFont');}
   mergeTerminal=false;
 }
 // Multi-selected text layers read, atomic single-history mixed-color batch write, selection restore and rollback.
 {
   const makeMultiLayer=(id,name,itemIndex,text,runs)=>({
     layerID:id,name,itemIndex,layerKind:3,layerLocking:{protectAll:false},
     textKey:{_obj:'textLayer',textKey:text,
       textStyleRange:runs.map(([from,to,rgb])=>({_obj:'textStyleRange',from,to,textStyle:{fontPostScriptName:'Alpha',size:{_unit:'pointsUnit',_value:16},color:{_obj:'RGBColor',red:rgb[0],grain:rgb[1],blue:rgb[2]}}})),
       paragraphStyleRange:[{_obj:'paragraphStyleRange',from:0,to:text.length+1,paragraphStyle:{align:{_enum:'alignmentType',_value:'left'}}}],
       antiAlias:{_value:'antiAliasCrisp'},textClickPoint:{horizontal:{_unit:'percentUnit',_value:10},vertical:{_unit:'percentUnit',_value:20}},
       orientation:{_enum:'orientation',_value:'horizontal'},textShape:[{char:{_enum:'char',_value:'paint'},transform:{xx:1,yy:1}}],
       warp:{warpStyle:{_enum:'warpStyle',_value:'warpNone'}},kerningRange:[]}
   });
   const layers=new Map([
     [21,makeMultiLayer(21,'主标题',5,'限时特惠',[[0,2,[255,0,0]],[2,5,[0,80,255]]])],
     [22,makeMultiLayer(22,'副标题',8,'立即抢购',[[0,5,[255,0,0]]])]
   ]);
   let selectedIds=[21,22],activeId=21,multiHistory=0,multiCommits=0,multiRollbacks=0,failLayerId=0,savedLayers=null,dropEffects=0;
   const multiPs={
     constants:{DocumentMode:{RGB:2},BitsPerChannelType:{EIGHT:8}},
     app:{activeDocument:{id:9,width:1200,height:900,resolution:72,mode:2,bitsPerChannel:8,colorProfileName:'sRGB IEC61966-2.1'}},
     core:{getActiveTool:async()=>({classID:'moveTool',isModal:false}),
       executeAsModal:async fn=>fn({isCancelled:false,hostControl:{
         suspendHistory:async()=>{multiHistory++;savedLayers=clone(Object.fromEntries(layers));return 'mh';},
         resumeHistory:async(_,commit)=>{if(commit)multiCommits++;else{multiRollbacks++;for(const [k,v] of Object.entries(savedLayers))layers.set(Number(k),clone(v));selectedIds=[21,22];activeId=21;}}
       }})},
     action:{batchPlay:async commands=>commands.map(c=>{
       if(c._obj==='get'&&c._target[0]._ref==='historyState')return {ID:501};
       if(c._obj==='multiGet'){const id=c._target._ref[0]._id;return clone(layers.get(id));}
       if(c._obj==='select'){
         const id=c._target[0]._id;
         if(c.selectionModifier?._value==='addToSelection'){if(!selectedIds.includes(id))selectedIds.push(id);}
         else selectedIds=[id];
         activeId=id;return {};
       }
       if(c._obj==='set'){
         if(activeId===failLayerId)return {_obj:'error',message:'simulated multi write fail'};
         const cur=layers.get(activeId);
         if(c._target[0]._property==='layerEffects'){
           assert.equal(c._target[1]._id,activeId);
           assert.equal(c._target[2]._id,9);
           if(dropEffects!==activeId)cur.layerEffects=clone(c.to);
           return {};
         }
         cur.textKey={...cur.textKey,...clone(c.to)};
         return {};
       }
       return {};
     })}
   };
   const multiTarget=()=>({session:'ms',document_id:9,active_layer_id:activeId,layer_ids:[...selectedIds].sort((a,b)=>a-b)});
   const multiTools=createTextTools(multiPs,'ms',async()=>multiTarget(),async()=>({order:[22,21],rows:[]}),{});
   const mread=await multiTools.read(true);
   assert.equal(mread.multi_text,true);
   assert.equal(mread.layers.length,2);
   // Sorted by itemIndex descending (22 on top of 21)
   assert.deepEqual(mread.layers.map(l=>l.layer_id),[22,21]);
   const reqTarget=multiTarget();
   // Rollback test when second layer fails
   failLayerId=21;
   await assert.rejects(multiTools.replace({
     target:reqTarget,command:'text.replace',expires_at_ms:Date.now()+5000,
     text:{revision:mread.revision,multi_edits:[
       {layer_id:22,value:'立即抢购',origins:[0,1,2,3,4],count:0,typography_runs:[{range:[0,5],color:[10,180,90]}]},
       {layer_id:21,value:'限时特惠',origins:[0,1,2,3,4],count:0,typography_runs:[{range:[0,2],color:[10,180,90]}]}
     ]}
   }),/simulated multi write fail/);
   assert.equal(multiRollbacks,1);
   assert.equal(layers.get(22).textKey.textStyleRange[0].textStyle.color.red,255);
   // Full atomic commit test: recolor ONLY red runs across both layers, leaving blue run untouched!
   failLayerId=0;
   const out=await multiTools.replace({
     target:reqTarget,command:'text.replace',expires_at_ms:Date.now()+5000,
     text:{revision:mread.revision,multi_edits:[
       {layer_id:22,value:'立即抢购',origins:[0,1,2,3,4],count:0,typography_runs:[{range:[0,5],color:[10,180,90]}]},
       {layer_id:21,value:'限时特惠',origins:[0,1,2,3,4],count:0,typography_runs:[{range:[0,2],color:[10,180,90]}]}
     ]}
   });
   assert.deepEqual(out,{verified:true,count:2,layer_ids:[22,21]});
   assert.equal(multiCommits,1);
   assert.deepEqual(multiTarget(),reqTarget);
   assert.equal(Math.round(layers.get(22).textKey.textStyleRange[0].textStyle.color.grain),180);
   assert.equal(Math.round(layers.get(21).textKey.textStyleRange[0].textStyle.color.grain),180);
   assert.equal(Math.round(layers.get(21).textKey.textStyleRange[1].textStyle.color.blue),255);

   // Copy a mixed source, then edit it. A paste must use the captured styles
   // without copying the original string or splitting a target surrogate pair.
   multiPs.constants.LayerKind={TEXT:'text'};
   const doc=multiPs.app.activeDocument;
   Object.defineProperty(doc,'activeLayers',{get:()=>selectedIds.map(id=>({id,kind:'text',parent:null}))});
   doc.activeHistoryState={id:501};
   const routes=require('../uxp/offline-probe/src/clipboard.js').createClipboardRoutes(
     multiPs,'ms',async()=>multiTarget(),{available:()=>false,contents:()=>null},
     {styleClipboard:()=>true,execute:async (request,{effects,check})=>{
       check();
       assert.equal(request.command,'copyStyle');
       assert.deepEqual(effects,layers.get(activeId).layerEffects);
       assert.deepEqual(effects.dropShadow,{enabled:true});
       return {verified:true,count:1};
     }},null,'24.0.1',multiTools);
   const req=()=>({target:multiTarget(),command:'pasteStyle',expires_at_ms:Date.now()+5000});
   selectedIds=[21];activeId=21;
   const copy=await routes.clipboardSmartCopy({direct:'shape.copyFill'},req());
   assert.equal(copy.command,'shape.copyFill');
   assert.equal(copy.last_paste_command,'text.format');
   assert.equal(copy.text_format,true);
   assert.equal(routes.hasKnownStyleClipboard(),false);
   assert(!JSON.stringify(copy).includes('限时特惠'));
   const copiedColor=clone(layers.get(21).textKey.textStyleRange[0].textStyle.color);
   layers.get(21).textKey.textStyleRange[0].textStyle.color.red=191;
   layers.set(22,makeMultiLayer(22,'target',8,'A😀BC\rD',[[0,8,[2,3,4]]]));
   selectedIds=[22];activeId=22;
   assert.deepEqual((await routes.clipboardOptions('paste')).commands,['pasteStyle']);
   assert.equal((await routes.pasteTextFormat(req())).count,1);
   const pasted=layers.get(22).textKey;
   assert.equal(pasted.textKey,'A😀BC\rD');
   assert.deepEqual(pasted.textStyleRange.map(r=>[r.from,r.to]),[[0,3],[3,8]]);
   assert.deepEqual(pasted.textStyleRange[0].textStyle.color,copiedColor);
   assert.equal(pasted.textStyleRange[1].textStyle.color.blue,255);
   assert.deepEqual(pasted.paragraphStyleRange.map(r=>[r.from,r.to]),[[0,6],[6,8]]);
   selectedIds=[21,22];activeId=21;
   const both=req(),original=clone(Object.fromEntries(layers)),before=multiHistory;
   layers.get(22).layerLocking.protectAll=true;
   await assert.rejects(routes.pasteTextFormat(both),/解锁/);
   layers.get(22).layerLocking.protectAll=false;
   layers.get(22).layerKind=1;
   await assert.rejects(routes.pasteTextFormat(both),/普通文字/);
   layers.get(22).layerKind=3;
   await assert.rejects(routes.pasteTextFormat({...both,expires_at_ms:0}),/取消/);
   await assert.rejects(routes.pasteTextFormat({...both,target:{...both.target,session:'old'}}),/文字/);
   assert.equal(multiHistory,before);
   failLayerId=22;
   await assert.rejects(routes.pasteTextFormat(both),/simulated multi write fail/);
   assert.deepEqual(Object.fromEntries(layers),original);
   assert.deepEqual(multiTarget(),both.target);
   failLayerId=0;
   assert.equal((await routes.pasteTextFormat(both)).count,2);
   assert.deepEqual(multiTarget(),both.target);
   assert.equal(multiHistory,before+2);
   // Both orders of D+C reach the same route. Keep the previous brush
   // when effects are missing. Verify a frozen copy and atomic rollback.
   selectedIds=[21];activeId=21;
   const combined=()=>routes.clipboardSmartCopy({direct:'shape.copyFillStyle'},req());
   assert.deepEqual((await combined()).commands,[]);
   layers.get(21).layerEffects={gradientFill:{enabled:true,angle:35},dropShadow:{enabled:true}};
   const pair=async direct=>{
     const first=await routes.clipboardSmartCopy({direct},req());
     assert.match(first.pair_token,/^ms:clipboard:/);
     return ()=>routes.clipboardSmartCopy({cache_token:first.pair_token,target:first.target,
       command:'shape.copyFillStyle'},req());
   };
   for(const direct of ['shape.copyFill','copyStyle']){
     const next=await pair(direct);
     assert.equal((await next()).text_effects,true);
     await assert.rejects(next,/已过期/);
     const stale=await pair(direct);
     doc.activeHistoryState.id++;
     await assert.rejects(stale,/历史已改变/);
     const moved=await pair(direct);
     selectedIds=[22];activeId=22;
     await assert.rejects(moved,/目标或历史已改变/);
     selectedIds=[21];activeId=21;
   }
   const dual=await combined();
   assert.equal(dual.text_format,true);
   assert.equal(dual.text_effects,true);
   assert(!JSON.stringify(dual).includes('gradientFill'));
   assert.equal(routes.hasKnownStyleClipboard(),false);
   layers.get(21).layerEffects.gradientFill.angle=72;
   selectedIds=[21,22];activeId=21;
   const oldLayers=clone(Object.fromEntries(layers)),oldCommits=multiCommits;
   dropEffects=22;
   await assert.rejects(routes.pasteTextFormat(req()),/效果读回/);
   assert.deepEqual(Object.fromEntries(layers),oldLayers);
   assert.deepEqual(multiTarget(),both.target);
   assert.equal(multiCommits,oldCommits);
   dropEffects=0;
   const dualPaste=await routes.pasteTextFormat(req());
   assert.equal(dualPaste.count,2);
   assert.equal(dualPaste.text_effects,true);
   assert.equal(multiCommits,oldCommits+1);
   assert.deepEqual(multiTarget(),both.target);
   for(const id of [21,22]){
     assert.equal(layers.get(id).layerEffects.gradientFill.angle,35);
     assert.equal(layers.get(id).textKey.textKey,oldLayers[id].textKey.textKey);
   }
   // On the same text layer, C copies only effects and replaces the text brush.
   selectedIds=[21];activeId=21;
   layers.get(21).layerEffects={dropShadow:{enabled:true}};
   const effectsCopy=await routes.clipboardSmartCopy({direct:'copyStyle'},req());
   assert.equal(effectsCopy.command,'copyStyle');
   assert.equal(effectsCopy.text_format,undefined);
   assert.equal(routes.hasKnownStyleClipboard(),true);
   assert.equal(routes.pasteTextFormat(both),null);
 }
 console.log('Text tools: mixed styles, UTF-16, rollback, multi-text batch, and shared draft proof and write passed');
})().catch(error=>{console.error(error);process.exitCode=1;});
