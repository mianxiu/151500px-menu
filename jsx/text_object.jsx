/* One PDF text object transaction. Called only while UXP reserves this request. */
(function(){
    var request=__PS_MENU_TEXT_OBJECT_REQUEST__,s=stringIDToTypeID,c=charIDToTypeID;
    var prepared=request.prepared,source=request.source,doc=null,anchor=null,work=null,historyId=null,changed=false,result,colorType,colorValue,documentsBefore=null,dialogs=null,identityConflict=false;
    var proof=request.object_proof===true,scale=request.proof_scale||1,proofUnknown=false,fontFallbacks=[];
    var preparingPdf=request.render_stage==='prepare',placingPdf=request.render_stage==='place',inlinePdf=request.render_stage==='inline';
    var externalTable=source.schema===3&&prepared.external_table===true;
    var externalText=source.schema===1&&prepared.external_text_bounds instanceof Array;
    var externalPdf=externalTable||externalText;
    var nativeTimes={},splitSources=request.split_sources,splitIndex=-1,splitFinal=[],splitInventory=null,renderWorkspace=null,renderFit=1;
    var isolated=proof&&request.proof_isolated===true;
    var inPlaceFixture=request.in_place_fixture,inPlaceStamp=null,anchorVisible,combinedCreation=null;
    var convert=prepared&&prepared.plain_conversion;
    var placementTitle=convert?'转为普通文字层':(splitSources?'拆成多个文字对象':'Vector text object'),placementBaseline=null,updatedOriginal=false,pdfBounds=null;
    var folder=new Folder(request.folder),pdf=new File(folder+'/text-object-'+request.id+'.pdf'),receipt=new File(folder+'/legacy-result-'+request.id+'.json');
    var proofFile=new File(folder+'/text-proof-'+request.id+'.png');
    __PS_MENU_TEXT_HASH_HELPER__
    function encode(v){
        if(v===null)return 'null';
        if(typeof v==='string')return '"'+v.replace(/["\\\x00-\x1f]/g,function(ch){return '\\u'+('0000'+ch.charCodeAt(0).toString(16)).slice(-4);})+'"';
        if(typeof v==='number'){if(!isFinite(v))throw Error('Invalid source number');return String(v);}
        if(typeof v==='boolean')return String(v);
        var a=[],i,keys=[];if(v instanceof Array){for(i=0;i<v.length;i++)a.push(encode(v[i]));return '['+a.join(',')+']';}
        for(i in v)if(v.hasOwnProperty(i)&&typeof v[i]!=='undefined')keys.push(i);
        keys.sort();for(i=0;i<keys.length;i++)a.push(encode(keys[i])+':'+encode(v[keys[i]]));return '{'+a.join(',')+'}';
    }
    // UXP JSON numbers can land one binary64 step away when ExtendScript
    // parses the same descriptor. At a decimal rounding boundary even String()
    // changes. Keep exact keys, types, units, integers and array order.
    function sameTextSource(a,b){
        if(a===b)return true;
        if(typeof a==='number'&&typeof b==='number'){
            if(!isFinite(a)||!isFinite(b))return false;
            if(a===Math.floor(a)&&b===Math.floor(b))return false;
            if(String(a)===String(b))return true;
            return Math.abs(a-b)<=Math.max(Math.abs(a),Math.abs(b))*2.220446049250313e-16;
        }
        if(!a||!b||typeof a!=='object'||typeof b!=='object'||(a instanceof Array)!==(b instanceof Array))return false;
        if(a instanceof Array&&a.length!==b.length)return false;
        for(var key in a)if(a.hasOwnProperty(key)&&(!b.hasOwnProperty(key)||!sameTextSource(a[key],b[key])))return false;
        for(var other in b)if(b.hasOwnProperty(other)&&!a.hasOwnProperty(other))return false;
        return true;
    }
    // PS 26 may repeat a full point-text run without repeating its shared
    // parent. UXP styleRuns returns one run. Compare every other field intact.
    function matchesPreparedText(actual,expected){
        if(sameTextSource(actual,expected))return true;
        var rows=actual&&actual.textStyleRange,wanted=expected&&expected.textStyleRange;
        if(!(rows instanceof Array)||rows.length!==2||!(wanted instanceof Array)||wanted.length!==1||
           typeof actual.textKey!=='string'||!rows[0]||!rows[1]||rows[0].from!==0||
           rows[0].to!==actual.textKey.length+1||!rows[0].textStyle||!rows[1].textStyle||
           !rows[0].textStyle.baseParentStyle||rows[1].textStyle.hasOwnProperty('baseParentStyle'))return false;
        var key,style={},run={},copy={};
        for(key in rows[0].textStyle)if(rows[0].textStyle.hasOwnProperty(key)&&key!=='baseParentStyle')style[key]=rows[0].textStyle[key];
        for(key in rows[0])if(rows[0].hasOwnProperty(key))run[key]=rows[0][key];
        run.textStyle=style;
        if(!sameTextSource(run,rows[1]))return false;
        for(key in actual)if(actual.hasOwnProperty(key))copy[key]=actual[key];
        copy.textStyleRange=[rows[0]];
        return sameTextSource(copy,expected);
    }
    function name(id){return typeIDToStringID(id)||typeIDToCharID(id);}
    function documents(){var ids=[];for(var i=0;i<app.documents.length;i++)ids.push(app.documents[i].id);ids.sort(function(a,b){return a-b;});return ids;}
    function contains(ids,id){for(var i=0;i<ids.length;i++)if(ids[i]===id)return true;return false;}
    function unit(id){if(id===c('#Pxl'))return 'pixelsUnit';if(id===c('#Pnt'))return 'pointsUnit';if(id===c('#Prc'))return 'percentUnit';if(id===c('#Ang'))return 'angleUnit';return name(id);}
    function object(d){var o={},i,k;for(i=0;i<d.count;i++){k=d.getKey(i);o[name(k)]=item(d,k);}return o;}
    function item(d,k){
        var t=d.getType(k),o,i;
        if(t===DescValueType.OBJECTTYPE){o=object(d.getObjectValue(k));o._obj=name(d.getObjectType(k));return o;}
        if(t===DescValueType.LISTTYPE){o=[];var a=d.getList(k);for(i=0;i<a.count;i++)o.push(item(a,i));return o;}
        if(t===DescValueType.ENUMERATEDTYPE)return {_enum:name(d.getEnumerationType(k)),_value:name(d.getEnumerationValue(k))};
        if(t===DescValueType.UNITDOUBLE)return {_unit:unit(d.getUnitDoubleType(k)),_value:d.getUnitDoubleValue(k)};
        if(t===DescValueType.DOUBLETYPE)return d.getDouble(k);if(t===DescValueType.INTEGERTYPE)return d.getInteger(k);
        if(t===DescValueType.BOOLEANTYPE)return d.getBoolean(k);if(t===DescValueType.STRINGTYPE)return d.getString(k);
        throw Error('Unsupported text descriptor');
    }
    function property(key){var r=new ActionReference();r.putProperty(s('property'),s(key));r.putIdentifier(s('layer'),app.activeDocument.activeLayer.id);return executeActionGet(r);}
    function currentHistoryId(){var r=new ActionReference();r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));return executeActionGet(r).getInteger(s('ID'));}
    function rawText(){return object(property('textKey')).textKey;}
    function metadata(){var d=property('XMPMetadataAsUTF8');return d.hasKey(s('XMPMetadataAsUTF8'))?d.getString(s('XMPMetadataAsUTF8')):'';}
    function setMetadata(xml){var r=new ActionReference(),a=new ActionDescriptor(),v=new ActionDescriptor();r.putProperty(s('property'),s('XMPMetadataAsUTF8'));r.putIdentifier(s('layer'),app.activeDocument.activeLayer.id);a.putReference(s('null'),r);v.putString(s('XMPMetadataAsUTF8'),xml);a.putObject(s('to'),s('layer'),v);executeAction(s('set'),a,DialogModes.NO);}
    function renderFile(suffix){return new File(folder+'/text-object-'+suffix+'-'+request.id+'.pdf');}
    function exportRender(suffix){
        var file=renderFile(suffix);
        if(file.exists)throw Error('Render evidence already exists');
        var a=new ActionDescriptor();a.putPath(c('null'),file);executeAction(s('placedLayerExportContents'),a,DialogModes.NO);
        return file;
    }
    function pdfBytes(file){
        var size=file.length;
        if(size<100||size>16777216)throw Error('Invalid vector source size');
        file.encoding='BINARY';if(!file.open('r'))throw Error('Cannot read vector source');
        try{
            var bytes=file.read();
            if(bytes.length!==size||bytes.slice(0,5)!=='%PDF-')throw Error('Vector source format mismatch');
            return bytes;
        }finally{file.close();}
    }
    function renderHash(suffix){
        var file=exportRender(suffix);
        return backendRenderHash(file,suffix)||sha256(pdfBytes(file));
    }
    // The worker publishes by rename. A File created before that rename may
    // cache stale metadata, or Windows may briefly deny the first open.
    // Only poll for a readable handle. Never republish or retry invalid data.
    function openWorkerReceipt(path,limit,deadline,timeoutError,readError){
        var found=false;
        for(var i=0;i<=1000;i++){
            var answer=new File(path);
            if(answer.exists){
                found=true;
                answer.encoding='UTF-8';
                if(answer.length>limit)throw Error(readError);
                if(answer.open('r'))return answer;
            }
            if(new Date().getTime()>=deadline)break;
            $.sleep(5);
        }
        throw Error(found?readError:timeoutError);
    }
    function backendRenderHash(file,suffix){
        var nonce=request.native_hash_nonce;
        if(!(placingPdf||inlinePdf||externalPdf||splitSources||convert)||typeof nonce!=='string'||!/^[a-f0-9]{32}$/.test(nonce))return null;
        var size=file.length;
        if(size<100||size>16777216)throw Error('Invalid embedded PDF size');
        var prefix=folder+'/text-object-';
        if(suffix!=='render')prefix+=suffix+'-';
        prefix+='hash-';
        var marker=new File(prefix+'request-'+request.id+'.json'),
            answer=new File(prefix+'response-'+request.id+'.txt'),
            staging=new File(prefix+'request-'+request.id+'.tmp');
        if(marker.exists||answer.exists||staging.exists)throw Error('Embedded PDF verification evidence already exists');
        var expected={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,
            nonce:nonce,size:size};
        var group=splitSources&&suffix.indexOf('group-')===0;
        if(group){expected.bounds=pdfBounds;expected.workspace=renderWorkspace;}
        staging.encoding='UTF-8';if(!staging.open('w'))throw Error('Cannot publish embedded PDF verification');
        try{staging.write(encode(expected));}finally{staging.close();}
        if(!staging.rename(marker.name))throw Error('Cannot publish embedded PDF verification');
        answer=openWorkerReceipt(answer.fsName,4096,new Date().getTime()+(group?5000:1500),
            'Embedded PDF hash worker did not return a receipt: '+suffix,'Invalid embedded PDF verification receipt');
        var result;
        try{result=answer.read().split('|');}finally{answer.close();}
        if(result.length!==(group?5:4)||result[0]!==request.id||result[1]!==nonce||result[2]!==String(size))
            throw Error('Embedded PDF verification identity mismatch');
        if(group){
            file=pdf=new File(file.fsName);
            size=Number(result[4]);
            if(!/^[0-9]{3,8}$/.test(result[4])||size<100||size>16777216||!file.exists)
                throw Error('分组 PDF 裁切凭据无效');
        }
        if(splitSources&&result[3]==='mismatch')throw Error('分组置入的矢量 PDF 与隔离参考不一致');
        if(splitSources&&result[3]==='unverifiable')throw Error('分组嵌入 PDF 的内容无法核对');
        if(!/^[a-f0-9]{64}$/.test(result[3])||
           file.length!==size)throw Error('Embedded PDF changed during verification');
        return result[3];
    }
    function cropReceipt(rendered){
        var nonce=request.native_hash_nonce,prefix=folder+'/text-object-crop-';
        var marker=new File(prefix+'request-'+request.id+'.json'),
            staging=new File(prefix+'request-'+request.id+'.tmp'),
            answer=new File(prefix+'response-'+request.id+'.txt');
        if(marker.exists||staging.exists||answer.exists){identityConflict=true;throw Error('原生 PDF 裁切凭据已经存在');}
        var data={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,
            nonce:nonce,size:rendered.pdf_size,bounds:rendered.bounds};
        if(typeof renderWorkspace!=='undefined'&&renderWorkspace)data.workspace=renderWorkspace;
        staging.encoding='UTF-8';
        if(!staging.open('w'))throw Error('无法写入 PDF 裁切请求');
        try{staging.write(encode(data));}finally{staging.close();}
        if(!staging.rename(marker.name))throw Error('无法发布 PDF 裁切请求');
        answer=openWorkerReceipt(answer.fsName,512,rendered.finished_ms+5000,
            'PDF 裁切未在原确认有效期内完成','无法读取 PDF 裁切凭据');
        var response;
        try{response=answer.read().split('|');}finally{answer.close();}
        if(response[0]!==request.id||response[1]!==nonce||response[2]!==String(rendered.pdf_size)||
           response[3]==='collision'){
            identityConflict=true;throw Error('PDF 裁切凭据与本次请求不符');
        }
        if(response.length===4&&response[3]==='failed')throw Error('PDF 裁切或原始内容校验失败');
        if(response.length!==7||!/^[0-9]{3,8}$/.test(response[3])||!/^[a-f0-9]{64}$/.test(response[4])||
           response[5]!==String(prepared.before_render||'-')||!/^[0-9]{1,5}$/.test(response[6]))
            throw Error('无效的 PDF 裁切凭据');
        var now=new Date().getTime(),size=Number(response[3]);
        if(now<rendered.finished_ms-1000||now-rendered.finished_ms>5000)
            throw Error('PDF 已生成，但原确认已失效');
        // The backend replaces the path atomically; ExtendScript caches metadata on the old File.
        pdf=new File(pdf.fsName);
        if(size<100||size>16777216||!pdf.exists||pdf.length!==size)throw Error('已裁切 PDF 尺寸不符');
        rendered.pdf_size=size;
        rendered.compact_ms=Number(response[6]);
        return rendered;
    }
    function checkCurrentRender(){
        var currentPdf=exportRender('before-current');
        if(pdfBytes(currentPdf)!==pdfBytes(renderFile('before')))throw Error('Vector content changed outside this tool; original object was not updated');
        if(!currentPdf.remove())throw Error('Cannot clean the current vector readback');
    }
    function useStagedPdf(staged){
        if(source.schema!==1||!pdf.exists||pdf.length!==staged.pdf_size||proofStamp(!!staged.retained_history)!==staged.stamp)
            throw Error('原文档或生成的 PDF 已改变，请重新确认');
        pdfBounds=staged.bounds;
        fontFallbacks=staged.font_fallbacks;
        nativeTimes.export_ms=staged.export_ms;
        nativeTimes.render_ms=staged.render_ms;
        nativeTimes.compact_ms=staged.compact_ms;
        return staged.retained_history;
    }
    function finalMetadata(){
        var started=new Date().getTime();
        var suffix=splitSources?'render-'+splitIndex:'render';
        var file=exportRender(suffix),hashStarted=new Date().getTime();
        var digest=backendRenderHash(file,suffix);
        nativeTimes.embedded_hash=digest?'backend':'extendscript';
        if(!digest)digest=sha256(pdfBytes(file));
        nativeTimes.embedded_hash_ms=new Date().getTime()-hashStarted;
        if(!ExternalObject.AdobeXMPScript)ExternalObject.AdobeXMPScript=new ExternalObject('lib:AdobeXMPScript');
        nativeTimes.embedded_readback_ms=new Date().getTime()-started;
        var ns='https://15100px.menu/ns/text-object/1.0/';XMPMeta.registerNamespace(ns,'pxText');
        var meta=new XMPMeta(request.xmp);meta.setProperty(ns,'render',digest);
        if(fontFallbacks.length)meta.setProperty(ns,'fontFallbacks',encode(fontFallbacks));
        else meta.deleteProperty(ns,'fontFallbacks');
        if(pdfBounds)meta.setProperty(ns,'pageBounds',encode(pdfBounds));
        else meta.deleteProperty(ns,'pageBounds');
        request.xmp=meta.serialize();
        if(splitSources){
            if(nativeTimes.embedded_hash!=='backend')throw Error('分组对象缺少嵌入内容核验凭据');
            splitFinal.push({id:doc.activeLayer.id,xmp:request.xmp});
        }else publishFinal({xmp:request.xmp});
    }
    function publishFinal(fields){
        var value={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token};
        for(var k in fields)if(fields.hasOwnProperty(k))value[k]=fields[k];
        var file=new File(folder+'/text-object-final-'+request.id+'.json');if(file.exists)throw Error('Final source evidence already exists');file.encoding='UTF-8';if(!file.open('w'))throw Error('Cannot persist final source evidence');try{file.write(encode(value));}finally{file.close();}
    }
    function target(start){
        if(!app.documents.length||app.activeDocument.id!==request.target.document_id||app.activeDocument.activeLayer.id!==request.target.active_layer_id)throw Error('Text object target changed');
        if(request.target.layer_ids.length!==1)throw Error('Select one text object');
        if(start){
            var now=new Date().getTime();
            if(splitSources){
                if(!(prepared.measure_started_ms<=request.expires_at_ms&&prepared.measure_started_ms>request.expires_at_ms-5000&&
                    prepared.measure_finished_ms>=prepared.measure_started_ms&&now>=prepared.measure_finished_ms-1000&&
                    now-prepared.measure_finished_ms<=5000&&now-prepared.measure_started_ms<=45000))throw Error('分组文字测量已过期');
            }else if(placingPdf){
                if(!request.rendered||now<request.rendered.finished_ms-1000||now-request.rendered.finished_ms>5000)
                    throw Error('PDF 已生成，但原确认已失效');
            }else if(source.renderer==='list-v1'||externalPdf){
                if(!(prepared.render_started_ms<=request.expires_at_ms&&prepared.render_started_ms>request.expires_at_ms-5000&&prepared.render_finished_ms>=prepared.render_started_ms&&now>=prepared.render_finished_ms-1000&&now-prepared.render_started_ms<=45000&&now-prepared.render_finished_ms<=5000))throw Error('文字对象排版身份已过期；未提交修改');
            }else if(now>request.expires_at_ms)throw Error('Text object request expired before execution');
        }
    }
    function put(d,key,v,list){
        var k=list?null:s(key),t=typeof v;
        function call(method,args){if(!list)args.unshift(k);d[method].apply(d,args);}
        if(t==='string')call('putString',[v]);else if(t==='boolean')call('putBoolean',[v]);
        else if(t==='number')call(v===Math.floor(v)?'putInteger':'putDouble',[v]);
        else if(v instanceof Array){var a=new ActionList();for(var i=0;i<v.length;i++)put(a,null,v[i],true);call('putList',[a]);}
        else if(v&&v._unit)call('putUnitDouble',[s(v._unit),v._value]);
        else if(v&&v._enum)call('putEnumerated',[s(v._enum),s(v._value)]);
        else if(v&&v._obj)call('putObject',[s(v._obj),descriptor(v)]);else throw Error('Unsupported source value');
    }
    function descriptor(value){var d=new ActionDescriptor();for(var key in value)if(value.hasOwnProperty(key)&&key!=='_obj')put(d,key,value[key],false);return d;}
    function applyText(raw){
        var to={_obj:'textLayer'},keys=['textKey','textStyleRange','paragraphStyleRange','antiAlias','orientation','textGridding','textShape','textClickPoint','transform','warp','kerningRange'];
        for(var i=0;i<keys.length;i++)if(raw.hasOwnProperty(keys[i]))to[keys[i]]=raw[keys[i]];
        // PS can give a stale, derived impliedFontSize precedence over size.
        // Only strip the derived fields on the write copy, never on the source
        // used for verification, the editable object or rollback.
        function writableStyle(style){
            var out={};
            for(var key in style)if(style.hasOwnProperty(key)){
                if((key==='impliedFontSize'&&style.size!==undefined)||
                   (key==='impliedLeading'&&(style.leading!==undefined||style.autoLeading===true)))continue;
                out[key]=key==='baseParentStyle'&&style[key]?writableStyle(style[key]):style[key];
            }
            return out;
        }
        if(to.textStyleRange){
            to.textStyleRange=[];
            for(var j=0;j<raw.textStyleRange.length;j++){
                var row=raw.textStyleRange[j],copy={};
                for(var k in row)if(row.hasOwnProperty(k))copy[k]=k==='textStyle'?writableStyle(row[k]):row[k];
                to.textStyleRange.push(copy);
            }
        }
        if(to.kerningRange)to.kerningRange=to.kerningRange.slice().reverse();
        var a=new ActionDescriptor(),r=new ActionReference();r.putEnumerated(s('textLayer'),s('ordinal'),s('targetEnum'));a.putReference(s('null'),r);a.putObject(s('to'),s('textLayer'),descriptor(to));executeAction(s('set'),a,DialogModes.NO);
    }
    function signature(style){var o={},key;if(style.baseParentStyle)o=signature(style.baseParentStyle);for(key in style)if(style.hasOwnProperty(key)&&key!=='_obj'&&key!=='baseParentStyle'&&key!=='styleSheetHasParent'&&key!=='fontAvailable'&&key!=='fontName'&&key!=='fontStyleName'&&key.indexOf('implied')!==0)o[key]=style[key];return o;}
    function nearestSingle(exact){
        // Photoshop stores selected typography values as IEEE binary32, rounded to nearest-even.
        var magnitude=Math.abs(exact);
        if(!isFinite(magnitude)||magnitude<Math.pow(2,-126)||magnitude>=Math.pow(2,128))return null;
        var exponent=Math.floor(Math.log(magnitude)/Math.LN2);
        if(Math.pow(2,exponent)>magnitude)exponent--;
        else if(Math.pow(2,exponent+1)<=magnitude)exponent++;
        var step=Math.pow(2,exponent-23),count=magnitude/step,lower=Math.floor(count),fraction=count-lower;
        if(fraction>.5||(fraction===.5&&lower%2))lower++;
        return (exact<0?-1:1)*lower*step;
    }
    function matchesSingleReadback(actual, wanted){
        if(typeof actual!=='number'||typeof wanted!=='number'||!isFinite(actual)||!isFinite(wanted))return false;
        var rounded=nearestSingle(wanted);
        // ExtendScript can serialize the host double with 15 significant digits.
        return rounded!==null&&(actual===rounded||actual===Number(rounded.toPrecision(15)));
    }
    function checkText(actual,wanted,original,edit,scaledRender,workspaceDpi){
        if(actual.textKey!==wanted.textKey)throw Error('Text source content readback mismatch');
        var textDpi=workspaceDpi||(typeof source!=='undefined'&&source.canvas.resolution);
        function pairs(value){
            var out=[],rows=value.kerningRange||[],previous=0;
            for(var i=0;i<rows.length;i++){
                var row=rows[i];
                if(row._obj!=='kerningRange'||row.from<previous||row.to<=row.from||
                   row.to>value.textKey.length||row.kerning!==Math.floor(row.kerning))throw Error('Invalid native kerning range');
                for(var at=row.from;at<row.to;){
                    var code=value.textKey.charCodeAt(at),next=at+(code>=0xd800&&code<=0xdbff?2:1);
                    if(next>row.to||(code>=0xdc00&&code<=0xdfff))throw Error('Invalid native kerning boundary');
                    out.push([at,next,row.kerning]);at=next;
                }
                previous=row.to;
            }
            return out;
        }
        if(encode(pairs(actual))!==encode(pairs(wanted)))throw Error('Native kerning readback mismatch');
        function glyphAt(text,offset){
            if(typeof offset!=='number'||offset<0||offset>=text.length)return '';
            var code=text.charCodeAt(offset);
            if(code>=0xdc00&&code<=0xdfff&&offset>0)offset--;
            code=text.charCodeAt(offset);
            return text.substr(offset,code>=0xd800&&code<=0xdbff?2:1);
        }
        function allowsFallback(offset,font,replacement){
            if(!original||!edit||!edit.origins||offset>=edit.origins.length)return false;
            var styles=edit.typography_runs||(edit.typography?[edit.typography]:[]);
            for(var i=0;i<styles.length;i++){
                var style=styles[i],range=style.range;
                if(style.fontPostScriptName&&(!range||offset>=range[0]&&offset<range[1]))return false;
            }
            if(edit.list_layout&&edit.list_layout.marker_font==='SegoeUISymbol'&&font==='SegoeUISymbol')return false;
            var origin=edit.origins[offset];
            if(glyphAt(wanted.textKey,offset)!==glyphAt(original.textKey,origin))return true;
            var rows=edit.previous_fallbacks||[],lo=0,hi=rows.length;
            while(lo<hi){
                var middle=Math.floor((lo+hi)/2),row=rows[middle];
                if(origin<row[0])hi=middle;
                else if(origin>=row[1])lo=middle+1;
                else return row[2]===replacement;
            }
            return false;
        }
        var fallbacks=[];
        // Photoshop can expand a sparse Optyca paragraph to explicit defaults on a new text layer.
        var optycaDefaults={
            align:{_enum:'alignmentType',_value:'left'},autoLeadingPercentage:1.2,
            burasagari:{_enum:'burasagari',_value:'burasagariStandard'},hangingRoman:false,hyphenate:false,
            justificationGlyphDesired:1,justificationGlyphMaximum:1,justificationGlyphMinimum:1,
            justificationLetterDesired:0,justificationLetterMaximum:0,justificationLetterMinimum:0,
            justificationWordDesired:1,justificationWordMaximum:1.33,justificationWordMinimum:.8,
            kashidaWidthType:{_enum:'kashidaWidthType',_value:'kashidaWidthMedium'},
            leadingType:{_enum:'leadingType',_value:'leadingBelow'},
            preferredKinsokuOrder:{_enum:'preferredKinsokuOrder',_value:'pushIn'},textEveryLineComposer:true
        };
        function dimensionLabel(value){return value===undefined?'missing':encode(value);}
        function inactiveStrokeDefault(key,actual,wanted){
            // With stroke disabled Photoshop can report its own 1 pt / 4 pt
            // defaults instead of converting the new-text template's 1 px / 4 px.
            if(key!=='lineWidth'&&key!=='miterLimit')return false;
            var value=key==='lineWidth'?1:4;
            return actual.fields.stroke===false&&wanted.fields.stroke===false&&
                dimensionLabel(actual.dimensions[key])===encode({_unit:'pointsUnit',_value:value})&&
                dimensionLabel(wanted.dimensions[key])===encode({_unit:'pixelsUnit',_value:value});
        }
        function sameDimension(a,b){
            if(a===undefined||b===undefined||typeof a==='number'||typeof b==='number')return a===b;
            function supported(v){
                if(!v||(v._unit!=='pointsUnit'&&v._unit!=='pixelsUnit')||typeof v._value!=='number'||!isFinite(v._value))return false;
                for(var key in v)if(v.hasOwnProperty(key)&&key!=='_unit'&&key!=='_value')return false;
                return true;
            }
            if(!supported(a)||!supported(b))return false;
            if(a._unit===b._unit&&(a._value===b._value||matchesSingleReadback(a._value,b._value)))return true;
            if(a._unit===b._unit&&a._unit!=='pointsUnit')return false;
            var dpi=textDpi;
            if(typeof dpi!=='number'||!isFinite(dpi)||dpi<=0)return false;
            // PS may store a single-precision pixel size and report it in points.
            // Compare the actual conversion, including ExtendScript's decimal serialization.
            if(a._unit==='pointsUnit'){
                var stored=nearestSingle(b._unit==='pointsUnit'?b._value*dpi/72:b._value);
                if(stored!==null){
                    // A precomputed pt/px factor and a final division can land on
                    // opposite sides of a 15-digit rounding boundary (150/350 ppi).
                    var reported=stored*72/dpi,scaled=stored*(72/dpi);
                    if(a._value===reported||a._value===scaled)return true;
                    var serialized=a._value.toPrecision(15);
                    if(serialized===reported.toPrecision(15)||serialized===scaled.toPrecision(15))return true;
                }
                if(b._unit==='pointsUnit')return false;
            }
            var points=a._unit==='pointsUnit'?a._value:b._value,pixels=a._unit==='pixelsUnit'?a._value:b._value;
            var exact=points*dpi/72;
            if(pixels===exact||matchesSingleReadback(pixels,exact))return true;
            return a._unit==='pointsUnit'&&matchesSingleReadback(points,pixels*72/dpi);
        }
        function sameLeadingRatio(actualRatio,wantedRatio){
            if(actualRatio===undefined||wantedRatio===undefined)return actualRatio===wantedRatio;
            if(typeof actualRatio!=='number'||typeof wantedRatio!=='number'||!isFinite(actualRatio)||!isFinite(wantedRatio))return false;
            if(actualRatio===wantedRatio)return true;
            return matchesSingleReadback(actualRatio,wantedRatio);
        }
        // In a newly created render layer PS can omit the paragraph's unused
        // fallback font after a partial size edit splits a line into runs.
        // Verify full coverage independently on both sides; Photoshop may
        // merge equal neighbours or include a final paragraph terminator.
        // Keep the original paragraph (including defaultStyle) in the XMP source.
        function explicitRuns(text){
            var rows=text.textStyleRange,paragraphs=text.paragraphStyleRange,end=0;
            if(!text.textKey||/[\r\n]/.test(text.textKey)||paragraphs.length!==1||
                paragraphs[0].from!==0||paragraphs[0].to<text.textKey.length)return false;
            // The parent belongs to the first run. As in effective(), later
            // runs use it even when PS drops their redundant parent copy.
            if(!rows.length||!rows[0].textStyle.baseParentStyle)return false;
            for(var i=0;i<rows.length;i++){
                var row=rows[i],style=row.textStyle;
                if(row.from!==end||row.to<=end||row.to!==Math.floor(row.to)||row.to>text.textKey.length+1||
                    !style.fontPostScriptName||!style.size||
                    style.fontAvailable!==true||!(style.autoLeading===true||style.leading))return false;
                end=row.to;
            }
            return end>=text.textKey.length;
        }
        var implicitDefault=scaledRender===true&&explicitRuns(wanted)&&explicitRuns(actual)&&
            actual.paragraphStyleRange[0].paragraphStyle.defaultStyle===undefined;
        // PS 26 materializes this exact pair for paragraphs created before
        // native lists existed. Keep any tier, tag or additional option that
        // could actually change the list.
        var noList=encode({_obj:'listStyleDetails',
            bulletListStyleTag:{_enum:'bulletListStyleTag',_value:'listStylePredefinedTagNone'},
            listStylePredefinedTag:{_enum:'listStylePredefinedTag',_value:'listStylePredefinedTagNone'}});
        var keys=['textStyleRange','paragraphStyleRange'];
        for(var k=0;k<keys.length;k++){
            var field=k===0?'textStyle':'paragraphStyle',a=actual[keys[k]],b=wanted[keys[k]],ai=0,bi=0;
            function effective(rows,index){
                var o=signature(rows[0][field].baseParentStyle||{}),v=signature(rows[index][field]);
                for(var p in v)if(v.hasOwnProperty(p))o[p]=v[p];
                // The PostScript name identifies the face; Photoshop recalculates its script and technology tags.
                if(k===0&&typeof o.fontPostScriptName==='string'){delete o.fontScript;delete o.fontTechnology;}
                if(k===0&&o.autoLeading===true)delete o.leading;
                if(k===1){
                    if(o.listTier===0&&o.listStyle&&encode(o.listStyle)===noList){
                        delete o.listStyle;delete o.listTier;
                    }
                    if(implicitDefault&&rows===wanted.paragraphStyleRange&&o.defaultStyle&&
                       o.defaultStyle._obj==='textStyle'&&o.defaultStyle.fontPostScriptName&&
                       o.defaultStyle.size&&o.defaultStyle.autoLeading===true)delete o.defaultStyle;
                    // Photoshop omits the descriptor when mojikumi is disabled.
                    if(o.mojiKumiName&&o.mojiKumiName._enum==='mojiKumiName'&&o.mojiKumiName._value==='Photoshop6MojiKumiNone')
                        delete o.mojiKumiName;
                    var defaults={hyphenateLimit:0,hyphenateCapitalized:true,hyphenationZone:36,hyphenatePreLength:2,hyphenatePostLength:2,hyphenateWordSize:6};
                    // Photoshop can materialize a shared dictionary's settings on a paragraph
                    // with hyphenation off. Those fields affect rendering only when it is on.
                    for(var fieldName in defaults)if(defaults.hasOwnProperty(fieldName)){
                        if(o.hyphenate!==true)delete o[fieldName];
                        else if(o[fieldName]===undefined)o[fieldName]=defaults[fieldName];
                    }
                }
                var leadingRatio;
                if(k===1){leadingRatio=o.autoLeadingPercentage;delete o.autoLeadingPercentage;}
                if(k===1&&o.textComposerEngine&&o.textComposerEngine._value==='textOptycaComposer'&&
                    o.directionType&&o.directionType._value==='dirLeftToRight'){
                    if(leadingRatio===undefined)leadingRatio=optycaDefaults.autoLeadingPercentage;
                    for(var fieldName in optycaDefaults)if(optycaDefaults.hasOwnProperty(fieldName)&&near(o[fieldName],optycaDefaults[fieldName]))delete o[fieldName];
                }
                var keys=k===0?['baselineShift']:['startIndent','endIndent','firstLineIndent','spaceBefore','spaceAfter'];
                for(var q=0;q<keys.length;q++){
                    var key=keys[q],b=o[key];
                    if(b===undefined||b===0)o[key]=0;
                    else if(b&&b._unit==='pointsUnit')o[key]=Math.round(b._value*textDpi/72*1000)/1000;
                    else if(b&&b._unit==='pixelsUnit')o[key]=Math.round(b._value*1000)/1000;
                }
                if(k===1)for(var key in o)if(o.hasOwnProperty(key)&&/^justification(?:Word|Letter|Glyph)(?:Minimum|Desired|Maximum)$/.test(key)&&typeof o[key]==='number')
                    o[key]=Math.round(o[key]*100000)/100000;
                var dimensions={};
                if(k===0){
                    // New text supplies pixel measurements. Photoshop reports
                    // these in points, including offsets that are exactly zero.
                    var measures=['size','leading','diacXOffset','diacYOffset','lineWidth',
                        'markYDistFromBaseline','miterLimit','underlineOffset'];
                    for(var m=0;m<measures.length;m++){
                        dimensions[measures[m]]=o[measures[m]];
                        delete o[measures[m]];
                    }
                }
                var complete=encode(o),kern=o.autoKern,font=o.fontPostScriptName,fields={};
                for(var key in o)if(o.hasOwnProperty(key))fields[key]=o[key];
                var available=false;
                if(k===0){
                    var style=rows[index][field],parent=style.baseParentStyle;
                    available=style.fontAvailable===true;
                    if(!available&&parent)available=parent.fontAvailable===true;
                }
                delete o.autoKern;
                var kernless=encode(o);
                if(kern)o.autoKern=kern;
                delete o.fontPostScriptName;
                return {complete:complete,kerning:kern?kern._value:null,kernless:kernless,font:font,fontless:encode(o),available:available,fields:fields,dimensions:dimensions,leadingRatio:leadingRatio};
            }
            var left=[],right=[],j;for(j=0;j<a.length;j++)left.push(effective(a,j));for(j=0;j<b.length;j++)right.push(effective(b,j));
            var dimensionAi=-1,dimensionBi=-1;
            for(var offset=0;offset<wanted.textKey.length;offset++){
                while(ai<a.length-1&&offset>=a[ai].to)ai++;
                while(bi<b.length-1&&offset>=b[bi].to)bi++;
                var spanA=left[ai],spanB=right[bi],text=wanted.textKey;
                if(k===1&&(dimensionAi!==ai||dimensionBi!==bi)){
                    dimensionAi=ai;dimensionBi=bi;
                    if(!sameLeadingRatio(spanA.leadingRatio,spanB.leadingRatio))
                        throw Error('Text source style readback mismatch: '+field+' at '+offset+' autoLeadingPercentage actual='+
                            dimensionLabel(spanA.leadingRatio)+' expected='+dimensionLabel(spanB.leadingRatio));
                }
                if(k===0&&(dimensionAi!==ai||dimensionBi!==bi)){
                    dimensionAi=ai;dimensionBi=bi;
                    for(var dimension in spanA.dimensions)if(spanA.dimensions.hasOwnProperty(dimension)){
                        var actualDimension=spanA.dimensions[dimension],wantedDimension=spanB.dimensions[dimension];
                        if(!sameDimension(actualDimension,wantedDimension)&&!inactiveStrokeDefault(dimension,spanA,spanB))
                            throw Error('Text source style readback mismatch: '+field+' at '+offset+' '+dimension+
                                ' actual='+dimensionLabel(actualDimension)+' expected='+dimensionLabel(wantedDimension));
                    }
                }
                var noPair=k===0&&(offset===text.length-1||text.charAt(offset)==='\r'||text.charAt(offset+1)==='\r');
                var terminalKern=noPair&&spanA.kerning==='metricsKern'&&spanB.kerning==='opticalKern'&&spanA.kernless===spanB.kernless;
                // Photoshop selects an installed font for a newly entered glyph missing in the current face.
                var fallback=k===0&&spanA.available&&typeof spanA.font==='string'&&spanA.font!==spanB.font&&
                    spanA.fontless===spanB.fontless&&allowsFallback(offset,spanB.font,spanA.font);
                if(spanA.complete!==spanB.complete&&!terminalKern&&!fallback){
                    var fieldNames={},different=[];
                    for(var name in spanA.fields)if(spanA.fields.hasOwnProperty(name))fieldNames[name]=true;
                    for(var name in spanB.fields)if(spanB.fields.hasOwnProperty(name))fieldNames[name]=true;
                    for(var name in fieldNames)if(fieldNames.hasOwnProperty(name)){
                        var x=spanA.fields[name],y=spanB.fields[name];
                        var leftValue=typeof x==='undefined'?'undefined':encode(x);
                        var rightValue=typeof y==='undefined'?'undefined':encode(y);
                        if(leftValue!==rightValue)different.push(name+(k===1&&
                            (typeof x==='number'||typeof x==='boolean'||typeof x==='undefined')&&
                            (typeof y==='number'||typeof y==='boolean'||typeof y==='undefined')?
                            '='+leftValue+'/'+rightValue:''));
                    }
                    throw Error('Text source style readback mismatch: '+field+' at '+offset+' '+different.sort().join(', '));
                }
                if(fallback){
                    var previous=fallbacks[fallbacks.length-1];
                    if(previous&&previous[1]===offset&&previous[2]===spanA.font)previous[1]++;
                    else fallbacks.push([offset,offset+1,spanA.font]);
                }
            }
        }
        if(fallbacks.length>1024)throw Error('Too many resolved font fallback ranges');
        return fallbacks;
    }
    function checkSourceFonts(raw){
        var runs=raw.textStyleRange,known={};
        for(var i=0;i<runs.length;i++){
            var font=signature(runs[i].textStyle).fontPostScriptName;
            if(typeof font!=='string'||!font)throw Error('Source font identity missing');
            var key='$'+font;
            if(known.hasOwnProperty(key))continue;
            try{app.fonts.getByName(font);}catch(e){throw Error('Source font unavailable: '+font);}
            known[key]=true;
        }
    }
    function layout(value){var shape=value.textShape&&value.textShape[0];return {orientation:value.orientation,transform:value.transform,warp:value.warp&&value.warp.warpStyle&&value.warp.warpStyle._value==='warpNone'?value.warp.warpStyle:value.warp,shape:{'char':shape['char'],orientation:shape.orientation,transform:shape.transform,bounds:shape['char']._value==='box'?shape.bounds:null}};}
    function near(a,b){if(typeof a==='number'&&typeof b==='number')return Math.abs(a-b)<.00001;if(a===b)return true;if(!a||!b||typeof a!=='object'||typeof b!=='object')return false;var k,keys=0;for(k in a)if(a.hasOwnProperty(k)){keys++;if(!b.hasOwnProperty(k)||!near(a[k],b[k]))return false;}for(k in b)if(b.hasOwnProperty(k))keys--;return keys===0;}
    function checkSourceLayout(actual,wanted,measuredBox){
        function label(value){return value===undefined?'missing':typeof value==='number'?String(value):encode(value);}
        function changed(path,left,right){return path+' actual='+label(left)+' expected='+label(right);}
        function compare(left,right,path){
            if(near(left,right))return '';
            // Photoshop stores boxed text edges as single-precision pixel coordinates.
            if(/^shape\.bounds\.(left|top|right|bottom)$/.test(path)&&matchesSingleReadback(left,right))return '';
            // For a new box only, require an independent Photoshop DOM setter
            // to yield the same edge and at most one float32 step of rounding.
            if(measuredBox&&(path==='shape.bounds.right'||path==='shape.bounds.bottom')&&
               typeof right==='number'&&isFinite(right)&&right>=1&&left===measuredBox[path.slice(13)]){
                var unit=Math.pow(2,Math.floor(Math.log(right)/Math.LN2)-23);
                if(unit<=.001&&(matchesSingleReadback(left,right+unit)||matchesSingleReadback(left,right-unit)))return '';
            }
            if(!left||!right||typeof left!=='object'||typeof right!=='object')return changed(path,left,right);
            var key,field,mismatch,prefix=path?path+'.':'';
            for(key in left)if(left.hasOwnProperty(key)){
                field=prefix+key;
                if(!right.hasOwnProperty(key))return changed(field,left[key],undefined);
                mismatch=compare(left[key],right[key],field);
                if(mismatch)return mismatch;
            }
            for(key in right)if(right.hasOwnProperty(key)&&!left.hasOwnProperty(key))
                return changed(prefix+key,undefined,right[key]);
            return '';
        }
        var mismatch=compare(layout(actual),layout(wanted),'');
        if(mismatch)throw Error('Text source layout readback mismatch: '+mismatch);
    }
    function embeddedId(layer){
        var r=new ActionReference(),key=s('smartObjectMore');
        r.putProperty(s('property'),key);
        r.putIdentifier(s('layer'),layer.id);
        r.putIdentifier(s('document'),doc.id);
        var id=executeActionGet(r).getObjectValue(key).getString(s('ID'));
        if(!id)throw Error('Smart Object content identity unavailable');
        return id;
    }
    function canUpdateOriginal(){
        if(proof||splitSources||prepared.kind!=='smart-object'||(source.schema!==1&&source.schema!==3))return false;
        try{
            var placed=object(property('smartObject')).smartObject;
            if(placed.linked!==false||placed.placed._value!=='vectorData')return false;
            var id=embeddedId(anchor),owners=0,r=new ActionReference(),countKey=s('numberOfLayers');
            r.putProperty(s('property'),countKey);r.putIdentifier(s('document'),doc.id);
            var count=executeActionGet(r).getInteger(countKey),first=1;
            try{doc.backgroundLayer;first=0;}catch(_){}
            for(var index=first;index<=count;index++){
                r=new ActionReference();r.putIndex(s('layer'),index);r.putIdentifier(s('document'),doc.id);
                var descriptor=executeActionGet(r),section=name(descriptor.getEnumerationValue(s('layerSection')));
                if(section==='layerSectionEnd'||section==='layerSectionStart')continue;
                if(section!=='layerSectionContent')return false;
                if(descriptor.getInteger(s('layerKind'))!==5)continue;
                var layerId=descriptor.getInteger(s('layerID'));
                if(embeddedId({id:layerId})===id&&(layerId!==anchor.id||++owners!==1))return false;
            }
            return owners===1;
        }catch(_){return false;}
    }
    function fullPdfBounds(){return [0,0,source.canvas.width,source.canvas.height];}
    function affineFrame(frame){
        return frame&&frame.length===8&&Math.abs(frame[0]+frame[4]-frame[2]-frame[6])<.01&&
            Math.abs(frame[1]+frame[5]-frame[3]-frame[7])<.01;
    }
    function remapPdfFrame(frame,from,to){
        if(near(from,to))return frame;
        if(!affineFrame(frame))throw Error('当前矢量透视需要保持 PDF 范围才能更新');
        var result=[];
        function add(x,y){
            var horizontal=(x-from[0])/(from[2]-from[0]),vertical=(y-from[1])/(from[3]-from[1]);
            result.push(frame[0]+horizontal*(frame[2]-frame[0])+vertical*(frame[6]-frame[0]));
            result.push(frame[1]+horizontal*(frame[3]-frame[1])+vertical*(frame[7]-frame[1]));
        }
        add(to[0],to[1]);add(to[2],to[1]);add(to[2],to[3]);add(to[0],to[3]);
        return result;
    }
    function transformPdf(from,to,scaleX,scaleY){
        var dx=(to[0]+to[4]-from[0]-from[4])/2,dy=(to[1]+to[5]-from[1]-from[5])/2;
        var x=Math.round(dx),y=Math.round(dy);
        if(scaleX===100&&scaleY===100){
            if(x||y)movePdf(x,y);
            return;
        }
        var r=new ActionReference(),a=new ActionDescriptor(),offset=new ActionDescriptor();
        r.putEnumerated(c('Lyr '),c('Ordn'),c('Trgt'));a.putReference(c('null'),r);
        a.putEnumerated(c('FTcs'),c('QCSt'),c('Qcsa'));
        a.putUnitDouble(c('Wdth'),c('#Prc'),scaleX);a.putUnitDouble(c('Hght'),c('#Prc'),scaleY);
        a.putBoolean(s('constrainProportions'),false);
        offset.putUnitDouble(c('Hrzn'),c('#Pxl'),dx);offset.putUnitDouble(c('Vrtc'),c('#Pxl'),dy);
        a.putObject(c('Ofst'),c('Ofst'),offset);
        try{executeAction(c('Trnf'),a,DialogModes.NO);}
        catch(e){throw Error('Vector PDF transform: '+String(e));}
    }
    function placeTextFrame(more,expected,resolution){
        var frame=more.transform,fw=frame[2]-frame[0],fh=frame[5]-frame[1];
        var w=expected[2]-expected[0],h=expected[5]-expected[1],px=resolution/72;
        // Photoshop can round one centered edge by a pixel even when the
        // PDF's intrinsic dimensions match the desired frame exactly.
        if(!more.size||Math.abs(more.size.width*px-w)>.01||Math.abs(more.size.height*px-h)>.01||
           fw<=0||fh<=0||Math.abs(fw-w)>1.01||Math.abs(fh-h)>1.01||
           Math.abs(frame[3]-frame[1])>.01||Math.abs(frame[6]-frame[0])>.01||!affineFrame(frame))return;
        transformPdf(frame,expected,Math.abs(fw-w)<.01?100:100*w/fw,Math.abs(fh-h)<.01?100:100*h/fh);
    }
    function movePdf(x,y){
        // Move the layer directly. Free Transform can fall back to the
        // active pixel selection or an empty render rectangle.
        var r=new ActionReference(),a=new ActionDescriptor(),offset=new ActionDescriptor();
        r.putIdentifier(c('Lyr '),doc.activeLayer.id);a.putReference(c('null'),r);
        offset.putUnitDouble(c('Hrzn'),c('#Pxl'),x);offset.putUnitDouble(c('Vrtc'),c('#Pxl'),y);
        a.putObject(c('T   '),c('Ofst'),offset);
        try{executeAction(c('move'),a,DialogModes.NO);}
        catch(e){throw Error('Vector PDF layer move: '+String(e));}
        return true;
    }
    function correctReplacementSnap(frame,expected,refreshTranslation){
        if(!affineFrame(frame)||!affineFrame(expected))return false;
        var dx=expected[0]-frame[0],dy=expected[1]-frame[1],translation=true,maxError=0,pixelGrid=true,fractional=false;
        for(var i=0;i<8;i+=2){
            var x=expected[i]-frame[i],y=expected[i+1]-frame[i+1];
            maxError=Math.max(maxError,Math.abs(x),Math.abs(y));
            if(Math.abs(x-dx)>.01||Math.abs(y-dy)>.01)translation=false;
            if(Math.abs(frame[i]-Math.round(frame[i]))>.01||Math.abs(frame[i+1]-Math.round(frame[i+1]))>.01)pixelGrid=false;
            if(Math.abs(expected[i]-Math.round(expected[i]))>.01||Math.abs(expected[i+1]-Math.round(expected[i+1]))>.01)fractional=true;
        }
        if(maxError<=.01)return false;
        // Replace Contents can leave the old preview's bounds cached.
        if(translation&&maxError<=1.01&&Math.abs(dx-Math.round(dx))<.01&&Math.abs(dy-Math.round(dy))<.01){
            if(refreshTranslation)app.refresh();
            return movePdf(Math.round(dx),Math.round(dy));
        }
        // Replace Contents rounds each edge independently on axis-aligned
        // placements. Restore the requested scale and centre inside this undo step.
        function positiveRect(points){
            return points[2]>points[0]&&points[7]>points[1]&&Math.abs(points[3]-points[1])<.01&&Math.abs(points[6]-points[0])<.01;
        }
        if(!positiveRect(frame)||!positiveRect(expected))return false;
        var w=frame[2]-frame[0],h=frame[7]-frame[1],desiredW=expected[2]-expected[0],desiredH=expected[7]-expected[1];
        // Replace Contents can snap its origin and separately round the
        // scaled PDF dimensions, so a fractional far edge can drift by 1.5 px.
        if(maxError>1.01&&(!pixelGrid||!fractional||maxError>1.51||Math.abs(w-desiredW)>1.01||Math.abs(h-desiredH)>1.01))return false;
        if(pixelGrid&&fractional&&Math.abs(w-(Math.round(expected[2])-Math.round(expected[0])))<.01&&
           Math.abs(h-(Math.round(expected[7])-Math.round(expected[1])))<.01){
            // Moving an already correct integer-sized crop preserves the
            // embedded scale. Free Transform after replacement can distort it.
            var pixelX=Math.round(expected[0])-Math.round(frame[0]),pixelY=Math.round(expected[1])-Math.round(frame[1]);
            if(!pixelX&&!pixelY)return false;
            if(refreshTranslation)app.refresh();
            return movePdf(pixelX,pixelY);
        }
        if(maxError>1.01)return false;
        app.refresh();
        transformPdf(frame,expected,100*desiredW/w,100*desiredH/h);
        return true;
    }
    function exactPixelSnap(frame,expected){
        // The replacement can report whole document pixels even though the
        // previous logical scale is fractional. Admit only the nearest pixel
        // for every coordinate, and never an extra pixel on an integer target.
        if(!affineFrame(frame)||!affineFrame(expected)||
           Math.abs(expected[3]-expected[1])>.01||Math.abs(expected[6]-expected[0])>.01||
           expected[2]<=expected[0]||expected[7]<=expected[1])return false;
        for(var i=0;i<8;i++)if(Math.abs(frame[i]-Math.round(expected[i]))>.01)return false;
        return true;
    }
    function containsPlacedInk(layer){
        var b=layer.bounds;
        return b.length===4&&b[2].as('px')>b[0].as('px')&&b[3].as('px')>b[1].as('px');
    }
    function canvasSelection(){
        var r=new ActionReference(),key=s('selection');
        r.putProperty(s('property'),key);r.putIdentifier(s('document'),doc.id);
        var state=executeActionGet(r);
        return state.hasKey(key)?encode(item(state,key)):null;
    }
    function withCanvasSelection(factor){
        target();
        var selection=canvasSelection();
        if(selection===null){replace(factor);return;}
        // Even an explicit layer Move shifts an active pixel selection.
        // Preserve its mask across placement in the same undo transaction.
        changed=true;
        var count=doc.channels.length,channels=doc.activeChannels,saved=doc.channels.add();
        doc.selection.store(saved,SelectionType.REPLACE);
        doc.activeChannels=channels;
        doc.selection.deselect();
        replace(factor);
        doc.selection.load(saved,SelectionType.REPLACE);
        saved.remove();
        doc.activeChannels=channels;
        if(doc.channels.length!==count||canvasSelection()!==selection||doc.activeLayer.id!==result.layer_id)
            throw Error('Vector PDF selection restoration mismatch');
    }
    // Placing or removing a layer may reveal the current selection. Read
    // visibility before any scratch work and restore it on the final layer.
    function restoreObjectVisibility(id,visible){
        if(doc.activeLayer.id!==id)throw Error('Text object selection readback mismatch');
        if(doc.activeLayer.visible!==visible)doc.activeLayer.visible=visible;
        if(doc.activeLayer.id!==id||doc.activeLayer.visible!==visible)
            throw Error('Text object visibility readback mismatch');
    }
    function replace(factor){
        factor=factor||1;
        target();
        if(prepared.text_update){
            if(proof||prepared.kind!=='new-table'||doc.activeLayer.kind!==LayerKind.TEXT||
               !matchesPreparedText(rawText(),prepared.before_text)||metadata()!==prepared.before_xmp)
                throw Error('合并应用的原文字层已改变');
            changed=true;
            var update=prepared.text_update;
            applyText(update.text);
            var actual=rawText();
            checkText(actual,update.text,prepared.before_text,request.edit);
            if(!near(layout(actual),layout(update.text)))throw Error('合并应用的文字排版读回不一致');
            if(update.xmp!==prepared.before_xmp)setMetadata(update.xmp);
            if(metadata()!==update.xmp)throw Error('合并应用的文字源读回不一致');
        }
        updatedOriginal=canUpdateOriginal();
        var placement='new-layer',originalId=request.target.active_layer_id;
        var beforeFrame=prepared.kind==='smart-object'?prepared.transform:null,expected;
        if(prepared.kind==='smart-object'&&(!beforeFrame||beforeFrame.length!==8))throw Error('Text object frame missing');
        if(factor!==1&&beforeFrame){
            var scaled=[];for(var n=0;n<beforeFrame.length;n++)scaled.push(factor*beforeFrame[n]);
            beforeFrame=scaled;
        }
        var bounds=pdfBounds||fullPdfBounds(),left=bounds[0]*factor,top=bounds[1]*factor,right=bounds[2]*factor,bottom=bounds[3]*factor;
        if(beforeFrame)expected=remapPdfFrame(beforeFrame,prepared.before_pdf_bounds||fullPdfBounds(),bounds);
        else expected=[left,top,right,top,right,bottom,left,bottom];
        changed=true;
        if(prepared.kind==='smart-object'){
            if(updatedOriginal)placement='original-layer';
            else{
                placement='independent-copy';
                executeAction(s('placedLayerMakeCopy'),new ActionDescriptor(),DialogModes.NO);
            }
            if(beforeFrame&&(pdfBounds||prepared.before_pdf_bounds)){
                var placementFrame=expected;
                if(affineFrame(expected)&&Math.abs(expected[3]-expected[1])<.01&&Math.abs(expected[6]-expected[0])<.01){
                    // Match the origin of the rounded replacement box, keeping its center.
                    placementFrame=[];
                    for(var corner=0;corner<8;corner++)placementFrame.push(Math.round(expected[corner]));
                }
                transformPdf(beforeFrame,placementFrame,100,100);
            }
            replaceContents();
        }else{
            if(prepared.kind==='new-table'&&(right>doc.width.as('px')+.01||bottom>doc.height.as('px')+.01))
                throw Error('表格宽高超过 Photoshop 画布');
            var a=new ActionDescriptor();a.putPath(c('null'),pdf);a.putEnumerated(c('FTcs'),c('QCSt'),c('Qcsa'));a.putInteger(s('crop'),2);executeAction(c('Plc '),a,DialogModes.NO);
        }
        var created=doc.activeLayer;
        if((created.id===originalId)!==updatedOriginal||created.kind!==LayerKind.SMARTOBJECT)throw Error('Vector object placement identity mismatch');
        var vector=object(property('smartObject')).smartObject;if(vector.placed._value!=='vectorData'||vector.linked)throw Error('Embedded vector source readback mismatch');
        var more=object(property('smartObjectMore')).smartObjectMore,frame=more.transform;
        if(prepared.kind==='new-table'){
            var w=source.canvas.width*factor,h=source.canvas.height*factor;
            // Photoshop snaps each edge of a newly centred placement to a pixel.
            var fw=frame[2]-frame[0],fh=frame[5]-frame[1],px=source.canvas.resolution*factor/72;
            if(!more.size||Math.abs(more.size.width*px-w)>.01||Math.abs(more.size.height*px-h)>.01||fw<=0||fh<=0||Math.abs(fw-w)>1.01||Math.abs(fh-h)>1.01)throw Error('Table intrinsic size or placement mismatch');
            var x=frame[0],y=frame[1],position=prepared.table_position;
            if(position){
                x=Math.round(position[0]*Math.max(0,doc.width.as('px')-fw));
                y=Math.round(position[1]*Math.max(0,doc.height.as('px')-fh));
                var dx=x-frame[0],dy=y-frame[1];
                if(Math.round(dx)||Math.round(dy))movePdf(Math.round(dx),Math.round(dy));
                frame=object(property('smartObjectMore')).smartObjectMore.transform;
            }
            expected=[x,y,x+fw,y,x+fw,y+fh,x,y+fh];
        }
        var pixelSnapped=false;
        if(prepared.kind==='text'||prepared.kind==='new-text'){
            placeTextFrame(more,expected,doc.resolution);
            frame=object(property('smartObjectMore')).smartObjectMore.transform;
        }else if(prepared.kind==='smart-object'){
            pixelSnapped=!near(frame,expected)&&exactPixelSnap(frame,expected);
            if(!pixelSnapped&&correctReplacementSnap(frame,expected)){
                more=object(property('smartObjectMore')).smartObjectMore;frame=more.transform;
                pixelSnapped=!near(frame,expected)&&exactPixelSnap(frame,expected);
                if(!near(frame,expected)&&!pixelSnapped){
                    app.refresh();
                    more=object(property('smartObjectMore')).smartObjectMore;frame=more.transform;
                    if(!near(frame,expected)&&!exactPixelSnap(frame,expected)&&correctReplacementSnap(frame,expected,true)){
                        more=object(property('smartObjectMore')).smartObjectMore;frame=more.transform;
                    }
                    pixelSnapped=!near(frame,expected)&&exactPixelSnap(frame,expected);
                }
            }
            if(pixelSnapped){
                if(!containsPlacedInk(created))app.refresh();
                if(!containsPlacedInk(created))throw Error('置入的文字对象没有可见内容，已保留原对象');
            }
        }
        if(!expected||frame.length!==8)throw Error('Text object frame missing');for(var i=0;i<8;i++)if(!pixelSnapped&&Math.abs(frame[i]-expected[i])>.01)throw Error('Text object placement readback mismatch: '+encode({crop:more.crop,frame:frame,expected:expected,size:more.size}));
        if(created.parent.typename!==anchor.parent.typename||created.parent.id!==anchor.parent.id)throw Error('Vector object parent changed');
        finalMetadata();setMetadata(request.xmp);if(metadata()!==request.xmp)throw Error('Text object metadata readback mismatch');
        if(colorType!==undefined)setLabel(created);
        if(prepared.kind==='new-table')created.name='表格';
        else if(prepared.kind==='new-text')created.name=source.layer.name;
        else if(splitSources){created.name=source.layer.name;created.visible=anchor.visible;}
        else{
            var placedId=created.id;
            if(!updatedOriginal){created.name=anchor.name;anchor.remove();}
            restoreObjectVisibility(placedId,anchorVisible);
        }
        if(doc.activeLayer.id!==created.id)throw Error('Text object selection readback mismatch');
        result={verified:true,count:1,layer_id:created.id,source_sha256:prepared.source_sha256,engine:'native-pdf-vector',placement:placement};
        if(prepared.text_update)result.text_layer_id=originalId;
        if(pixelSnapped)result.placement_pixel_snap=true;
        if(pdfBounds)result.pdf_bounds=pdfBounds;
    }
    function layerInventory(){
        // Read the live indices again after each placement. These checks
        // need the exact order and parent IDs, but no DOM visibility data.
        if(app.activeDocument.id!==doc.id)throw Error('图层结构核对时文档已改变');
        return sourceLayerState(true);
    }
    function prepareSplitPdfs(){
        if(splitSources.length<2||splitSources.length>64||proof||!prepared.before_render)throw Error('文字分组无效');
        var siblings=anchor.parent.layers;
        for(var l=1;l<siblings.length;l++){
            if(siblings[l].id===anchor.id&&siblings[l-1].grouped)throw Error('被上方图层剪贴的对象暂不能安全拆分');
        }
        for(var i=0;i<splitSources.length;i++){
            var group=splitSources[i];source=group.source;pdf=renderFile('group-'+i);
            if(pdf.exists||renderFile('render-'+i).exists||renderFile('reference-'+i).exists){identityConflict=true;throw Error('分组文件身份已被占用');}
            renderScratch(combinedCreation);
            group.bounds=pdfBounds;group.fallbacks=fontFallbacks;
            if(!backendRenderHash(pdf,'group-'+i))throw Error('分组生成文件未锁定');
            group.lockedSize=pdf.length;
            // Photoshop rewrites vector PDF bytes on import. Build the expected
            // embedded contents with a verified temporary placement on this document.
            var inventory=layerInventory();
            var place=new ActionDescriptor();place.putPath(c('null'),pdf);
            place.putEnumerated(c('FTcs'),c('QCSt'),c('Qcsa'));place.putInteger(s('crop'),2);
            executeAction(c('Plc '),place,DialogModes.NO);
            var layer=doc.activeLayer,placed=object(property('smartObject')).smartObject;
            if(app.activeDocument.id!==doc.id||layer.kind!==LayerKind.SMARTOBJECT||placed.linked!==false||placed.placed._value!=='vectorData'||
               !backendRenderHash(exportRender('reference-'+i),'reference-'+i))throw Error('分组参考必须是已核验的嵌入矢量对象');
            removeScratch(layer,combinedCreation);
            if(!near(layerInventory(),inventory))throw Error('分组参考图层没有恢复');
        }
        verifyScratch(combinedCreation);
        if(renderHash('before-split')!==prepared.before_render)throw Error('分组渲染期间原对象已改变');
    }
    function setLabel(created){
            var label=new ActionDescriptor(),value=new ActionDescriptor(),ref=new ActionReference();ref.putIdentifier(s('layer'),created.id);label.putReference(s('null'),ref);value.putEnumerated(s('color'),colorType,colorValue);label.putObject(s('to'),s('layer'),value);executeAction(s('set'),label,DialogModes.NO);
            if(property('color').getEnumerationValue(s('color'))!==colorValue)throw Error('Text object color label readback mismatch');
    }
    function placePlainText(){
        target();
        var raw=source.layer.text,canvas=source.canvas,shape=raw.textShape[0],click=raw.textClickPoint;
        var more=object(property('smartObjectMore')).smartObjectMore,frame=more.transform;
        var page=prepared.before_pdf_bounds||fullPdfBounds(),before=layerInventory();
        if(!affineFrame(frame)||!near(frame,prepared.transform)||frame[2]<=frame[0]||frame[5]<=frame[1]||
           Math.abs(frame[3]-frame[1])>.01||Math.abs(frame[6]-frame[0])>.01||
           more.nonAffineTransform&&!near(more.nonAffineTransform,frame)||
           more.warp&&more.warp.warpStyle&&more.warp.warpStyle._value!=='warpNone'||
           Math.abs(doc.resolution-canvas.resolution)>.001||doc.width.as('px')!==canvas.width||
           doc.height.as('px')!==canvas.height||documentProfile()!==canvas.profile)
            throw Error('请先确认画布大小、色彩配置和文字对象变换');
        if(!click||click.horizontal._unit!=='percentUnit'||click.vertical._unit!=='percentUnit'||
           !shape||raw.textShape.length!==1||raw.orientation._value!=='horizontal'||anchor.grouped)
            throw Error('暂不支持此文字对象的布局或剪贴关系');
        checkSourceFonts(raw);
        var sx=(frame[2]-frame[0])/(page[2]-page[0]),sy=(frame[5]-frame[1])/(page[3]-page[1]);
        var x=frame[0]+(click.horizontal._value*canvas.width/100-page[0])*sx;
        var y=frame[1]+(click.vertical._value*canvas.height/100-page[1])*sy;
        if(!isFinite(x)||!isFinite(y)||sx<.01||sy<.01||sx>100||sy>100)throw Error('文字层变换超出范围');
        click.horizontal._value=x*100/canvas.width;click.vertical._value=y*100/canvas.height;
        if(Math.abs(sx-1)>.00001||Math.abs(sy-1)>.00001){
            var matrix=raw.transform||{_obj:'transform',xx:1,xy:0,yx:0,yy:1,tx:0,ty:0};
            matrix.xx=sx;matrix.yy=sy;raw.transform=matrix;
        }
        var originalName=anchor.name,opacity=anchor.opacity,fill=anchor.fillOpacity,blend=anchor.blendMode,visible=anchor.visible;
        changed=true;
        var layer=doc.artLayers.add();
        layer.kind=LayerKind.TEXT;
        layer.textItem.kind=shape['char']._value==='box'?TextType.PARAGRAPHTEXT:TextType.POINTTEXT;
        if(layer.parent.id!==anchor.parent.id)layer.move(anchor,ElementPlacement.PLACEBEFORE);
        applyText(raw);
        layer.textItem.position=[UnitValue(x,'px'),UnitValue(y,'px')];
        layer.name=originalName;layer.blendMode=blend;layer.opacity=opacity;layer.fillOpacity=fill;
        if(source.layer.xmp)setMetadata(source.layer.xmp);
        if(colorType!==undefined)setLabel(layer);
        layer.visible=visible;
        var read=rawText();
        checkText(read,raw,{textKey:request.edit.original_text},request.edit);
        checkSourceLayout(read,raw);
        if(Math.abs(read.textClickPoint.horizontal._value-click.horizontal._value)>.0001||
           Math.abs(read.textClickPoint.vertical._value-click.vertical._value)>.0001||
           layer.name!==originalName||layer.opacity!==opacity||layer.fillOpacity!==fill||layer.blendMode!==blend||
           layer.visible!==visible||metadata()!==source.layer.xmp||doc.activeLayer.id!==layer.id)
            throw Error('普通文字层的位置、外观或元数据读回不一致');
        var id=layer.id;
        for(var i=0;i<before.length;i++)if(before[i].id===anchor.id)before[i].id=id;
        doc.activeLayer=anchor;target();
        if(metadata()!==prepared.before_xmp)throw Error('转换期间原对象已改变');
        anchor.remove();
        var select=new ActionReference(),cmd=new ActionDescriptor();
        select.putIdentifier(s('layer'),id);cmd.putReference(c('null'),select);cmd.putBoolean(s('makeVisible'),false);
        executeAction(s('select'),cmd,DialogModes.NO);
        if(!near(layerInventory(),before)||doc.activeLayer.id!==id||doc.activeLayer.kind!==LayerKind.TEXT||
           !near(rawText(),read)||metadata()!==source.layer.xmp||layer.visible!==visible)
            throw Error('普通文字层的内容、图层顺序或选区不一致');
        publishFinal({layer_id:id});
        result={verified:true,count:1,layer_id:id,engine:'native-text-layer'};
    }
    function placeSplit(){
        var oldId=embeddedId(anchor),owners={},ids=[],wanted=[],i;
        for(i=0;i<splitSources.length;i++){
            doc.activeLayer=anchor;target();
            var group=splitSources[i];splitIndex=i;source=group.source;
            pdf=renderFile('group-'+i);pdfBounds=group.bounds;fontFallbacks=group.fallbacks;
            if(!pdf.exists||pdf.length!==group.lockedSize)throw Error('分组 PDF 在置入前已改变');
            request.xmp=group.xmp;prepared.source_sha256=group.source_sha256;
            withCanvasSelection();
            var layer=doc.activeLayer,key=embeddedId(layer);
            if(key===oldId||owners[key]||result.layer_id!==layer.id)throw Error('分组对象没有独立内容');
            owners[key]=true;ids.push(layer.id);
        }
        for(i=0;i<splitInventory.length;i++){
            var row=splitInventory[i];
            if(row.id!==anchor.id)wanted.push(row);
            else for(var n=0;n<ids.length;n++)wanted.push({id:ids[n],parent:row.parent});
        }
        doc.activeLayer=anchor;target();anchor.remove();
        var select=new ActionReference(),cmd=new ActionDescriptor();
        select.putIdentifier(s('layer'),ids[0]);cmd.putReference(c('null'),select);cmd.putBoolean(s('makeVisible'),false);
        executeAction(s('select'),cmd,DialogModes.NO);
        if(doc.activeLayer.id!==ids[0]||!near(layerInventory(),wanted))throw Error('分组图层顺序或选区不一致');
        publishFinal({groups:splitFinal});
        result={verified:true,count:ids.length,layer_id:ids[0],layer_ids:ids,engine:'native-pdf-vector'};
    }
    function replaceContents(){
        var a=new ActionDescriptor();a.putPath(s('null'),pdf);a.putInteger(s('crop'),2);
        executeAction(s('placedLayerReplaceContents'),a,DialogModes.NO);
    }
    function compactBounds(copy,fit){
        var previous=prepared.before_pdf_bounds,canvas=source.canvas;
        var limits=copy.bounds,ink=[];
        for(var i=0;i<4;i++){
            var pixel=limits[i].as('px')/(fit||1);
            if(!isFinite(pixel))return null;
            ink.push(pixel);
        }
        if(ink[2]<=ink[0]||ink[3]<=ink[1])return previous||null;
        var bounds=[Math.max(0,Math.floor(ink[0]-2)),Math.max(0,Math.floor(ink[1]-2)),
            Math.min(Math.round(canvas.width),Math.ceil(ink[2]+2)),Math.min(Math.round(canvas.height),Math.ceil(ink[3]+2))];
        if(bounds[2]-bounds[0]<2||bounds[3]-bounds[1]<2)return previous||null;
        if(prepared.kind==='smart-object'){
            // Reuse a crop that contains the complete new ink. Changes
            // inside it do not require moving or rescaling the placement.
            if(previous&&previous[0]<=bounds[0]&&previous[1]<=bounds[1]&&previous[2]>=bounds[2]&&previous[3]>=bounds[3])return previous;
        }
        if(prepared.kind==='smart-object'&&!affineFrame(prepared.transform)){
            if(previous)throw Error('当前矢量透视下的新文字超过原有 PDF 范围');
            return null;
        }
        return near(bounds,fullPdfBounds())?null:bounds;
    }
    function cropSource(copy,bounds){
        var text=copy.textItem,position=text.position,original=[position[0].as('px'),position[1].as('px')];
        var content=text.contents,id=copy.id,rect=[];
        for(var i=0;i<4;i++)rect.push(UnitValue(bounds[i],'px'));
        work.crop(rect);
        var layer=work.activeLayer;
        if(layer.id!==id||layer.kind!==LayerKind.TEXT||layer.textItem.contents!==content||
           Math.abs(work.width.as('px')-(bounds[2]-bounds[0]))>.01||
           Math.abs(work.height.as('px')-(bounds[3]-bounds[1]))>.01)throw Error('紧凑 PDF 的文字或画布尺寸无法核对');
        position=layer.textItem.position;
        for(var n=0;n<2;n++)if(Math.abs(position[n].as('px')+bounds[n]-original[n])>.01)
            throw Error('紧凑 PDF 的原稿坐标无法核对');
    }
    function setSourceVisibility(ids,visible){
        if(!ids.length)return;
        if(app.activeDocument.id!==work.id)throw Error('导出文字时文档已改变');
        var list=new ActionList(),cmd=new ActionDescriptor(),ref,i;
        for(i=0;i<ids.length;i++){
            ref=new ActionReference();ref.putIdentifier(s('layer'),ids[i]);list.putReference(ref);
        }
        cmd.putList(s('null'),list);
        executeAction(s(visible?'show':'hide'),cmd,DialogModes.NO);
        // A successful action does not prove every requested switch changed.
        for(i=0;i<ids.length;i++){
            ref=new ActionReference();ref.putProperty(s('property'),s('visible'));
            ref.putIdentifier(s('layer'),ids[i]);ref.putIdentifier(s('document'),work.id);
            if(executeActionGet(ref).getBoolean(s('visible'))!==visible)
                throw Error(visible?'导出后图层可见状态无法恢复':'无法隐藏文字草稿背景');
        }
    }
    function saveSourcePdf(layers,copy,bounds){
        var options=new PDFSaveOptions();
        options.preserveEditing=false;options.embedColorProfile=true;
        try{
            setSourceVisibility(layers,false);
            if(app.activeDocument.id!==work.id||work.activeLayer.id!==copy.id||!copy.visible)
                throw Error('导出前文字草稿已改变');
            if(bounds)cropSource(copy,bounds);
            var started=new Date().getTime();
            work.saveAs(pdf,options,true,Extension.LOWERCASE);
            nativeTimes.export_ms=new Date().getTime()-started;
        }finally{
            // Visibility can survive undo, including a partial hide or failed save.
            setSourceVisibility(layers,true);
        }
    }
    function axisScale(matrix){
        return typeof matrix.xx==='number'&&isFinite(matrix.xx)&&matrix.xx>0&&
            typeof matrix.yy==='number'&&isFinite(matrix.yy)&&matrix.yy>0&&matrix.xy===0&&matrix.yx===0&&
            (matrix.tx===undefined||matrix.tx===0)&&(matrix.ty===undefined||matrix.ty===0);
    }
    function workspaceText(raw,canvas,w,h,dpi){
        function adapt(v){
            if(!v||typeof v!=='object')return v;
            if(dpi!==canvas.resolution&&v._unit==='pointsUnit')
                return {_unit:'pixelsUnit',_value:v._value*canvas.resolution/72};
            var out=v instanceof Array?[]:{};
            for(var k in v)if(v.hasOwnProperty(k)){
                // Disabled strokes keep Photoshop's default 1 pt / 4 pt at any resolution.
                var fixed=(k==='lineWidth'||k==='miterLimit')&&v.stroke!==true&&v[k]&&
                    v[k]._unit==='pointsUnit'&&v[k]._value===(k==='lineWidth'?1:4);
                out[k]=fixed?v[k]:adapt(v[k]);
            }
            return out;
        }
        if(!(w>0&&h>0&&dpi>0&&canvas.width>0&&canvas.height>0&&canvas.resolution>0))
            throw Error('文字源或工作区尺寸无效');
        renderWorkspace=[w,h,dpi];renderFit=1;
        while(canvas.width*renderFit>w||canvas.height*renderFit>h){
            renderFit/=2;
            if(renderFit<1/524288)throw Error('文字源与工作区比例超出范围');
        }
        var text=adapt(raw),point=text.textClickPoint;
        point.horizontal._value*=canvas.width*renderFit/w;
        point.vertical._value*=canvas.height*renderFit/h;
        if(renderFit!==1){
            var matrix=text.transform||{_obj:'transform',xx:1,yy:1,xy:0,yx:0,tx:0,ty:0};
            if(!axisScale(matrix))throw Error('当前文字变换无法在目标画布排版');
            matrix.xx*=renderFit;matrix.yy*=renderFit;text.transform=matrix;
        }
        return text;
    }
    function visibleSourceIds(states){
        var layers=[];
        // Use only the verified top-level switches from this transaction.
        // Touching children of hidden groups can reveal their ancestors.
        if(states){
            for(var i=0;i<states.length;i++)if(states[i][3]===1&&states[i][2])layers.push(states[i][0]);
        }else{
            for(var j=0,n=work.layers.length;j<n;j++){
                var layer=work.layers[j];if(layer.visible)layers.push(layer.id);
            }
        }
        return layers;
    }
    function renderSource(inPlace,states){
        var canvas=source.canvas;
        if(source.schema===3)throw Error('表格 PDF 未在外部完成排版');
        checkSourceFonts(source.layer.text);
        var layers=inPlace?visibleSourceIds(states):[];
        var raw=source.layer.text;
        renderWorkspace=null;renderFit=1;
        if(inPlace&&prepared.kind==='smart-object'&&!proof){
            var width=doc.width.as('px'),height=doc.height.as('px');
            if(canvas.width!==width||canvas.height!==height||canvas.resolution!==doc.resolution)
                raw=workspaceText(raw,canvas,width,height,doc.resolution);
        }
        var shape=raw.textShape&&raw.textShape[0],matrix=raw.transform||{xx:1,yy:1,xy:0,yx:0};
        var scaled=Math.abs(matrix.xx-1)>.00001||Math.abs(matrix.yy-1)>.00001;
        if(!shape||raw.textShape.length!==1||(shape['char']._value!=='paint'&&shape['char']._value!=='box')||raw.orientation._value!=='horizontal'||raw.warp&&raw.warp.warpStyle._value!=='warpNone'||(shape.columnCount||1)!==1||(shape.rowCount||1)!==1||
            (scaled?!axisScale(matrix):Math.abs(matrix.xy)>.00001||Math.abs(matrix.yx)>.00001))throw Error('Vector source currently requires horizontal, unwarped, single-column text');
        // Start outside the selected group. Creating a layer inside a hidden
        // group can reveal ancestors even after the scratch layer is undone.
        if(inPlace&&(inlinePdf||splitSources)&&anchor.parent.typename!=='Document'){
            var first=work.layers[0],ref=new ActionReference(),cmd=new ActionDescriptor();
            ref.putIdentifier(s('layer'),first.id);cmd.putReference(s('null'),ref);cmd.putBoolean(s('makeVisible'),false);
            executeAction(s('select'),cmd,DialogModes.NO);
            if(work.activeLayer.id!==first.id)throw Error('无法定位顶层文字草稿');
        }
        var copy=work.artLayers.add();copy.kind=LayerKind.TEXT;
        if(inPlace&&copy.parent.typename!=='Document')copy.move(work.layers[0],ElementPlacement.PLACEBEFORE);
        if(inPlace&&copy.parent.typename!=='Document')throw Error('无法隔离草稿文字层');
        copy.visible=true;copy.textItem.kind=shape['char']._value==='box'?TextType.PARAGRAPHTEXT:TextType.POINTTEXT;
        var measuredBox=null;
        if(prepared.kind==='new-text'&&shape['char']._value==='box'&&shape.bounds.left===0&&shape.bounds.top===0){
            copy.textItem.width=UnitValue(shape.bounds.right,'px');
            copy.textItem.height=UnitValue(shape.bounds.bottom,'px');
            measuredBox=rawText().textShape[0].bounds;
        }
        var click=raw.textClickPoint;
        if(!click||!click.horizontal||!click.vertical||click.horizontal._unit!=='percentUnit'||click.vertical._unit!=='percentUnit')throw Error('Unsupported native text anchor units');
        var position=[UnitValue(click.horizontal._value*(renderWorkspace?renderWorkspace[0]:canvas.width)/100,'px'),
                      UnitValue(click.vertical._value*(renderWorkspace?renderWorkspace[1]:canvas.height)/100,'px')];
        var hasKerns=raw.kerningRange&&raw.kerningRange.length;
        // Repositioning after the descriptor write can collapse adjacent manual pairs.
        if(scaled){
            // A combined set makes PS divide the size and leading by yy. Positioning
            // with textItem after scaling can quantize them again. Set the anchor
            // together with the matrix, after the unscaled text is in place.
            var unscaled={};
            for(var key in raw)if(raw.hasOwnProperty(key)&&key!=='transform')unscaled[key]=raw[key];
            applyText(unscaled);
            if(app.activeDocument.id!==work.id||work.activeLayer.id!==copy.id)throw Error('Scaled source layer changed');
            applyText({transform:matrix,textClickPoint:click});
        }else{
            if(hasKerns)copy.textItem.position=position;
            applyText(raw);
            if(!hasKerns)copy.textItem.position=position;
        }
        var edit=request.edit;
        var original=prepared.before_text||(edit&&typeof edit.original_text==='string'&&{textKey:edit.original_text});
        var actualText=rawText();fontFallbacks=checkText(actualText,raw,original,edit,scaled,work.resolution);
        checkSourceLayout(actualText,raw,measuredBox);
        var point=actualText.textClickPoint;
        if(!point||!point.horizontal||!point.vertical||point.horizontal._unit!=='percentUnit'||point.vertical._unit!=='percentUnit'||
           !isFinite(point.horizontal._value)||!isFinite(point.vertical._value)||
           Math.abs(point.horizontal._value-click.horizontal._value)>.00001||Math.abs(point.vertical._value-click.vertical._value)>.00001)throw Error('Text anchor readback mismatch');
        pdfBounds=compactBounds(copy,renderFit);
        saveSourcePdf(layers,copy,inPlace&&proof?pdfBounds:null);
        return copy;
    }
    function historyAt(index){
        var r=new ActionReference();r.putIndex(s('historyState'),index);return executeActionGet(r).getInteger(s('ID'));
    }
    function historyIds(){
        var ages=[];
        for(var i=1,n=doc.historyStates.length;i<=n;i++)ages.push(historyAt(i));
        return ages;
    }
    function documentFileStamp(){
        var r=new ActionReference(),key=s('fileReference'),file;
        r.putIdentifier(s('document'),doc.id);
        var descriptor=executeActionGet(r);
        try{file=doc.fullName;}
        catch(error){
            // On the verified host, a never-saved document has neither a DOM
            // full name nor an Action Manager file reference.
            if(error.number===8103&&!doc.saved&&!descriptor.hasKey(key))return null;
            throw error;
        }
        if(!file||!file.exists||!descriptor.hasKey(key)||descriptor.getType(key)!==DescValueType.ALIASTYPE||
           descriptor.getPath(key).fsName!==file.fsName)throw Error('Document file identity mismatch');
        return file.fsName;
    }
    // The DOM walks the whole layer stack for many Layer accesses. Read
    // only the three descriptor properties needed for this identity check.
    // 'visible' is the layer switch, even inside a hidden group. Preserve both
    // the switch and effective visibility, plus the complete group structure.
    function sourceLayerState(inventoryOnly){
        function prop(key,index){
            var r=new ActionReference();
            r.putProperty(s('property'),s(key));
            if(index===undefined)r.putEnumerated(s('document'),s('ordinal'),s('targetEnum'));
            else r.putIndex(s('layer'),index);
            return executeActionGet(r);
        }
        var n=prop('numberOfLayers').getInteger(s('numberOfLayers'));
        var first=prop('hasBackgroundLayer').getBoolean(s('hasBackgroundLayer'))?0:1;
        var states=[],parents=[{id:doc.id,visible:true,next:0,layer:doc}];
        // For children of a hidden group the DOM can report either the
        // individual switch or inherited visibility. Preserve that reading too.
        function resolve(row){
            if(!row.layer){
                row.layer=resolve(row.parent).layers[row.index];
                if(row.layer.id!==row.id)throw Error('文字源图层顺序已改变');
            }
            return row.layer;
        }
        for(var i=n;i>=first;i--){
            var section=prop('layerSection',i).getEnumerationValue(s('layerSection'));
            if(section===s('layerSectionEnd')){
                if(parents.length<=1)throw Error('文字源图层组边界异常');
                parents.pop();
                continue;
            }
            var group=section===s('layerSectionStart');
            if(!group&&section!==s('layerSectionContent'))throw Error('文字源图层类型异常');
            var id=prop('layerID',i).getInteger(s('layerID')),parent=parents[parents.length-1];
            if(inventoryOnly){
                states.push({id:id,parent:parent.id});
                if(group)parents.push({id:id});
                continue;
            }
            var own=prop('visible',i).getBoolean(s('visible')),visible=own&&parent.visible;
            var row={id:id,visible:visible,next:0,index:parent.next++,parent:parent};
            var dom=visible!==own?resolve(row).visible:visible;
            states.push([id,dom,own,parents.length,group,visible]);
            if(group)parents.push(row);
        }
        if(!states.length||parents.length!==1)throw Error('文字源图层组不完整');
        return states;
    }
    function proofStamp(verifyDocument,ownRedo,insidePlacement,knownLayers){
        var layers=[],paths=[];
        function visibility(parent){
            for(var j=0;j<parent.layers.length;j++){
                var l=parent.layers[j];layers.push([l.id,l.visible]);
                if(isolated&&l.typename==='LayerSet')visibility(l);
            }
        }
        if(verifyDocument)layers=knownLayers||sourceLayerState();
        else visibility(doc);
        for(var k=0;k<doc.pathItems.length;k++){var p=doc.pathItems[k];paths.push([p.name,String(p.kind)]);}
        function docProperty(name){
            var r=new ActionReference();r.putProperty(s('property'),s(name));
            r.putEnumerated(s('document'),s('ordinal'),s('targetEnum'));
            return item(executeActionGet(r),s(name));
        }
        var ages=insidePlacement?[]:historyIds();
        // Inside one synchronous render-and-place call only, Photoshop can
        // keep our undone export at the very end. Verify the entire prefix.
        if(ownRedo!==undefined&&ages[ages.length-1]===ownRedo)ages.pop();
        // Photoshop can mark the file dirty while suspendHistory is open.
        // The outer placement verifies the actual history IDs after commit.
        var state=[insidePlacement?null:doc.saved,insidePlacement?null:currentHistoryId(),ages,layers,paths,doc.activeLayer.id,documents(),metadata(),
            doc.width.as('px'),doc.height.as('px'),doc.resolution,docProperty('zoom'),docProperty('center')];
        if(verifyDocument){
            var r=new ActionReference(),selection=s('targetLayersIDs'),ids=[];
            r.putProperty(s('property'),selection);r.putEnumerated(s('document'),s('ordinal'),s('targetEnum'));
            var selected=executeActionGet(r).getList(selection);
            for(var n=0;n<selected.count;n++)ids.push(selected.getReference(n).getIdentifier());
            state.push(doc.name,documentFileStamp(),ids);
        }
        return encode(state);
    }
    function documentProfile(){
        // UXP reports "None" for untagged documents. ExtendScript throws
        // 1302 on colorProfileName in that case. Keep other read errors fatal.
        return doc.colorProfileType===ColorProfile.NONE?'None':String(doc.colorProfileName);
    }
    function creationPlan(ages,limit){
        var update=prepared.kind==='smart-object'&&!!prepared.before_render;
        if(!(inlinePdf||splitSources)||proof||inPlaceFixture||source.schema!==1||externalPdf||convert||
           (!update&&(splitSources||prepared.kind!=='new-text'&&prepared.kind!=='text')))return null;
        var canvas=source.canvas,at=-1;
        for(var i=0;i<ages.length;i++)if(ages[i]===historyId){
            if(at!==-1)throw Error('文字置入历史身份重复');
            at=i;
        }
        if(at<0||!limit||canvas.mode!=='RGB'||canvas.depth!==8||
           doc.mode!==DocumentMode.RGB||doc.bitsPerChannel!==BitsPerChannelType.EIGHT||
           !update&&(Math.abs(canvas.width-doc.width.as('px'))>.00001||Math.abs(canvas.height-doc.height.as('px'))>.00001||
           canvas.profile!==documentProfile()||Math.abs(canvas.resolution-doc.resolution)>.001))
            throw Error('文字的画布或历史已改变，请重新读取');
        if(!splitSources)checkSourceFonts(source.layer.text);
        var layers=sourceLayerState();
        return {prefix:ages.slice(0,at+1),stamp:proofStamp(true,undefined,true,layers),layers:layers};
    }
    function renderScratch(plan){
        var copy;
        work=doc;changed=true;
        try{copy=renderSource(true,plan.layers);}finally{work=null;}
        if(copy.parent.typename!=='Document'||copy.kind!==LayerKind.TEXT)throw Error('原位文字草稿身份改变');
        removeScratch(copy,plan);
        if(!pdf.exists||pdf.length<100||pdf.length>16777216)throw Error('PDF 导出结果无效');
    }
    function removeScratch(copy,plan){
        var id=copy.id;
        if(app.activeDocument.id!==doc.id||doc.activeLayer.id!==id||id===request.target.active_layer_id)
            throw Error('原位文字草稿身份改变');
        for(var i=0;i<plan.layers.length;i++)if(plan.layers[i][0]===id)throw Error('不能移除原有图层');
        copy.remove();
        var ref=new ActionReference(),cmd=new ActionDescriptor();
        ref.putIdentifier(s('layer'),request.target.active_layer_id);
        cmd.putReference(s('null'),ref);cmd.putBoolean(s('makeVisible'),false);
        executeAction(s('select'),cmd,DialogModes.NO);
        target();
    }
    function verifyScratch(plan){
        target();
        if(proofStamp(true,undefined,true)!==plan.stamp||doc.channels.length!==placementBaseline.channels||
           canvasSelection()!==placementBaseline.selection||prepared.before_text&&!matchesPreparedText(rawText(),prepared.before_text))
            throw Error('移除排版草稿后原图层或选区已改变');
    }
    function createInPlacement(){
        target();
        var plan=combinedCreation;
        if(!plan||currentHistoryId()!==historyId||proofStamp(true,undefined,true)!==plan.stamp)
            throw Error('生成前原文档已改变');
        var started=new Date().getTime();
        if(splitSources){
            prepareSplitPdfs();
            nativeTimes.render_ms=new Date().getTime()-started;
            nativeTimes.compact_ms=0;
            placeSplit();
            return;
        }
        renderScratch(plan);
        var rendered=cropReceipt({pdf_size:pdf.length,bounds:pdfBounds,finished_ms:new Date().getTime()});
        nativeTimes.compact_ms=rendered.compact_ms;
        nativeTimes.render_ms=rendered.finished_ms-started;
        nativeTimes.com_round_trips=1;
        verifyScratch(plan);
        if(prepared.before_render)checkCurrentRender();
        withCanvasSelection();
    }
    function verifyCreationHistory(plan,after,baseline){
        var last=after.pop(),prefix=plan.prefix;
        if(last!==currentHistoryId()||contains(baseline.histories,last)||!after.length||after[after.length-1]!==historyId)
            throw Error('新建文字没有形成可撤销的单次写入');
        if(encode(after)!==encode(prefix)){
            var retained=baseline.initialSnapshot?prefix.slice(0,1).concat(prefix.slice(2)):prefix.slice(1);
            if(!baseline.fullHistory||prefix.length!==baseline.histories.length||encode(after)!==encode(retained))
                throw Error('新建文字后原有撤销记录发生意外变化');
        }
        return after.length;
    }
    function grouped(operation,name){
        var key='__psMenuTextObject_'+request.id;if($.global[key])throw Error('Text object already running');$.global[key]=operation;
        try{doc.suspendHistory(name,'$.global['+encode(key)+']()');}finally{delete $.global[key];}
    }
    function restorePlacement(){
        if(!app.documents.length||app.activeDocument.id!==doc.id||!placementBaseline)throw Error('Vector placement rollback target changed');
        var current=currentHistoryId(),count=doc.historyStates.length;
        if(current!==historyId){
            if(count<2||historyAt(count)!==current||historyAt(count-1)!==historyId||doc.activeHistoryState.name!==placementTitle)
                throw Error('Cannot identify the failed vector placement history step');
            // Native undo restores the selection and saved flag together with the document contents.
            executeAction(s('undoEvent'),new ActionDescriptor(),DialogModes.NO);
        }
        var restoredHistory=historyIds(),beforeHistory=placementBaseline.histories;
        var historyMatches=encode(restoredHistory)===encode(beforeHistory);
        if(!historyMatches&&placementBaseline.fullHistory&&beforeHistory.length>1){
            var retained=placementBaseline.initialSnapshot?beforeHistory.slice(0,1).concat(beforeHistory.slice(2)):beforeHistory.slice(1);
            historyMatches=encode(restoredHistory)===encode(retained);
        }
        if(currentHistoryId()!==historyId||!historyMatches||
           doc.saved!==placementBaseline.saved||doc.activeLayer.id!==request.target.active_layer_id||metadata()!==prepared.before_xmp||
           doc.channels.length!==placementBaseline.channels||canvasSelection()!==placementBaseline.selection||
           prepared.before_text&&!matchesPreparedText(rawText(),prepared.before_text))throw Error('Vector placement rollback state mismatch');
        if((splitSources||convert)&&!near(layerInventory(),splitInventory))throw Error('分组回滚后图层结构未恢复');
        if(updatedOriginal||splitSources||convert){
            var evidence=exportRender('rollback');
            var restored=backendRenderHash(evidence,'rollback')||sha256(pdfBytes(evidence));
            if(!prepared.before_render||restored!==prepared.before_render)
                throw Error('Vector placement rollback content mismatch');
            if(!request.native_hash_nonce&&!evidence.remove())throw Error('Vector placement rollback evidence cleanup failed');
        }
    }
    function proofStep(operation,name,documentStamp){
        var before=documentStamp||proofStamp(),failure=null;
        try{grouped(operation,name);}catch(e){failure=e;}
        try{
            if(!app.documents.length||app.activeDocument.id!==doc.id)throw Error('草稿文档已改变');
            var ownRedo,step=currentHistoryId();
            if(step!==historyId){
                if(doc.activeHistoryState.name!==name)throw Error('无法确认草稿历史归属');
                if(documentStamp&&inlinePdf&&!failure){
                    var n=doc.historyStates.length;
                    if(n<2||historyAt(n)!==step||historyAt(n-1)!==historyId)throw Error('草稿历史顺序已改变');
                    ownRedo=step;
                }
                executeAction(s('undoEvent'),new ActionDescriptor(),DialogModes.NO);
            }
            if(currentHistoryId()!==historyId||proofStamp(!!documentStamp,ownRedo)!==before)throw Error('草稿后原文档状态不一致');
        }catch(e){proofUnknown=true;throw e;}
        if(failure)throw failure;
    }
    function currentSourceStamp(){
        if(proof||source.schema!==1)return null;
        try{
            var matrix=source.layer.text.transform;
            if(inlinePdf){
                if(matrix&&!axisScale(matrix))return null;
            }else if(!anchor.visible||anchor.parent.typename!=='Document'||
                     matrix&&(matrix.xx!==1||matrix.yy!==1||matrix.xy!==0||matrix.yx!==0))return null;
            var canvas=source.canvas,count=doc.historyStates.length,limit=app.preferences.numberOfHistoryStates;
            // Adding and undoing a temporary step would otherwise discard redo
            // states or evict the oldest history entry.
            if(!count||!limit||count>=limit||historyAt(count)!==historyId||
               canvas.mode!=='RGB'||canvas.depth!==8||doc.mode!==DocumentMode.RGB||doc.bitsPerChannel!==BitsPerChannelType.EIGHT||
               Math.abs(canvas.width-doc.width.as('px'))>.00001||
               Math.abs(canvas.height-doc.height.as('px'))>.00001||canvas.profile!==documentProfile()||
               Math.abs(canvas.resolution-doc.resolution)>.001)return null;
            var layers=sourceLayerState();
            return {stamp:proofStamp(true,undefined,false,layers),layers:layers};
        }catch(_){return null;}
    }
    function renderInPlace(plan){
        if(!plan||inPlaceFixture&&(!/^151500px text acceptance [a-f0-9]{32} (72|300)$/.test(inPlaceFixture)||
           (doc.name!==inPlaceFixture&&doc.name!==inPlaceFixture+'.psd')))
            throw Error('原位导出需要匹配的文字文档和可用的撤销历史');
        inPlaceStamp=plan.stamp;
        var ages=historyIds();
        work=doc;
        try{proofStep(function(){renderSource(true,plan.layers);},'排版生成 PDF '+request.id,plan.stamp);}
        finally{work=null;}
        return ages;
    }
    function renderProof(){
        var width=Math.round(doc.width.as('px')),height=Math.round(doc.height.as('px')),canvas=source.canvas;
        if(scale!==Math.floor(scale)||scale<1||scale>8||scale*width>8192||scale*height>8192||scale*scale*width*height>16777216)throw Error('草稿预览分辨率超出范围');
        // History at capacity would evict an older user step even if our own step is undone.
        var count=doc.historyStates.length,limit=app.preferences.numberOfHistoryStates;
        if(!count||!limit||count>=limit||historyAt(count)!==historyId)throw Error('当前撤销历史无法安全生成矢量草稿');
        if(canvas.profile!==documentProfile()||Math.abs(canvas.resolution-doc.resolution)>.001||
           source.schema===1&&(canvas.width!==width||canvas.height!==height))throw Error('矢量源和当前文档的画布规格不同');
        if(source.schema===3&&!externalTable)
            throw Error('缺少外部表格 PDF');
        if(source.renderer!=='list-v1'&&!externalPdf){
            work=doc;
            try{proofStep(function(){renderSource(true);},'排版草稿 PDF '+request.id);}
            finally{work=null;}
        }
        proofStep(function(){
            if(scale>1){
                // Place the same PDF at the preview density so Photoshop rebuilds its vector pixels.
                doc.resizeImage(UnitValue(width*scale,'px'),UnitValue(height*scale,'px'),doc.resolution*scale,ResampleMethod.BICUBIC);
                if(Math.round(doc.width.as('px'))!==width*scale||Math.round(doc.height.as('px'))!==height*scale)
                    throw Error('高清草稿尺寸或图层未确认');
            }
            withCanvasSelection(scale);
            var hidden=[];
            try{
                if(isolated){
                    var layer=doc.activeLayer;
                    while(layer.typename!=='Document'){
                        var parent=layer.parent;
                        for(var i=0;i<parent.layers.length;i++){
                            var sibling=parent.layers[i];
                            if(sibling.id!==layer.id&&sibling.visible){
                                hidden.push(sibling);sibling.visible=false;
                                if(sibling.visible)throw Error('无法隐藏草稿背景图层');
                            }
                        }
                        layer=parent;
                    }
                }
                var png=new PNGSaveOptions();png.compression=1;png.interlaced=false;
                doc.saveAs(proofFile,png,true,Extension.LOWERCASE);
            }finally{
                var visibilityError=null;
                for(var h=0;h<hidden.length;h++)try{hidden[h].visible=true;}catch(e){visibilityError=e;}
                if(visibilityError)throw visibilityError;
            }
            if(!proofFile.exists||proofFile.length<8)throw Error('没有可读取的草稿像素');
        },'排版草稿 PNG '+request.id);
        result={verified:true,restored:true,frame_id:request.id,document_id:doc.id,layer_id:request.target.active_layer_id,
            history:historyId,width:width*scale,height:height*scale,scale:scale};
        if(isolated)result.isolated=true;
    }
    try{
        if(!/^[0-9a-f]{32}$/.test(request.id))throw Error('Invalid text object identity');
        if(receipt.exists||proofFile.exists||pdf.exists&&!placingPdf&&!externalPdf&&source.renderer!=='list-v1'||new File(folder+'/legacy-result-'+request.id+'.tmp').exists||renderFile('before').exists!==!!(placingPdf&&prepared.before_render)||renderFile('before-current').exists||renderFile('render').exists||renderFile('rollback').exists||new File(folder+'/text-object-final-'+request.id+'.json').exists){identityConflict=true;throw Error('Text object identity already used; preserve original unknown');}
        if(request.command!=='text.object'||!source||(source.schema!==1&&source.schema!==3&&!(source.schema===2&&source.renderer==='list-v1'))||!prepared)throw Error('Invalid text object command');
        if(inlinePdf){
            if(proof||splitSources||externalPdf||source.schema!==1||prepared.legacy_vector_trial||
               !/^[a-f0-9]{32}$/.test(request.native_hash_nonce||''))throw Error('无效的原生 PDF 合并请求');
            if(new File(folder+'/text-object-crop-request-'+request.id+'.json').exists||
               new File(folder+'/text-object-crop-request-'+request.id+'.tmp').exists||
               new File(folder+'/text-object-crop-response-'+request.id+'.txt').exists||
               new File(folder+'/text-object-crop-response-'+request.id+'.tmp').exists||
               new File(folder+'/text-object-'+request.id+'.crop.tmp').exists){
                identityConflict=true;throw Error('原生 PDF 裁切凭据已经存在');
            }
        }
        if(source.schema===3&&!externalTable)throw Error('缺少外部表格 PDF');
        if(sha256('abc')!=='ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad')throw Error('SHA256 self-check failed');
        target(true);doc=app.activeDocument;anchor=doc.activeLayer;anchorVisible=anchor.visible;historyId=currentHistoryId();documentsBefore=documents();
        if(splitSources&&prepared.measure_history!==historyId)throw Error('文字对象在测量后已改变');
        if(proof&&(!prepared.proofBefore||prepared.proofBefore.history!==historyId))throw Error('矢量草稿的文档历史已改变');
        dialogs=app.displayDialogs;app.displayDialogs=DialogModes.NO;
        var label=property('color'),colorKey=s('color');
        if(label.hasKey(colorKey)){
            colorType=label.getEnumerationType(colorKey);colorValue=label.getEnumerationValue(colorKey);
        }else if(!anchor.isBackgroundLayer||(prepared.kind!=='new-table'&&prepared.kind!=='new-text')){
            throw Error('Text object color label is unavailable');
        }
        if(prepared.anchor_history!==undefined && ((prepared.kind!=='new-table'&&prepared.kind!=='new-text')||currentHistoryId()!==prepared.anchor_history))throw Error('Canvas placement target changed');
        if(metadata()!==prepared.before_xmp)throw Error('Text object metadata changed');
        if(prepared.before_text&&!matchesPreparedText(rawText(),prepared.before_text))throw Error('Text source changed');
        if(placingPdf&&(!request.rendered||!/^[0-9a-f]{64}$/.test(request.rendered.pdf_sha256)||
           prepared.before_render&&request.rendered.original_sha256!==prepared.before_render))throw Error('Vector PDF digest missing');
        if(prepared.before_render){
            var readbackStarted=new Date().getTime();
            if(preparingPdf||inlinePdf)exportRender('before');
            else if(placingPdf)checkCurrentRender();
            else if(renderHash('before')!==prepared.before_render)throw Error('Vector content changed outside this tool; original object was not updated');
            nativeTimes.original_readback_ms=new Date().getTime()-readbackStarted;
        }
        if(prepared.kind==='text'||splitSources){
            var check=new ActionReference();check.putIdentifier(s('layer'),anchor.id);var state=executeActionGet(check);
            if(anchor.opacity!==100||anchor.fillOpacity!==100||anchor.blendMode!==BlendMode.NORMAL||anchor.grouped||state.hasKey(s('layerEffects'))||state.hasKey(s('hasUserMask'))&&state.getBoolean(s('hasUserMask'))||state.hasKey(s('hasVectorMask'))&&state.getBoolean(s('hasVectorMask')))throw Error('Text object creation currently requires normal text without masks, effects or clipping');
        }
        if(source.renderer==='list-v1'){
            if(!/^[0-9a-f]{64}$/.test(prepared.vector_pdf_sha256)||!pdf.exists||pdf.length>16777216)throw Error('矢量文字输出凭据缺失');
            if(prepared.locked_pdf_size!==undefined){
                if(pdf.length!==prepared.locked_pdf_size||pdf.length<100||!/^[a-f0-9]{32}$/.test(request.native_hash_nonce||''))
                    throw Error('锁定的矢量文字输出身份已改变');
            }else if(sha256(pdfBytes(pdf))!==prepared.vector_pdf_sha256)throw Error('矢量文字输出已改变');
        }
        if(externalText)pdfBounds=prepared.external_text_bounds;
        if(request.proof_history!==undefined&&request.proof_history!==historyId)throw Error('画布自草稿预览后已改变');
        if(proof)renderProof();
        else{
            var retainedHistory=null;
            if(convert){
                if(splitSources||externalPdf||placingPdf||inlinePdf||preparingPdf||prepared.kind!=='smart-object'||
                   source.schema!==1||!prepared.before_render||historyId!==convert.history||canvasSelection()!==null)
                    throw Error('原稿已改变或存在像素选区，请取消选区后重新读取');
                splitInventory=layerInventory();
            }else if(splitSources){
                splitInventory=layerInventory();
                combinedCreation=creationPlan(historyIds(),app.preferences.numberOfHistoryStates);
                if(!combinedCreation)throw Error('无法在原文档中拆分文字');
            }else if(placingPdf){
                retainedHistory=useStagedPdf(request.rendered);
            }else if(preparingPdf&&prepared.legacy_vector_trial){
                // The verified legacy renderer uses the exported original PDF,
                // never a newly typeset Photoshop page.
                if(!prepared.before_render||prepared.kind!=='smart-object')throw Error('缺少历史文字源');
                checkSourceFonts(source.layer.text);
                app.displayDialogs=dialogs;
                return encode({schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,
                    phase:'rendered',legacy_source_only:true,stamp:proofStamp(false),retained_history:null,
                    finished_ms:new Date().getTime(),render_ms:0,export_ms:0});
            }else{
                var stamp=externalPdf?null:currentSourceStamp(),renderStarted=new Date().getTime();
                if(inPlaceFixture||stamp)retainedHistory=renderInPlace(stamp);
                else if(inlinePdf&&!externalPdf)
                    combinedCreation=creationPlan(historyIds(),app.preferences.numberOfHistoryStates);
                if(!retainedHistory&&!combinedCreation&&source.renderer!=='list-v1'&&!externalPdf)
                    throw Error('当前画布无法安全原位排版，请重新读取');
                if(!combinedCreation&&(preparingPdf||inlinePdf)){
                    if(!pdf.exists||pdf.length<100||pdf.length>16777216)throw Error('PDF 导出结果无效');
                    var rendered={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,
                        phase:'rendered',bounds:pdfBounds,retained_history:retainedHistory,stamp:proofStamp(!!retainedHistory),
                        font_fallbacks:fontFallbacks,pdf_size:pdf.length,finished_ms:new Date().getTime(),
                        export_ms:nativeTimes.export_ms,render_ms:new Date().getTime()-renderStarted};
                    if(preparingPdf){
                        app.displayDialogs=dialogs;
                        return encode(rendered);
                    }
                    rendered=cropReceipt(rendered);
                    target();
                    if(prepared.before_render)checkCurrentRender();
                    retainedHistory=useStagedPdf(rendered);
                    nativeTimes.com_round_trips=1;
                }
            }
            if(currentHistoryId()!==historyId||metadata()!==prepared.before_xmp||prepared.before_text&&!matchesPreparedText(rawText(),prepared.before_text))throw Error('Original changed during source generation');
            // The placement replaces the owned redo. Its final history must
            // equal the pre-export history followed by exactly one new state.
            var beforeHistory=retainedHistory||historyIds(),historyLimit=app.preferences.numberOfHistoryStates;
            // Photoshop can retain the document's initial snapshot outside the undo limit.
            var initialSnapshot=beforeHistory.length===historyLimit+1&&doc.historyStates[0].snapshot===true;
            placementBaseline={histories:beforeHistory,fullHistory:beforeHistory.length===historyLimit||initialSnapshot,
                initialSnapshot:initialSnapshot,
                saved:doc.saved,channels:doc.channels.length,selection:canvasSelection()};
            var placementStarted=new Date().getTime();
            grouped(combinedCreation?createInPlacement:(convert?placePlainText:withCanvasSelection),placementTitle);
            if(combinedCreation){
                result.retained_history_count=verifyCreationHistory(combinedCreation,historyIds(),placementBaseline);
                result.source_workspace='in-place';
                result.source_history='single-step';
            }
            if(convert){
                var after=historyIds(),lastId=after.pop();
                var retained=beforeHistory.slice();
                if(placementBaseline.fullHistory)retained.splice(initialSnapshot?1:0,1);
                if(currentHistoryId()===historyId||currentHistoryId()!==lastId||
                    !(near(beforeHistory,after)||near(retained,after)))throw Error('分组操作的撤销记录不一致');
            }
            nativeTimes.placement_ms=new Date().getTime()-placementStarted;
            if(combinedCreation)nativeTimes.placement_ms=Math.max(0,nativeTimes.placement_ms-nativeTimes.render_ms-nativeTimes.compact_ms);
            result.native_timing=nativeTimes;
            var legacyRoute=prepared.legacy_list_route;
            if(result.verified===true&&(legacyRoute==='native-list-v1'||legacyRoute==='edge-list-v1'))
                result.legacy_list_route=legacyRoute;
            if(externalPdf){
                result.source_workspace='external';
                nativeTimes.render_ms=prepared.render_finished_ms-prepared.render_started_ms;
            }
            if(retainedHistory){
                var committedHistory=historyIds(),last=committedHistory.pop();
                if(last===historyId||last!==currentHistoryId()||encode(committedHistory)!==encode(retainedHistory))
                    throw Error('原位导出没有保留原有撤销历史及一次确认写入');
                result.source_workspace='in-place';
                result.retained_history_count=retainedHistory.length;
            }
        }
        if(encode(documents())!==encode(documentsBefore))throw Error('Final document inventory mismatch');
        result={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,phase:'completed',result:result};
    }catch(error){
        var unknown=identityConflict||proofUnknown,restore='';
        try{
            if(work)throw Error('原位排版退出未确认');
            if(doc){
                if(changed&&!proof)restorePlacement();
                if(encode(documents())!==encode(documentsBefore))throw Error('Source document cleanup unknown');
                if(inPlaceStamp&&(!app.documents.length||app.activeDocument.id!==doc.id||proofStamp(true)!==inPlaceStamp))
                    throw Error('原位导出后文档历史或状态待核对');
            }
        }catch(e){unknown=true;restore=String(e);}
        result={schema:1,id:request.id,session:request.session,operation:request.operation,token:request.token,phase:'failed',error:String(error),error_line:error.line,result_unknown:unknown,not_executed:!changed&&!unknown,rollback_error:restore};
    }
    try{if(dialogs!==null)app.displayDialogs=dialogs;}catch(error){result.phase='failed';result.result_unknown=true;result.error='Photoshop dialog state restore unknown: '+String(error);}
    // Bind this receipt to the exact COM invocation, including on rollback.
    if(request.exit_nonce)result.exit_nonce=request.exit_nonce;
    var text=encode(result),temporary=new File(folder+'/legacy-result-'+request.id+'.tmp');
    if(receipt.exists)throw Error('Native receipt already exists');temporary.encoding='UTF-8';if(!temporary.open('w'))throw Error('Cannot persist native result');try{temporary.write(text);}finally{temporary.close();}if(!temporary.rename(receipt.name))throw Error('Cannot publish native result');return text;
})();
