// Isolated Photoshop prototype. The caller verifies the scratch document, history
// and session before each call. No menu command dispatches to this script.
(function (doc, request) {
    var s=stringIDToTypeID, anchor=doc.activeLayer, created=null, error=null;
    function check() {
        if (app.activeDocument.id!==request.document || doc.id!==request.document ||
            doc.name!==request.name || request.name.indexOf("PX-Flow-")!==0 ||
            doc.resolution!==72 || doc.mode!==DocumentMode.RGB || anchor.id!==request.layer)
            throw Error("串排测试目标已改变");
    }
    function property(key) {
        var r=new ActionReference();
        r.putProperty(s("property"),s(key));
        r.putIdentifier(s("layer"),doc.activeLayer.id);
        return executeActionGet(r);
    }
    function history() {
        var r=new ActionReference();
        r.putEnumerated(s("historyState"),s("ordinal"),s("targetEnum"));
        return executeActionGet(r).getInteger(s("ID"));
    }
    function read() {
        return property("XMPMetadataAsUTF8").getString(s("XMPMetadataAsUTF8"));
    }
    function style(item, run) {
        item.contents=run.value;
        item.font=run.style.font;
        item.size=UnitValue(run.style.size,"pt");
        var color=new SolidColor(), rgb=run.style.color;
        color.rgb.red=rgb[0];color.rgb.green=rgb[1];color.rgb.blue=rgb[2];
        item.color=color;
        item.position=[UnitValue(run.x,"px"),UnitValue(run.y,"px")];
        if (item.contents!==run.value || item.font!==run.style.font ||
            Math.abs(item.size.as("pt")-run.style.size)>.01 ||
            Math.abs(item.position[0].as("px")-run.x)>.02 || Math.abs(item.position[1].as("px")-run.y)>.02)
            throw Error("串排文字读回不一致");
    }
    function place() {
        created=doc.layerSets.add();
        created.name="串排文字";
        for (var i=0;i<request.frames.length;i++) {
            var data=request.frames[i], group=created.layerSets.add();
            group.name="框 "+(i+1)+" ["+data.start+", "+data.end+")";
            for (var j=0;j<data.runs.length;j++) {
                var layer=group.artLayers.add();
                layer.kind=LayerKind.TEXT;
                style(layer.textItem,data.runs[j]);
                if (layer.parent.id!==group.id) throw Error("串排文字框不一致");
            }
        }
        doc.activeLayer=created;
        var ref=new ActionReference(), to=new ActionDescriptor(), cmd=new ActionDescriptor();
        ref.putProperty(s("property"),s("XMPMetadataAsUTF8"));
        ref.putIdentifier(s("layer"),created.id);
        cmd.putReference(s("null"),ref);
        to.putString(s("XMPMetadataAsUTF8"),request.source);
        cmd.putObject(s("to"),s("layer"),to);
        executeAction(s("set"),cmd,DialogModes.NO);
        if (read()!==request.source) throw Error("串排文字源读回不一致");
    }
    check();
    if (history()!==request.history) throw Error("串排测试历史已改变");
    if (request.action==="read") return read();
    if (request.action==="measure") {
        if (doc.layers.length!==2 || anchor.kind!==LayerKind.TEXT || anchor.name!=="PX-Measure")
            throw Error("未找到隔离测量层");
        style(anchor.textItem,request.run);
        var bounds=property("textKey").getObjectValue(s("textKey")).getObjectValue(s("bounds"));
        return bounds.getUnitDoubleValue(s("right"))-bounds.getUnitDoubleValue(s("left"));
    }
    if (request.action!=="place" || request.overflow!==null || !request.frames.length ||
        !/^[a-f0-9]{32}$/.test(request.id)) throw Error("串排提交无效或存在溢出");
    var key="__flow_"+request.id, title="串排样张 "+request.id;
    if ($.global[key]) throw Error("串排样张已在生成");
    $.global[key]=function(){try { place(); } catch(e) { error=e; }};
    try {
        doc.suspendHistory(title,"$.global."+key+"()");
        if (error) throw error;
        if (doc.activeLayer.id!==created.id || doc.activeHistoryState.name!==title)
            throw Error("串排历史无法确认");
        return created.id;
    } catch (e) {
        if (app.activeDocument.id===request.document && doc.activeHistoryState.name===title)
            executeAction(s("undoEvent"),new ActionDescriptor(),DialogModes.NO);
        if (app.activeDocument.id!==request.document || history()!==request.history ||
            doc.activeLayer.id!==request.layer) throw Error("串排恢复待核对");
        throw e;
    } finally { delete $.global[key]; }
})(app.activeDocument, __TEXT_FLOW_REQUEST__);
