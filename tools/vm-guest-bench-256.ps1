# Loaded only by the guarded guest benchmark after verifying the live session.
param([Parameter(Mandatory)]$Photoshop)
$scriptText = @'
(function(){
if (app.documents.length !== 0) throw 'Unexpected document';
function makeRectShape(name, x, y, w, h, r, g, b) {
    var d = new ActionDescriptor();
    var ref = new ActionReference();
    ref.putClass(stringIDToTypeID("contentLayer"));
    d.putReference(charIDToTypeID("null"), ref);
    var desc = new ActionDescriptor();
    var col = new ActionDescriptor();
    var rgb = new ActionDescriptor();
    rgb.putDouble(charIDToTypeID("Rd  "), r);
    rgb.putDouble(charIDToTypeID("Grn "), g);
    rgb.putDouble(charIDToTypeID("Bl  "), b);
    col.putObject(charIDToTypeID("Clr "), charIDToTypeID("RGBC"), rgb);
    desc.putObject(charIDToTypeID("Type"), stringIDToTypeID("solidColorLayer"), col);
    var rect = new ActionDescriptor();
    rect.putUnitDouble(charIDToTypeID("Top "), charIDToTypeID("#Pxl"), y);
    rect.putUnitDouble(charIDToTypeID("Left"), charIDToTypeID("#Pxl"), x);
    rect.putUnitDouble(charIDToTypeID("Btom"), charIDToTypeID("#Pxl"), y + h);
    rect.putUnitDouble(charIDToTypeID("Rght"), charIDToTypeID("#Pxl"), x + w);
    desc.putObject(charIDToTypeID("Shp "), charIDToTypeID("Rctn"), rect);
    d.putObject(charIDToTypeID("Usng"), stringIDToTypeID("contentLayer"), desc);
    executeAction(charIDToTypeID("Mk  "), d, DialogModes.NO);
    app.activeDocument.activeLayer.name = name;
}
function getLayerId() {
    var ref = new ActionReference();
    ref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("LyrI"));
    ref.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
    return executeActionGet(ref).getInteger(charIDToTypeID("LyrI"));
}
function applyDropShadow() {
    var d = new ActionDescriptor();
    var r = new ActionReference();
    r.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("Lefx"));
    r.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
    d.putReference(charIDToTypeID("null"), r);
    var fx = new ActionDescriptor();
    fx.putUnitDouble(charIDToTypeID("Scl "), charIDToTypeID("#Prc"), 100.0);
    var ds = new ActionDescriptor();
    ds.putBoolean(charIDToTypeID("enab"), true);
    ds.putBoolean(stringIDToTypeID("present"), true);
    ds.putBoolean(stringIDToTypeID("showInDialog"), true);
    ds.putEnumerated(charIDToTypeID("Md  "), charIDToTypeID("BlnM"), charIDToTypeID("Mltp"));
    var sc = new ActionDescriptor();
    sc.putDouble(charIDToTypeID("Rd  "), 0); sc.putDouble(charIDToTypeID("Grn "), 0); sc.putDouble(charIDToTypeID("Bl  "), 0);
    ds.putObject(charIDToTypeID("Clr "), charIDToTypeID("RGBC"), sc);
    ds.putUnitDouble(charIDToTypeID("Opct"), charIDToTypeID("#Prc"), 60.0);
    ds.putBoolean(charIDToTypeID("uglg"), true);
    ds.putUnitDouble(charIDToTypeID("lagl"), charIDToTypeID("#Ang"), 120.0);
    ds.putUnitDouble(charIDToTypeID("Dstn"), charIDToTypeID("#Pxl"), 10.0);
    ds.putUnitDouble(charIDToTypeID("Ckmt"), charIDToTypeID("#Pxl"), 0.0);
    ds.putUnitDouble(charIDToTypeID("blur"), charIDToTypeID("#Pxl"), 14.0);
    fx.putObject(charIDToTypeID("DrSh"), charIDToTypeID("DrSh"), ds);
    d.putObject(charIDToTypeID("T   "), charIDToTypeID("Lefx"), fx);
    executeAction(charIDToTypeID("setd"), d, DialogModes.NO);
}
var doc = app.documents.add(UnitValue(1600,"px"), UnitValue(1000,"px"), 72, "Synthetic-256", NewDocumentMode.RGB, DocumentFill.WHITE);
var allIds = [];
var idx = 0;
for (var g = 0; g < 8; g++) {
    var grp = doc.layerSets.add();
    grp.name = "Group_" + g;
    doc.activeLayer = grp;
    for (var k = 0; k < 32; k++) {
        var col = idx % 16;
        var row = Math.floor(idx / 16);
        makeRectShape("S_" + g + "_" + k, 40 + col * 92, 40 + row * 56, 76, 44, (g * 31) % 240, (k * 7 + 40) % 240, (idx * 3 + 80) % 240);
        allIds.push(getLayerId());
        idx++;
    }
}
// Source styled layer: last layer created (Group_7 / S_7_31)
applyDropShadow();
var srcId = allIds[allIds.length - 1];
// Same-group 3 targets in Group_7: S_7_20, S_7_21, S_7_22
var sameIds = [allIds[7*32 + 20], allIds[7*32 + 21], allIds[7*32 + 22]];
// Cross-group 3 targets across Group_1, Group_3, Group_5
var crossIds = [allIds[1*32 + 10], allIds[3*32 + 10], allIds[5*32 + 10]];
// Select anchor in Group_7: S_7_15 (has neighbor above S_7_16 and below S_7_14)
var anchorId = allIds[7*32 + 15];
var aboveId  = allIds[7*32 + 16];
var belowId  = allIds[7*32 + 14];

if (allIds.length !== 256 || doc.layerSets.length !== 8) throw 'Invalid 256 shape fixture';
return [doc.id,srcId,sameIds.join(','),crossIds.join(','),anchorId,aboveId,belowId,allIds[7*32+8]].join('|');
})();
'@
$info = $Photoshop.DoJavaScript($scriptText).Trim().Split('|')
if ($info.Count -ne 8 -or $info[0] -notmatch '^[1-9]\d*$') { throw 'Missing fixture metadata' }
[pscustomobject]@{
    doc=[int]$info[0]; source=[int]$info[1]; same=[int[]]$info[2].Split(',')
    cross=[int[]]$info[3].Split(','); anchor=[int]$info[4]; above=[int]$info[5]
    below=[int]$info[6]; single=[int]$info[7]; layers=256
}
