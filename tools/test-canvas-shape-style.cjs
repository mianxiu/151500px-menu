const assert=require('node:assert/strict');
const {validateStyle,createToolStyle}=require('../uxp/offline-probe/src/shape-tool-style.js');
const createShapePaint=require('../uxp/offline-probe/src/shape-gradient.js');
const gradient={kind:'gradient',enabled:true,method:'perceptual',
  stops:[{location:0,rgb:[30,40,50],midpoint:40},{location:4096,rgb:[250,240,230],midpoint:50}],
  opacity_stops:[{location:0,opacity:80,midpoint:45},{location:4096,opacity:100,midpoint:50}],
  options:{style:'radial',angle:45,scale:100,align:true,dither:false,reverse:false,offset_x:0,offset_y:0,smoothness:4096}};
const pattern={kind:'pattern',enabled:true,name:'Leaves'};
const style={fill:[20,40,60],stroke:[88,95,102],width:7,dash:'dashed'};
const old={_obj:'currentToolOptions',geometryToolMode:{_enum:'geometryToolMode',_value:'shape'},makeShapeLayers:true,
  shapeStyle:{_obj:'shapeStyle',fillContents:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:107,grain:72,blue:84}},strokeStyle:{_obj:'strokeStyle',strokeEnabled:false,
    fillEnabled:true,strokeStyleMiterLimit:10,strokeStyleLineDashSet:[],strokeStyleLineWidth:{_unit:'pixelsUnit',_value:1}}}};
