// Test the isolated JSX protocol without a Photoshop session.
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const assert = require("node:assert/strict");
const source = fs.readFileSync(path.join(__dirname, "text_flow.jsx"), "utf8");
let next = 1;
function group(parent) {
    const row = {id: next++, parent, typename: "LayerSet", layers: [], layerSets: [], artLayers: []};
    function collection(key, create) {
        row[key].add = () => {
            const item = create();
            row.layers.unshift(item);
            row[key].unshift(item);
            item.remove = () => {
                for (const arr of [row.layers, row[key]]) arr.splice(arr.indexOf(item), 1);
            };
            return item;
        };
    }
    collection("layerSets", () => group(row));
    collection("artLayers", () => ({id: next++, parent: row, textItem: {}}));
    return row;
}
const doc = Object.assign(group(), {name: "PX-Flow-qa", resolution: 72, mode: "rgb",
    activeHistoryState: {id: 1, name: "start"}});
doc.activeLayer = doc.artLayers.add();
let restore, failWrite = false;
const context = vm.createContext({
    app:{activeDocument:doc}, LayerKind:{TEXT:"text"}, DocumentMode:{RGB:"rgb"}, DialogModes:{NO:0},
    stringIDToTypeID:x=>x, UnitValue:v=>({as:()=>v}), SolidColor:function(){this.rgb={};},
    ActionReference:class{putIdentifier(k,id){this.id=id;} putProperty(){} putEnumerated(){}},
    ActionDescriptor:class{
        putReference(k,ref){this.id=ref.id;} putString(k, v){this.value=v;} putObject(k,t,v){this.value=v.value;}
    },
    executeActionGet:ref=>({getInteger:()=>doc.activeHistoryState.id, getString:()=>layerById(ref.id).source}),
    executeAction:(action,d)=>{
        if (action === "undoEvent") return restore();
        assert.equal(action,"set");
        if (failWrite) throw Error("source rejected");
        layerById(d.id).source=d.value;
    }, $:{global:{}}
});
function layerById(id, node=doc) {
    if (node.id===id) return node;
    for (const child of node.layers || []) {
        const found = layerById(id, child);
        if (found) return found;
    }
}
doc.suspendHistory = (name, script) => {
    const target = doc.activeLayer;
    const history = doc.activeHistoryState;
    const snapshots = [doc.layers,doc.layerSets,target.layers,target.layerSets].filter(Boolean).map(arr=>[arr,[...arr]]);
    restore = () => {
        for (const [arr,old] of snapshots) arr.splice(0,arr.length,...old);
        // Photoshop 25.5.1 does not rewind metadata on a surviving layer.
        doc.activeHistoryState=history;
        doc.activeLayer=target;
    };
    vm.runInContext(script, context);
    doc.activeHistoryState={id:history.id+1,name};
};
function invoke(action, data) {
    context.__TEXT_FLOW_REQUEST__ = {document:doc.id,name:doc.name,layer:doc.activeLayer.id,
        history:doc.activeHistoryState.id,action,id:"a".repeat(32),overflow:null,...data};
    return vm.runInContext(source,context);
}
const run = (value,x) => ({value,x,y:12,style:{font:"ArialMT",size:10,color:[21,22,23]}});
const before = {source:"qa-1",frames:[{start:0,end:2,runs:[run("A",5),run("V",12)]},{start:2,end:2,runs:[]}]};
const after = {source:"qa-2",frames:[{start:0,end:1,runs:[run("A",5)]},{start:1,end:2,runs:[run("V",80)]}]};
const id = invoke("place", before);
const previous = {...before, ids:invoke("inspect",before)};
assert.equal(invoke("read",{}),before.source);
const parent = doc.activeLayer;
assert.equal(parent.source,undefined);
assert.equal(parent.layerSets[1].source,before.source);
const update = opts => invoke("update",{previous,...after,...opts});
assert.throws(()=>update({previous:{...previous,ids:"stale"}}),/标识/);
assert.throws(()=>update({previous:{...previous,source:"bad"}}),/文字源/);
assert.throws(()=>update({history:1}),/历史/);
assert.throws(()=>update({overflow:1}),/溢出/);
const other = parent.layerSets[0].artLayers.add();
assert.throws(()=>update(),/文字框/);
other.remove();
const old = parent.layerSets[1].artLayers[0].textItem;
old.contents = "edited";
assert.throws(()=>update(),/读回/);
old.contents = "V";
assert.equal(doc.activeHistoryState.id,2);
failWrite=true;
assert.throws(()=>update(),/source rejected/);
assert.equal(invoke("inspect",before),previous.ids);
failWrite=false;
assert.equal(update(),id);
assert.equal(doc.activeLayer,parent);
assert.equal(doc.activeHistoryState.id,3);
assert.equal(invoke("read",{}),after.source);
assert.notEqual(invoke("inspect",after),previous.ids);
restore();
assert.equal(invoke("inspect",before),previous.ids);
assert.equal(doc.activeHistoryState.id,2);
// Legacy packets reside on the parent. An update must keep that packet
// untouched so that restoring the legacy frames also restores the old source.
const legacy = parent.layerSets[1];
legacy.name=legacy.name.replace(/ · 文字源$/, "");
parent.source=legacy.source;
delete legacy.source;
assert.equal(invoke("read",{}),before.source);
assert.equal(update(),id);
assert.equal(parent.source,before.source);
assert.equal(invoke("read",{}),after.source);
restore();
assert.equal(invoke("read",{}),before.source);
assert.equal(invoke("inspect",before),previous.ids);
console.log("PASS text flow JSX: linked frames, legacy XMP, stable group, stale targets, rollback, one undo");
