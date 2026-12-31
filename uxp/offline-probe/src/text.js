const createTableTools=require('./table.js');
const {effectPayload}=require('./core.js');

function createTextTools(ps,session,capture,readTree,options={}) {
  let snapshot=null,serial=0,reference=options.canvasReference;
  const canReference=doc=>reference ? reference.available(doc) : typeof ps.imaging?.getPixels==='function'||canProof(doc);
  const indents=['startIndent','endIndent','firstLineIndent'];
  const paragraphDistances=['spaceBefore','spaceAfter',...indents];
  const hyphenationFields={hyphenateWordSize:[1,99],hyphenatePreLength:[0,99],hyphenatePostLength:[0,99],hyphenateLimit:[0,99],hyphenationZone:[0,1296]};
  const justificationFields={justifyWord:['Word',0,1000],justifyLetter:['Letter',-100,500],justifyGlyph:['Glyph',50,200]};
  const paragraphSwitches=['hyphenate','hyphenateCapitalized','hangingRoman','textEveryLineComposer'];
  const eastAsianParagraph={
    kinsokuSetName:['None','Soft','Hard'],
    mojiKumiName:['Photoshop6MojiKumiNone','Photoshop6MojiKumiSet1','Photoshop6MojiKumiSet2','Photoshop6MojiKumiSet3','Photoshop6MojiKumiSet4'],
    burasagari:['burasagariNone','burasagariStandard','burasagariStrong'],
    preferredKinsokuOrder:['pushIn','pushOutFirst','pushOut']
  };
  function supportsEastAsianParagraph(raw){
    // Default paragraph settings can be omitted from a valid descriptor.
    // Verify the requested values during the existing transaction readback.
    return Array.isArray(raw?.paragraphStyleRange) && raw.paragraphStyleRange.length>0 &&
      raw.paragraphStyleRange.every(row=>row?.paragraphStyle && typeof row.paragraphStyle==='object');
  }
  const paragraphComposition=[...paragraphSwitches,...Object.keys(hyphenationFields),...Object.keys(justificationFields),...Object.keys(eastAsianParagraph)];
  const paragraphFields=[...paragraphDistances,'align',...paragraphComposition];
  const scales=['horizontalScale','verticalScale'];
  const switches=['syntheticBold','syntheticItalic','ligature','noBreak',...paragraphSwitches,'contextualLigatures','stylisticAlternates',
    'swash','titling','ornaments','fractions','ordinals'];
  const enums={
    align:['left','center','right','justifyLeft','justifyCenter','justifyRight','justifyAll'],
    autoKern:['metricsKern','opticalKern'],
    fontCaps:['normal','allCaps','smallCaps'],
    baseline:['normal','superScript','subScript'],
    underline:['underlineOff','underlineOnLeftInVertical','underlineOnRightInVertical'],
    strikethrough:['strikethroughOff','xHeightStrikethroughOn'],
    figureStyle:['normal','proportionalLining','tabularLining','proportionalOldStyle','tabularOldStyle'],
    ...eastAsianParagraph
  };
  const hyphenationDefaults={hyphenateLimit:0,hyphenateCapitalized:true,hyphenationZone:36,
    hyphenatePreLength:2,hyphenatePostLength:2,hyphenateWordSize:6};
  const clone=value=>JSON.parse(JSON.stringify(value));
  const stable=value=>JSON.stringify(value,(key,item)=>item&&!Array.isArray(item)&&typeof item==='object'?Object.fromEntries(Object.keys(item).sort().map(key=>[key,item[key]])):item);
  const same=(a,b)=>stable(a)===stable(b);
  const sameTarget=(a,b)=>a?.session===b?.session&&a.document_id===b.document_id&&a.active_layer_id===b.active_layer_id&&a.layer_ids.join(',')===b.layer_ids.join(',');
  async function batch(commands) {
    const rows=await ps.action.batchPlay(commands,{});
    const sequence=commands.map(c=>c._obj).join('/');
    if(!Array.isArray(rows))throw Error('Photoshop 未返回文字操作结果（'+sequence+'）');
    const failed=rows.findIndex(row=>!row||row._obj==='error');
    if(failed>=0){
      const failure=rows[failed],op=commands[failed]?._obj;
      throw Error((op==='set'?'文本写入失败：':'文本读取失败：')+(failure?.message||'Photoshop rejected command')+
        ' ('+op+' '+(failure?.result??'')+'，'+(failed+1)+'/'+commands.length+')');
    }
    if(rows.length!==commands.length)throw Error('文本读取或写入结果不完整（'+sequence+'，'+rows.length+'/'+commands.length+'）');
    return rows;
  }
  const ref=target=>[{_ref:'layer',_id:target.active_layer_id},{_ref:'document',_id:target.document_id}];
  const historyRequest=()=>({_obj:'get',_target:[{_ref:'historyState',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'silent'}});
  const {tableAnchor,prepareTable,verifyTextUpdate}=createTableTools(ps,session,{
    capture,historyRequest,descriptorCommands,batch,sameTarget,same,prepareTextObject
  });
  async function menuSource(context) {
    if(context.kind!=='smart'||context.locked||context.layer_ids.length!==1)return null;
    const active=await capture();
    if(active.document_id!==context.document_id||active.layer_ids.length!==1||active.active_layer_id!==context.layer_ids[0])return null;
    const property=key=>({_obj:'get',_target:[{_ref:'property',_property:key},...ref(active)],_options:{dialogOptions:'silent'}});
    const [before,metadata,embedded,after]=await batch([historyRequest(),property('XMPMetadataAsUTF8'),property('smartObject'),historyRequest()]);
    const xmp=metadata.XMPMetadataAsUTF8,object=embedded.smartObject;
    if(typeof xmp!=='string'||xmp.length>2097152||!xmp.includes('https://15100px.menu/ns/text-object/1.0/')||
       object?.placed?._value!=='vectorData'||object.linked===true||!Number.isSafeInteger(before.ID)||before.ID!==after.ID||
       !sameTarget(await capture(),active))return null;
    const [current]=await batch([historyRequest()]);
    return current.ID===before.ID?xmp:null;
  }
  function layerDescriptorCommand(documentId,layerId,withIndex=false,withEffects=false) {
    const fields=['layerID','name','layerKind','layerLocking','textKey'];
    if(withIndex)fields.push('itemIndex');
    if(withEffects)fields.push('layerEffects');
    return {_obj:'multiGet',_target:{_ref:[{_ref:'layer',_id:layerId},{_ref:'document',_id:documentId}]},
      extendedReference:[fields],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}};
  }
  function checkMultiRow(layerId,row) {
    if(!row||row.layerID!==layerId||row.layerKind!==3)throw Error('多选文字排版仅支持普通文字图层');
    if(row.layerLocking&&Object.entries(row.layerLocking).some(([key,value])=>key!=='_obj'&&value===true))throw Error('请先解锁所有选中的文字图层');
    if(!row.textKey||typeof row.textKey.textKey!=='string')throw Error('多选文字图层内容无效');
    if(row.textKey.textKey.length>20000)throw Error('正文超过 20,000 个 UTF-16 代码单元');
    if(JSON.stringify(row.textKey).length>524288)throw Error('文字样式描述超过 524,288 个 UTF-16 代码单元');
    kernings(row.textKey);
    const result=clone(row);
    for(const key of ['textStyleRange','paragraphStyleRange'])result.textKey[key]=styleRuns(result.textKey,key);
    return result;
  }
  async function multiDescriptors(target,stamp=null,withIndex=false,allowSingle=false,withEffects=false) {
    if(target?.session!==session||!Array.isArray(target.layer_ids)||target.layer_ids.length<(allowSingle?1:2))throw Error('请选择至少两个文字图层');
    if(target.layer_ids.length>64)throw Error('多选文字排版最多支持 64 个文字图层');
    const reads=target.layer_ids.map(id=>layerDescriptorCommand(target.document_id,id,withIndex,withEffects));
    const rows=await batch(stamp?[historyRequest(),...reads,historyRequest()]:reads);
    const items=stamp?rows.slice(1,1+reads.length):rows;
    if(stamp){
      if(!Number.isSafeInteger(rows[0].ID)||rows[0].ID!==rows[rows.length-1].ID)throw Error('读取期间画布已改变，请重新读取');
      stamp.history=rows[0].ID;
    }
    const checked=items.map((row,i)=>checkMultiRow(target.layer_ids[i],row));
    if(!sameTarget(await capture(),target))throw Error('文字目标已改变，请重新读取');
    return checked;
  }
  function descriptorCommands(target) {
    if(target?.session!==session||target.layer_ids.length!==1)throw Error('请单选一个文字图层');
    return [{_obj:'multiGet',_target:{_ref:ref(target)},extendedReference:[['layerID','name','layerKind','layerLocking','textKey']],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}},
      {_obj:'get',_target:[{_ref:'property',_property:'XMPMetadataAsUTF8'},...ref(target)],_options:{dialogOptions:'silent'}}];
  }
  async function descriptor(target,objects=false,stamp=null) {
    const read=descriptorCommands(target);
    const rows=await batch(stamp?[historyRequest(),...read,historyRequest()]:read);
    const [row,metadata]=stamp?rows.slice(1,3):rows;
    if(stamp){
      if(!Number.isSafeInteger(rows[0].ID)||rows[0].ID!==rows[3].ID)throw Error('读取期间画布已改变，请重新读取');
      stamp.history=rows[0].ID;
    }
    return checkedDescriptor(target,row,metadata,objects,stamp);
  }
  async function checkedDescriptor(target,row,metadata,objects=false,stamp=null) {
    if(metadata.XMPMetadataAsUTF8!==undefined&&typeof metadata.XMPMetadataAsUTF8!=='string')throw Error('图层元数据读取结果无效');
    row.XMPMetadataAsUTF8=metadata.XMPMetadataAsUTF8||'';
    if(row.layerID!==target.active_layer_id||![3,...(objects?[5]:[])].includes(row.layerKind))throw Error('请单选一个文字图层或本工具的文字对象');
    if(row.layerLocking&&Object.entries(row.layerLocking).some(([key,value])=>key!=='_obj'&&value===true))throw Error('请先解锁文字图层');
    if(row.layerKind===5){
      if(row.XMPMetadataAsUTF8.length>2097152)throw Error('文字对象源超出上限');
      const query={_obj:'get',_target:[{_ref:'property',_property:'smartObjectMore'},...ref(target)],_options:{dialogOptions:'silent'}};
      const object={...query,_target:[{_ref:'property',_property:'smartObject'},...ref(target)]};
      const [more,embedded,check]=await batch(stamp?[query,object,historyRequest()]:[query,object]);
      if(embedded.smartObject?.placed?._value!=='vectorData'||embedded.smartObject.linked===true)
        throw Error('选中的图层没有嵌入矢量文字源');
      row.smartObjectMore=more.smartObjectMore;
      if(stamp&&check.ID!==stamp.history||!sameTarget(await capture(),target))throw Error('文字对象目标已改变');
      return clone(row);
    }
    if(!row.textKey||typeof row.textKey.textKey!=='string')throw Error('请单选一个文字图层');
    if(row.textKey.textKey.length>20000)throw Error('正文超过 20,000 个 UTF-16 代码单元');
    if(JSON.stringify(row.textKey).length>524288)throw Error('文字样式描述超过 524,288 个 UTF-16 代码单元');
    kernings(row.textKey);
    if(!sameTarget(await capture(),target))throw Error('文字目标已改变，请重新读取');
    const result=clone(row);
    for(const key of ['textStyleRange','paragraphStyleRange'])result.textKey[key]=styleRuns(result.textKey,key);
    return result;
  }
  function styleRuns(raw,key) {
    const ranges=raw[key];let end=0;
    if(!Array.isArray(ranges)||!ranges.length||ranges.length>1024)throw Error('文本样式范围不完整');
    const field=key==='textStyleRange'?'textStyle':'paragraphStyle',base=styleSignature(ranges[0]?.[field]?.baseParentStyle),normalized=[];
    for(const range of ranges) {
      if(!range[field]||typeof range[field]!=='object')throw Error('文本样式范围不完整');
      if(key==='textStyleRange'&&(range.textStyle?.fontAvailable===false||range.textStyle?.baseParentStyle?.fontAvailable===false))throw Error('文本包含缺失字体，请先在PS中处理');
      const previous=normalized[normalized.length-1];
      // PS may repeat the same complete style range after reopening a PSD.
      if(previous&&range.from===previous.from&&range.to===previous.to&&range[field].styleSheetHasParent===previous[field].styleSheetHasParent&&same({...base,...styleSignature(previous[field])},{...base,...styleSignature(range[field])}))continue;
      if(!Number.isInteger(range.from)||!Number.isInteger(range.to)||range.from!==end||range.to<=end||range.to>raw.textKey.length+1)throw Error('文本样式范围不完整');
      end=range.to;normalized.push(range);
    }
    if(end<raw.textKey.length)throw Error('文本样式范围不完整');
    return normalized;
  }
  function applyTypography(text,style,resolution) {
    if(!style||typeof style!=='object'||Array.isArray(style)||!Object.keys(style).length)throw Error('排版参数无效');
    const {range,...fields}=style;
    if(!Object.keys(fields).length)throw Error('缺少排版字段');
    let paragraphs;
    if(range!==undefined){
      const value=text.textKey;
      if(!Array.isArray(range)||range.length!==2||!range.every(Number.isInteger)||range[0]<0||range[0]>=range[1]||range[1]>value.length+1||
          range.some(offset=>offset<value.length&&/[\uDC00-\uDFFF]/.test(value[offset])))throw Error('排版选区已改变');
      const first=range[0]===0?0:value.lastIndexOf('\r',range[0]-1)+1;
      const lineEnd=value.indexOf('\r',range[1]-1);
      paragraphs=[first,lineEnd<0?value.length+1:lineEnd+1];
      function split(field,span) {
        text[field+'Range']=text[field+'Range'].flatMap(row=>{
          const stops=[row.from,...span.filter(i=>i>row.from&&i<row.to),row.to];
          return stops.slice(1).map((to,i)=>({...row,from:stops[i],to,[field]:{...row[field]}}));
        });
      }
      const keys=Object.keys(fields);
      if(keys.some(key=>!paragraphFields.includes(key)))split('textStyle',range);
      if(keys.some(key=>paragraphFields.includes(key)))split('paragraphStyle',paragraphs);
    }
    for(const [key,value] of Object.entries(fields)) {
      const paragraph=paragraphFields.includes(key),scale=scales.includes(key);
      const auto=key==='leading'&&value==='auto';
      const hyphen=Object.prototype.hasOwnProperty.call(hyphenationFields,key);
      const justify=Object.prototype.hasOwnProperty.call(justificationFields,key);
      if(key==='fontPostScriptName'){
        if(typeof value!=='string'||!value.length||value.length>200||/[\x00-\x1f]/.test(value))throw Error('字体名称无效');
      }else if(key==='tracking'){
        if(!Number.isInteger(value)||Math.abs(value)>1000)throw Error('字距超出范围');
      }else if(Object.prototype.hasOwnProperty.call(enums,key)){
        if(!enums[key].includes(value))throw Error('字符或段落样式无效');
      }else if(switches.includes(key)){
        if(typeof value!=='boolean')throw Error('排版开关无效');
      }else if(hyphen){
        const [low,high]=hyphenationFields[key];
        if(!Number.isFinite(value)||value<low||value>high||(key!=='hyphenationZone'&&!Number.isInteger(value)))throw Error('断字数值超出范围');
      }else if(justify){
        const [,low,high]=justificationFields[key];
        if(!Array.isArray(value)||value.length!==3||value.some((n,i)=>!Number.isFinite(n)||n<low||n>high||(i&&n<value[i-1])))
          throw Error('两端对齐参数需要按最小、理想、最大排列');
      }else if(key==='color'){
        if(!Array.isArray(value)||value.length!==3||!value.every(v=>Number.isInteger(v)&&v>=0&&v<=255)||
            ps.app.activeDocument.mode!==ps.constants.DocumentMode.RGB||
            ps.app.activeDocument.bitsPerChannel!==ps.constants.BitsPerChannelType.EIGHT||
            ps.app.activeDocument.colorProfileName!=='sRGB IEC61966-2.1')throw Error('文字取色需要 sRGB 8 位文档');
      }else if(scale){
        if(!Number.isFinite(value)||value<1||value>1000)throw Error('字符缩放超出范围');
      }else if(!auto&&((!paragraph&&!['size','leading','baselineShift'].includes(key))||!Number.isFinite(value)
                ||value<(['firstLineIndent','baselineShift'].includes(key)?-1296:0)||value>1296||(['size','leading'].includes(key)&&!value)))throw Error('排版数值无效');
      const field=paragraph?'paragraphStyle':'textStyle';
      const span=paragraph?paragraphs:range;
      for(const row of text[field+'Range']) {
        if(span&&(row.from>=span[1]||row.to<=span[0]))continue;
        const target=row[field];
        if(key==='fontPostScriptName'||key==='tracking'||switches.includes(key)||hyphen)target[key]=value;
        else if(justify){
          const prefix='justification'+justificationFields[key][0];
          ['Minimum','Desired','Maximum'].forEach((part,i)=>{target[prefix+part]=Math.fround(value[i]/100);});
        }
        else if(Object.prototype.hasOwnProperty.call(enums,key))target[key]={_enum:key==='align'?'alignmentType':key,_value:value};
        else if(key==='color'){
          // The text engine stores normalized RGB channels as single-precision values.
          const [red,grain,blue]=value.map(channel=>Math.fround(channel/255)*255);
          target.color={_obj:'RGBColor',red,grain,blue};
        }
        // Photoshop stores the fraction at single precision, then reports percent.
        else if(scale)target[key]=Math.fround(value/100)*100;
        else if(auto){target.autoLeading=true;delete target.leading;delete target.impliedLeading;}
        else{
          const inheritedUnit=target[key]?._unit||target.baseParentStyle?.[key]?._unit||text.textStyleRange?.[0]?.textStyle?.baseParentStyle?.[key]?._unit;
          const unit=inheritedUnit==='pointsUnit'?'pointsUnit':'pixelsUnit';
          // Photoshop stores these distances as single-precision values.
          target[key]={_unit:unit,_value:Math.fround(unit==='pixelsUnit'?value*resolution/72:value)};
          if(key==='leading')target.autoLeading=false;
          delete target[key==='size'?'impliedFontSize':'implied'+key[0].toUpperCase()+key.slice(1)];
        }
      }
    }
  }
  function plannedStyles(params) {
    if(params.typography_runs===undefined)return params.typography?[params.typography]:[];
    if(params.typography!==undefined||!Array.isArray(params.typography_runs)||!params.typography_runs.length||
       params.typography_runs.length>256||params.typography_runs.some(run=>!run||typeof run!=='object'||Array.isArray(run)))
      throw Error('多范围排版草稿无效');
    return params.typography_runs;
  }
  function plan(raw,params,resolution,sourceWidth,frame) {
    if(params&&Object.prototype.hasOwnProperty.call(params,'value')) {
      const value=params.value,origins=params.origins;
      if(typeof value!=='string'||!value.length||value.length>20000||/[\n\0]/.test(value)||!Number.isInteger(params.count)||params.count<0||params.count>40001||
          !Array.isArray(origins)||origins.length!==value.length+1||origins.some((origin,index)=>!Number.isInteger(origin)||origin<0||origin>raw.textKey.length||index>0&&origin<origins[index-1]))throw Error('文字预览计划无效');
      for(const char of value)if(char.length===1&&char.charCodeAt(0)>=0xd800&&char.charCodeAt(0)<=0xdfff)throw Error('文字包含不完整的Unicode字符');
      if(params.text_kind!==undefined)raw=convertedText(raw,params,frame);
      const styles=plannedStyles(params);
      const includes=key=>styles.some(run=>Object.prototype.hasOwnProperty.call(run,key));
      if(Object.keys(eastAsianParagraph).some(includes)&&(!supportsEastAsianParagraph(raw)||!canIndent(raw)))
        throw Error('东亚段落排版需要支持的水平段落文字');
      if(indents.some(includes)){
        if(!canIndent(raw))throw Error('段落缩进需要水平段落文字');
        if(params.list_layout&&['startIndent','firstLineIndent'].some(includes))throw Error('列表的左缩进和首行缩进由列表层级控制');
      }
      if(includes('align')&&(raw.orientation?._value!=='horizontal'||params.list_layout))throw Error('段落对齐需要普通水平文字');
      if((styles.some(run=>typeof run.align==='string'&&run.align.startsWith('justify'))||paragraphComposition.some(includes))&&(!canIndent(raw)||params.list_layout))
        throw Error('两端对齐和断字需要水平段落文字');
      const mapped=mappedText(raw,value,origins);
      for(const style of styles)applyTypography(mapped,style,resolution??ps.app.activeDocument.resolution);
      if(mapped.textStyleRange.length>1024||mapped.paragraphStyleRange.length>1024)throw Error('排版草稿产生过多样式范围');
      if(params.box_size!==undefined){
        const size=params.box_size;
        if(!boxSize(raw)||!Array.isArray(size)||size.length!==2||size.some(side=>!Number.isFinite(side)||side<1||side>100000))throw Error('当前文字框无法调整尺寸');
        mapped.textShape=clone(raw.textShape);
        const bounds=mapped.textShape[0].bounds;
        bounds.right=Math.fround(bounds.left+size[0]);bounds.bottom=Math.fround(bounds.top+size[1]);
      }
      if(params.box_shift_x!==undefined){
        const shift=params.box_shift_x,anchor=raw.textClickPoint?.horizontal;
        const documentWidth=sourceWidth??ps.app.activeDocument.width;
        if(!params.box_size||!Number.isFinite(shift)||Math.abs(shift)>100000||anchor?._unit!=='percentUnit'||
           !Number.isFinite(anchor._value)||!Number.isFinite(documentWidth)||documentWidth<=0)throw Error('当前文字框无法移动左边缘');
        const res=resolution??ps.app.activeDocument.resolution;
        const ptToPx=(Number.isFinite(res)&&res>0?res:72)/72;
        mapped.textClickPoint=clone(raw.textClickPoint);
        mapped.textClickPoint.horizontal._value=Math.fround(anchor._value+100*(shift*ptToPx)/documentWidth);
      }
      if(params.text_kind==='paint')mapped.textShape=clone(raw.textShape);
      if(params.text_kind==='box')mapped.textClickPoint=clone(raw.textClickPoint);
      if(params.kerning!==undefined){
        if(!canKern(raw)||params.list_layout||!Array.isArray(params.kerning)||!params.kerning.length||params.kerning.length>256)
          throw Error('手动字偶微调需要支持的水平文字');
        const pairs=kernings(mapped);
        let last=0;
        for(const entry of params.kerning){
          if(!Array.isArray(entry)||entry.length!==2||!Number.isInteger(entry[0])||entry[0]<=last||
              entry[1]!==null&&(!Number.isInteger(entry[1])||Math.abs(entry[1])>1000))throw Error('字偶草稿无效');
          const [end,amount]=entry,start=pairStart(value,end);
          if(start<0)throw Error('请把光标放在同一段的两个字符之间');
          if(amount===null)pairs.delete(start);else pairs.set(start,{_obj:'kerningRange',from:start,to:end,kerning:amount});
          last=end;
        }
        mapped.kerningRange=Array.from(pairs.values()).sort((a,b)=>a.from-b.from);
      }
      if(mapped.kerningRange)applyKerningModes(mapped,params.typography?.autoKern);
      return {value:mapped,count:styles.length||params.kerning||params.text_kind?Math.max(1,params.count):params.count,origins};
    }
    if(!params||typeof params.find!=='string'||!params.find||params.find.length>200||typeof params.replacement!=='string'||params.replacement.length>500)throw Error('查找内容不能为空，查找／替换内容超出上限');
    const find=params.find.replace(/\r\n|\n/g,'\r'),replacement=params.replacement.replace(/\r\n|\n/g,'\r');
    for(const char of find+replacement)if(char.length===1&&char.charCodeAt(0)>=0xd800&&char.charCodeAt(0)<=0xdfff)throw Error('文字包含不完整的Unicode字符');
    const text=raw.textKey,origins=[],parts=[];let cursor=0,count=0,hit,lastHit=-1;
    function append(from,to){parts.push(text.slice(from,to));for(let i=from;i<to;i++)origins.push(i);}
    while((hit=text.indexOf(find,cursor))!==-1) {
      append(cursor,hit);parts.push(replacement);for(let i=0;i<replacement.length;i++)origins.push(hit);
      cursor=hit+find.length;lastHit=hit;count++;
      if(origins.length>20000)throw Error('替换后的文本超过20000字符');
    }
    append(cursor,text.length);origins.push(cursor<text.length?text.length:(lastHit>=0?lastHit:text.length));
    const value=parts.join('');
    if(!value.length||value.length>20000)throw Error('替换后的文本为空或超过20000字符');
    const mapped=mappedText(raw,value,origins);
    if(mapped.kerningRange)applyKerningModes(mapped);
    return {value:mapped,count,origins};
  }
  const lowSurrogate=code=>code>=0xdc00&&code<=0xdfff;
  function pairStart(text,end){
    if(end<=0||end>=text.length||lowSurrogate(text.charCodeAt(end))||text[end]==='\r'||text[end-1]==='\r')return -1;
    return end-(lowSurrogate(text.charCodeAt(end-1))?2:1);
  }
  function kernings(raw){
    const rows=raw.kerningRange??[],pairs=new Map(),text=raw.textKey;
    if(!Array.isArray(rows)||rows.length>20000)throw Error('字偶样式范围无效');
    let previous=0;
    for(const row of rows){
      if(row?._obj!=='kerningRange'||!Number.isInteger(row.from)||!Number.isInteger(row.to)||
          !Number.isInteger(row.kerning)||row.from<previous||row.to<=row.from||row.to>text.length)
        throw Error('字偶样式范围无效');
      for(let at=row.from;at<row.to;){
        const next=at+(text.codePointAt(at)>65535?2:1);
        if(next>row.to||lowSurrogate(text.charCodeAt(at)))throw Error('字偶超出字符边界');
        pairs.set(at,{_obj:'kerningRange',from:at,to:next,kerning:row.kerning});
        at=next;
      }
      previous=row.to;
    }
    return pairs;
  }
  function applyKerningModes(text,automatic='metricsKern'){
    const pairs=kernings(text);
    const isManual=new Uint8Array(text.textKey.length+1);
    for(const {from,to} of pairs.values()){
      // Photoshop marks the preceding character's mode as part of a manual pair.
      const start=from>0&&text.textKey[from-1]!=='\r'?from-(lowSurrogate(text.textKey.charCodeAt(from-1))?2:1):from;
      isManual.fill(1,start,to);
    }
    const mapped=[];
    for(const row of text.textStyleRange){
      let from=row.from;
      for(let to=row.from+1;to<=row.to;to++){
        if(to<row.to&&isManual[to]===isManual[from])continue;
        const style={...row.textStyle};
        if(isManual[from])style.autoKern={_enum:'autoKern',_value:'manual'};
        else if(styleSignature(style)?.autoKern?._value==='manual')style.autoKern={_enum:'autoKern',_value:automatic};
        mapped.push({...row,from,to,textStyle:style});from=to;
      }
    }
    if(mapped.length>1024)throw Error('字偶与字符样式范围超过上限');
    text.textStyleRange=mapped;
  }
  function mappedText(raw,value,origins) {
    const result={_obj:'textLayer',textKey:value};
    for(const key of ['antiAlias','orientation','textGridding'])if(raw[key]!==undefined)result[key]=clone(raw[key]);
    for(const key of ['textStyleRange','paragraphStyleRange']) {
      const ranges=styleRuns(raw,key),mapped=[];let index=0,previous=-1;
      // PS omits the shared parent on later runs; independent text needs those defaults explicitly.
      const field=key==='textStyleRange'?'textStyle':'paragraphStyle',base=ranges[0][field].baseParentStyle||{};
      const copy=source=>({...clone(source),[field]:{...clone(base),...clone(source[field])}});
      if(key==='paragraphStyleRange') {
        let from=0;
        while(from<=value.length) {
          while(index<ranges.length-1&&origins[from]>=ranges[index].to)index++;
          const newline=value.indexOf('\r',from),to=newline<0?value.length+1:newline+1;
          mapped.push({...copy(ranges[index]),from,to});from=to;
        }
        result[key]=mapped;continue;
      }
      for(let offset=0;offset<origins.length;offset++) {
        while(index<ranges.length-1&&origins[offset]>=ranges[index].to)index++;
        const source=ranges[index],prior=mapped[mapped.length-1];
        if(prior&&previous===index)prior.to=offset+1;
        else mapped.push({...copy(source),from:offset,to:offset+1});
        previous=index;
      }
      result[key]=mapped;
    }
    if(raw.kerningRange?.length){
      const pairs=kernings(raw);
      result.kerningRange=[];
      for(let end=1;end<value.length;end++){
        const start=pairStart(value,end);
        if(start<0)continue;
        const row=pairs.get(origins[start]),oldEnd=origins[end];
        if(row?.to===oldEnd&&value.slice(start,end)===raw.textKey.slice(row.from,row.to)&&
            value.codePointAt(end)===raw.textKey.codePointAt(oldEnd))
          result.kerningRange.push({...row,from:start,to:end});
      }
    }
    return result;
  }
  function styleSignature(style) {
    if(!style||typeof style!=='object')return style;
    const value={...(style.baseParentStyle?styleSignature(style.baseParentStyle):{})};
    for(const [key,item] of Object.entries(style))if(!['_obj','baseParentStyle','styleSheetHasParent','fontAvailable','fontName','fontStyleName'].includes(key)&&!key.startsWith('implied'))value[key]=item;
    return value;
  }
  function pixels(value,resolution) {
    if(!Number.isFinite(value?._value))return NaN;
    return value._unit==='pixelsUnit'?value._value:value._unit==='pointsUnit'&&Number.isFinite(resolution)&&resolution>0?value._value*resolution/72:NaN;
  }
  // On a newly reconstructed text layer Photoshop expands sparse horizontal Optyca paragraphs.
  const noListStyle={_obj:'listStyleDetails',
    bulletListStyleTag:{_enum:'bulletListStyleTag',_value:'listStylePredefinedTagNone'},
    listStylePredefinedTag:{_enum:'listStylePredefinedTag',_value:'listStylePredefinedTagNone'}};
  const reconstructedParagraphDefaults={
    align:{_enum:'alignmentType',_value:'left'},autoLeadingPercentage:1.2,
    burasagari:{_enum:'burasagari',_value:'burasagariStandard'},hangingRoman:false,hyphenate:false,
    justificationGlyphDesired:1,justificationGlyphMaximum:1,justificationGlyphMinimum:1,
    justificationLetterDesired:0,justificationLetterMaximum:0,justificationLetterMinimum:0,
    justificationWordDesired:1,justificationWordMaximum:1.33,justificationWordMinimum:.8,
    kashidaWidthType:{_enum:'kashidaWidthType',_value:'kashidaWidthMedium'},
    leadingType:{_enum:'leadingType',_value:'leadingBelow'},
    preferredKinsokuOrder:{_enum:'preferredKinsokuOrder',_value:'pushIn'},textEveryLineComposer:true
  };
  function reconstructedEqual(left,right) {
    if(left===right)return true;
    if(typeof left==='number'&&typeof right==='number')return Math.abs(left-right)<1e-7;
    if(!left||!right||typeof left!=='object'||typeof right!=='object'||Array.isArray(left)!==Array.isArray(right))return false;
    const keys=Object.keys(left);
    return keys.length===Object.keys(right).length&&keys.every(key=>Object.prototype.hasOwnProperty.call(right,key)&&reconstructedEqual(left[key],right[key]));
  }
  function stylesMatch(actual,wanted,resolution,original,origins,listFormatting=false,reconstructed=false,edits=[],mismatch=null) {
    if(!same(Array.from(kernings(actual).values()),Array.from(kernings(wanted).values())))return false;
    for(const [key,field] of [['textStyleRange','textStyle'],['paragraphStyleRange','paragraphStyle']]) {
      const a=styleRuns(actual,key),b=styleRuns(wanted,key);let ai=0,bi=0;
      const signatures=ranges=>ranges.map(row=>{
        const style={...styleSignature(ranges[0][field].baseParentStyle),...styleSignature(row[field])},baseline=style.baselineShift;
        if(baseline?._unit==='pointsUnit'&&resolution===undefined)resolution=ps.app.activeDocument.resolution;
        const offset=baseline===undefined||baseline===0?0:pixels(baseline,resolution);
        if(field==='textStyle'&&Number.isFinite(offset))delete style.baselineShift;
        if(field==='textStyle'&&style.autoLeading===true)delete style.leading;
        const dimensions=reconstructed?['size','leading','diacXOffset','diacYOffset','markYDistFromBaseline',
          'underlineOffset','lineWidth','miterLimit']:['size','leading'];
        if(field==='textStyle')for(const k of dimensions)if(style[k]&&typeof style[k]==='object'&&'_unit' in style[k]&&'_value' in style[k]){
          // Canvas templates store 1 px / 4 px. Photoshop reports inactive
          // stroke defaults as 1 pt / 4 pt even when the document is not 72 ppi.
          if(style.stroke===false&&(k==='lineWidth'||k==='miterLimit')&&
             style[k]._unit==='pixelsUnit'&&style[k]._value===(k==='lineWidth'?1:4))
            style[k]={_unit:'pointsUnit',_value:style[k]._value};
          if(style[k]._unit==='pointsUnit'&&resolution===undefined)resolution=ps.app.activeDocument.resolution;
          const px=pixels(style[k],resolution);
          if(Number.isFinite(px))style[k]=Math.fround(px);
        }
        if(field==='paragraphStyle'&&style.hyphenate===true)
          for(const [key,value] of Object.entries(hyphenationDefaults))if(style[key]===undefined)style[key]=value;
        // Photoshop omits the mojikumi descriptor when the selected set is Off.
        if(field==='paragraphStyle'&&same(style.mojiKumiName,{_enum:'mojiKumiName',_value:'Photoshop6MojiKumiNone'}))
          delete style.mojiKumiName;
        // PS 26 materializes this exact pair on a scratch layer rebuilt from
        // older text. Keep partial descriptors, real lists and normal edits strict.
        if(reconstructed&&field==='paragraphStyle'&&style.listTier===0&&same(style.listStyle,noListStyle)){
          delete style.listStyle;
          delete style.listTier;
        }
        if(field==='paragraphStyle')for(const key of paragraphDistances)if(style[key]!==undefined){if(resolution===undefined)resolution=ps.app.activeDocument.resolution;style[key]=style[key]===0?0:Math.fround(pixels(style[key],resolution));}
        if(reconstructed&&field==='paragraphStyle'&&style.textComposerEngine?._value==='textOptycaComposer'&&style.directionType?._value==='dirLeftToRight'){
          for(const [name,value] of Object.entries(reconstructedParagraphDefaults))
            if(reconstructedEqual(style[name],value))delete style[name];
          for(const name of paragraphDistances)if(style[name]===0)delete style[name];
        }
        if(field==='textStyle'&&style.color?._obj==='RGBColor'){
          const {red,grain,blue}=style.color;
          if([red,grain,blue].every(Number.isFinite))
            style.color={...style.color,red:Math.fround(red/255),grain:Math.fround(grain/255),blue:Math.fround(blue/255)};
        }
        // Photoshop derives these tags from the installed face on write. Match the face by its PostScript name.
        if(field==='textStyle'&&typeof style.fontPostScriptName==='string'){
          delete style.fontScript;
          delete style.fontTechnology;
        }
        const {fontPostScriptName,...fontless}=style;
        const {autoKern,...kernless}=style;
        return {style:stable(style),fontless:stable(fontless),font:fontPostScriptName,
          kernless:stable(kernless),kerning:autoKern?._value,
          available:row[field].fontAvailable===true||row[field].baseParentStyle?.fontAvailable===true,offset};
      });
      const signaturesA=signatures(a),signaturesB=signatures(b),scopedRows=listFormatting?.scoped?listFormatting.paragraphs:null;
      let scopedRow=0;
      for(let offset=0;offset<=wanted.textKey.length;offset++) {
        while(ai<a.length-1&&offset>=a[ai].to)ai++;
        while(bi<b.length-1&&offset>=b[bi].to)bi++;
        const left=signaturesA[ai],right=signaturesB[bi];
        // Compare the same physical shift across descriptor unit conversions.
        const inserted=original&&origins&&offset<wanted.textKey.length&&wanted.textKey.codePointAt(offset)!==original.textKey.codePointAt(origins[offset]);
        // PS chooses a fallback for a new glyph absent from the requested font.
        const forcedSymbol=listFormatting?.marker_font==='SegoeUISymbol'&&right.font==='SegoeUISymbol';
        const fallback=field==='textStyle'&&!forcedSymbol&&inserted&&left.available&&typeof left.font==='string'&&left.font!==right.font&&left.fontless===right.fontless;
        // Photoshop stores Metrics at some paragraph ends, where there is no glyph pair.
        const pos=wanted.textKey;
        const noPair=field==='textStyle' && (offset>=pos.length-1 || pos[offset]==='\r' || pos[offset+1]==='\r');
        const terminalKern=noPair&&left.kerning==='metricsKern'&&right.kerning==='opticalKern'&&left.kernless===right.kernless;
        if(scopedRows)while(scopedRow<scopedRows.length-1&&offset>=scopedRows[scopedRow].to)scopedRow++;
        const paragraphDefaults=field==='paragraphStyle'&&listFormatting&&(!scopedRows||scopedRows[scopedRow].apply)&&Object.entries(JSON.parse(right.style)).every(([key,value])=>{
          const actual=JSON.parse(left.style)[key];return indents.includes(key)&&Number.isFinite(actual)&&Number.isFinite(value)?Math.abs(actual-value)<.001:same(actual,value);
        });
        // PS 24 may merge the nonprinting end marker with the last edited
        // glyph. Only accept inherited fields explicitly set on that glyph.
        let inheritedEnd=false;
        if(field==='textStyle' && offset===pos.length && offset>0 && !pos.endsWith('\r') &&
           left.style!==right.style && a[ai].from<offset && b[bi].from===offset && bi>0){
          const expected=JSON.parse(right.style),last=JSON.parse(signaturesB[bi-1].style);
          for(const key of ['fontPostScriptName','color']){
            const editsKey=edits.filter(edit=>Object.prototype.hasOwnProperty.call(edit,key));
            if(editsKey.some(edit=>edit.range?.[1]===offset) &&
               !editsKey.some(edit=>!edit.range || edit.range[1]>offset) && last[key]!==undefined)
              expected[key]=last[key];
          }
          inheritedEnd=left.style===stable(expected);
        }
        if(left.style!==right.style&&!fallback&&!terminalKern&&!paragraphDefaults&&!inheritedEnd || Number.isFinite(left.offset)&&Number.isFinite(right.offset)&&Math.abs(left.offset-right.offset)>.0001){
          if(mismatch){
            const a=JSON.parse(left.style),b=JSON.parse(right.style);
            const keys=[...new Set([...Object.keys(a),...Object.keys(b)])].filter(k=>!same(a[k],b[k]));
            mismatch.push(field,offset,...keys.slice(0,6));
          }
          return false;
        }
      }
    }
    return true;
  }
  function textWriteCommand(raw,keepParagraphs=false) {
    const ranges=styleRuns(raw,'paragraphStyleRange');
    const uniform=ranges.every(range=>same(range.paragraphStyle,ranges[0].paragraphStyle));
    const base=uniform?styleSignature(ranges[0].paragraphStyle):null;
    return value=>{
      const to={...value};
      // The host applies adjacent pair ranges from right to left.
      if(to.kerningRange)to.kerningRange=[...to.kerningRange].reverse();
      // Rewriting identical inherited paragraphs materializes PS defaults.
      if(!keepParagraphs&&uniform&&value.paragraphStyleRange?.every(range=>same(styleSignature(range.paragraphStyle),base)))delete to.paragraphStyleRange;
      return {_obj:'set',_target:[{_ref:'textLayer',_enum:'ordinal',_value:'targetEnum'}],to,_options:{dialogOptions:'silent'}};
    };
  }
  function layout(raw) {
    return {antiAlias:raw.antiAlias,textGridding:raw.textGridding,orientation:raw.orientation,textClickPoint:raw.textClickPoint,transform:raw.transform,warp:raw.warp,
      textShape:raw.textShape?.map(shape=>({shapeType:shape.shapeType,orientation:shape.orientation,transform:shape.transform,
        ...(shape.char?._value==='box'?{bounds:shape.bounds}:{}),char:shape.char}))};
  }
  function supportsListShape(raw) {
    return raw.orientation?._value==='horizontal'&&raw.textShape?.length===1&&
      ['paint','box'].includes(raw.textShape[0].char?._value)&&raw.warp?.warpStyle?._value==='warpNone';
  }
  function paragraphLayout(raw) {
    const resolution=ps.app.activeDocument.resolution;
    const points=value=>value===undefined||value===0?0:pixels(value,resolution)*72/resolution;
    return styleRuns(raw,'paragraphStyleRange').map(range=>{const style=styleSignature(range.paragraphStyle);return {from:range.from,to:range.to,start:points(style.startIndent),first:points(style.firstLineIndent)};});
  }
  async function formatList(raw,wanted,params,target,context) {
    const rows=params?.paragraphs,resolution=ps.app.activeDocument.resolution,scoped=params?.scoped===true;
    if(typeof params?.enabled!=='boolean'||!Array.isArray(rows)||!rows.length||rows.length>1024||rows.length!==wanted.paragraphStyleRange.length||
        rows.some((row,i)=>!Number.isInteger(row.from)||!Number.isInteger(row.to)||row.from!==wanted.paragraphStyleRange[i].from||row.to!==wanted.paragraphStyleRange[i].to||!Number.isInteger(row.prefix)||row.prefix<row.from||row.prefix>=row.to||['start','first'].some(k=>!Number.isFinite(row[k])||Math.abs(row[k])>1296)))throw Error('列表排版范围无效');
    if((params.scoped!==undefined&&!scoped)||scoped&&(!rows.some(row=>row.apply===true)||
        rows.some(row=>typeof row.apply!=='boolean'||!row.apply&&row.prefix!==row.from)))throw Error('列表选区范围无效');
    if(!supportsListShape(raw))throw Error('列表排版目前需要水平普通文字');
    if(wanted.paragraphStyleRange.some((range,index)=>{const align=styleSignature(range.paragraphStyle).align;return (!scoped||rows[index].apply)&&align!==undefined&&align._value!=='left';}))throw Error('列表排版目前需要左对齐段落，请先在PS中调整');
    if(params.marker_font!==undefined) {
      if(!params.enabled||params.marker_font!=='SegoeUISymbol')throw Error('列表符号字体参数无效');
      let font;try{font=ps.app.fonts.getByName(params.marker_font);}catch(_){throw Error('PS未识别Segoe UI Symbol，请确认系统符号字体可用');}
      if(font?.postScriptName!==params.marker_font)throw Error('列表符号字体身份不一致');
      for(const row of rows) {
        if(scoped&&!row.apply)continue;
        const prefix=wanted.textKey.slice(row.from,row.prefix),symbol=prefix.trim();
        if(Array.from(symbol).length!==1||symbol.codePointAt(0)<=127)continue;
        const from=row.from+prefix.search(/\S/),to=from+symbol.length;
        wanted.textStyleRange=wanted.textStyleRange.flatMap(range=>{
          if(range.to<=from||range.from>=to)return [range];
          const style={...styleSignature(range.textStyle),_obj:'textStyle',fontPostScriptName:font.postScriptName,fontName:font.family,fontStyleName:font.style,fontScript:0,fontTechnology:1};
          return [...(range.from<from?[{...clone(range),to:from}]:[]),{...clone(range),from:Math.max(from,range.from),to:Math.min(to,range.to),textStyle:style},...(range.to>to?[{...clone(range),from:to}]:[])];
        });
      }
      if(wanted.textStyleRange.length>1024)throw Error('列表符号与正文样式超过范围上限');
    }
    let probe=null;
    try {
      const cache=new Map(),advances=[],columns=new Map();
      for(let index=0;index<rows.length;index++) {
        if(context.isCancelled)throw Error('列表排版已取消');
        const row=rows[index];
        if(scoped&&!row.apply){advances.push(null);continue;}
        let advance=0;
        if(params.enabled&&row.prefix>row.from) {
          const prefix=wanted.textKey.slice(row.from,row.prefix);
          if(!prefix.endsWith('\t'))throw Error('列表正文起点缺少制表符');
          const at=Math.min(row.prefix,wanted.textKey.length-1),single=mappedText(wanted,'M',[at,at]);
          const text=prefix+'M',origins=Array.from({length:text.length+1},(_,i)=>Math.min(row.from+i,at)),full=mappedText(wanted,text,origins);
          const key=stable([prefix,full.textStyleRange,single.textStyleRange]);
          if(cache.has(key))advance=cache.get(key);
          else {
            if(probe===null) {
              const seed={...clone(raw),...single,textShape:[{...clone(raw.textShape[0]),char:{_enum:'char',_value:'paint'}}]};
              delete seed.textShape[0].bounds;
              const [made]=await batch([{_obj:'make',_target:[{_ref:'textLayer'}],using:seed,_options:{dialogOptions:'silent'}}]);
              const selected=await capture();
              if(selected.document_id!==target.document_id||selected.layer_ids.length!==1||selected.active_layer_id===target.active_layer_id||made.layerID!==selected.active_layer_id)throw Error('列表测量图层身份无效');
              probe=selected.active_layer_id;
              await batch([{_obj:'set',_target:[{_ref:'layer',_id:probe}],to:{_obj:'layer',opacity:{_unit:'percentUnit',_value:0}},_options:{dialogOptions:'silent'}}]);
            }
            const write=value=>({_obj:'set',_target:[{_ref:'textLayer',_enum:'ordinal',_value:'targetEnum'}],to:{...value,paragraphStyleRange:[{from:0,to:value.textKey.length+1,paragraphStyle:{_obj:'paragraphStyle',align:{_enum:'alignmentType',_value:'left'},startIndent:{_unit:'pointsUnit',_value:0},firstLineIndent:{_unit:'pointsUnit',_value:0}}}]},_options:{dialogOptions:'silent'}});
            const read={_obj:'get',_target:[{_ref:'property',_property:'textKey'},{_ref:'layer',_id:probe}],_options:{dialogOptions:'silent'}};
            const measured=await batch([write(full),read,write(single),read]);
            advance=(pixels(measured[1].textKey?.boundingBox?.right,resolution)-pixels(measured[3].textKey?.boundingBox?.right,resolution))*72/resolution;
            if(!Number.isFinite(advance)||advance<=0||advance>1296)throw Error('无法核对列表符号宽度');
            cache.set(key,advance);
          }
        }
        const level=(wanted.textKey.slice(row.from,row.prefix).match(/^ */)?.[0].length||0)/4;
        advances.push({advance,level});columns.set(level,Math.max(columns.get(level)||0,advance));
      }
      for(let index=0;index<rows.length;index++) {
        if(!advances[index])continue;
        const row=rows[index],paragraph=wanted.paragraphStyleRange[index],{advance,level}=advances[index];
        // Shorter numbers move right so every body in this level shares a column.
        const start=advance?row.start+row.first+columns.get(level):row.start,first=advance?-advance:row.first;
        if(Math.abs(start)>1296||Math.abs(first)>1296)throw Error('列表缩进超出PS范围');
        // Readback's implied values override edits if sent back to Photoshop.
        const style=styleSignature(paragraph.paragraphStyle);
        paragraph.paragraphStyle={...style,_obj:'paragraphStyle',...(advance?{align:{_enum:'alignmentType',_value:'left'}}:{}),startIndent:{_unit:'pointsUnit',_value:start},firstLineIndent:{_unit:'pointsUnit',_value:first}};
      }
    } finally {
      if(probe!==null)await batch([{_obj:'delete',_target:[{_ref:'layer',_id:probe}],_options:{dialogOptions:'silent'}},{_obj:'select',_target:[{_ref:'layer',_id:target.active_layer_id}],makeVisible:false,_options:{dialogOptions:'silent'}}]);
    }
  }
  function canProof(doc){
    return typeof options.saveProof==='function' && typeof doc.saveAs?.png==='function' &&
      doc.mode===ps.constants.DocumentMode.RGB && doc.bitsPerChannel===ps.constants.BitsPerChannelType.EIGHT &&
      doc.colorProfileName==='sRGB IEC61966-2.1' && doc.width<=8192 && doc.height<=8192 && doc.width*doc.height<=16777216;
  }
  function canIndent(raw){
    const shape=raw.textShape?.[0];
    return raw.orientation?._value==='horizontal' && raw.textShape?.length===1 &&
      shape?.char?._value==='box' && (shape.columnCount??1)===1 && (shape.rowCount??1)===1 &&
      raw.warp?.warpStyle?._value==='warpNone';
  }
  function boxSize(raw){
    if(!canIndent(raw))return null;
    const shape=raw.textShape[0],bounds=shape.bounds;
    const upright=m=>!m||[m.xx-1,m.yy-1,m.xy,m.yx].every(v=>Math.abs(v)<.00001);
    if(!bounds||!upright(raw.transform)||!upright(shape.transform))return null;
    const size=[bounds.right-bounds.left,bounds.bottom-bounds.top];
    return size.every(v=>Number.isFinite(v)&&v>=1&&v<=100000)?size:null;
  }
  function canKern(raw){
    return raw.orientation?._value==='horizontal'&&raw.textShape?.length===1&&
      ['paint','box'].includes(raw.textShape[0].char?._value)&&raw.warp?.warpStyle?._value==='warpNone';
  }
  function convertibleTextKind(raw){
    const aligned=m=>m==null||typeof m==='object'&&!Array.isArray(m)&&
      [['xx',1],['yy',1],['xy',0],['yx',0]].every(([key,value])=>Math.abs((m[key]??value)-value)<.00001);
    if(!canKern(raw))return null;
    const shape=raw.textShape[0],kind=shape.char._value;
    if((shape.rowCount??1)!==1||(shape.columnCount??1)!==1||!aligned(raw.transform)||!aligned(shape.transform)||
       (kind==='box'&&!boxSize(raw)))return null;
    return kind;
  }
  function convertedText(raw,params,frame){
    const from=convertibleTextKind(raw),to=params.text_kind,box=params.box_size;
    if(!from||frame?.kind!==from||to===from||!['paint','box'].includes(to)||params.list_layout||params.list_xmp!==undefined||
       params.box_shift_x!==undefined||(to==='box'&&(!Array.isArray(box)||box.length!==2||
       box.some(side=>!Number.isFinite(side)||side<1||side>100000)))||(to==='paint'&&box!==undefined))
      throw Error('当前文字无法转换形态');
    const textShape=clone(raw.textShape),shape=textShape[0];
    shape.char={_enum:'char',_value:to};
    if(to==='box'){
      delete shape.base;
      shape.bounds={_obj:'rectangle',left:0,top:0,right:Math.fround(box[0]),bottom:Math.fround(box[1])};
      const origin=frame.origin;
      if(!Array.isArray(origin)||origin.length!==2||!origin.every(Number.isFinite))throw Error('无法核对点文字边界');
      const coordinate=value=>({_unit:'percentUnit',_value:Math.fround(100*value)});
      return {...raw,textShape,textClickPoint:{_obj:'paint',horizontal:coordinate(origin[0]),vertical:coordinate(origin[1])}};
    }else{
      delete shape.bounds;
      shape.base={_obj:'paint',horizontal:0,vertical:0};
    }
    return {...raw,textShape};
  }
  function nativeTextShape(row,doc){
    const kind=convertibleTextKind(row.textKey);
    if(!kind||!Number.isFinite(doc.width)||doc.width<=0||!Number.isFinite(doc.height)||doc.height<=0)return null;
    const result={kind,document_size:[doc.width,doc.height]};
    if(kind==='paint'){
      const active=doc.activeLayers?.[0];
      if(active?.id!==row.layerID)return null;
      let bounds;
      try{bounds=active.boundsNoEffects;}catch(_){return null;}
      const amount=key=>bounds?.[key]?._value??bounds?.[key];
      const left=amount('left'),top=amount('top'),width=amount('right')-left,height=amount('bottom')-top;
      if(![width,height].every(side=>Number.isFinite(side)&&side>0&&side<=100000))return null;
      const ptScale=72/(Number.isFinite(doc.resolution)&&doc.resolution>0?doc.resolution:72);
      result.box_size=[Math.max(1,width*ptScale),Math.max(1,height*ptScale)];
      result.origin=[left/doc.width,top/doc.height];
    }
    return result;
  }
  function proofVisibility(layers,parent=0){
    return Array.from(layers,layer=>[[layer.id,parent,layer.visible],
      ...(layer.kind===ps.constants.LayerKind.GROUP?proofVisibility(layer.layers,layer.id):[])]).flat();
  }
  async function historyID(){
    const [state]=await batch([historyRequest()]);
    if(!Number.isSafeInteger(state.ID))throw Error('无法核对排版历史');
    return state.ID;
  }
  async function proofStamp(doc,isolated=false){
    return {history:await historyID(),saved:doc.saved,count:doc.historyStates.length,documents:Array.from(ps.app.documents,d=>d.id),
      size:[doc.width,doc.height,doc.resolution],
      ...(isolated?{visibility:proofVisibility(doc.layers)}:{})};
  }
  let fontCatalog=null;
  async function availableFonts(refresh=false){
    if(refresh)fontCatalog=null;
    if(fontCatalog)return fontCatalog;
    const rows=new Map();
    const add=(family,style,id)=>{
      if(typeof id==='string' && id.length>0 && id.length<=200 && !/[\x00-\x1f]/.test(id) &&
          typeof family==='string' && family.length>0 && family.length<=160 && typeof style==='string' && style.length<=110 &&
          !rows.has(id))rows.set(id,[family,style,id]);
    };
    try {
      const [result]=await batch([{_obj:'get',_target:[{_ref:'property',_property:'fontList'},
        {_ref:'application',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'silent'}}]);
      const {fontFamilyName,familyName,fontStyleName,fontPostScriptName}=result.fontList||{};
      const families=fontFamilyName??familyName;
      if([families,fontStyleName,fontPostScriptName].every(Array.isArray)&&families.length===fontStyleName.length&&families.length===fontPostScriptName.length)
        for(let i=0;i<Math.min(families.length,4096);++i)add(families[i],fontStyleName[i],fontPostScriptName[i]);
    }catch(_){}
    if(!rows.size)try {
      const fonts=ps.app.fonts,count=Math.min(fonts.length,4096);
      for(let i=0;i<count;++i){
        if(i>0 && i%24===0)await new Promise(resolve=>setTimeout(resolve,0));
        const font=fonts[i];add(font?.family,font?.style,font?.postScriptName);
      }
    }catch(_){}
    if(!rows.size)return [];
    fontCatalog=Array.from(rows.values()).sort((a,b)=>a[0].localeCompare(b[0])||a[1].localeCompare(b[1]));
    return fontCatalog;
  }
  function installedFace(id){
    try{
      const face=ps.app.fonts.getByName(id);
      if(face?.postScriptName===id && face.family && typeof face.style==='string')
        return {fontPostScriptName:id,fontName:face.family,fontStyleName:face.style};
    }catch(_){}
    return null;
  }
  async function newTextFace(defaults){
    if(!defaults?.font)return null;
    const exact=installedFace(defaults.font);
    if(exact)return exact;
    // A font can be removed while Photoshop is running. Recheck the host
    // catalogue before falling back to another face in the remembered family.
    const rows=await availableFonts(true),family=rows.filter(row=>row[0]===defaults.family);
    const row=rows.find(row=>row[2]===defaults.font) ||
      family.find(row=>/^(regular|normal|常规|标准)$/i.test(row[1])) || family[0] ||
      rows.find(row=>row[2]==='MicrosoftYaHei') || rows[0];
    return row?{fontName:row[0],fontStyleName:row[1],fontPostScriptName:row[2]}:null;
  }
  // Capture losses with the actual layer history. Never infer consent from a
  // cached menu label or a matching object name.
  async function conversionInfo(target,frame){
    if(!Array.isArray(frame)||frame.length!==8||!frame.every(Number.isFinite)||
      frame[2]<=frame[0]||frame[5]<=frame[1]||Math.max(Math.abs(frame[3]-frame[1]),Math.abs(frame[6]-frame[0]),
      Math.abs(frame[4]-frame[2]),Math.abs(frame[7]-frame[5]))>.01)return null;
    const query=descriptorCommands(target)[0];
    query.extendedReference[0]=['layerID','layerEffects','hasUserMask','hasVectorMask','hasFilterMask','filterFX','group','linkedLayerIDs'];
    const [before,layer,after]=await batch([historyRequest(),query,historyRequest()]);
    if(!Number.isSafeInteger(before.ID)||before.ID!==after.ID||layer.layerID!==target.active_layer_id||
       layer.group===true||layer.linkedLayerIDs?.length||!sameTarget(await capture(),target))return null;
    const labels={dropShadow:'投影',innerShadow:'内阴影',outerGlow:'外发光',innerGlow:'内发光',
      bevelEmboss:'斜面和浮雕',chromeFX:'光泽',solidFill:'颜色叠加',gradientFill:'渐变叠加',
      patternFill:'图案叠加',frameFX:'描边'};
    const losses=[];
    for(const [key,value] of Object.entries(layer.layerEffects||{})){
      if(key==='_obj'||key==='scale'||key==='masterFXSwitch')continue;
      const name=labels[key.replace(/Multi$/,'')]||key;
      const rows=Array.isArray(value)?value:[value];
      rows.forEach((item,i)=>{if(item&&item.present!==false)losses.push(rows.length>1?name+' '+(i+1):name);});
    }
    if(layer.hasUserMask)losses.push('图层蒙版');
    if(layer.hasVectorMask)losses.push('矢量蒙版');
    if(layer.hasFilterMask||layer.filterFX?.length)return null;
    return {history:before.ID,losses};
  }
  async function read(fast=false,trace=null,tableOnly=false,newText=false,defaults=null) {
    snapshot=null;
    const now=()=>typeof performance!=='undefined'&&typeof performance.now==='function'?performance.now():Date.now();
    let started=now(),target;
    try {target=await capture();}
    finally {if(trace)trace.target_ms=Math.round(now()-started);}
    if(tableOnly||newText){
      const row=await tableAnchor(target),doc=ps.app.activeDocument,revision=session+':table:'+String(++serial);
      snapshot={target,row,revision,time:Date.now(),tableOnly:true,newText,document:row.document,history:row.history};
      if(newText){
        const size=Number.isFinite(defaults?.size)&&defaults.size>=.01&&defaults.size<=1296?
          defaults.size:Math.min(24,doc.height*.075*72/doc.resolution);
        const face=await newTextFace(defaults),em=size*doc.resolution/72/doc.height;
        if(defaults?.font && !sameTarget(await capture(),target))throw Error('新建文字目标已改变');
        const rgb=ps.app.foregroundColor.rgb;
        const channels=[rgb.red,rgb.green,rgb.blue];
        if(!channels.every(v=>Number.isFinite(v)&&v>=0&&v<=255))throw Error('无法读取 Photoshop 前景色');
        const style={face,size:{_unit:'pointsUnit',_value:size},
          color:{_obj:'RGBColor',red:rgb.red,grain:rgb.green,blue:rgb.blue}};
        snapshot.newStyle=style;
        const initial=newPointText(snapshot,[.1,.1],doc);
        return {target,revision,name:'新建文字',text:'',new_text:true,plain_text_create:true,resolution:doc.resolution,
          typography_supported:true,style_scope_supported:true,typography_runs_supported:true,fonts_available:true,
          advanced_typography:true,extended_typography:true,opentype_supported:true,
          paragraph_alignment_supported:true,paragraph_indents_supported:canIndent(initial),kerning_supported:canKern(initial),
          text_rgb:doc.colorProfileName==='sRGB IEC61966-2.1',table_document:row.document,canvas_history:row.history,
          object_text_frame:{box:[.1,.1,1,1],em,wrap:false,color:channels.map(Math.round)},
          style_source:{textStyleRange:initial.textStyleRange,paragraphStyleRange:initial.paragraphStyleRange,kerningRange:[]},
          canvas_document:snapshot.document,canvas_reference_available:canReference(doc)};
      }
      return {target,revision,name:doc.title||doc.name||'表格',text:'',table_only:true,table_document:row.document,
        table_color_profile:doc.colorProfileName,
        canvas_history:row.history,canvas_document:snapshot.document,canvas_reference_available:canReference(doc)};
    }
    const stamp=fast?{}:null;
    if(target.layer_ids.length>1){
      const multiStamp=stamp||{};
      let rows;
      started=now();
      try {rows=await multiDescriptors(target,multiStamp,true);}
      finally {if(trace)trace.descriptor_ms=Math.round(now()-started);}
      rows.sort((a,b)=>(b.itemIndex??0)-(a.itemIndex??0));
      const revision=session+':multi-text:'+String(++serial);
      const byId=new Map(rows.map(row=>[row.layerID,clone({...row,itemIndex:undefined})]));
      const doc=ps.app.activeDocument;
      snapshot={target,rows:byId,revision,time:Date.now(),multi:true,history:multiStamp.history,
        document:[doc.width,doc.height,doc.resolution]};
      if(trace)Object.assign(trace,{source_width:doc.width,source_height:doc.height,layers:rows.length});
      return {
        target,revision,multi_text:true,name:rows.length+' 个文字图层',text:'',resolution:doc.resolution,
        typography_supported:true,style_scope_supported:true,typography_runs_supported:true,
        advanced_typography:true,extended_typography:true,opentype_supported:true,
        east_asian_paragraph_supported:rows.every(r=>supportsEastAsianParagraph(r.textKey)),
        canvas_document:snapshot.document,canvas_reference_available:canReference(doc),
        text_rgb:doc.mode===ps.constants.DocumentMode.RGB &&
          doc.bitsPerChannel===ps.constants.BitsPerChannelType.EIGHT && doc.colorProfileName==='sRGB IEC61966-2.1',
        canvas_history:multiStamp.history,
        ...(fast?{fonts_available:true,...(fontCatalog?{fonts:fontCatalog}:{})}:
          {fonts:(await availableFonts()).map(([family,style,id])=>[[family,style].filter(Boolean).join(' '),id])}),
        layers:rows.map(row=>({
          layer_id:row.layerID,
          name:row.name||'',
          text:row.textKey.textKey,
          resolution:doc.resolution,
          paragraph_alignment_supported:row.textKey.orientation?._value==='horizontal',
          paragraph_indents_supported:canIndent(row.textKey),
          style_source:{textStyleRange:row.textKey.textStyleRange,paragraphStyleRange:row.textKey.paragraphStyleRange,kerningRange:row.textKey.kerningRange||[]}
        }))
      };
    }
    let row;
    started=now();
    try {row=await descriptor(target,true,stamp);}
    finally {if(trace)trace.descriptor_ms=Math.round(now()-started);}
    const revision=session+':text:'+String(++serial);
    const doc=ps.app.activeDocument,supportsProof=canProof(doc);
    snapshot={target,row,revision,time:Date.now(),history:stamp?.history,document:[doc.width,doc.height,doc.resolution]};
    if(trace)Object.assign(trace,{source_width:doc.width,source_height:doc.height,characters:row.textKey?.textKey?.length??0});
    const capabilities={split_typography_supported:true,canvas_document:snapshot.document,canvas_reference_available:canReference(doc),advanced_typography:true,typography_runs_supported:true,opentype_supported:true,kerning_supported:row.layerKind===5||canKern(row.textKey),
      east_asian_paragraph_supported:supportsEastAsianParagraph(row.textKey),
      ...(doc.mode===ps.constants.DocumentMode.RGB && doc.bitsPerChannel===ps.constants.BitsPerChannelType.EIGHT
        ?{table_document:[doc.width,doc.height,doc.resolution],table_color_profile:doc.colorProfileName}:{}),
      box_shift_supported:row.layerKind===5||row.textKey.textClickPoint?.horizontal?._unit==='percentUnit',text_rgb:doc.mode===ps.constants.DocumentMode.RGB &&
      doc.bitsPerChannel===ps.constants.BitsPerChannelType.EIGHT && doc.colorProfileName==='sRGB IEC61966-2.1',
      ...(fast?{canvas_history:stamp.history,fonts_available:true,...(fontCatalog?{fonts:fontCatalog}:{})}:
        {fonts:(await availableFonts()).map(([family,style,id])=>[[family,style].filter(Boolean).join(' '),id])})};
    const objectProof=supportsProof?{object_proof:true,isolated_proof:true,proof_size:[doc.width,doc.height],proof_resolution:doc.resolution}: {};
    if(row.layerKind===5){
      try{
        const info=await conversionInfo(target,row.smartObjectMore?.transform);
        if(info)capabilities.plain_conversion=info;
      }catch(_){/* Conversion is optional; keep the verified editable source. */}
    }
    if(row.layerKind===5)return {target,revision,name:row.name,object_xmp:row.XMPMetadataAsUTF8,object_split_supported:true,typography_supported:true,style_scope_supported:true,extended_typography:true,...capabilities,...objectProof,box_resize_available:true,object_frame:row.smartObjectMore?.transform,object_canvas_size:[doc.width,doc.height]};
    const shape=nativeTextShape(row,doc);
    snapshot.nativeTextShape=shape;
    return {target,revision,proof_available:supportsProof,proof_encoding:'png',...capabilities,...objectProof,
      ...(shape?{native_text_shape:shape}:{}),
      text:row.textKey.textKey,name:row.name,list_xmp:row.XMPMetadataAsUTF8,list_paragraphs:paragraphLayout(row.textKey),
      scoped_list_supported:supportsListShape(row.textKey),
      typography_supported:true,style_scope_supported:true,extended_typography:true,paragraph_alignment_supported:row.textKey.orientation?._value==='horizontal',paragraph_indents_supported:canIndent(row.textKey),box_size:boxSize(row.textKey),resolution:ps.app.activeDocument.resolution,style_source:{textStyleRange:row.textKey.textStyleRange,paragraphStyleRange:row.textKey.paragraphStyleRange,kerningRange:row.textKey.kerningRange||[]}};
  }
  async function finishEditing(request,saved) {
    const tool=await ps.core.getActiveTool(),kind=tool?.classID??tool?.classId;
    if(tool?.isModal===false)return;
    if(tool?.isModal!==true||!['typeCreateOrEditTool','typeVerticalCreateOrEditTool'].includes(kind))throw Error('请先结束当前PS工具操作，再写回文字');
    if(Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
    if(!same(await descriptor(request.target),saved.row))throw Error('文字内容或样式已改变，请重新读取');
    const current=await ps.core.getActiveTool();
    if(Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
    if(current?.isModal!==true||(current.classID??current.classId)!==kind)throw Error('PS工具编辑状态已改变，本次未写回');
    // Commit the user's native edit before requesting our own modal scope.
    try {
      await ps.core.endModalToolState(true);
      if((await ps.core.getActiveTool())?.isModal!==false||!sameTarget(await capture(),request.target))throw Error('文字编辑退出或目标待核对');
    } catch(error) {error.resultUnknown=true;throw error;}
    if(!same(await descriptor(request.target),saved.row))throw Error('PS文字编辑已确认，最新内容已保留；请重新读取后写回');
  }
  // Product defaults for a new point-text object. All editable typography is
  // explicit so applying it does not depend on the last-used Photoshop type tool.
  function newPointText(saved,origin,doc,box=null){
    const px=value=>({_unit:'pixelsUnit',_value:value});
    const choice=(type,value)=>({_enum:type,_value:value});
    const em=saved.newStyle.size._value*doc.resolution/72;
    const character={
      _obj: 'textStyle', fontPostScriptName: 'MicrosoftYaHei', fontName: 'Microsoft YaHei',
      fontStyleName: 'Regular', fontScript: 25, fontTechnology: 1, fontAvailable: true, horizontalScale: 100,
      verticalScale: 100, syntheticBold: false, syntheticItalic: false, autoLeading: true, tracking: 0,
      baselineShift: px(0), impliedBaselineShift: px(0), characterRotation: 0,
      autoKern: choice('autoKern', 'metricsKern'), fontCaps: choice('fontCaps', 'normal'),
      digitSet: choice('digitSet', 'defaultDigits'), dirOverride: choice('dirOverride', 'dirOverrideDefault'),
      kashidas: choice('kashidas', 'kashidaDefault'), diacVPos: choice('diacVPos', 'diacVPosOpenType'),
      diacXOffset: px(0), diacYOffset: px(0), markYDistFromBaseline: px(100),
      baseline: choice('baseline', 'normal'), otbaseline: choice('otbaseline', 'normal'),
      strikethrough: choice('strikethrough', 'strikethroughOff'), underline: choice('underline', 'underlineOff'),
      underlineOffset: px(0), ligature: true, altligature: false, contextualLigatures: false,
      alternateLigatures: false, oldStyle: false, fractions: false, ordinals: false, swash: false, titling: false,
      connectionForms: false, stylisticAlternates: false, stylisticSets: 0, ornaments: false,
      justificationAlternates: false, figureStyle: choice('figureStyle', 'normal'), proportionalMetrics: false,
      kana: false, italics: false, ruby: false, baselineDirection: choice('baselineDirection', 'rotated'),
      textLanguage: choice('textLanguage', 'chineseLanguage'),
      japaneseAlternate: choice('japaneseAlternate', 'defaultForm'), mojiZume: 0,
      gridAlignment: choice('gridAlignment', 'roman'), enableWariChu: false, wariChuCount: 2, wariChuLineGap: 0,
      wariChuScale: 0.5, wariChuWidow: 2, wariChuOrphan: 2,
      wariChuJustification: choice('wariChuJustification', 'wariChuAutoJustify'), tcyUpDown: 0, tcyLeftRight: 0,
      leftAki: -1, rightAki: -1, jiDori: 0, noBreak: false,
      color: clone(saved.newStyle.color),
      strokeColor: {_obj: 'RGBColor', red: 0, grain: 0, blue: 0}, fill: true, stroke: false, fillFirst: true,
      fillOverPrint: false, strokeOverPrint: false, lineCap: choice('lineCap', 'buttCap'),
      lineJoin: choice('lineJoin', 'miterJoin'), lineWidth: px(1), miterLimit: px(4), lineDashoffset: 0,
      styleSheetHasParent: true,
      size:px(em), impliedFontSize:px(em)
    };
    if(saved.newStyle.face){
      Object.assign(character,saved.newStyle.face);
      if(character.fontPostScriptName!=='MicrosoftYaHei'){
        delete character.fontScript;delete character.fontTechnology;
      }
    }
    const paragraph={
      _obj: 'paragraphStyle', styleSheetHasParent: true, align: choice('alignmentType', 'left'),
      firstLineIndent: px(0), impliedFirstLineIndent: px(0), startIndent: px(0), impliedStartIndent: px(0),
      endIndent: px(0), impliedEndIndent: px(0), spaceBefore: px(0), impliedSpaceBefore: px(0), spaceAfter: px(0),
      impliedSpaceAfter: px(0), autoLeadingPercentage: 1.75, leadingType: choice('leadingType', 'leadingAbove'),
      directionType: choice('directionType', 'dirLeftToRight'),
      kashidaWidthType: choice('kashidaWidthType', 'kashidaWidthMedium'), hyphenate: false,
      justificationWordMinimum: 0.800000011920929, justificationWordDesired: 1,
      justificationWordMaximum: 1.3300000429153442, justificationLetterMinimum: 0, justificationLetterDesired: 0,
      justificationLetterMaximum: 0, justificationGlyphMinimum: 1, justificationGlyphDesired: 1,
      justificationGlyphMaximum: 1, hangingRoman: false, burasagari: choice('burasagari', 'burasagariNone'),
      preferredKinsokuOrder: choice('preferredKinsokuOrder', 'pushIn'),
      kinsokuSetName: choice('kinsokuSetName', 'Hard'),
      mojiKumiName: choice('mojiKumiName', 'Photoshop6MojiKumiSet2'), textEveryLineComposer: false,
      textComposerEngine: choice('textComposerEngine', 'textOptycaComposer')
    };
    const shape={
      _obj: 'textShape', char: choice('char', 'paint'), orientation: choice('orientation', 'horizontal'),
      transform: {_obj: 'transform', xx: 1, xy: 0, yx: 0, yy: 1, tx: 0, ty: 0}, rowCount: 1, columnCount: 1,
      rowMajorOrder: true, rowGutter: px(0), columnGutter: px(0), spacing: px(0),
      frameBaselineAlignment: choice('frameBaselineAlignment', 'alignByAscent'), firstBaselineMinimum: px(0),
      base: {_obj: 'paint', horizontal: 0, vertical: 0}
    };
    if(box){
      if(!Array.isArray(box)||box.length!==2||!box.every(side=>Number.isFinite(side)&&side>=1&&side<=100000))
        throw Error('文字框尺寸超出范围');
      shape.char=choice('char','box');
      delete shape.base;
      shape.bounds={_obj:'rectangle',left:0,top:0,right:box[0],bottom:box[1]};
    }
    return {_obj:'textLayer',textKey:'',textStyleRange:[{_obj:'textStyleRange',from:0,to:1,textStyle:character}],
      paragraphStyleRange:[{_obj:'paragraphStyleRange',from:0,to:1,paragraphStyle:paragraph}],
      orientation:shape.orientation,antiAlias:choice('antiAliasType','antiAliasSharp'),
      textGridding:choice('textGridding','none'),textShape:[shape],kerningRange:[],
      warp:{_obj:'warp',warpStyle:choice('warpStyle','warpNone'),warpValue:0,warpPerspective:0,
        warpPerspectiveOther:0,warpRotate:shape.orientation},
      textClickPoint:{_obj:'paint',horizontal:{_unit:'percentUnit',_value:origin[0]*100},
        vertical:{_unit:'percentUnit',_value:100*(origin[1]+em/doc.height)}}};
  }
  function measurementText(text,from,to,partial=false){
    // A placed object's origin is relative to its source, not to the current
    // document. Keep pixel distances unchanged in both directions.
    const raw=clone(text),click=raw.textClickPoint;
    if(!partial||click)for(const [key,side] of [['horizontal','width'],['vertical','height']]){
      const value=click?.[key];
      if(value?._unit!=='percentUnit'||!Number.isFinite(value._value)||!(from[side]>0&&to[side]>0))
        throw Error('无法核对文字源锚点');
      if(from[side]!==to[side])value._value*=from[side]/to[side];
    }
    if(from.resolution!==to.resolution){
      function convert(value){
        if(!value||typeof value!=='object')return;
        if(value._unit==='pointsUnit'){
          if(!Number.isFinite(value._value))throw Error('文字源尺寸无效');
          value._value*=from.resolution/to.resolution;
        }else for(const [key,child] of Object.entries(value)){
          // Keep Photoshop's inactive stroke defaults in points at every DPI.
          if((key==='lineWidth'||key==='miterLimit')&&value.stroke!==true&&
             child?._unit==='pointsUnit'&&child._value===(key==='lineWidth'?1:4))continue;
          convert(child);
        }
      }
      convert(raw);
    }
    return raw;
  }
  async function prepareObject(request,params){
    const saved=snapshot;
    if(!saved||params?.revision!==saved.revision||!sameTarget(saved.target,request.target)||Date.now()-saved.time>1800000)throw Error('文字对象读取已过期');
    let proofBefore=null;
    const doc=ps.app.activeDocument;
    if(saved.newText){
      if(params.new_text!==true || request.object_proof || params.cells || params.object_source ||
         (await ps.core.getActiveTool())?.isModal!==false)throw Error('新文字放置目标已改变');
      const row=await tableAnchor(request.target);
      if(Date.now()>request.expires_at_ms||!same(row,saved.row))throw Error('画布已改变，请重新打开新建文字');
      const origin=params.position;
      if(!Array.isArray(origin)||origin.length!==2||origin.some(n=>!Number.isFinite(n)||n<0||n>1))throw Error('文字起点超出画布');
      const raw=newPointText(saved,origin,doc,params.box_size),wanted=plan(raw,params,doc.resolution,doc.width).value;
      return {kind:'new-text',row,anchor_history:row.history,before_xmp:row.XMPMetadataAsUTF8,
        source:{schema:1,canvas:{width:doc.width,height:doc.height,resolution:doc.resolution,mode:'RGB',depth:8,profile:doc.colorProfileName},
          layer:{name:'文字',text:{...raw,...wanted},xmp:''}}};
    }
    if(request.object_proof===true){
      if(!canProof(doc)||(await ps.core.getActiveTool())?.isModal!==false)throw Error('当前 Photoshop 或文档尚不能静默预览矢量对象');
      proofBefore=await proofStamp(doc,request.proof_isolated===true);
    }else if(saved.tableOnly){
      if(!params.cells||params.text_edit||params.object_source||(await ps.core.getActiveTool())?.isModal!==false)throw Error('请先结束当前编辑再创建独立表格');
    }else await finishEditing(request,saved);
    const row=saved.tableOnly?await tableAnchor(request.target):await descriptor(request.target,true);if(!same(row,saved.row))throw Error('文字或对象已改变，请重新读取');
    const existing=!saved.tableOnly && row.layerKind===5;
    if(params.plain_conversion!==undefined){
      if(!existing||!params.plain_conversion||params.object_source?.schema!==1||request.object_proof||
         params.cells||params.breaks||!same(params.plain_conversion,await conversionInfo(request.target,row.smartObjectMore?.transform)))
        throw Error('文字对象或效果已变更，请重新读取后确认转换');
    }
    if(saved.tableOnly && (request.object_proof || !params.cells))throw Error('独立表格只支持创建新对象');
    if(params.breaks!==undefined){
      if(!existing||request.object_proof||params.object_source?.schema!==1||
          !/^[0-9a-f]{64}$/.test(params.object_render))throw Error('文字对象分组目标无效');
      const model=params.object_source,canvas=model.canvas;
      if(canvas.mode!=='RGB'||canvas.depth!==8)throw Error('文字对象拆分需要 RGB 8 位源');
      const stamp=await proofStamp(doc,true);
      const started=Date.now();
      const groups=await ps.core.executeAsModal(async context=>{
        if(context.isCancelled||Date.now()>request.expires_at_ms||!same(await descriptor(request.target,true),row)||
            !same(stamp,await proofStamp(doc,true)))throw Error('拆分前文字对象已改变');
        const original=stamp.visibility.map(layer=>layer[0]);
        if(doc.mode!==ps.constants.DocumentMode.RGB||doc.bitsPerChannel!==ps.constants.BitsPerChannelType.EIGHT||
           !original.includes(request.target.active_layer_id))throw Error('拆分需要当前 RGB 8 位文档');
        const raw=measurementText(model.layer.text,canvas,doc);
        const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'测量分组文字'});
        try{
          const [made]=await batch([{_obj:'make',_target:[{_ref:'textLayer'}],using:clone(raw),_options:{dialogOptions:'silent'}}]);
          const target=await capture();
          if(target.document_id!==doc.id||target.layer_ids.length!==1||target.active_layer_id!==made.layerID||
             !Number.isSafeInteger(made.layerID)||original.includes(made.layerID))
            throw Error('无法核对文字测量图层');
          // A single make can drop the composer and direction of the last real paragraph.
          // Apply the editable fields to the identified scratch layer before verifying all runs.
          const restored={_obj:'textLayer'};
          for(const name of ['textKey','textStyleRange','paragraphStyleRange','antiAlias','orientation','textGridding','textShape','textClickPoint','transform','warp','kerningRange'])
            if(raw[name]!==undefined)restored[name]=clone(raw[name]);
          await batch([{_obj:'set',_target:[{_ref:'layer',_id:made.layerID}],
            to:{_obj:'layer',opacity:{_unit:'percentUnit',_value:0}},_options:{dialogOptions:'silent'}},
            {_obj:'set',_target:[{_ref:'textLayer',_id:made.layerID}],to:restored,_options:{dialogOptions:'silent'}}]);
          const measured=await descriptor(target);
          if(measured.textKey.textKey!==raw.textKey)throw Error('测量文字与对象内容不一致');
          const found=layout(measured.textKey),expected=layout(raw);
          for(const key of Object.keys(expected))if(!reconstructedEqual(found[key],expected[key]))
            throw Error('文字测量源与对象排版不一致 · '+key);
          const mismatch=[];
          if(!stylesMatch(measured.textKey,raw,doc.resolution,undefined,undefined,false,true,[],mismatch))
            throw Error('测量文字与对象样式不一致 · '+mismatch.join(' '));
          let wanted=null;
          if(Object.prototype.hasOwnProperty.call(params,'value')){
            const originalText=measurementText(measured.textKey,doc,canvas);
            const edited=plan(originalText,params,canvas.resolution,canvas.width).value;
            wanted=measurementText(edited,canvas,doc,true);
          }
          if(params.list_layout){
            if(!wanted)throw Error('缺少列表文字映射');
            await formatList(measured.textKey,wanted,params.list_layout,target,context);
          }
          const preview={...saved,row:measured,target};
          const slices=await split({...request,target,text:params},{saved:preview,context,wanted});
          return slices.map(group=>({...group,text:measurementText(group.text,doc,canvas)}));
        }finally{
          try{
            await context.hostControl.resumeHistory(history,false);
            if(ps.app.activeDocument.id!==doc.id||!same(stamp,await proofStamp(doc,true))||
                !same(await descriptor(request.target,true),row))throw Error('文字拆分测量恢复结果待核对');
          }catch(error){error.resultUnknown=true;throw error;}
        }
      },{commandName:'测量分组文字',timeOut:0});
      return {kind:'smart-object',row,before_xmp:row.XMPMetadataAsUTF8,before_render:params.object_render,
        transform:row.smartObjectMore?.transform,split_groups:groups,source:model,measure_history:stamp.history,measure_started_ms:started,measure_finished_ms:Date.now()};
    }
    if(params.cells)return prepareTable({request,params,row,proofBefore,doc,existing,tableOnly:saved.tableOnly});
    return prepareTextObject(request,params,row,proofBefore,doc);
  }
  async function prepareTextObject(request,params,row,proofBefore,doc){
    const existing=row.layerKind===5,raw=existing?params.object_source?.layer?.text:row.textKey;
    if(!raw||existing&&(!params.object_source||!/^[0-9a-f]{64}$/.test(params.object_render)))throw Error('文字对象源或显示校验缺失');
    if(existing&&plannedStyles(params).length&&params.object_source.schema!==1){
      // The service verifies the canonical source, embedded PDF and complete edit
      // before granting this single fixed-fixture dispatch. Normal updates retain their gate.
      const model=params.object_source;
      const reference={72:'af6782f84697093defe6f9a3cca3d43154ee14c6d88e993a1d7b41b2c8ab26cc',
        300:'c1b797f85097f6f6ad315ccda201cf08bc643c65263277298c66a28e7d2a415b'};
      if(request.list_v1_mixed_fixture!==true||request.object_proof||model.schema!==2||
         model.renderer!=='list-v1'||reference[model.canvas?.resolution]!==params.object_render)
        throw Error('此历史文字对象暂不支持排版修改');
    }
    if(params.text_kind!==undefined&&(existing||!same(nativeTextShape(row,doc),snapshot?.nativeTextShape)))
      throw Error('文字框或点文字边界已改变');
    const wanted=plan(raw,params,existing?params.object_source.canvas.resolution:undefined,
      existing?params.object_source.canvas.width:undefined,snapshot?.nativeTextShape).value;
    const canvas=existing?params.object_source.canvas:{width:doc.width,height:doc.height,resolution:doc.resolution,mode:doc.mode===ps.constants.DocumentMode.RGB?'RGB':'unsupported',depth:doc.bitsPerChannel===ps.constants.BitsPerChannelType.EIGHT?8:0,profile:doc.colorProfileName};
    if(canvas.mode!=='RGB'||canvas.depth!==8)throw Error('矢量文字对象目前仅支持RGB8源');
    const legacy=existing&&params.object_source.schema===2;
    const originalXmp=existing?params.object_source.layer.xmp:row.XMPMetadataAsUTF8;
    if(legacy && request.object_proof)throw Error('旧版文字对象在确认更新时迁移，请先结束预览');
    if(Object.prototype.hasOwnProperty.call(params,'list_xmp')&&params.list_xmp!==originalXmp&&!params.list_layout)
      throw Error('矢量列表缺少排版数据');
    if(params.list_layout){
      if(typeof params.list_xmp!=='string'||Math.abs(doc.resolution-canvas.resolution)>.001)throw Error('当前对象无法测量列表字宽');
      await ps.core.executeAsModal(async context=>{
        if(context.isCancelled||Date.now()>request.expires_at_ms||!same(await descriptor(request.target,true),row))throw Error('列表目标已改变');
        const stamp=await proofStamp(doc,true);
        if(request.proof_history!==undefined&&request.proof_history!==stamp.history)throw Error('画布自草稿预览后已改变');
        const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'测量矢量列表'});
        try{await formatList(raw,wanted,params.list_layout,request.target,context);}
        finally{
          try{
            await context.hostControl.resumeHistory(history,false);
            if(!same(await descriptor(request.target,true),row)||!same(await proofStamp(doc,true),stamp))throw Error('列表测量后的原稿状态待核对');
          }catch(error){error.resultUnknown=true;throw error;}
        }
      },{commandName:'测量矢量列表'});
    }
    return {kind:existing?'smart-object':'text',row,proofBefore,
      ...(params.plain_conversion?{plain_conversion:params.plain_conversion}:{}),before_xmp:row.XMPMetadataAsUTF8,...(!existing?{before_text:row.textKey}:{transform:row.smartObjectMore?.transform,before_render:params.object_render}),
      source:{schema:1,canvas,layer:{name:row.name,text:{...raw,...wanted},xmp:Object.prototype.hasOwnProperty.call(params,'list_xmp')?params.list_xmp:originalXmp}}};
  }
  async function finishObject(request,prepared,native,expected){
    if(native.phase!=='completed'){
      let unknown=native.result_unknown===true;
      if(!unknown)try{const row=prepared.anchor_history!==undefined?await tableAnchor(request.target):await descriptor(request.target,true);unknown=!same(row,prepared.row);}catch(_){unknown=true;}
      const error=Error(native.error||'文字对象执行失败');error.resultUnknown=unknown;
      if(!unknown && native.not_executed===true && native.legacy_list_route==='legacy-list-v1-not-executed'){
        error.legacyListRoute=native.legacy_list_route;error.notExecuted=true;
      }
      throw error;
    }
    if(request.object_proof===true){
      const f=native.result,scale=request.proof_scale??1,before=prepared.proofBefore;
      if(f?.verified!==true||f.restored!==true||f.frame_id!==request.id||f.document_id!==request.target.document_id||
         f.layer_id!==request.target.active_layer_id||f.history!==before?.history||f.scale!==scale||
         (f.isolated??false)!==(request.proof_isolated===true)||
         f.width!==before.size[0]*scale||f.height!==before.size[1]*scale||
         !same(await descriptor(request.target,true),prepared.row)||!same(await proofStamp(ps.app.activeDocument,request.proof_isolated===true),before))
        throw Error('矢量草稿恢复结果待核对');
      return f;
    }
    const target=await capture();
    if(target.document_id!==request.target.document_id||target.layer_ids.length!==1||target.active_layer_id!==native.result?.layer_id){const e=Error('文字对象目标结果待核对');e.resultUnknown=true;throw e;}
    if(prepared.plain_conversion){
      const row=await descriptor(target);
      if(native.result?.engine!=='native-text-layer'||native.result.verified!==true||native.result.count!==1||
         target.active_layer_id===request.target.active_layer_id||expected.layer_id!==target.active_layer_id||
         row.name!==prepared.row.name||row.textKey.textKey!==prepared.source.layer.text.textKey||
         row.XMPMetadataAsUTF8!==prepared.source.layer.xmp||!sameTarget(await capture(),target))
        throw Error('普通文字层的目标、正文或元数据读回不一致');
      snapshot=null;
      return native.result;
    }
    if(prepared.split_groups){
      const ids=native.result?.layer_ids,groups=expected.groups;
      if(native.result?.verified!==true||!Array.isArray(ids)||!Array.isArray(groups)||ids.length!==groups.length||
          groups.length!==prepared.split_groups.length||ids.length!==native.result.count||ids[0]!==target.active_layer_id||
          ids.includes(request.target.active_layer_id)||new Set(ids).size!==ids.length)throw Error('分组对象身份不一致');
      for(let i=0;i<ids.length;i++){
        const id=ids[i],specific={...target,layer_ids:[id],active_layer_id:id};
        const [row,meta,embedded]=await batch([...descriptorCommands(specific),
          {_obj:'get',_target:[{_ref:'property',_property:'smartObject'},...ref(specific)],_options:{dialogOptions:'silent'}}]);
        if(row.layerID!==id||groups[i].id!==id||row.layerKind!==5||typeof groups[i].xmp!=='string'||
            meta.XMPMetadataAsUTF8!==groups[i].xmp||embedded.smartObject?.placed?._value!=='vectorData'||
            embedded.smartObject.linked!==false)throw Error('分组矢量内容或文字源读回不一致');
      }
      if(!sameTarget(await capture(),target))throw Error('核对期间分组选区已改变');
      snapshot=null;return native.result;
    }
    const row=await descriptor(target,true);
    if(row.layerKind!==5||row.XMPMetadataAsUTF8!==expected.xmp){const e=Error('文字对象源读回不一致');e.resultUnknown=true;throw e;}
    if(prepared.text_update)await verifyTextUpdate(request,prepared,native,target);
    snapshot=null;
    if(prepared.kind==='new-text' && native.result?.verified===true)
      return rememberNewText(native.result,prepared.source.layer.text,prepared.source.canvas.resolution);
    return native.result;
  }
  function rememberNewText(result,raw,resolution){
    // Remember the first written character, even when the draft has mixed runs.
    const style=styleSignature(raw.textStyleRange[0].textStyle);
    const size=Number((pixels(style.size,resolution)*72/resolution).toFixed(6)),font=style.fontPostScriptName;
    if(typeof font!=='string'||!Number.isFinite(size)||size<.01||size>1296)return result;
    const family=installedFace(font)?.fontName || fontCatalog?.find(row=>row[2]===font)?.[0];
    return {...result,new_text_style:{font,size,...(family?{family}:{})}};
  }
  async function replaceNewText(request,saved,params){
    const origin=params.position;
    if(params.new_text!==true||request.command!=='text.replace'||request.proof_history!==undefined||
       params.text_kind!==undefined||params.list_xmp!==undefined||params.list_layout||!Array.isArray(origin)||
       origin.length!==2||origin.some(value=>!Number.isFinite(value)||value<0||value>1))
      throw Error('新建普通文字的放置参数无效');
    let uncertain=false;
    try{return await ps.core.executeAsModal(async context=>{
      const doc=ps.app.activeDocument,target=request.target;
      if(context.isCancelled||Date.now()>request.expires_at_ms||doc.id!==target.document_id||
         (await ps.core.getActiveTool())?.isModal!==false||!same(await tableAnchor(target),saved.row))
        throw Error('新建普通文字的画布或插入目标已改变');
      const stamp=await proofStamp(doc,true);
      if(stamp.history!==saved.row.history||!sameTarget(await capture(),target))throw Error('新建普通文字的画布已改变');
      const raw=newPointText(saved,origin,doc,params.box_size),wanted={...raw,...plan(raw,params,doc.resolution,doc.width).value};
      const history=await context.hostControl.suspendHistory({documentID:target.document_id,name:'新建普通文字'});
      let committing=false;
      try{
        async function requireSelection(expected) {
          if(context.isCancelled||Date.now()>request.expires_at_ms||!sameTarget(await capture(),expected))
            throw Error('新建普通文字操作已取消或选区已改变');
        }
        const original=stamp.visibility;
        const anchorIndex=original.findIndex(layer=>layer[0]===target.active_layer_id);
        await requireSelection(target);
        const [anchor]=doc.activeLayers;
        if(anchorIndex<0||anchor?.id!==target.active_layer_id)throw Error('新建文字锚点读取失败');

        // As with fill/adjustment creation, Photoshop can consume an empty
        // non-background pixel layer. Unknown pixel bounds require protection.
        let mayConsume=anchor.kind===ps.constants.LayerKind.NORMAL&&!anchor.isBackgroundLayer;
        if(mayConsume) {
          try {
            const bounds=anchor.boundsNoEffects;
            if(bounds&&['left','top','right','bottom'].every(key=>Number.isFinite(bounds[key]))&&
               bounds.right>bounds.left&&bounds.bottom>bounds.top)mayConsume=false;
          } catch(_) {}
        }
        let insertTarget=target,protection=null;
        if(mayConsume) {
          const [blank]=await batch([{_obj:'make',_target:[{_ref:'layer'}],_options:{dialogOptions:'dontDisplay'}}]);
          insertTarget=await capture();
          const id=insertTarget.active_layer_id,[layer]=doc.activeLayers,tree=proofVisibility(doc.layers);
          protection=tree[anchorIndex];
          if(!Number.isSafeInteger(id)||id<=0||insertTarget.document_id!==target.document_id||
             insertTarget.session!==target.session||insertTarget.layer_ids.length!==1||insertTarget.layer_ids[0]!==id||layer?.id!==id||
             layer.kind!==ps.constants.LayerKind.NORMAL||layer.isBackgroundLayer||
             blank.layerID!==undefined&&blank.layerID!==id||original.some(row=>row[0]===id)||
             tree.length!==original.length+1||protection?.[0]!==id||protection[1]!==original[anchorIndex][1]||
             !same(tree.filter(row=>row[0]!==id),original))throw Error('新建文字保护层身份或位置不一致');
        }
        await requireSelection(insertTarget);
        const [made]=await batch([{_obj:'make',_target:[{_ref:'textLayer'}],using:clone(wanted),_options:{dialogOptions:'silent'}}]);
        const selected=await capture(),id=selected.active_layer_id,protectionId=protection?.[0];
        let inventory=proofVisibility(doc.layers);
        const transient=protection&&inventory.find(row=>row[0]===protectionId);
        if(!Number.isSafeInteger(id)||id<=0||id!==made.layerID||id===protectionId||
           selected.session!==target.session||selected.document_id!==target.document_id||
           selected.layer_ids.length!==1||selected.layer_ids[0]!==id||
           original.some(layer=>layer[0]===id)||inventory.filter(layer=>layer[0]===id).length!==1||
           !same(inventory.filter(layer=>layer[0]!==id&&layer[0]!==protectionId),original)||
           protection&&(inventory.filter(layer=>layer[0]!==protectionId)[anchorIndex]?.[0]!==id||
             inventory.find(layer=>layer[0]===id)?.[1]!==protection[1])||
           transient&&(!same(transient,protection)||inventory.filter(layer=>layer[0]===protectionId).length!==1))
          throw Error('新建文字图层身份或选区不一致');
        if(transient) {
          await requireSelection(selected);
          const retained=Array.from(anchor.parent?.layers??doc.layers).find(layer=>layer.id===protectionId);
          if(retained?.kind!==ps.constants.LayerKind.NORMAL||retained.isBackgroundLayer)
            throw Error('无法核对待删除的新建文字保护层');
          const expected=inventory.filter(layer=>layer[0]!==protectionId);
          await batch([{_obj:'delete',_target:ref(insertTarget),_options:{dialogOptions:'silent'}}]);
          inventory=proofVisibility(doc.layers);
          if(!same(inventory,expected))throw Error('新建文字保护层删除后图层树不一致');
        }
        // A bare make can materialize the host defaults on the final paragraph.
        const afterMake=await descriptor(selected);
        await requireSelection(selected);
        await batch([textWriteCommand(afterMake.textKey,true)(wanted)]);
        const after=await descriptor(selected);
        await requireSelection(selected);
        if(after.textKey.textKey!==wanted.textKey||!stylesMatch(after.textKey,wanted,doc.resolution,undefined,undefined,false,true)||
           !reconstructedEqual(layout(after.textKey),layout(wanted))||!same(proofVisibility(doc.layers),inventory)||
           !same([doc.width,doc.height,doc.resolution],stamp.size)||
           !same(Array.from(ps.app.documents,d=>d.id),stamp.documents))throw Error('新建文字或样式读回不一致');
        const result=rememberNewText({verified:true,count:1,layer_id:id,engine:'native-text-layer'},after.textKey,doc.resolution);
        committing=true;
        await context.hostControl.resumeHistory(history,true);
        snapshot=null;
        return result;
      }catch(error){
        try{
          if(committing)throw error;
          await context.hostControl.resumeHistory(history,false);
          if(!same(await tableAnchor(target),saved.row)||!same(await proofStamp(doc,true),stamp))throw Error('新建文字恢复不一致');
        }catch(_){uncertain=true;}
        throw error;
      }
    },{commandName:'新建普通文字',timeOut:0});}
    catch(error){if(uncertain){const unknown=Error('新建普通文字结果待核对');unknown.resultUnknown=true;throw unknown;}throw error;}
  }
  // Store range boundaries and formatting only. Never put the source string on
  // the system clipboard or in a task receipt. Range endpoints are UTF-16.
  async function copyFormat(request,check) {
    const target=request.target;
    if(target?.session!==session||target.layer_ids?.length!==1||target.layer_ids[0]!==target.active_layer_id||
       !sameTarget(await capture(),target))throw Error('请单选一个普通文字图层');
    const combined=request.command==='shape.copyFillStyle';
    const [start,row,end]=await batch([historyRequest(),layerDescriptorCommand(target.document_id,target.active_layer_id,false,combined),historyRequest()]);
    if(!Number.isSafeInteger(start.ID)||start.ID!==end.ID||!sameTarget(await capture(),target))throw Error('复制期间文字图层已改变');
    check();
    const source=checkMultiRow(target.active_layer_id,row),raw=source.textKey;
    // Freeze both parts in the same history snapshot. Do not depend on a
    // native effects clipboard that can change before (or between) pastes.
    const effects=combined&&source.layerEffects?effectPayload(source.layerEffects):null;
    if(combined&&(!effects||!Object.keys(effects).some(k=>k!=='_obj'&&k!=='scale')))return null;
    const chars=[],paragraphs=[0];
    for(let at=0;at<raw.textKey.length;){
      chars.push(at);
      if(raw.textKey[at]==='\r')paragraphs.push(at+1);
      at+=raw.textKey.codePointAt(at)>65535?2:1;
    }
    return {chars,paragraphs,pairs:kernings(raw),...(effects?{effects}:{}),textStyleRange:raw.textStyleRange,
      paragraphStyleRange:raw.paragraphStyleRange,antiAlias:raw.antiAlias,textGridding:raw.textGridding};
  }
  function formattedText(raw,brush) {
    const value={_obj:'textLayer',textKey:raw.textKey,kerningRange:[]};
    for(const key of ['antiAlias','textGridding'])if(brush[key]!==undefined)value[key]=clone(brush[key]);
    // Match runs by character and paragraph, extending the last visible
    // style when a destination is longer. Never split a surrogate pair.
    for(const field of ['textStyle','paragraphStyle']){
      const key=field+'Range',src=brush[key],paragraph=field==='paragraphStyle';
      const offsets=paragraph?brush.paragraphs:brush.chars;
      let index=0,prior=-1,ordinal=0;
      const rows=value[key]=[];
      for(let from=0;from<=raw.textKey.length;ordinal++){
        const at=offsets[Math.min(ordinal,offsets.length-1)]??0;
        while(index<src.length-1&&at>=src[index].to)index++;
        const newline=paragraph?raw.textKey.indexOf('\r',from):-1;
        const to=paragraph?(newline<0?raw.textKey.length+1:newline+1):from+(raw.textKey.codePointAt(from)>65535?2:1);
        if(!paragraph&&index===prior)rows[rows.length-1].to=to;
        else {
          if(rows.length>=1024)throw Error('目标文字的样式范围超过上限');
          rows.push({...clone(src[index]),from,to});
        }
        const pair=!paragraph&&ordinal+1<offsets.length&&brush.pairs.get(at);
        if(pair&&pair.to===offsets[ordinal+1]&&to<raw.textKey.length&&raw.textKey[from]!=='\r'&&raw.textKey[to]!=='\r')
          value.kerningRange.push({...pair,from,to});
        prior=index;from=to;
      }
    }
    if(brush.pairs.size)applyKerningModes(value);
    if(JSON.stringify(value).length>524288)throw Error('目标文字的样式描述过大');
    return value;
  }

  async function pasteFormat(request,brush) {
    if(request.command!=='pasteStyle'||!brush)throw Error('请先复制文字样式');
    return replaceMulti(request,null,null,brush);
  }
  async function replaceMulti(request,saved,params,brush=null) {
    if(!brush&&(request.command!=='text.replace'||request.proof_history!==undefined))throw Error('多选文字排版暂不支持此操作');
    const edits=brush?request.target.layer_ids.map(layer_id=>({layer_id})):params?.multi_edits;
    if(!Array.isArray(edits)||edits.length>64)throw Error('批量文字修改参数无效');
    const seen=new Set();
    for(const item of edits){
      if(!item||typeof item!=='object'||!Number.isInteger(item.layer_id)||(!brush&&!saved.rows.has(item.layer_id))||seen.has(item.layer_id))
        throw Error('批量文字目标图层无效');
      seen.add(item.layer_id);
    }
    const tool=await ps.core.getActiveTool();
    if(tool?.isModal!==false)throw Error('请先完成当前 Photoshop 工具编辑');
    if(brush&&!edits.length)throw Error("请选择文字图层");
    if(!edits.length){
      const current=await multiDescriptors(request.target);
      for(const row of current){
        if(!same(clone({...row,itemIndex:undefined}),saved.rows.get(row.layerID)))throw Error('文字内容或样式已改变，请重新读取');
      }
      return {verified:true,count:0,layer_ids:[]};
    }
    let uncertain=false;
    try{return await ps.core.executeAsModal(async context=>{
      if(context.isCancelled||Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
      const doc=ps.app.activeDocument;
      const effects=brush?.effects;
      const beforeRows=await multiDescriptors(request.target,null,false,!!brush,!!effects);
      if(brush){
        const layers=Array.from(doc.activeLayers);
        if(layers.length!==edits.length||layers.some(layer=>{
          if(layer.kind!==ps.constants.LayerKind.TEXT||!seen.has(layer.id))return true;
          for(let p=layer;p;p=p.parent)if(p.allLocked)return true;
          return false;
        }))throw Error('请选择未锁定的普通文字图层');
      }
      const beforeById=new Map(beforeRows.map(r=>[r.layerID,clone({...r,itemIndex:undefined})]));
      if(!brush)for(const [id,expected] of saved.rows.entries()){
        if(!same(beforeById.get(id),expected))throw Error('文字内容或样式已改变，请重新读取');
      }
      const prepared=[];
      for(const item of edits){
        const before=beforeById.get(item.layer_id);
        if(brush){
          const value=formattedText(before.textKey,brush);
          prepared.push({layer_id:item.layer_id,before,wanted:{value},styles:[]});
          continue;
        }
        const wanted=plan(before.textKey,item,doc.resolution,doc.width);
        const styles=plannedStyles(item);
        if(wanted.value.textKey===before.textKey.textKey && !styles.length)continue;
        prepared.push({layer_id:item.layer_id,before,wanted,styles});
      }
      if(!prepared.length)return {verified:true,count:0,layer_ids:[]};
      const history=await context.hostControl.suspendHistory({documentID:request.target.document_id,
        name:effects?'粘贴文字样式和图层效果':brush?'粘贴文字样式':'批量处理文字'});
      let ending=false;
      const selectOnly=id=>({_obj:'select',_target:[{_ref:'layer',_id:id}],makeVisible:false,_options:{dialogOptions:'silent'}});
      const restoreSelection=()=>{
        const ordered=[...request.target.layer_ids.filter(id=>id!==request.target.active_layer_id),request.target.active_layer_id];
        return ordered.map((id,i)=>({_obj:'select',_target:[{_ref:'layer',_id:id}],makeVisible:false,
          ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),_options:{dialogOptions:'silent'}}));
      };
      try{
        for(let i=0;i<prepared.length;++i){
          if(context.isCancelled||Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
          const {layer_id,before,wanted,styles}=prepared[i];
          context.reportProgress?.({commandName:'写入文字 ('+(i+1)+'/'+prepared.length+')'});
          const writeCmd=textWriteCommand(before.textKey,!!brush)(wanted.value);
          const readCmd=layerDescriptorCommand(request.target.document_id,layer_id,false,!!effects);
          const writes=[selectOnly(layer_id),writeCmd];
          if(effects)writes.push({_obj:'set',_target:[{_ref:'property',_property:'layerEffects'},...readCmd._target._ref],
            to:clone(effects),_options:{dialogOptions:'silent'}});
          const rows=await batch([...writes,readCmd]);
          const after=checkMultiRow(layer_id,rows[writes.length]);
          if(effects&&(!after.layerEffects||!same(effectPayload(after.layerEffects),effects)))
            throw Error('文字图层效果读回不一致');
          const mismatch=[];
          if(after.textKey.textKey!==wanted.value.textKey||
             !stylesMatch(after.textKey,wanted.value,doc.resolution,brush||styles.some(s=>s.fontPostScriptName)?undefined:before.textKey,wanted.origins,undefined,!!brush,styles,mismatch))
            throw Error('批量文本或样式读回不一致 '+mismatch.join(' '));
          if(!same(layout(after.textKey),layout({...before.textKey,...wanted.value})))
            throw Error('批量文字框位置或尺寸读回不一致');
        }
        await batch(restoreSelection());
        if(!sameTarget(await capture(),request.target))throw Error('批量写入后选区未能恢复');
        if(context.isCancelled)throw Error('文本操作已取消');
        ending=true;
        await context.hostControl.resumeHistory(history,true);
        snapshot=null;
        return {verified:true,count:prepared.length,layer_ids:prepared.map(p=>p.layer_id),...(brush?{text_format:true}:{}),
          ...(effects?{text_effects:true}:{})};
      }catch(error){
        try{
          if(ending)throw error;
          await context.hostControl.resumeHistory(history,false);
          const afterRollback=await multiDescriptors(request.target,null,false,!!brush,!!effects);
          for(const row of afterRollback){
            if(!same(clone({...row,itemIndex:undefined}),beforeById.get(row.layerID)))throw Error('Multi text restore mismatch');
          }
        }catch(_){uncertain=true;}
        throw error;
      }
    },{commandName:'批量处理文字',timeOut:0});}
    catch(error){if(uncertain){const unknown=Error('批量文字恢复结果待核对');unknown.resultUnknown=true;throw unknown;}throw error;}
  }
  async function replace(request) {
    const saved=snapshot,params=request.text;
    if(!saved||params?.revision!==saved.revision||!sameTarget(saved.target,request.target)||Date.now()-saved.time>(Object.prototype.hasOwnProperty.call(params || {},'value')||saved.multi?1800000:60000))throw Error('文本预览已过期，请重新读取');
    if(saved.multi)return replaceMulti(request,saved,params);
    if(saved.newText)return replaceNewText(request,saved,params);
    const wanted=plan(saved.row.textKey,params,undefined,undefined,saved.nativeTextShape);
    const tagging=Object.prototype.hasOwnProperty.call(params,'list_xmp');
    if(tagging&&(typeof params.list_xmp!=='string'||params.list_xmp.length>131072||params.list_xmp.includes('\0')))throw Error('列表标记数据无效');
    const proof=request.command==='text.proof',scale=request.proof_scale??1,isolated=proof&&request.proof_isolated===true;
    if(proof&&!canProof(ps.app.activeDocument))throw Error('当前文档或宿主未验证草稿预览');
    if(!Number.isInteger(scale)||scale<1||scale>8||scale!==1&&(!proof||!Number.isSafeInteger(request.proof_history)))
      throw Error('高清草稿预览缺少有效原尺寸草稿');
    const styles=plannedStyles(params);
    if(!proof && request.proof_history===undefined && wanted.value.textKey===saved.row.textKey.textKey&&!styles.length&&!params.kerning&&!params.box_size&&!params.text_kind&&!params.list_layout&&(!tagging||params.list_xmp===(saved.row.XMPMetadataAsUTF8||''))){
      if(!same(await descriptor(request.target),saved.row))throw Error('文字内容或样式已改变，请重新读取');
      return {verified:true,count:0};
    }
    if(proof || request.proof_history!==undefined){
      if((await ps.core.getActiveTool())?.isModal!==false)throw Error('请先完成当前 Photoshop 工具编辑');
    }else await finishEditing(request,saved);
    let uncertain=false;
    try {return await ps.core.executeAsModal(async context=>{
      if(context.isCancelled||Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
      const doc=ps.app.activeDocument;
      const stamp=proof || request.proof_history!==undefined?await proofStamp(doc,isolated):null;
      if(request.proof_history!==undefined && request.proof_history!==stamp.history)throw Error('画布自预览后已改变，请重新预览');
      const before=await descriptor(request.target);
      if(!same(before,saved.row))throw Error('文字内容或样式已改变，请重新读取');
      if(params.text_kind!==undefined&&!same(nativeTextShape(before,doc),saved.nativeTextShape))throw Error('文字框或点文字边界已改变');
      const history=await context.hostControl.suspendHistory({documentID:request.target.document_id,name:'处理文字'});
      let ending=false;
      try {
        if(context.isCancelled||Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
        // PS24.0 rejects a document-qualified textLayer identifier. The modal
        // fresh capture above binds the active text reference to this exact ID.
        if(params.list_layout){if(!tagging)throw Error('列表排版缺少持久标记');await formatList(before.textKey,wanted.value,params.list_layout,request.target,context);}
        if(context.isCancelled||Date.now()>request.expires_at_ms||params.list_layout&&!sameTarget(await capture(),request.target))throw Error('文本操作已取消或目标已改变');
        const writes=[textWriteCommand(before.textKey,!!params.text_kind)(wanted.value)];
        if(tagging&&params.list_xmp!==(before.XMPMetadataAsUTF8||''))writes.push({_obj:'set',_target:[{_ref:'property',_property:'XMPMetadataAsUTF8'},...ref(request.target)],to:{_obj:'layer',XMPMetadataAsUTF8:params.list_xmp},_options:{dialogOptions:'silent'}});
        if(!proof)context.reportProgress?.({commandName:'写入文字和样式'});
        const rows=await batch([...writes,...descriptorCommands(request.target)]);
        if(!proof)context.reportProgress?.({commandName:'核对文字和样式'});
        const after=await checkedDescriptor(request.target,rows[writes.length],rows[writes.length+1]);
        if(after.textKey.textKey!==wanted.value.textKey||!stylesMatch(after.textKey,wanted.value,undefined,styles.some(style=>style.fontPostScriptName)?undefined:before.textKey,wanted.origins,params.list_layout,false,styles))throw Error('文本或样式读回不一致');
        if(!same(layout(after.textKey),layout({...before.textKey,...wanted.value})))throw Error('文字框位置或尺寸读回不一致');
        if((after.XMPMetadataAsUTF8||'')!==(tagging?params.list_xmp:(before.XMPMetadataAsUTF8||'')))throw Error('列表标记读回不一致');
        if(proof){
          if(context.isCancelled || !sameTarget(await capture(),request.target))throw Error('草稿预览目标已改变');
          const [width,height,resolution]=stamp.size;
          if(scale>1){
            if(![width,height].every(v=>v*scale<=8192)||width*height*scale*scale>16777216)
              throw Error('高清草稿超出像素上限');
            await doc.resizeImage(width*scale,height*scale,resolution*scale,ps.constants.ResampleMethod.BICUBIC);
            if(doc.width!==width*scale||doc.height!==height*scale||Math.abs(doc.resolution-resolution*scale)>.001||
                context.isCancelled||!sameTarget(await capture(),request.target))throw Error('高清草稿尺寸或目标未确认');
            if((await descriptor(request.target)).textKey.textKey!==after.textKey.textKey)throw Error('高清草稿文字改变');
          }
          const hidden=[];
          if(isolated){
            const tree=stamp.visibility;
            let active=request.target.active_layer_id;
            while(active){
              const row=tree.find(([id])=>id===active);
              if(!row)throw Error('无法定位草稿背景图层');
              hidden.push(...tree.filter(([id,parent,visible])=>parent===row[1]&&id!==active&&visible).map(([id])=>id));
              active=row[1];
            }
          }
          const visibility=(action,ids)=>batch(ids.map(id=>({_obj:action,_target:[{_ref:'layer',_id:id}],_options:{dialogOptions:'silent'}})));
          try {
            if(hidden.length){
              await visibility('hide',hidden);
              const remaining=proofVisibility(doc.layers);
              if(remaining.some(([id,,visible])=>visible&&hidden.includes(id)))throw Error('无法隐藏草稿背景图层');
            }
            await options.saveProof(request,doc);
          }finally{
            if(hidden.length)await visibility('show',hidden);
          }
          ending=true;
          await context.hostControl.resumeHistory(history,false);
          if(!sameTarget(await capture(),request.target)||!same(await descriptor(request.target),before)||!same(await proofStamp(doc,isolated),stamp))throw Error('草稿预览后的原文档状态待核对');
          return {verified:true,restored:true,frame_id:request.id,document_id:doc.id,layer_id:request.target.active_layer_id,
            history:stamp.history,width:width*scale,height:height*scale,scale,...(isolated?{isolated:true}:{})};
        }
        if(context.isCancelled)throw Error('文本操作已取消');
        ending=true;
        await context.hostControl.resumeHistory(history,true);snapshot=null;
        return {verified:true,count:wanted.count};
      } catch(error) {
        try {
          if(ending)throw error;
          await context.hostControl.resumeHistory(history,false);
          if(!same(await descriptor(request.target),before)||proof&&!same(await proofStamp(doc,isolated),stamp))throw Error('Text restore mismatch');
        } catch(_) {uncertain=true;}
        throw error;
      }
    },{commandName:'处理文字',timeOut:0,interactive:proof});}
    catch(error){if(uncertain){const unknown=Error('文字恢复结果待核对');unknown.resultUnknown=true;throw unknown;}throw error;}
  }
  async function split(request,measurement=null) {
    const saved=measurement?.saved||snapshot,params=request.text,ends=params?.breaks;let raw=saved?.row.textKey;
    if(!saved||params?.revision!==saved.revision||!sameTarget(saved.target,request.target)||Date.now()-saved.time>(Object.prototype.hasOwnProperty.call(params || {},'value')?1800000:60000))throw Error('文本预览已过期，请重新读取');
    if(raw.kerningRange?.length)throw Error('含有手动字偶的文字暂不支持拆分');
    const prepared=measurement?measurement.wanted:params&&Object.prototype.hasOwnProperty.call(params,'value')?plan(raw,params).value:null;
    if(prepared)raw={...raw,...prepared};
    if(prepared&&!['original','lines'].includes(params.layout))throw Error('文字拆分布局无效');
    const flow=prepared&&params.layout==='lines';
    if(flow&&raw.orientation&&raw.orientation._value!=='horizontal')throw Error('逐行排列暂不支持竖排文字，请选择保留位置');
    if(!Array.isArray(ends)||ends.length<2||ends.length>64||ends[ends.length-1]!==raw.textKey.length||ends.some((end,index)=>!Number.isInteger(end)||end<1||end>raw.textKey.length||(index>0&&end<=ends[index-1])||(end<raw.textKey.length&&raw.textKey[end-1]!=='\r')))throw Error('分组必须按预览行顺序完整覆盖文字，最多64组');
    let from=0;const groups=[];
    for(const end of ends) {
      const to=raw.textKey[end-1]==='\r'?end-1:end,text=raw.textKey.slice(from,to);
      if(/\S/.test(text))groups.push({from,to,text});from=end;
    }
    if(groups.length<2)throw Error('拆分需要至少两组非空文字');
    const shape=raw.textShape?.[0],matrix=raw.transform||{xx:1,xy:0,yx:0,yy:1};
    // shortcut: path/warp/effect text is rejected until its glyph geometry can be verified.
    if(raw.textShape?.length!==1||!['paint','box'].includes(shape?.char?._value)||raw.warp?.warpStyle?._value!=='warpNone'||
        (shape.columnCount??1)!==1||(shape.rowCount??1)!==1||shape.char._value==='box'&&raw.orientation?._value!=='horizontal'||
        shape.transform&&(['xx','yy'].some(key=>shape.transform[key]!==1)||['xy','yx'].some(key=>shape.transform[key]!==0))||
        ['xx','xy','yx','yy'].some(key=>!Number.isFinite(matrix[key]))||Math.abs(matrix.xx*matrix.yy-matrix.xy*matrix.yx)<.000001)throw Error('此文字的路径或变形暂不能安全拆分');
    if(!measurement)await finishEditing(request,saved);
    let uncertain=false,commitAttempted=false;
    const perform=async context=>{
      if(context.isCancelled||!measurement&&Date.now()>request.expires_at_ms)throw Error('文本操作已取消');
      const sourceReads=descriptorCommands(request.target);
      const [beforeRow,beforeMetadata,flags]=await batch([...sourceReads,{_obj:'multiGet',_target:{_ref:ref(request.target)},extendedReference:[['visible','group','layerEffects','opacity']],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}}]);
      const before=await checkedDescriptor(request.target,beforeRow,beforeMetadata);
      if(!same(before,saved.row))throw Error('文字内容或样式已改变，请重新读取');
      if(typeof flags.visible!=='boolean'||typeof flags.group!=='boolean'||flags.group===true||flags.layerEffects&&Object.keys(flags.layerEffects).some(key=>!['_obj','scale'].includes(key)))throw Error('带剪贴或图层效果的文字暂不能安全拆分');
      const doc=ps.app.activeDocument,width=doc.width,height=doc.height,resolution=doc.resolution,selected=doc.activeLayers;
      const opacity=selected?.length===1&&selected[0].id===request.target.active_layer_id?selected[0].opacity:NaN;
      if(!Number.isFinite(opacity)||opacity<0||opacity>100||flags.opacity===undefined)throw Error('无法核对原文字透明度，未执行拆分');
      if(doc.id!==request.target.document_id||!Number.isFinite(width)||!Number.isFinite(height)||width<=0||height<=0)throw Error('无法读取文字画布尺寸');
      const tree=await readTree(doc),original=request.target.active_layer_id,index=tree.order.indexOf(original),parent=tree.rows.find(row=>row.layerID===original)?.parentLayerID;
      if(index<0||!Number.isInteger(parent))throw Error('文字位置已改变，请重新读取');
      const measuredGroups=[];
      const history=measurement?null:await context.hostControl.suspendHistory({documentID:doc.id,name:'拆分文字图层'}),created=[],positions=[];
      const property=target=>({_obj:'multiGet',_target:{_ref:ref(target)},extendedReference:[['layerID','textKey','parentLayerID']],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}});
      const opacityTo=(id,value)=>({_obj:'set',_target:[{_ref:'layer',_id:id}],to:{_obj:'layer',opacity:{_unit:'percentUnit',_value:value}},_options:{dialogOptions:'silent'}});
      const visibility=target=>({_obj:'multiGet',_target:{_ref:ref(target)},extendedReference:[['layerID','visible','opacity']],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}});
      const sameCopy=(row,target)=>row.layerID===target.active_layer_id&&row.parentLayerID===parent;
      const rawStylesEqual=(left,right)=>['textStyleRange','paragraphStyleRange','kerningRange']
        .every(key=>JSON.stringify(left[key])===JSON.stringify(right[key]));
      let phase='完整文字';
      function ink(value) {
        const box=value?.boundingBox,keys=['left','top','right','bottom'];
        const values=keys.map(key=>pixels(box?.[key],resolution));
        if(values.some(value=>!Number.isFinite(value))||values[2]<=values[0]||values[3]<=values[1])throw Error('无法读取独立文字字形（'+phase+'；单位='+keys.map(key=>box?.[key]?._unit||'缺失').join('/')+'；DPI='+doc.resolution+'）');
        return values;
      }
      let prepareWrite=textWriteCommand(raw);
      let preparedOriginal=before;
      try {
        if(prepared&&(measurement||prepared.textKey!==before.textKey.textKey||plannedStyles(params).length)) {
          const [,preparedRow,preparedMetadata]=await batch([prepareWrite(prepared),...sourceReads]);
          preparedOriginal=await checkedDescriptor(request.target,preparedRow,preparedMetadata);
          if(preparedOriginal.textKey.textKey!==prepared.textKey||!stylesMatch(preparedOriginal.textKey,prepared,resolution)||!same(layout(preparedOriginal.textKey),layout(before.textKey)))throw Error('拆分前的文字或样式读回不一致');
          raw=preparedOriginal.textKey;prepareWrite=textWriteCommand(raw);
        }
        let measureShape=null,origBoxTop=0,origBoxBottom=0,boxScaleToPx=1;
        if(shape.char._value==='box'&&shape.bounds&&Number.isFinite(shape.bounds.top)&&Number.isFinite(shape.bounds.bottom)){
          origBoxTop=shape.bounds.top;origBoxBottom=shape.bounds.bottom;
          const origHeight=origBoxBottom-origBoxTop;
          boxScaleToPx=Number.isFinite(resolution)&&resolution>0?(resolution/72):1;
          if(origHeight>0&&origHeight<=100000){
            measureShape=clone(raw.textShape);
            measureShape[0].bounds.bottom=Math.fround(origBoxTop+Math.min(100000,Math.max(origHeight*8,origHeight+4000/boxScaleToPx)));
          }
        }
        const identityOrigins=measureShape?Array.from({length:raw.textKey.length+1},(_,i)=>Math.min(i,raw.textKey.length-1)):null;
        for(const group of groups) {
          if(context.isCancelled)throw Error('文本操作已取消');
          phase='复制分组 '+(created.length+1);
          await batch([{_obj:'duplicate',_target:ref(request.target),_options:{dialogOptions:'silent'}}]);
          const target=await capture();
          if(target.document_id!==doc.id||target.layer_ids.length!==1||tree.order.includes(target.active_layer_id)||created.includes(target.active_layer_id))throw Error('新文字图层身份未确认');
          created.push(target.active_layer_id);
          // Keep text layout active without painting the measurement copy.
          const setup=[];
          if(!flags.visible)setup.push({_obj:'show',_target:[{_ref:'layer',_id:target.active_layer_id}],_options:{dialogOptions:'silent'}});
          setup.push(opacityTo(target.active_layer_id,0));
          if(measureShape)setup.push(prepareWrite({...mappedText(raw,raw.textKey,identityOrigins),textShape:clone(measureShape)}));
          const readCopy=property(target);
          const initial=await batch([...setup,readCopy]),fullRow=initial[setup.length];
          if(!sameCopy(fullRow,target)||fullRow.textKey?.textKey!==raw.textKey||
             !rawStylesEqual(fullRow.textKey,raw)&&!stylesMatch(fullRow.textKey,raw,resolution))throw Error('新文字副本读取不一致');
          phase='完整文字';const sourceBox=ink(fullRow.textKey);
          // All probes stay on this transparent copy. Photoshop runs the ordered
          // write/read pairs before any document-visible replacement is allowed.
          const probes=[];
          let probe=null,masked=null,originalTop=null,expected=null;
          if((shape.char._value==='box'||flow)&&group.from) {
            const distance=2*(sourceBox[3]-sourceBox[1])+100;
            if(!Number.isFinite(resolution)||resolution<=0)throw Error('无法核对文字分辨率');
            const prefix=raw.textKey.slice(0,group.to),origins=Array.from({length:prefix.length+1},(_,i)=>Math.min(i,group.to-1));
            probe=mappedText(raw,prefix,origins);
            // Preserve the real prefix's wrapping; move only its ink below the target to read that target's top.
            probe.textStyleRange=probe.textStyleRange.flatMap(range=>{
              if(range.from>=group.from)return [range];
              const shifted=clone(range),style=shifted.textStyle,baseline=style.baselineShift;
              const offset=baseline===undefined||baseline===0?0:pixels(baseline,resolution);
              if(!Number.isFinite(offset))throw Error('无法核对文字基线（单位='+String(baseline?._unit||'缺失')+'；DPI='+resolution+'）');
              shifted.to=Math.min(range.to,group.from);style.baselineShift={_unit:'pixelsUnit',_value:offset-distance};delete style.impliedBaselineShift;
              return range.to>group.from?[shifted,{...range,from:group.from}]:[shifted];
            });
            const outgoing=clone(probe);
            for(const range of outgoing.textStyleRange)if(range.from<group.from)range.textStyle.baselineShift={_unit:'pointsUnit',_value:range.textStyle.baselineShift._value*72/resolution};
            probes.push(prepareWrite(outgoing),readCopy);
          }
          if(!flow) {
            masked=raw.textKey.slice(0,group.from).replace(/[^\r]/g,' ')+group.text;
            const maskedOrigins=Array.from({length:masked.length+1},(_,index)=>Math.min(index,group.to-1));
            probes.push(prepareWrite(mappedText(raw,masked,maskedOrigins)),readCopy);
          }
          const origins=Array.from({length:group.text.length+1},(_,index)=>Math.min(group.from+index,group.to-1)),value=mappedText(raw,group.text,origins);
          probes.push(prepareWrite(value),readCopy);
          if(context.isCancelled)throw Error('文本操作已取消');
          phase='测量分组 '+created.length;
          const observed=await batch(probes);
          if(probe) {
            const measured=observed[1];
            // The artificial baseline shift affects the placement calculation.
            if(!sameCopy(measured,target)||measured.textKey?.textKey!==probe.textKey||!stylesMatch(measured.textKey,probe,resolution))throw Error('文字基线测量读回不一致');
            phase='分组定位';originalTop=ink(measured.textKey)[1];
            if(originalTop<sourceBox[1]-.05||originalTop>sourceBox[3]+.05)throw Error('溢出文本框的文字暂不能安全拆分');
          }
          if(!flow) {
            const maskRow=observed[probe?3:1];
            if(!sameCopy(maskRow,target)||maskRow.textKey?.textKey!==masked)throw Error('文字位置参照读回不一致');
            phase='位置参照';expected=ink(maskRow.textKey);
          }
          const isolated=observed[observed.length-1];phase='独立分组';const box=ink(isolated.textKey);
          if(!sameCopy(isolated,target))throw Error('拆分后的父组改变，已取消');
          if(isolated.textKey.textKey!==group.text)throw Error('拆分后的文字读回不一致，已取消');
          if(!flow&&(Math.abs((expected[2]-expected[0])-(box[2]-box[0]))>.05||Math.abs((expected[3]-expected[1])-(box[3]-box[1]))>.05))throw Error('保留位置的排版校验未通过，请改用逐行排列（'+expected.map((v,i)=>Math.round((v-box[i])*1000)/1000).join(',')+'）');
          if(!flow&&shape.char._value==='box'&&(originalTop??expected[1])+box[3]-box[1]>sourceBox[3]+.05)throw Error('溢出文本框的文字暂不能安全拆分');
          const localX=flow?0:expected[0]-box[0],localY=(originalTop??(flow?box[1]:expected[1]))-box[1],dx=matrix.xx*localX+matrix.yx*localY,dy=matrix.xy*localX+matrix.yy*localY;
          const click=clone(raw.textClickPoint);
          if(click?.horizontal?._unit!=='percentUnit'||click?.vertical?._unit!=='percentUnit'||!Number.isFinite(click.horizontal._value)||!Number.isFinite(click.vertical._value))throw Error('无法核对文字锚点');
          click.horizontal._value+=dx/width*100;click.vertical._value+=dy/height*100;
          let placedValue={...value,textClickPoint:click};
          if(measureShape){
            const neededHeight=Math.min(100000,Math.max(1,Math.ceil((Math.max(box[3],box[3]-box[1])+16)/boxScaleToPx)));
            const placedShape=clone(raw.textShape);
            placedShape[0].bounds.bottom=Math.fround(origBoxTop+neededHeight);
            placedValue={...value,textClickPoint:click,textShape:placedShape};
          }
          if(context.isCancelled)throw Error('文本操作已取消');
          const [,placed]=await batch([prepareWrite(placedValue),readCopy]),actualClick=placed.textKey?.textClickPoint;
          if(!sameCopy(placed,target)||placed.textKey?.textKey!==group.text||!Number.isFinite(actualClick?.horizontal?._value)||!Number.isFinite(actualClick?.vertical?._value)||
              !same(placed.textKey.antiAlias,raw.antiAlias)||!same(placed.textKey.textGridding,raw.textGridding)||!same(placed.textKey.orientation,raw.orientation)||!same(placed.textKey.transform,raw.transform)||Math.abs((actualClick?.horizontal?._value-click.horizontal._value)*width/100)>.05||Math.abs((actualClick?.vertical?._value-click.vertical._value)*height/100)>.05)throw Error('拆分位置或样式读回不一致');
          // Verify both writes from one comparison when their style runs agree.
          // Some hosts expand defaults during placement, so retain the original
          // normalized comparison for the isolated measurement on that path.
          if(!stylesMatch(placed.textKey,value,resolution)||
             !rawStylesEqual(isolated.textKey,placed.textKey)&&!stylesMatch(isolated.textKey,value,resolution))
            throw Error('拆分后的文字样式改变，已取消');
          if(measurement)measuredGroups.push({from:group.from,to:group.to,text:placed.textKey});
          positions.push({layer_id:target.active_layer_id,dx,dy});
          context.reportProgress?.({value:positions.length/groups.length,commandName:'已定位 '+positions.length+'/'+groups.length+' 组文字'});
        }
        if(context.isCancelled)throw Error('文本操作已取消');
        if(measurement)return measuredGroups;
        const [,sourceRow,sourceMetadata]=await batch([{_obj:'select',_target:[{_ref:'layer',_id:original}],makeVisible:false,_options:{dialogOptions:'silent'}},...sourceReads]);
        if(!same(await checkedDescriptor(request.target,sourceRow,sourceMetadata),preparedOriginal))throw Error('原文字已改变，已取消拆分');
        if(context.isCancelled)throw Error('文本操作已取消');
        phase='替换原文字层';
        // Photoshop can reject opacity changes on hidden layers. Leave the source untouched for undo.
        await batch([...created.map(id=>opacityTo(id,opacity)),
          ...(!flags.visible?created.map(id=>({_obj:'hide',_target:[{_ref:'layer',_id:id}],_options:{dialogOptions:'silent'}})):[]),
          {_obj:'delete',_target:ref(request.target),_options:{dialogOptions:'silent'}},
          {_obj:'select',_target:[{_ref:'layer',_id:created[0]}],makeVisible:false,_options:{dialogOptions:'silent'}}]);
        const after=await readTree(doc),wanted=tree.order.slice();wanted.splice(index,1,...created);
        if(after.order.join(',')!==wanted.join(',')||created.some(id=>after.rows.find(row=>row.layerID===id)?.parentLayerID!==parent))throw Error('拆分图层顺序读回不一致');
        const visible=await batch(created.map(id=>visibility({...request.target,active_layer_id:id})));
        if(visible.some((row,i)=>row.layerID!==created[i]||row.visible!==flags.visible||!same(row.opacity,flags.opacity)))throw Error('拆分文字透明度或可见性读回不一致');
        if(context.isCancelled)throw Error('文本操作已取消');
        // The host may commit and then lose its reply. The original history
        // suspension and draft can no longer authorize another write.
        commitAttempted=true;snapshot=null;
        await context.hostControl.resumeHistory(history,true);
        return {verified:true,count:created.length,layer_ids:created,positions};
      } catch(error) {
        if(measurement)throw error; // The caller rolls back and verifies the measurement history.
        if(commitAttempted)throw error;
        try {
          await context.hostControl.resumeHistory(history,false);
          await batch([{_obj:'select',_target:[{_ref:'layer',_id:original}],makeVisible:false,_options:{dialogOptions:'silent'}}]);
          const [restored]=await batch([visibility(request.target)]);
          if(restored.visible!==flags.visible||!same(restored.opacity,flags.opacity)||!same(await descriptor(request.target),before)||(await readTree(doc)).order.join(',')!==tree.order.join(','))throw Error('Text split restore mismatch');
        } catch(_) {uncertain=true;}
        throw Error(phase+'：'+String(error.message||error));
      }
    };
    try{return measurement?await perform(measurement.context):await ps.core.executeAsModal(perform,{commandName:'拆分文字图层',timeOut:0});}
    catch(error){
      if(uncertain || commitAttempted){
        const unknown=Error(commitAttempted?'文字拆分提交结果待核对':'文字拆分恢复结果待核对');
        unknown.resultUnknown=true;
        throw unknown;
      }
      throw error;
    }
  }
  // A reference contains the original text. It must never be painted as a background under the draft.
  async function canvas(request,writePixels){
    const saved=snapshot,expected=request.text_canvas;
    if(!saved || !expected || expected.revision!==saved.revision || !Number.isSafeInteger(expected.history) ||
       expected.history!==saved.history || !sameTarget(saved.target,request.target))return {stale:true};
    const current=async()=>{
      if(!sameTarget(await capture(),saved.target) || await historyID()!==expected.history)return false;
      const doc=ps.app.activeDocument;
      return doc.id===saved.target.document_id && doc.width===saved.document[0] &&
        doc.height===saved.document[1] && doc.resolution===saved.document[2];
    };
    if(!reference)reference=require('./canvas-reference.js')(ps,options);
    return reference.read({request,saved,expected,current,writePixels,proofStamp,legacyProof:canProof});
  }
  return {read,canvas,replace,split,copyFormat,pasteFormat,prepareObject,finishObject,menuSource,fonts:availableFonts};
}

module.exports=createTextTools;
