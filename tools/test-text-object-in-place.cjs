const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../jsx/text_object.jsx'), 'utf8');
const profile = source.slice(source.indexOf('    function documentProfile('), source.indexOf('    function creationPlan('));
const functions = profile + source.slice(source.indexOf('    function axisScale('), source.indexOf('    function renderSource(')) +
    source.slice(source.indexOf('    function proofStep('), source.indexOf('    function renderProof('));
const documentFileStamp = source.slice(source.indexOf('    function documentFileStamp('), source.indexOf('    function proofStamp('));
const name = '151500px text acceptance ' + 'a'.repeat(32) + ' 72';

// The vector pipeline must neither allocate nor switch Photoshop documents.
{
    const uxp=fs.readFileSync(path.join(__dirname,'../uxp/offline-probe/src/text.js'),'utf8');
    assert.doesNotMatch(source,/documents\.add\s*\(|app\.activeDocument\s*=[^=]/);
    assert.doesNotMatch(uxp,/\.createDocument\s*\(/);
    const styles=vm.runInNewContext(uxp.slice(uxp.indexOf('function createTextTools'),uxp.lastIndexOf('  return {read,canvas,replace,split,'))+
        'return stylesMatch;} createTextTools({})',{createTableTools:()=>({})});
    const dim=(_value,_unit='pixelsUnit')=>({_unit,_value});
    const template={textKey:'A',textStyleRange:[{from:0,to:2,textStyle:{stroke:false,
        lineWidth:dim(1),miterLimit:dim(4),diacXOffset:dim(0),markYDistFromBaseline:dim(100)}}],
        paragraphStyleRange:[{from:0,to:2,paragraphStyle:{}}]};
    const observed=structuredClone(template);
    for(const [k,v] of Object.entries({lineWidth:1,miterLimit:4,diacXOffset:0,markYDistFromBaseline:48}))
        observed.textStyleRange[0].textStyle[k]=dim(v,'pointsUnit');
    const match=()=>styles(observed,template,150,undefined,undefined,false,true);
    assert.equal(match(),true);
    observed.textStyleRange[0].textStyle.markYDistFromBaseline._value++;
    assert.equal(match(),false);
    observed.textStyleRange[0].textStyle.markYDistFromBaseline._value--;
    for(const source of [observed,template])source.textStyleRange[0].textStyle.stroke=true;
    assert.equal(match(),false);
    const fragment=uxp.slice(uxp.indexOf('  function measurementText('),uxp.indexOf('  async function prepareObject('));
    const measure=vm.runInNewContext(fragment+';measurementText',{clone:structuredClone});
    const canvas={width:1500,height:1200,resolution:300},doc={width:1100,height:950,resolution:150};
    const raw={textClickPoint:{horizontal:{_unit:'percentUnit',_value:22},vertical:{_unit:'percentUnit',_value:38}},
        textStyleRange:[false,true].map(stroke=>({stroke,size:{_unit:'pointsUnit',_value:12},
            lineWidth:{_unit:'pointsUnit',_value:1},miterLimit:{_unit:'pointsUnit',_value:4}}))};
    const original=structuredClone(raw);
    const measured=measure(raw,canvas,doc),again=measure(measured,doc,canvas);
    assert.equal(measured.textStyleRange[0].size._value,24);
    assert.deepEqual(again.textStyleRange,raw.textStyleRange);
    assert.equal(measured.textStyleRange[0].lineWidth._value,1);
    assert.equal(measured.textStyleRange[0].miterLimit._value,4);
    assert.equal(measured.textStyleRange[1].lineWidth._value,2);
    for(const k of ['horizontal','vertical'])assert.ok(Math.abs(again.textClickPoint[k]._value-raw.textClickPoint[k]._value)<1e-8);
    const context={Array};
    const map=vm.runInNewContext(source.slice(source.indexOf('    function axisScale('),
        source.indexOf('    function renderSource('))+';workspaceText',context);
    const result=map(raw,canvas,doc.width,doc.height,doc.resolution);
    assert.equal(result.transform.xx,.5);
    assert.equal(result.transform.yy,.5);
    assert.equal(result.textStyleRange[0].size._value,50);
    assert.equal(result.textStyleRange[0].lineWidth._value,1);
    assert.equal(result.textStyleRange[0].miterLimit._value,4);
    assert.equal(result.textStyleRange[1].lineWidth._value,300/72);
    assert.ok(Math.abs(result.textClickPoint.horizontal._value*doc.width/100-165)<.00001);
    assert.deepEqual(raw,original);
    assert.throws(()=>map({...raw,transform:{xx:1,xy:1,yx:0,yy:1}},canvas,200,300,150),/变换/);
}

// A new vector must not spend a separate history entry on rendering at
// capacity or discard redo just to prepare the PDF.
{
    const code=source.slice(source.indexOf('    function creationPlan('),source.indexOf('    function grouped('));
    assert.doesNotMatch(code,/documents\.add|undoEvent|\.close\(/);
    function creationFixture(kind,override={}){
        const anchor={id:11},doc={id:5,mode:'RGB',bitsPerChannel:8,colorProfileName:'sRGB',
            width:{as:()=>800},height:{as:()=>400},resolution:72,activeLayer:anchor,channels:[1,2,3]};
        const calls=[];
        const ctx={ColorProfile:{NONE:'untagged'},inlinePdf:true,proof:false,inPlaceFixture:null,externalPdf:false,splitSources:null,convert:false,
            prepared:{kind},historyId:3,source:{schema:1,layer:{text:{}},canvas:{profile:'sRGB',width:800,height:400,resolution:72,mode:'RGB',depth:8}},
            doc,app:{activeDocument:doc},DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8},LayerKind:{TEXT:'type'},
            request:{target:{active_layer_id:11}},checkSourceFonts(){},proofStamp:()=>'clean',sourceLayerState:()=>[[10],[11]],
            encode:JSON.stringify,contains:(ids,id)=>ids.includes(id),currentHistoryId:()=>3,
            target:()=>assert.equal(doc.activeLayer.id,11),placementBaseline:{channels:3,selection:'mask'},canvasSelection:()=>'mask',
            pdf:{exists:true,length:1024},pdfBounds:[],nativeTimes:{},cropReceipt:r=>({...r,compact_ms:2}),
            ActionDescriptor:class{putReference(){}putBoolean(){}},ActionReference:class{putIdentifier(){}},
            DialogModes:{NO:0},s:x=>x,executeAction:()=>{doc.activeLayer=anchor;},
            renderSource(inPlace){
                assert.equal(inPlace,true);assert.equal(ctx.work,doc);calls.push('render');
                return doc.activeLayer={id:ctx.copyId||12,kind:'type',parent:{typename:'Document'},remove(){calls.push('remove');}};
            },
            withCanvasSelection(){calls.push('place');},...override};
        const api=vm.runInNewContext(profile+code+'({creationPlan,createInPlacement,verifyCreationHistory})',ctx);
        return {...api,ctx,calls};
    }
    for(const kind of ['new-text','text']){
        for(const [ages,limit,initialSnapshot,after] of [
            [[1,2,3,4],10,false,[1,2,3,5]],[[1,2,3],3,false,[2,3,5]],[[1,2,3],2,true,[1,3,5]]
        ]){
            const f=creationFixture(kind),plan=f.ctx.combinedCreation=f.creationPlan(ages,limit);
            const baseline={histories:ages,fullHistory:ages.length>=limit,initialSnapshot};
            f.createInPlacement();
            assert.deepEqual(f.calls,['render','remove','place']);
            assert.equal(f.ctx.work,null);
            f.ctx.currentHistoryId=()=>5;
            assert.equal(f.verifyCreationHistory(plan,[...after],baseline),after.length-1);
            for(const bad of [[3,5],[2,1,3,5],[1,2,5],[1,2,3,4],[1,2,3,4,5]])
                assert.throws(()=>f.verifyCreationHistory(plan,bad,baseline),/新建文字/);
        }
    }
    for(const kind of ['new-text','text']){
        const f=creationFixture(kind);
        untagged(f.ctx);
        assert.throws(()=>f.creationPlan([1,2,3],3),/画布/);
        f.ctx.source.canvas.profile='None';
        f.ctx.combinedCreation=f.creationPlan([1,2,3],3);
        f.createInPlacement();
        assert.deepEqual(f.calls,['render','remove','place']);
        f.ctx.doc.colorProfileType='custom';
        assert.throws(()=>f.creationPlan([1,2,3],3),/1302/);
    }
    for(const guard of [{proof:true},{inlinePdf:false},{externalPdf:true},{splitSources:[{}]},{convert:true},{prepared:{kind:'smart-object'}}])
        assert.equal(creationFixture('text',guard).creationPlan([1,2,3],3),null);
    for(const change of [{copyId:10},{copyId:11},{renderSource(){throw Error('export failed');}},{canvasSelection:()=>null}]){
        const f=creationFixture('new-text',change);
        f.ctx.combinedCreation=f.creationPlan([1,2,3],3);
        assert.throws(f.createInPlacement);
        assert.equal(f.ctx.work,null);
        assert.ok(!f.calls.includes('place'));
        if(change.copyId)assert.ok(!f.calls.includes('remove'));
    }
    const f=creationFixture('text');
    for(const ages of [[1,2],[1,3,3]])assert.throws(()=>f.creationPlan(ages,3),/历史/);
    f.ctx.doc.resolution=300;
    assert.throws(()=>f.creationPlan([1,2,3],3),/画布/);
}

// PS 25.5.1, 72 ppi, 9.37 pt. One ULP straddled the last decimal
// digit of the right text bound. This guard also runs after source export.
{
    const check=vm.runInNewContext(source.slice(source.indexOf('    function sameTextSource('),
        source.indexOf('    function name(id)'))+'(a,b)=>matchesPreparedText(JSON.parse(a),JSON.parse(b))');
    const first={_obj:'textStyleRange',from:0,to:21,textStyle:{_obj:'textStyle',size:26,baseParentStyle:{size:24}}};
    const repeat=structuredClone(first);delete repeat.textStyle.baseParentStyle;
    const before={textKey:'Alpha test\rBeta text',textStyleRange:[first],orientation:'horizontal'};
    const duplicate={...before,textStyleRange:[first,repeat]};
    const compare=a=>check(JSON.stringify(a),JSON.stringify(before));
    assert.equal(compare(before),true);
    assert.equal(compare(duplicate),true);
    for(const change of [
        a=>a.textStyleRange[1].textStyle.size++,a=>a.textStyleRange[1].from++,
        a=>a.textStyleRange[1].textStyle.baseParentStyle={size:25},
        a=>a.textStyleRange[0].textStyle.baseParentStyle.size++,
        a=>a.textStyleRange[1].to--,a=>a.textStyleRange.reverse(),
        a=>a.textStyleRange.push(repeat),a=>a.textKey='X'+a.textKey.slice(1),a=>a.orientation='vertical'
    ]){
        const altered=structuredClone(duplicate);change(altered);assert.equal(compare(altered),false);
    }
    const same = vm.runInNewContext(source.slice(source.indexOf('    function sameTextSource('),
        source.indexOf('    function name(id)')) + 'sameTextSource', {Array});
    const original = {textKey:'Small text', bounds:{right:{_unit:'pixelsUnit', _value:41.135581970214844}},
        styles:[{size:9.37, from:0}, {size:11.11, from:5}]};
    const copy = structuredClone(original);
    copy.bounds.right._value += 2 ** -47;
    assert.notEqual(original.bounds.right._value, copy.bounds.right._value);
    assert.equal(same(original,copy),true);
    for(const change of [
        d=>d.bounds.right._value+=1e-10, d=>d.bounds.right._unit='pointsUnit',
        d=>d.styles[0].size+=.001, d=>d.styles.reverse(), d=>d.styles[1].from++,
        d=>d.textKey+=' ', d=>delete d.bounds, d=>d.extra=true, d=>d.styles={...d.styles}
    ]){
        const other=structuredClone(copy);change(other);
        assert.equal(same(original,other),false);
    }
}

{
    const doc={activeLayer:{id:9,visible:true}};
    const restore=vm.runInNewContext(source.slice(source.indexOf('    function restoreObjectVisibility('),
        source.indexOf('    function replace(factor)'))+'restoreObjectVisibility',{doc});
    restore(9,false);
    assert.equal(doc.activeLayer.visible,false);
    assert.throws(()=>restore(7,true),/selection/);
    assert.equal(doc.activeLayer.visible,false);
    restore(9,true);
    Object.freeze(doc.activeLayer);
    assert.throws(()=>restore(9,false),/visibility/);
}

// The indexed snapshot must retain hidden children, their own switches
// and the parent boundaries without querying unrelated layer metadata.
{
    const layers = [[7,true,'Content'],[0,false,'End'],[3,true,'Content'],[4,false,'Start']];
    let background=true, reads=0;
    const child={id:3,visible:false},doc={id:20,layers:[{id:4,layers:[child]}]};
    class Ref {
        putProperty(_,key){this.key=key;}
        putEnumerated(){}
        putIndex(_,index){this.index=index;}
    }
    const state = vm.runInNewContext(source.slice(source.indexOf('    function sourceLayerState('),
        source.indexOf('    function proofStamp('))+'sourceLayerState',{
        doc,ActionReference:Ref,s:key=>key,
        executeActionGet(ref){
            ++reads;
            const row=layers[ref.index];
            const get=key=>{
                assert.equal(key,ref.key);
                if(key==='numberOfLayers')return layers.length-1;
                if(key==='hasBackgroundLayer')return background;
                if(key==='layerSection')return 'layerSection'+row[2];
                if(key==='layerID')return row[0];
                if(key==='visible')return row[1];
                assert.fail(key);
            };
            return {getInteger:get,getBoolean:get,getEnumerationValue:get};
        }
    });
    assert.deepEqual(structuredClone(state()),[[4,false,false,1,true,false],[3,false,true,2,false,false],[7,true,true,1,false,true]]);
    assert.equal(reads,12);
    reads=0;
    assert.deepEqual(structuredClone(state(true)),[{id:4,parent:20},{id:3,parent:4},{id:7,parent:20}]);
    assert.equal(reads,9);
    background=false;
    child.visible=true;
    assert.deepEqual(structuredClone(state()[1]),[3,true,true,2,false,false]);
    child.id=6;
    assert.throws(state,/顺序/);
    assert.deepEqual(structuredClone(state(true)),[{id:4,parent:20},{id:3,parent:4}]);
    layers[2][0]=6;
    assert.deepEqual(structuredClone(state(true)),[{id:4,parent:20},{id:6,parent:4}]);
    layers[2][0]=3;
    layers[2][1]=false;
    assert.deepEqual(structuredClone(state()),[[4,false,false,1,true,false],[3,false,false,2,false,false]]);
    layers[1][2]='Content';
    assert.throws(state,/不完整/);
    assert.throws(()=>state(true),/不完整/);
    layers[3][2]='End';
    assert.throws(state,/边界异常/);
    assert.throws(()=>state(true),/边界异常/);
}

// PDF generation must apply the unscaled type once, then set matrix and anchor
// together. A DOM position assignment after that can change the type size.
{
    const render = source.slice(source.indexOf('    function axisScale('),source.indexOf('    function historyAt('));
    for (const [kind,xx,yy] of [['paint',1.19811183586774,1.19458450587867],['box',.92290749305821,.91757940306623]]) {
        const matrix={xx,yy,tx:0,ty:0,xy:0,yx:0};
        const click={horizontal:{_unit:'percentUnit',_value:12},vertical:{_unit:'percentUnit',_value:24}};
        const raw={textShape:[{char:{_value:kind}}],orientation:{_value:'horizontal'},textClickPoint:click,transform:matrix};
        const original=structuredClone(raw),calls=[],copy={id:2,textItem:{}};
        const work={id:10,activeLayer:copy,artLayers:{add:()=>copy}};
        const scope={source:{schema:1,canvas:{width:1500,height:1875},layer:{text:raw}},app:{activeDocument:work},
            work,prepared:{},request:{},LayerKind:{TEXT:3},TextType:{},UnitValue:function(){},
            checkSourceFonts(){},applyText:t=>calls.push(t),rawText:()=>raw,checkText(a,b,c,d,scaled){assert.equal(scaled,true)},
            checkSourceLayout(){},compactBounds(){},saveSourcePdf(){calls.push('saved')},inlinePdf:false,preparingPdf:false};
        const run=vm.runInNewContext(render+';renderSource',scope);
        run(false);
        assert.equal(calls.length,3);
        assert.equal(calls[0].transform,undefined);
        assert.equal(calls[1].transform,matrix);
        assert.equal(calls[1].textClickPoint,click);
        assert.equal(copy.textItem.position,undefined);
        assert.deepEqual(raw,original);
        for (const change of [{xx:-1},{yy:0},{tx:5},{xy:.01},{yx:.1},{yy:Infinity}]){
            raw.transform={...matrix,...change};
            assert.throws(()=>run(false),/requires horizontal/);
        }
        assert.equal(calls.length,3);
    }
}

{
    const affineFrame = source.slice(source.indexOf('    function affineFrame('), source.indexOf('    function remapPdfFrame('));
    const correction = source.slice(source.indexOf('    function correctReplacementSnap('), source.indexOf('    function replace('));
    const expected = [104,77,284,77,284,166,104,166];
    const shifted = [105,77,285,77,285,166,105,166];
    const snapped = [], moved = [];
    let refreshed = 0;
    const geometry = vm.runInNewContext(affineFrame + correction + ';correctReplacementSnap', {
        transformPdf: (...args) => snapped.push(args),
        movePdf: (...args) => {moved.push(args);return true;},
        app: {refresh() {refreshed++;}}
    });
    assert.equal(geometry(shifted, expected), true);
    assert.deepEqual(moved, [[-1, 0]]);
    assert.equal(refreshed,0,"A verified pure translation needs no refresh");
    for (const other of [expected, shifted.map((v,i)=>i%2?v:v+1),
        [105,77,286,77,286,166,105,166], [105,77,285,77,284,166,105,166]])
        assert.equal(geometry(other,expected),false);
    assert.equal(snapped.length, 0);
    const rounded = [33,72,464,72,464,285,33,285];
    const fractional = [32.56171,71.54532,463.97391,71.54532,463.97391,284.85468,32.56171,284.85468];
    assert.equal(geometry(rounded,fractional),false);
    const pixelSnap = vm.runInNewContext(affineFrame + correction + ';exactPixelSnap');
    assert.equal(pixelSnap(rounded,fractional),true);
    assert.equal(pixelSnap(shifted,expected),false);
    assert.equal(pixelSnap(rounded.map((v,i)=>i%2?v:v+1),fractional),false);
    const reported = [32,72,386,72,386,278,32,278];
    const intended = [32.5617095718959,71.5453164556962,387.278409899019,71.5453164556962,
        387.278409899019,277.664480159295,32.5617095718959,277.664480159295];
    assert.equal(geometry(reported,intended),true);
    assert.deepEqual(moved,[[-1,0],[1,0]]);
    assert.equal(refreshed,0);
    assert.equal(geometry(shifted,expected,true),true);
    assert.equal(refreshed,1,"The fallback can still refresh after failed readback");
    assert.equal(snapped.length,0);
    assert.equal(pixelSnap(reported,intended),false);
    assert.equal(geometry(reported.map((n,i)=>i%2?n:n-.25),intended),false);
    assert.equal(geometry([32,72,385,72,385,278,32,278],intended),false);
}

// Exercise the same per-range descriptor comparison used before PDF placement.
{
    const encoder = source.slice(source.indexOf('    function encode(v)'), source.indexOf('    function name(id)'));
    const check = source.slice(source.indexOf('    function signature(style)'), source.indexOf('    function checkSourceFonts('));
    const near = source.slice(source.indexOf('    function near('), source.indexOf('    function embeddedId('));
    // Photoshop retains the type dimensions as pixels even when reporting points.
    // Exercise the actual range verifier, including a later run with explicit leading.
    const template=JSON.parse(fs.readFileSync(path.join(__dirname,'fixtures/list-v1-mixed/300/expected.json'))).layer.text;
    const dimensions=[11.11,15,18.3,23.4567,39.99,47,64.2,87.5,120.75,45.83333,11,9,100.125,7.8];
    for(const dpi of [72,96,150,300,350,600,Math.fround(299.999)]){
        const compare=vm.runInNewContext(encoder+near+check+
            ';(function(a,b){return checkText(JSON.parse(a),JSON.parse(b))})',{source:{canvas:{resolution:dpi}}});
        for(const [field,value] of Object.entries({diacXOffset:0,diacYOffset:0,lineWidth:1,
            markYDistFromBaseline:100,miterLimit:4,underlineOffset:0})){
            const wanted=structuredClone(template),got=structuredClone(template);
            const actual=got.textStyleRange[0].textStyle;
            wanted.textStyleRange[0].textStyle[field]={_unit:'pixelsUnit',_value:value};
            actual[field]={_unit:'pointsUnit',_value:value*72/dpi};
            compare(JSON.stringify(got),JSON.stringify(wanted));
            actual[field]._value+=.002;
            assert.throws(()=>compare(JSON.stringify(got),JSON.stringify(wanted)),new RegExp(field));
            delete actual[field];
            if(!actual.baseParentStyle?.[field])
                assert.throws(()=>compare(JSON.stringify(got),JSON.stringify(wanted)),new RegExp(field));
        }
        if(dpi===300)for(const [field,value] of Object.entries({lineWidth:1,miterLimit:4})){
            const wanted=structuredClone(template),got=structuredClone(template);
            for(const row of wanted.textStyleRange)Object.assign(row.textStyle,{stroke:false,[field]:{_unit:'pixelsUnit',_value:value}});
            for(const row of got.textStyleRange)Object.assign(row.textStyle,{stroke:false,[field]:{_unit:'pointsUnit',_value:value}});
            compare(JSON.stringify(got),JSON.stringify(wanted));
            for(const doc of [got,wanted])doc.textStyleRange[0].textStyle.stroke=true;
            assert.throws(()=>compare(JSON.stringify(got),JSON.stringify(wanted)),new RegExp(field));
        }
        for(const unit of ['pointsUnit','pixelsUnit'])for(const value of dimensions){
            const wanted=structuredClone(template),got=structuredClone(template);
            const px=Math.fround(unit==='pointsUnit'?value*dpi/72:value);
            for(const [index,field] of [[0,'size'],[1,'leading']]){
                wanted.textStyleRange[index].textStyle[field]={_unit:unit,_value:value};
                got.textStyleRange[index].textStyle[field]={_unit:'pointsUnit',_value:px*72/dpi};
            }
            const raw=JSON.stringify(wanted);
            assert.doesNotThrow(()=>compare(JSON.stringify(got),raw),[dpi,unit,value].join(' '));
            if(unit==='pixelsUnit'&&value===45.83333&&(dpi===150||dpi===350)){
                got.textStyleRange[0].textStyle.size._value=dpi===150?21.9999975585937:9.42857038225446;
                assert.doesNotThrow(()=>compare(JSON.stringify(got),raw));
            }
            for(const [index,field,offset] of [[0,'size',0],[1,'leading',15]]){
                const changed=structuredClone(got);
                changed.textStyleRange[index].textStyle[field]._value+=.001;
                assert.throws(()=>compare(JSON.stringify(changed),raw),new RegExp('at '+offset+' '+field));
            }
        }
    }
    for (const dpi of [72, 300]) {
        const model = JSON.parse(fs.readFileSync(path.join(__dirname, 'fixtures/list-v1-mixed', String(dpi), 'expected.json')));
        const expected = model.layer.text;
        function verify(actual, wanted = expected) {
            const context = {source: {canvas: {resolution: dpi}}};
            return vm.runInNewContext(encoder + near + check + ';checkText(' +
                JSON.stringify(actual) + ',' + JSON.stringify(wanted) + ')', context);
        }
        // A new render layer may omit the unused paragraph fallback. A
        // positive result must still depend on every explicit glyph's style.
        const scaled = structuredClone(expected);
        scaled.textKey = 'ABCD';
        scaled.kerningRange = [];
        scaled.textStyleRange = [{...scaled.textStyleRange[0], from:0, to:4}];
        scaled.paragraphStyleRange = [{...scaled.paragraphStyleRange[0], from:0, to:4}];
        const paragraph = scaled.paragraphStyleRange[0].paragraphStyle;
        paragraph.defaultStyle = {_obj:'textStyle', fontPostScriptName:'ArialMT',
            size:{_unit:'pointsUnit',_value:12},autoLeading:true};
        const rendered = structuredClone(scaled);
        delete rendered.paragraphStyleRange[0].paragraphStyle.defaultStyle;
        const compareScaled = vm.runInNewContext(encoder+near+check+
            ';(function(a,b){return checkText(JSON.parse(a),JSON.parse(b),null,null,true)})',
            {source:{canvas:{resolution:dpi}}});
        const checkScaled = (a,b) => compareScaled(JSON.stringify(a),JSON.stringify(b));
        assert.doesNotThrow(() => checkScaled(rendered,scaled));
        assert.throws(() => verify(rendered,scaled),/defaultStyle/);
        const newer = structuredClone(rendered);
        const noList = newer.paragraphStyleRange[0].paragraphStyle;
        noList.listTier=0;
        noList.listStyle={
            _obj:'listStyleDetails',
            bulletListStyleTag:{_enum:'bulletListStyleTag',_value:'listStylePredefinedTagNone'},
            listStylePredefinedTag:{_enum:'listStylePredefinedTag',_value:'listStylePredefinedTagNone'}
        };
        assert.doesNotThrow(() => checkScaled(newer,scaled));
        assert.doesNotThrow(() => verify(newer,rendered));
        for(const change of [
            p => p.listTier=1,
            p => p.listStyle.bulletListStyleTag._value='bullet',
            p => p.listStyle.listStylePredefinedTag._value='numbered',
            p => p.listStyle.extra=true,
            p => delete p.listStyle.bulletListStyleTag,
            p => delete p.listTier
        ]){
            const changed = structuredClone(newer);
            change(changed.paragraphStyleRange[0].paragraphStyle);
            assert.throws(() => checkScaled(changed,scaled),/listStyle|listTier/);
        }
        const split = structuredClone(scaled);
        const first = split.textStyleRange[0];
        first.to = 2;
        first.textStyle.size = {_unit:'pointsUnit',_value:Math.fround(11.11)};
        const second = structuredClone(first);
        second.from = 2;
        second.to = 5;
        second.textStyle.size._value = 9;
        split.textStyleRange.push(second);
        const segmented = structuredClone(split);
        delete segmented.paragraphStyleRange[0].paragraphStyle.defaultStyle;
        assert.doesNotThrow(() => checkScaled(segmented,split));
        delete segmented.textStyleRange[1].textStyle.baseParentStyle;
        assert.doesNotThrow(() => checkScaled(segmented,split));
        for(const field of ['size','fontAvailable','fontPostScriptName','baseParentStyle']){
            const sparse = structuredClone(split);
            delete sparse.textStyleRange[field==='baseParentStyle'?0:1].textStyle[field];
            const missing = structuredClone(sparse);
            delete missing.paragraphStyleRange[0].paragraphStyle.defaultStyle;
            assert.throws(() => checkScaled(missing,sparse),/defaultStyle/);
        }
        const hole = structuredClone(split);
        hole.textStyleRange[1].from = 3;
        assert.throws(() => checkScaled(segmented,hole),/defaultStyle/);
        segmented.textStyleRange[1].textStyle.size._value += .001;
        assert.throws(() => checkScaled(segmented,split),/at 2 size/);
        const wrong = structuredClone(rendered);
        wrong.textStyleRange[0].textStyle.size._value += .001;
        assert.throws(() => checkScaled(wrong,scaled),/at 0 size/);
        const actual = structuredClone(expected);
        function convert(style) {
            for (const key of ['size','leading']) {
                const dim = style[key];
                if (dim?._unit === 'pointsUnit')
                    style[key] = {_unit:'pixelsUnit',_value:Math.fround(dim._value * dpi / 72)};
            }
            if (style.baseParentStyle) convert(style.baseParentStyle);
        }
        for (const range of actual.textStyleRange) convert(range.textStyle);
        assert.equal(expected.textStyleRange[1].textStyle.size._value,23);
        assert.doesNotThrow(() => verify(actual));
        assert.doesNotThrow(() => verify(expected,actual));
        const altered = structuredClone(actual);
        altered.textStyleRange[1].textStyle.size._value += .001;
        assert.throws(() => verify(altered), /at 15 size actual=.*pixelsUnit.*expected=.*pointsUnit/);
        const manual = structuredClone(actual);
        manual.textStyleRange[1].textStyle.leading._value += 1;
        assert.throws(() => verify(manual), /at 15 leading actual=/);
        const absent = structuredClone(actual);
        delete absent.textStyleRange[0].textStyle.size;
        delete absent.textStyleRange[0].textStyle.baseParentStyle.size;
        assert.throws(() => verify(absent), /at 0 size actual=missing/);
        const unknown = structuredClone(actual);
        unknown.textStyleRange[0].textStyle.size._unit = 'percentUnit';
        assert.throws(() => verify(unknown,unknown), /at 0 size actual=.*percentUnit/);
        const sameUnit = structuredClone(expected);
        sameUnit.textStyleRange[0].textStyle.size._value += 1e-10;
        assert.throws(() => verify(sameUnit), /at 0 size/);
        if (dpi===300) {
            const stale=structuredClone(expected),next=structuredClone(expected);
            next.textStyleRange[0].textStyle.size={_unit:'pointsUnit',_value:11};
            stale.textStyleRange[0].textStyle.size={_unit:'pointsUnit',_value:10.9999987792969};
            assert.throws(()=>verify(stale,next),/at 0 size/);
            for (const [unit,value,readback] of [
                ['pointsUnit',47,46.9999987792969],
                ['pointsUnit',11.11,11.1100003051758],
                ['pixelsUnit',18.3,4.39199981689453]
            ]) {
                const wanted=structuredClone(expected),got=structuredClone(expected);
                wanted.textStyleRange[0].textStyle.size={_unit:unit,_value:value};
                const size=got.textStyleRange[0].textStyle.size={_unit:'pointsUnit',_value:readback};
                assert.doesNotThrow(()=>verify(got,wanted));
                for(const bad of [readback+1e-10,readback-0.001,value+1]){
                    size._value=bad;
                    assert.throws(()=>verify(got,wanted),/at 0 size/);
                }
            }
        }
        const fractional = structuredClone(expected);
        fractional.textStyleRange[0].textStyle.size={_unit:'pointsUnit',_value:11.3};
        const stored = structuredClone(fractional);
        const size = stored.textStyleRange[0].textStyle.size;
        for(const scale of [1,dpi/72]){
            size._unit=scale===1?'pointsUnit':'pixelsUnit';
            const exact=Math.fround(11.3*scale);
            for(const value of [exact,Number(exact.toPrecision(15))]){
                size._value=value;
                assert.doesNotThrow(()=>verify(stored,fractional));
            }
            const bits=new Uint32Array(new Float32Array([exact]).buffer)[0];
            for(const delta of [-1,1]){
                size._value=new Float32Array(new Uint32Array([bits+delta]).buffer)[0];
                assert.throws(()=>verify(stored,fractional),/at 0 size/);
            }
        }
        const ratioReadback = structuredClone(actual);
        const ratio = ratioReadback.paragraphStyleRange[1].paragraphStyle;
        assert.equal(ratio.autoLeadingPercentage,1.35);
        for (const observed of [Math.fround(1.35),1.35000002384186]) {
            ratio.autoLeadingPercentage = observed;
            assert.doesNotThrow(() => verify(ratioReadback));
        }
        const bits = new Uint32Array(new Float32Array([1.35]).buffer);
        for (const drift of [-1,1]) {
            ratio.autoLeadingPercentage = new Float32Array(new Uint32Array([bits[0]+drift]).buffer)[0];
            assert.throws(() => verify(ratioReadback), /at 27 autoLeadingPercentage actual=/);
        }
        for (const wrong of [1.350000024,1.36,'1.35']) {
            ratio.autoLeadingPercentage=wrong;
            assert.throws(() => verify(ratioReadback), /at 27 autoLeadingPercentage actual=/);
        }
        const nearDefault=structuredClone(actual);
        nearDefault.paragraphStyleRange[0].paragraphStyle.autoLeadingPercentage=1.200000001;
        assert.throws(() => verify(nearDefault), /at 0 autoLeadingPercentage actual=/);
        const wrongFont = structuredClone(actual);
        wrongFont.textStyleRange[0].textStyle.fontPostScriptName = 'UnexpectedFont';
        assert.throws(() => verify(wrongFont), /fontPostScriptName/);
    }
}

// A high-DPI boxed edge can be stored as a binary32. Other layout fields still use their original checks.
{
    const encoder = source.slice(source.indexOf('    function encode(v)'), source.indexOf('    function name(id)'));
    const single = source.slice(source.indexOf('    function nearestSingle('), source.indexOf('    function checkText('));
    const layout = source.slice(source.indexOf('    function layout('), source.indexOf('    function embeddedId('));
    const model = JSON.parse(fs.readFileSync(path.join(__dirname, 'fixtures/list-v1-mixed/300/expected.json')));
    const expected = model.layer.text;
    const actual = structuredClone(expected);
    const bottom = expected.textShape[0].bounds.bottom;
    const rounded = Math.fround(bottom);
    function verify(wanted = expected, measured) {
        return vm.runInNewContext(encoder + single + layout + ';checkSourceLayout(actual,wanted,measured)', {actual,wanted,measured});
    }
    const box=structuredClone(expected);
    box.textShape[0].bounds.right=1000;
    actual.textShape[0].bounds.right=1000.00006103516;
    assert.throws(()=>verify(box),/shape\.bounds\.right/);
    assert.throws(()=>verify(box,{right:1000}),/shape\.bounds\.right/);
    assert.doesNotThrow(()=>verify(box,{right:1000.00006103516}));
    actual.textShape[0].bounds.right=1000.00012207031;
    assert.throws(()=>verify(box,{right:1000.00012207031}),/shape\.bounds\.right/);
    actual.textShape[0].bounds.right=expected.textShape[0].bounds.right;
    assert.ok(Math.abs(rounded-bottom) > .00001);
    for (const allowed of [bottom, rounded, Number(rounded.toPrecision(15))]) {
        actual.textShape[0].bounds.bottom = allowed;
        assert.doesNotThrow(() => verify());
    }
    const bits = new Uint32Array(new Float32Array([bottom]).buffer)[0];
    for (const drift of [-1,1]) {
        actual.textShape[0].bounds.bottom = new Float32Array(new Uint32Array([bits+drift]).buffer)[0];
        assert.throws(() => verify(), /shape\.bounds\.bottom actual=\d.*expected=1666\.6666666666667/);
    }
    actual.textShape[0].bounds.bottom = {_unit:'pixelsUnit',_value:bottom};
    assert.throws(() => verify(), /shape\.bounds\.bottom actual=.*pixelsUnit/);
    actual.textShape[0].bounds.bottom = rounded;
    actual.textShape[0].orientation._value = 'vertical';
    assert.throws(() => verify(), /shape\.orientation\._value actual="vertical" expected="horizontal"/);
    actual.textShape[0].orientation._value = 'horizontal';
    const translated = structuredClone(expected);
    translated.textShape[0].transform.tx = bottom;
    actual.textShape[0].transform.tx = rounded;
    assert.throws(() => verify(translated), /shape\.transform\.tx actual=.*expected=/);
}

const saveSourcePdf = source.slice(source.indexOf('    function setSourceVisibility('), source.indexOf('    function axisScale(')) +
    source.slice(source.indexOf('    function visibleSourceIds('),source.indexOf('    function renderSource('));
for (const fault of ['', 'save', 'partial', 'rejected', 'restore', 'switched', 'selection']) {
    const calls=[], switches=new Map([[1,true],[2,false],[3,true],[4,true]]),copy={id:5,visible:true};
    const states=[[1,true,true,1,false,true],[2,false,false,1,true,false],[3,false,true,2,false,false],[4,true,true,1,true,true]];
    const work={id:20,activeLayer:copy,saveAs(){
        calls.push('save');
        assert.deepEqual([...switches.values()],[false,false,true,false]);
        if(fault==='save')throw Error('Save failed');
    }};
    const ctx={work,app:{activeDocument:fault==='switched'?{id:21}:work},DialogModes:{NO:0},s:k=>k,
        pdf:{},nativeTimes:{},PDFSaveOptions:class{},Extension:{LOWERCASE:'lowercase'},
        ActionReference:class{putProperty(_,k){this.key=k;}putIdentifier(k,id){this[k]=id;}},
        ActionList:class{ids=[];putReference(ref){this.ids.push(ref.layer);}},
        ActionDescriptor:class{putList(_,list){this.ids=list.ids;}},
        executeAction(k,d){
            calls.push(k);
            assert.deepEqual(d.ids,[1,4]);
            for(const id of d.ids){
                if(id===4&&((fault==='partial'&&k==='hide')||(fault==='restore'&&k==='show')))continue;
                switches.set(id,k==='show');
                if(fault==='rejected'&&k==='hide')throw Error('partial write');
            }
            if(fault==='selection')work.activeLayer={id:1};
        },
        executeActionGet(ref){
            assert.equal(ref.document,20);
            assert.equal(ref.key,'visible');
            return {getBoolean:()=>switches.get(ref.layer)};
        }};
    const api=vm.runInNewContext(saveSourcePdf+'({saveSourcePdf,visibleSourceIds})',ctx);
    const ids=api.visibleSourceIds(states);
    assert.deepEqual([...ids],[1,4]);
    const run=()=>api.saveSourcePdf(ids,copy);
    if(fault)assert.throws(run,({save:/Save failed/,partial:/隐藏/,rejected:/partial write/,restore:/恢复/,
        switched:/文档/,selection:/草稿/})[fault]);
    else run();
    assert.deepEqual(calls,fault==='switched'?[]:['partial','rejected','selection'].includes(fault)?
        ['hide','show']:['hide','save','show']);
    if(fault!=='restore')assert.deepEqual([...switches.values()],[true,false,true,true]);
}

function untagged(ctx) {
    ctx.doc.colorProfileType=ctx.ColorProfile.NONE;
    Object.defineProperty(ctx.doc,'colorProfileName',{get(){throw Error('1302: No such element');}});
}

function fixture({limit = 20, documentName = name + '.psd', undoRestores = true, width = 600,
    fileExists = true, fileReference = true, unsaved = false} = {}) {
    const doc = {id: 7, name: documentName, historyStates: [41, 42], activeHistoryState: {name: 'before'},
        get fullName() {
            if (unsaved) throw Object.assign(new Error('Unsaved'), {number: 8103});
            return {exists: fileExists, fsName: 'document.psd'};
        },
        saved: !unsaved, mode: 'rgb', bitsPerChannel: 8, colorProfileName: 'sRGB IEC61966-2.1', resolution: 72,
        width: {as: () => width}, height: {as: () => 400}};
    const ctx = {
        doc, sourceLayerState:()=>[], proof: false, inlinePdf: false, inPlaceFixture: name, proofUnknown: false, work: null, historyId: 42,
        request: {id: 'b'.repeat(32)},
        anchor: {visible:true, parent:{typename:'Document'}},
        source: {schema: 1, layer:{text:{}}, canvas: {width: 600, height: 400, resolution: 72, mode: 'RGB', depth: 8, profile: doc.colorProfileName}},
        app: {version: '24.0.1', documents: [doc], activeDocument: doc, preferences: {numberOfHistoryStates: limit}},
        historyAt: index => doc.historyStates[index - 1],
        historyIds: () => doc.historyStates.slice(),
        currentHistoryId: () => doc.historyStates.at(-1),
        proofStamp: () => JSON.stringify([doc.historyStates, vm.runInContext(documentFileStamp + 'documentFileStamp()', ctx)]),
        s: value => value,
        ActionReference: class {putIdentifier(type, id) { assert.equal(type, 'document'); assert.equal(id, doc.id); }},
        DescValueType: {ALIASTYPE: 'alias'},
        executeActionGet: () => ({hasKey: () => fileReference, getType: () => 'alias', getPath: () => ({fsName: 'document.psd'})}),
        DocumentMode: {RGB: 'rgb'}, BitsPerChannelType: {EIGHT: 8}, ColorProfile: {NONE:'untagged'},
        DialogModes: {NO: 0},
        ActionDescriptor: class {},
        renders: 0,
        groups: 0
    };
    ctx.grouped = (operation, title) => {
        ++ctx.groups;
        doc.activeHistoryState = {name: title};
        doc.historyStates.push(43);
        operation();
    };
    ctx.renderSource = inPlace => {
        ++ctx.renders;
        assert.equal(inPlace, true);
        assert.equal(ctx.work, doc);
        assert.deepEqual(ctx.app.documents, [doc]);
    };
    ctx.executeAction = action => {
        assert.equal(action, 'undoEvent');
        if (undoRestores) doc.historyStates.pop();
    };
    return vm.createContext(ctx);
}

const restored = fixture({width: 600.0000000000001});
const renderOwned = functions + 'renderInPlace(currentSourceStamp())';
{
    const ctx=fixture({documentName:'backup.psb'});
    ctx.inPlaceFixture=null;
    ctx.inlinePdf=true;
    ctx.doc.resolution=ctx.source.canvas.resolution=300;
    untagged(ctx);
    assert.equal(vm.runInContext(functions+'currentSourceStamp()',ctx),null);
    ctx.source.canvas.profile='None';
    assert.deepEqual([...vm.runInContext(renderOwned,ctx)],[41,42]);
    assert.equal(ctx.renders,1);
    const tagged=fixture();
    tagged.source.canvas.profile='None';
    assert.equal(vm.runInContext(functions+'currentSourceStamp()',tagged),null);
}
assert.deepEqual([...vm.runInContext(renderOwned, restored)], [41, 42]);
assert.equal(restored.renders, 1);
assert.equal(restored.work, null);
assert.equal(restored.proofUnknown, false);
for (const options of [{limit: 2}, {documentName: 'an open PSD'}, {width: 601}, {fileExists: false}]) {
    const rejected = fixture(options);
    assert.throws(() => vm.runInContext(renderOwned, rejected), /需要匹配的文字文档/);
    assert.equal(rejected.groups, 0);
    assert.equal(rejected.renders, 0);
}
const unknown = fixture({undoRestores: false});
assert.throws(() => vm.runInContext(renderOwned, unknown), /状态不一致/);
assert.equal(unknown.work, null);
assert.equal(unknown.groups, 1);
assert.equal(unknown.renders, 1);
assert.equal(unknown.proofUnknown, true);

const production = fixture({documentName: 'editable.psd'});
for (const [visible,parent,scale] of [[false,'Document',1],[true,'LayerSet',1],[true,'Document',1.28]]) {
    const isolated=fixture();
    isolated.anchor={visible,parent:{typename:parent}};
    isolated.source.layer.text.transform={xx:scale,yy:1,xy:0,yx:0};
    assert.equal(vm.runInContext(functions + 'currentSourceStamp()', isolated), null);
    assert.equal(isolated.groups,0);
}
for (const [visible,parent] of [[false,'LayerSet'],[true,'LayerSet'],[true,'Document']]) {
    const inline=fixture();
    inline.inlinePdf=true;
    inline.anchor={visible,parent:{typename:parent}};
    inline.source.layer.text.transform={xx:1.28,yy:.86,xy:0,yx:0};
    assert.deepEqual([...vm.runInContext(renderOwned,inline)], [41,42]);
    inline.source.layer.text.transform.xy=.1;
    assert.equal(vm.runInContext(functions+'currentSourceStamp()',inline),null);
}
for (const after of [[41,42,43],[41,42,44],[40,42,43],[41,42,44,43]]) {
    const inline=fixture();
    inline.inlinePdf=true;
    inline.executeAction=action=>{
        assert.equal(action, 'undoEvent');
        inline.doc.historyStates=after;
        inline.currentHistoryId=()=>42;
    };
    // Exercise the real stamp with only the document properties mocked.
    const stamp=source.slice(source.indexOf('    function proofStamp('),source.indexOf('    function grouped('));
    Object.assign(inline.doc,{layers:[],pathItems:[],activeLayer:{id:27}});
    Object.assign(inline,{metadata:()=>'',documents:()=>[7],item:()=>1,documentFileStamp:()=>null,sourceLayerState:()=>[],
        encode:JSON.stringify,ActionReference:class {putProperty(){} putEnumerated(){}},
        executeActionGet:()=>({getList:()=>({count:0})})});
    if(after.join() === '41,42,43')assert.deepEqual([...vm.runInContext(stamp+renderOwned,inline)],[41,42]);
    else {
        assert.throws(()=>vm.runInContext(stamp+renderOwned,inline),/状态不一致/);
        assert.equal(inline.proofUnknown,true);
    }
}
production.inPlaceFixture = undefined;
assert.deepEqual([...vm.runInContext(renderOwned, production)], [41, 42]);
for (const host of ['23.3.0','24.7.5','25.5.1','27.0.0']) {
    const other = fixture({documentName: 'editable.psd'});
    other.app.version = host;
    other.inPlaceFixture = undefined;
    assert.deepEqual([...vm.runInContext(renderOwned, other)], [41, 42]);
}
for (const options of [{limit: 2}, {fileExists: false}, {unsaved: true}]) {
    const fallback = fixture(options);
    fallback.inPlaceFixture = undefined;
    assert.equal(vm.runInContext(functions + 'currentSourceStamp()', fallback), null);
    assert.equal(fallback.groups, 0);
}
const untitled = fixture({documentName: name, unsaved: true, fileReference: false});
assert.deepEqual([...vm.runInContext(renderOwned, untitled)], [41, 42]);
assert.equal(untitled.doc.saved, false);
const withRedo = fixture();
withRedo.doc.historyStates.push(43);
assert.equal(vm.runInContext(functions + 'currentSourceStamp()', withRedo), null);
const sixteenBit = fixture();
sixteenBit.doc.bitsPerChannel = 16;
assert.equal(vm.runInContext(functions + 'currentSourceStamp()', sixteenBit), null);

const canUpdateOriginal = source.slice(source.indexOf('    function canUpdateOriginal('), source.indexOf('    function replace(factor)'));
const anchor = {id: 31, kind: 'smart', contentId: 'embedded-A'};
const layer = {id: 32, kind: 'smart', contentId: 'embedded-B'};
const group = layers => ({typename: 'LayerSet', layers});
function preservesLayer({layers = [anchor, group([layer])], schema = 1, proof = false, linked = false,
    version = '24.0.1', splitSources = null} = {}) {
    const records = [];
    const flatten = items => {
        for (const value of items) {
            if (value.typename === 'LayerSet') {
                records.push({section: 'layerSectionStart'});
                flatten(value.layers);
                records.push({section: 'layerSectionEnd'});
            } else records.push({...value, section: 'layerSectionContent'});
        }
    };
    flatten(layers);
    const ctx = {
        anchor, proof, splitSources, doc: {id: 7, get backgroundLayer() {throw Error('No background');}},
        app: {version}, source: {schema}, prepared: {kind: 'smart-object'},
        s: value => value, name: value => value, object: value => value,
        ActionReference: class {
            putProperty(_, key) {this.key=key;}
            putIdentifier() {}
            putIndex(_, index) {this.index=index;}
        },
        executeActionGet(ref) {
            if(ref.key==='numberOfLayers')return {getInteger:()=>records.length};
            const row=records[ref.index-1];
            return {getEnumerationValue:()=>row.section,
                getInteger:key=>key==='layerKind'?(row.kind==='smart'?5:1):row.id};
        },
        property: () => ({smartObject: {linked, placed: {_value: 'vectorData'}}}),
        embeddedId: value => {
            const owner=records.find(item=>item.id===value.id);
            if (!owner?.contentId) throw Error('unreadable content identity');
            return owner.contentId;
        }
    };
    return vm.runInNewContext(canUpdateOriginal + 'canUpdateOriginal()', ctx);
}
assert.equal(preservesLayer(), true);
assert.equal(preservesLayer({layers: [anchor, group([group([{...layer, contentId: anchor.contentId}])])]}), false);
assert.equal(preservesLayer({layers: [anchor, {...layer, contentId: ''}]}), false);
assert.equal(preservesLayer({layers: [layer]}), false);
assert.equal(preservesLayer({version: '25.0.0'}), true);
for (const options of [{linked: true}, {schema: 2}, {proof: true}, {splitSources: [{text:'first'}, {text:'second'}]}]) {
    assert.equal(preservesLayer(options), false);
}

const placedFrame = canUpdateOriginal.slice(canUpdateOriginal.indexOf('    function placeTextFrame('));
const expected = [28, 95, 757, 95, 757, 336, 28, 336];
const frame = [385, 479, 1115, 479, 1115, 720, 385, 720];
const transforms = [];
const adjustment = {
    more: {transform: frame, size: {width: 174.96, height: 57.84}}, expected,
    affineFrame: () => true, transformPdf: (...args) => transforms.push(args)
};
vm.runInNewContext(placedFrame + 'placeTextFrame(more, expected, 300)', adjustment);
assert.deepEqual(transforms, [[frame, expected, 100 * 729 / 730, 100]]);
adjustment.more.size.width = 174;
vm.runInNewContext(placedFrame + 'placeTextFrame(more, expected, 300)', adjustment);
assert.equal(transforms.length, 1);

const restorePlacement = source.slice(source.indexOf('    function restorePlacement('), source.indexOf('    function proofStep('));
function failedPlacement({title = 'Vector text object', history = [41, 42, 43], restoreSaved = true,
    restoreLayer = true, otherDocument = false} = {}) {
    const ctx = fixture();ctx.splitSources=null;
    const doc = ctx.doc;
    doc.historyStates = history.slice();
    doc.activeHistoryState = {name: title};
    doc.activeLayer = {id: 12};
    doc.saved = false;
    doc.channels = [1, 2, 3];
    if (otherDocument) ctx.app.activeDocument = {id: 8};
    Object.assign(ctx, {
        placementTitle: 'Vector text object', placementBaseline: {histories: [41,42], saved: true, channels: 3, selection: null},
        canvasSelection: () => null, updatedOriginal: false, splitSources: null, convert: null,
        encode: JSON.stringify, prepared: {before_xmp: 'baseline'}, metadata: () => 'baseline', undos: 0
    });
    ctx.request.target = {active_layer_id: 9};
    ctx.executeAction = action => {
        assert.equal(action, 'undoEvent');
        ++ctx.undos;
        doc.historyStates.pop();
        if (restoreSaved) doc.saved = true;
        if (restoreLayer) doc.activeLayer.id = 9;
    };
    return ctx;
}
const placed = failedPlacement();
vm.runInContext(restorePlacement + 'restorePlacement()', placed);
assert.equal(placed.undos, 1);
const changedGroup = failedPlacement();
Object.assign(changedGroup, {
    splitSources: [{text:'first'}, {text:'second'}], splitInventory: [9,12],
    layerInventory: () => [9,13], near: (left,right) => JSON.stringify(left) === JSON.stringify(right)
});
assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', changedGroup), /图层结构未恢复/);
const failedConversion = failedPlacement();
Object.assign(failedConversion, {
    convert: {history: 42, losses: []}, splitInventory: [9,12],
    layerInventory: () => [9], near: (left,right) => JSON.stringify(left) === JSON.stringify(right)
});
assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', failedConversion), /图层结构未恢复/);
assert.equal(changedGroup.undos,1);
const capped = failedPlacement({history: [42,43]});
capped.placementBaseline.fullHistory = true;
vm.runInContext(restorePlacement + 'restorePlacement()', capped);
assert.equal(capped.undos, 1);
const snapshotCapped = failedPlacement({history: [40,42,43]});
Object.assign(snapshotCapped.placementBaseline, {histories:[40,41,42], fullHistory:true, initialSnapshot:true});
vm.runInContext(restorePlacement + 'restorePlacement()', snapshotCapped);
assert.equal(snapshotCapped.undos, 1);
const lostSnapshot = failedPlacement({history: [41,42,43]});
Object.assign(lostSnapshot.placementBaseline, {histories:[40,41,42], fullHistory:true, initialSnapshot:true});
assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', lostSnapshot), /rollback state mismatch/);
const damagedContent = failedPlacement();
damagedContent.updatedOriginal = true;
damagedContent.prepared.before_render = 'expected';
damagedContent.placingPdf = true;
damagedContent.exportRender = suffix => {
    assert.equal(suffix, 'rollback');
    return 'restored';
};
damagedContent.renderFile = suffix => {
    assert.equal(suffix, 'before');
    return 'staged';
};
damagedContent.pdfBytes = file => file;
damagedContent.backendRenderHash = () => 'different';
assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', damagedContent), /rollback content mismatch/);
assert.equal(damagedContent.undos, 1);
for (const options of [{title: 'Another operation'}, {history: [41, 42, 44, 43]}, {otherDocument: true}]) {
    const foreign = failedPlacement(options);
    assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', foreign), /rollback target changed|Cannot identify/);
    assert.equal(foreign.undos, 0);
}
for (const options of [{restoreLayer: false}, {restoreSaved: false}, {history: [42, 43]}]) {
    const partial = failedPlacement(options);
    assert.throws(() => vm.runInContext(restorePlacement + 'restorePlacement()', partial), /rollback state mismatch/);
    assert.equal(partial.undos, 1);
}
console.log('In-place vector creation, full history, redo, typography and ownership checks passed.');

{
    const inline = source.slice(source.indexOf('    function openWorkerReceipt('), source.indexOf('    function finalMetadata('));
    const id = 'a'.repeat(32), nonce = 'b'.repeat(32), digest = 'c'.repeat(64), prior = 'd'.repeat(64);
    const root = '/reservation';
    const pdfPath = path.posix.join(root, 'text-object-' + id + '.pdf');
    const reply = path.posix.join(root, 'text-object-crop-response-' + id + '.txt');
    function exercise(kind, beforeRender = prior) {
        const files = new Map([[pdfPath, 'a'.repeat(180)]]);
        let now = 1000, marker, opens = 0, requests = 0;
        class File {
            constructor(location) {
                this.fsName = location;
                // ExtendScript keeps the PDF stat from the handle opened before
                // the atomic replacement. Receipt lookups must see new files.
                this.pdfStat = location === pdfPath ? {exists: files.has(location), length: files.get(location)?.length ?? 0} : null;
            }

            get name() { return path.posix.basename(this.fsName); }
            get exists() { return this.pdfStat?.exists ?? files.has(this.fsName); }
            get length() { return this.pdfStat?.length ?? files.get(this.fsName)?.length ?? 0; }
            open(mode) {
                if (mode === 'w') return true;
                if (this.fsName === reply) {
                    assert.ok(!this.openAttempted, 'retry with a fresh File');
                    this.openAttempted = true;
                    ++opens;
                    if (kind === 'busy' || (kind === 'transient' && opens <= 2)) return false;
                }
                return this.exists;
            }
            write(data) { files.set(this.fsName, data); }
            read() { return files.get(this.fsName); }
            close() {}

            rename(name) {
                const target = path.posix.join(path.posix.dirname(this.fsName), name);
                if (files.has(target)) return false;
                const raw = files.get(this.fsName);
                files.set(target, raw);
                files.delete(this.fsName);
                this.fsName = target;
                assert.equal(++requests, 1);
                marker = JSON.parse(raw);
                if (kind === 'timeout') return true;

                const fields = [id, nonce, '180', '240', digest, beforeRender || '-', '9'];
                if (kind === 'wrong-id') fields[0] = 'f'.repeat(32);
                if (kind === 'wrong-digest') fields[4] = 'not-a-digest';
                if (kind === 'wrong-old-digest') fields[5] = digest;
                if (kind === 'collision' || kind === 'failed') {
                    fields.splice(3, 4, kind);
                } else if (kind === 'missing-pdf') {
                    files.delete(pdfPath);
                } else {
                    files.set(pdfPath, 'b'.repeat(kind === 'wrong-size' ? 239 : 240));
                }
                if (kind === 'late') now += 5001;
                files.set(reply, kind === 'oversize' ? 'x'.repeat(513) : fields.join('|'));
                return true;
            }
        }
        const exportedPdf = new File(pdfPath);
        const context = {
            folder:root, request:{id,session:'ps',operation:'set_label',token:'t',native_hash_nonce:nonce},
            prepared:beforeRender?{before_render:beforeRender}:{}, source:{schema:1},
            pdf:exportedPdf, nativeTimes:{}, identityConflict:false, File,
            Date:class { getTime(){return now;} }, $:{sleep(ms){now+=ms;}},
            encode:JSON.stringify, proofStamp:()=>kind==='changed-during-crop'?'different':'before'
        };
        if (kind==='existing')files.set(reply,'original-evidence');
        const funcs=vm.runInNewContext(inline+';({cropReceipt,useStagedPdf})',context);
        const rendered={pdf_size:180,bounds:[1,2,10,20],finished_ms:1000,stamp:'before',
            retained_history:[1,2],font_fallbacks:[],export_ms:4,render_ms:8};
        return {run:()=>funcs.useStagedPdf(funcs.cropReceipt(rendered)),context,exportedPdf,files,marker:()=>marker};
    }
    assert.deepEqual(exercise('transient').run(),[1,2]);
    for (const before of [prior,null]){
        const fixture=exercise('ready',before);
        assert.deepEqual(fixture.run(),[1,2]);
        assert.deepEqual(fixture.marker(),{schema:1,id,session:'ps',operation:'set_label',token:'t',
            nonce,size:180,bounds:[1,2,10,20]});
        assert.notEqual(fixture.context.pdf,fixture.exportedPdf);
        assert.equal(fixture.context.pdf.fsName,fixture.exportedPdf.fsName);
        assert.equal(fixture.exportedPdf.length,180);
        assert.equal(fixture.context.pdf.length,240);
        assert.deepEqual(fixture.context.pdfBounds,[1,2,10,20]);
        assert.equal(fixture.context.nativeTimes.compact_ms,9);
    }
    for(const [kind,error,unknown] of [
        ['wrong-id',/不符/,true],['existing',/已经存在/,true],['collision',/不符/,true],
        ['wrong-digest',/无效/,false],['wrong-old-digest',/无效/,false],['wrong-size',/尺寸不符/,false],
        ['missing-pdf',/尺寸不符/,false],['late',/已失效/,false],['failed',/校验失败/,false],
        ['busy',/无法读取/,false],['oversize',/无法读取/,false],
        ['timeout',/有效期/,false],['changed-during-crop',/原文档/,false]
    ]){
        const fixture=exercise(kind);
        assert.throws(fixture.run,error,kind);
        assert.equal(fixture.context.identityConflict,unknown,kind);
        assert.equal(fixture.context.pdfBounds,undefined,kind);
        if(kind==='existing')assert.equal(fixture.files.get(reply),'original-evidence');
    }
}