async function run(){
  for(const bad of [{fill:null,stroke:null},{width:0},{width:Infinity},{fill:[1,2,3,4]},
    {stroke:[1,2,-1]},{dash:'other'},{_target:[]}])assert.throws(()=>validateStyle({...style,...bad}));
  for(const shape of ['rectangle','ellipse','polygon','triangle','line','pen']){
    const tool=shape+'Tool';
    const shared=tool==='penTool'?'penTool':'rectangleTool';
    let options=old,sets=0,fail=false,switched=false,selects=0,preparedOwner=false;
    let vector=false;
    const doc={id:123,activeHistoryState:{id:33},activeLayers:[{id:5}]};
    const ps={app:{currentTool:{id:'moveTool'},activeDocument:doc},action:{async batchPlay(steps){
      const [d]=steps;
      assert.equal(d._options.dialogOptions,'dontDisplay');
      if(d._target[0]._property==='presetManager')return [{presetManager:[{_obj:'pattern',name:['Leaves']}]}];
      if(d._target[0]._property==='layerKind')return steps.map(step=>({layerKind:vector && step._target[1]._id===5?4:1}));
      if(d._obj==='selectNoLayers'){doc.activeLayers=[];return [{}];}
      if(d._obj==='select' && d._target[0]._ref==='layer'){
        assert.equal(d.makeVisible,false);
        assert.equal(d.selectionModifier?._value,doc.activeLayers.length?'addToSelection':undefined);
        doc.activeLayers.push({id:d._target[0]._id});return [{}];
      }
      if(d._obj==='get'){
        if(tool==='penTool')assert.equal(ps.app.currentTool.id,shared);
        return [{currentToolOptions:options}];
      }
      if(d._obj==='select'){selects++;ps.app.currentTool.id=d._target[0]._ref;return [{}];}
      assert.equal(d._obj,'set');assert.deepEqual(d._target,[{_ref:shared}]);
      assert.equal(ps.app.currentTool.id,preparedOwner?tool:shared);
      if(vector && d.to.shapeStyle)assert.equal(doc.activeLayers.length,0);
      sets++;options=JSON.parse(JSON.stringify(d.to));
      if(options.geometryToolMode._value==='path')return [{}];
      if(!options.shapeStyle)options.shapeStyle=JSON.parse(JSON.stringify(old.shapeStyle));
      if(shape==='line')options.shapeStyle.strokeStyle.strokeStyleLineDashSet=options.shapeStyle.strokeStyle.strokeStyleLineDashSet?.map(x=>x._value??x) || [];
      if(fail && options.shapeStyle.strokeStyle.strokeEnabled)options.shapeStyle.strokeStyle.strokeEnabled=false;
      if(switched)ps.app.currentTool.id='brushTool';
      return [{}];
    }}};
    const paint=createShapePaint(ps,'session',()=>{},()=>{}).toolPaint;
    const run=createToolStyle(ps,paint,[tool,'rectangleTool']);
    const target={session:'session',document_id:123,active_layer_id:5,layer_ids:[5]};
    const inspect=()=>run({id:'request',inspect_tool:true,target},tool,()=>{});
    const commit=(s,guard)=>run({style_source:'request',tool_style:validateStyle(s,paint),target},tool,guard);
    const apply=async(s,guard=()=>{})=>{await inspect();return commit(s,guard);};
    const prepare=()=>run({id:'request',inspect_tool:true,prepare_tool:true,target},tool,()=>{});
    const cancel=(id='request')=>run({style_source:id,cancel_tool:true,target},tool,()=>{});
    preparedOwner=true;
    const start=await prepare();
    assert.equal(start.prepared,true);
    assert.equal(ps.app.currentTool.id,tool);
    await assert.rejects(cancel('earlier'),/失效/);
    assert.equal((await cancel()).restored,true);
    assert.equal(ps.app.currentTool.id,'moveTool');
    await assert.rejects(cancel(),/失效/);
    await prepare();
    const initialSelects=selects;
    assert.equal((await commit(style,()=>{})).style_verified,true);
    assert.equal(selects,initialSelects,'no tool switching on pointer exit');
    assert.equal(ps.app.currentTool.id,tool);
    await prepare();
    ps.app.currentTool.id='moveTool';
    await assert.rejects(cancel(),/切换/);
    assert.equal(ps.app.currentTool.id,'moveTool');
    options={_obj:'currentToolOptions',geometryToolMode:{_enum:'geometryToolMode',_value:'path'}};
    const pathMode=structuredClone(options);
    await prepare();
    await cancel();
    assert.deepEqual(options,pathMode);
    assert.equal(ps.app.currentTool.id,'moveTool');
    await prepare();
    doc.activeHistoryState.id++;
    await assert.rejects(cancel(),/改变/);
    assert.equal(ps.app.currentTool.id,tool);
    ps.app.currentTool.id='moveTool';
    options=old;
    preparedOwner=false;sets=0;
    const first=await inspect();
    assert.equal(ps.app.currentTool.id,'moveTool');
    assert.deepEqual(first.tool_style,{fill:[107,72,84],stroke:null,width:1,dash:'solid'});
    // Photoshop 25.5.1 can report an enabled stroke at exactly 0 px.
    for(const strokeEnabled of [true,false]){
      options=structuredClone(old);
      const stroke=options.shapeStyle.strokeStyle;
      stroke.strokeEnabled=strokeEnabled;
      stroke.strokeStyleLineWidth._value=0;
      stroke.strokeStyleContent=structuredClone(old.shapeStyle.fillContents);
      const initial=structuredClone(stroke),before=sets;
      const zero=await inspect();
      assert.deepEqual(zero.tool_style,first.tool_style);
      assert.equal(ps.app.currentTool.id,'moveTool');
      await commit(zero.tool_style,()=>{});
      assert.equal(sets,before);
      await apply({...zero.tool_style,fill:[4,5,6]});
      assert.deepEqual(options.shapeStyle.strokeStyle,initial);
      assert.deepEqual((await inspect()).tool_style.fill,[4,5,6]);
      options.shapeStyle.strokeStyle.strokeStyleLineWidth._value=1;
      await assert.rejects(commit(style,()=>{}),/已改变/);
      options.shapeStyle.strokeStyle.strokeStyleLineWidth._value=0;
      await apply(style);
      assert.deepEqual((await inspect()).tool_style,style);
      ps.app.currentTool.id='moveTool';
    }
    sets=0;
    options=JSON.parse(JSON.stringify(old));
    options.shapeStyle.fillContents.color.red=200;
    await assert.rejects(commit(style,()=>{}),/已改变/);
    assert.equal(sets,0);
    assert.equal((await inspect()).tool_style.fill[0],200);
    await assert.rejects(apply({...style,fill:{...gradient,stops:[]}}),/stops/);
    await assert.rejects(apply({...style,stroke:{...pattern,name:'Missing'}}),/图案/);
    await assert.rejects(apply(style,()=>{throw Error('target changed');}),/target changed/);
    assert.equal(sets,0);
    await apply(style);
    assert.equal(ps.app.currentTool.id,tool);
    assert.deepEqual((await inspect()).tool_style,style);
    assert.equal(options.shapeStyle.strokeStyle.strokeStyleMiterLimit,10);
    assert.equal(options.shapeStyle.fillContents.color.grain,40);
    assert.deepEqual(options.shapeStyle.strokeStyle.strokeStyleLineDashSet.map(x=>x._value??x),[4,2]);
    await apply({...style,fill:null,dash:'solid'});
    assert.equal(options.shapeStyle.strokeStyle.fillEnabled,false);
    assert.deepEqual(options.shapeStyle.strokeStyle.strokeStyleLineDashSet,[]);
    await apply({...style,stroke:null});
    assert.equal(options.shapeStyle.strokeStyle.strokeEnabled,false);
    for(const [fill,stroke] of [[gradient,pattern],[pattern,gradient]]){
      await apply({...style,fill,stroke});
      assert.equal(options.shapeStyle.fillContents._obj,fill.kind+'Layer');
      assert.equal(options.shapeStyle.strokeStyle.strokeStyleContent._obj,stroke.kind+'Layer');
    }
    if(tool==='penTool'){
      options={_obj:'currentToolOptions',geometryToolMode:{_enum:'geometryToolMode',_value:'path'}};
      assert.equal((await inspect()).tool_style.fill[0],107);
      assert.equal(options.geometryToolMode._value,'path');
      assert.equal((await run({target},tool,()=>{})).shape_mode,true);
      assert.equal(options.geometryToolMode._value,'shape');
      assert.equal(ps.app.currentTool.id,'penTool');
    }
    if(tool==='penTool'){
      ps.app.currentTool.id='rectangleTool';
      options=structuredClone(old);
      options.shapeStyle.strokeStyle.strokeStyleContent={_obj:'unsupportedHiddenColor'};
      const empty={...target,active_layer_id:null,layer_ids:[]};
      doc.activeLayers=[];
      const preview=await run({id:'empty',inspect_tool:true,target:empty},tool,()=>{});
      assert.equal(preview.tool_style.stroke,null);
      assert.equal(ps.app.currentTool.id,'rectangleTool');
      const applied=await run({target:empty,style_source:'empty',tool_style:style},tool,()=>{});
      assert.equal(applied.style_verified,true);
      assert.equal(applied.selection_cleared,undefined);
      assert.deepEqual(doc.activeLayers,[]);
      doc.activeLayers=[{id:5}];
    }
    options=old;vector=true;
    const displayed=await inspect();
    await commit(displayed.tool_style,()=>{});
    assert.deepEqual(doc.activeLayers,[{id:5}]);
    await apply(style);
    assert.deepEqual(doc.activeLayers,[]);
    doc.activeLayers=[{id:5}];
    options=old;fail=true;
    await assert.rejects(apply(style),/回读/);assert.deepEqual(options,old);
    assert.deepEqual(doc.activeLayers,[{id:5}]);
    target.layer_ids=[3,5,7];
    doc.activeLayers=[{id:3},{id:7},{id:5}];
    await assert.rejects(apply(style),/回读/);
    assert.deepEqual(doc.activeLayers,[{id:3},{id:7},{id:5}]);
    target.layer_ids=[5];doc.activeLayers=[{id:5}];
    const beforeChange=sets;
    await assert.rejects(apply(style,verify=>{
      if(verify){doc.activeLayers=[{id:11}];verify();}
    }),err=>err.resultUnknown===true);
    assert.equal(sets,beforeChange);
    assert.deepEqual(doc.activeLayers,[{id:11}]);
    doc.activeLayers=[{id:5}];
    vector=false;
    switched=true;
    const before=sets;
    await assert.rejects(apply(style),err=>err.resultUnknown===true);
    assert.equal(sets,before+1);
  }
  console.log('Canvas shape defaults verified on six tool routes, including cancellation and rollback');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
