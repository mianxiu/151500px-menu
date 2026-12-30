# Invoked by the verified desktop runner in an empty Photoshop session.
param([Parameter(Mandatory)]$Photoshop, [ValidateRange(0,2147483647)][int]$PreserveDocumentId = 0)
# A second build can reuse the same version. Check the installed script
# digests against the backend bundle before creating any test document.
$ready = Invoke-RestMethod 'http://127.0.0.1:15151/api/status' -TimeoutSec 5
if ($ready.uxp.matches_builtin -ne $true -or $ready.uxp.error -or
    $ready.photoshop.uxp_ready -ne $true -or $ready.photoshop.uxp_version -ne $ready.uxp.version) {
    throw 'The active Photoshop UXP installation does not match the bundled scripts. Reload after updating UXP.'
}
$setupJsx = @'
if (app.documents.length !== (baseId ? 1 : 0) || (baseId && app.activeDocument.id !== baseId)) throw 'Unexpected document';
var doc = app.documents.add(UnitValue(1200,"px"), UnitValue(800,"px"), 72, "PSQA-Accept", NewDocumentMode.RGB, DocumentFill.WHITE);
function makeColoredLayer(name, r, g, b, x1, y1, x2, y2) {
    var lyr = doc.artLayers.add();
    lyr.name = name;
    var c = new SolidColor(); c.rgb.red = r; c.rgb.green = g; c.rgb.blue = b;
    doc.selection.select([[x1,y1],[x2,y1],[x2,y2],[x1,y2]]);
    doc.selection.fill(c);
    doc.selection.deselect();
    return lyr;
}
var l1 = makeColoredLayer("Layer_1", 80, 140, 220, 80, 80, 380, 380);
var l2 = makeColoredLayer("Layer_2", 90, 200, 130, 420, 80, 720, 380);
var l3 = makeColoredLayer("Layer_3", 230, 120, 90, 760, 80, 1060, 380);
doc.activeLayer = l3;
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
ds.putUnitDouble(charIDToTypeID("Opct"), charIDToTypeID("#Prc"), 65.0);
ds.putBoolean(charIDToTypeID("uglg"), true);
ds.putUnitDouble(charIDToTypeID("lagl"), charIDToTypeID("#Ang"), 120.0);
ds.putUnitDouble(charIDToTypeID("Dstn"), charIDToTypeID("#Pxl"), 12.0);
ds.putUnitDouble(charIDToTypeID("Ckmt"), charIDToTypeID("#Pxl"), 0.0);
ds.putUnitDouble(charIDToTypeID("blur"), charIDToTypeID("#Pxl"), 16.0);
fx.putObject(charIDToTypeID("DrSh"), charIDToTypeID("DrSh"), ds);
d.putObject(charIDToTypeID("T   "), charIDToTypeID("Lefx"), fx);
executeAction(charIDToTypeID("setd"), d, DialogModes.NO);

function layerId(lyr) {
    doc.activeLayer = lyr;
    var ref = new ActionReference();
    ref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("LyrI"));
    ref.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
    return executeActionGet(ref).getInteger(charIDToTypeID("LyrI"));
}
var id1 = layerId(l1), id2 = layerId(l2), id3 = layerId(l3);
doc.activeLayer = l3;
var dref = new ActionReference();
dref.putProperty(charIDToTypeID("Prpr"), charIDToTypeID("DocI"));
dref.putEnumerated(charIDToTypeID("Dcmn"), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
var docId = executeActionGet(dref).getInteger(charIDToTypeID("DocI"));
docId + "|" + id1 + "|" + id2 + "|" + id3;
'@

$info = $Photoshop.DoJavaScript("var baseId=$PreserveDocumentId;" + $setupJsx).Trim().Split('|')
if ($info.Count -ne 4 -or $info[0] -notmatch '^[1-9]\d*$') { throw 'Invalid basic fixture' }
[pscustomobject]@{
    doc=[int]$info[0]; source=[int]$info[3]; single=[int]$info[2]
    anchor=[int]$info[2]; above=[int]$info[3]; below=[int]$info[1]; layers=3
}
