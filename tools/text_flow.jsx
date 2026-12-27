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
    function property(key,layer) {
        var r=new ActionReference();
        r.putProperty(s("property"),s(key));
        r.putIdentifier(s("layer"),(layer || doc.activeLayer).id);
        return executeActionGet(r);
    }
    function history() {
        var r=new ActionReference();
        r.putEnumerated(s("historyState"),s("ordinal"),s("targetEnum"));
        return executeActionGet(r).getInteger(s("ID"));
    }
    // Layer XMP edits on a surviving group are not reverted by Photoshop
    // history. Store the packet on a newly built frame, never overwrite the
    // surviving group's XMP. A legacy unmarked frame uses the group's packet.
    var sourceMark=" · 文字源";
    function sourceLayer(parent) {
        var n=parent.layerSets && parent.layerSets.length;
        if (n) {
            var first=parent.layerSets[n-1], name=first.name;
            if (name.slice(-sourceMark.length)===sourceMark) return first;
        }
        return parent;
    }
    function read() {
        return property("XMPMetadataAsUTF8",sourceLayer(doc.activeLayer)).getString(s("XMPMetadataAsUTF8"));
    }
    function style(item, run) {
        item.contents=run.value;
        item.font=run.style.font;
        item.size=UnitValue(run.style.size,"pt");
        var color=new SolidColor(), rgb=run.style.color;
        color.rgb.red=rgb[0];color.rgb.green=rgb[1];color.rgb.blue=rgb[2];
        item.color=color;
        item.position=[UnitValue(run.x,"px"),UnitValue(run.y,"px")];
        verifyRun(item,run);
    }
    function verifyRun(item,run) {
        var rgb=item.color.rgb, expected=run.style.color;
        if (item.contents!==run.value || item.font!==run.style.font ||
            Math.abs(rgb.red-expected[0])>1 || Math.abs(rgb.green-expected[1])>1 || Math.abs(rgb.blue-expected[2])>1 ||
            Math.abs(item.size.as("pt")-run.style.size)>.01 ||
            Math.abs(item.position[0].as("px")-run.x)>.02 || Math.abs(item.position[1].as("px")-run.y)>.02)
            throw Error("串排文字读回不一致");
    }
    function frameName(i,data) {
        return "框 "+(i+1)+" ["+data.start+", "+data.end+")";
    }
    // Only allow replacement of a known prototype in its own scratch document.
    // Photoshop inserts newly created children at the front of each collection.
    function inspect(parent,expected) {
        if (parent.typename!=="LayerSet" || parent.name!=="串排文字" ||
            !expected || !expected.source || read()!==expected.source ||
            !expected.frames || !expected.frames.length || parent.layers.length!==expected.frames.length ||
            parent.layerSets.length!==expected.frames.length) throw Error("原串排组或文字源已改变");
        var ids=[parent.id];
        for (var i=0;i<expected.frames.length;i++) {
            var data=expected.frames[i],group=parent.layerSets[expected.frames.length-1-i];
            var suffix=i===0 && sourceLayer(parent).id!==parent.id ? sourceMark : "";
            if (group.name!==frameName(i,data)+suffix || group.parent.id!==parent.id ||
                group.layers.length!==data.runs.length || group.artLayers.length!==data.runs.length)
                throw Error("原串排文字框已改变");
            ids.push(group.id);
            for (var j=0;j<data.runs.length;j++) {
                var layer=group.artLayers[data.runs.length-1-j];
                if (layer.kind!==LayerKind.TEXT || layer.parent.id!==group.id)
                    throw Error("原串排图层已改变");
                verifyRun(layer.textItem,data.runs[j]);
                ids.push(layer.id);
            }
        }
        return ids.join(",");
    }
    function verifyPrevious() {
        if (doc.activeLayer.id!==anchor.id || inspect(anchor,request.previous)!==request.previous.ids)
            throw Error("原串排图层标识已改变");
    }
    function place() {
        var old=[];
        if (request.action==="update") {
            verifyPrevious();
            created=anchor;
            for (var k=0;k<created.layerSets.length;k++) old.push(created.layerSets[k]);
        } else {
            created=doc.layerSets.add();
            created.name="串排文字";
        }
        for (var i=0;i<request.frames.length;i++) {
            var data=request.frames[i], group=created.layerSets.add();
            group.name=frameName(i,data)+(i===0 ? sourceMark : "");
            for (var j=0;j<data.runs.length;j++) {
                var layer=group.artLayers.add();
                layer.kind=LayerKind.TEXT;
                style(layer.textItem,data.runs[j]);
                if (layer.parent.id!==group.id) throw Error("串排文字框不一致");
            }
        }
        for (var n=0;n<old.length;n++) old[n].remove();
        doc.activeLayer=created;
        var ref=new ActionReference(), to=new ActionDescriptor(), cmd=new ActionDescriptor();
        ref.putProperty(s("property"),s("XMPMetadataAsUTF8"));
        var storage=sourceLayer(created);
        if (storage.id===created.id) throw Error("缺少新建的串排文字源框");
        ref.putIdentifier(s("layer"),storage.id);
        cmd.putReference(s("null"),ref);
        to.putString(s("XMPMetadataAsUTF8"),request.source);
        cmd.putObject(s("to"),s("layer"),to);
        executeAction(s("set"),cmd,DialogModes.NO);
        doc.activeLayer=created;
        if (read()!==request.source) throw Error("串排文字源读回不一致");
        if (request.action==="update") inspect(created,request);
    }
    check();
    if (history()!==request.history) throw Error("串排测试历史已改变");
    if (request.action==="read") return read();
    if (request.action==="inspect") return inspect(anchor,request);
    if (request.action==="measure") {
        if (doc.layers.length!==2 || anchor.kind!==LayerKind.TEXT || anchor.name!=="PX-Measure")
            throw Error("未找到隔离测量层");
        style(anchor.textItem,request.run);
        var bounds=property("textKey").getObjectValue(s("textKey")).getObjectValue(s("bounds"));
        return bounds.getUnitDoubleValue(s("right"))-bounds.getUnitDoubleValue(s("left"));
    }
    if ((request.action!=="place" && request.action!=="update") || request.overflow!==null ||
        !request.frames || !request.frames.length || request.frames.length>64 || !request.source ||
        !/^[a-f0-9]{32}$/.test(request.id)) throw Error("串排提交无效或存在溢出");
    if (request.action==="update") verifyPrevious();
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
        if (request.action==="update") verifyPrevious();
        throw e;
    } finally { delete $.global[key]; }
})(app.activeDocument, __TEXT_FLOW_REQUEST__);
