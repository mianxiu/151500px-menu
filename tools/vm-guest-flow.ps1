# Called only from a verified PS-QA-22 run after closing the basic test document.
function Test-FlowEdit {
    if ($env:COMPUTERNAME -ne 'PS-QA-22' -or $env:USERNAME -ne 'PSQA' -or
        [Diagnostics.Process]::GetCurrentProcess().SessionId -ne 1 -or $com.Documents.Count -ne 0) {
        throw 'Expected the empty PSQA desktop'
    }
    $null = Wait-Idle
    $packet = Get-Content -LiteralPath "$PSScriptRoot\flow.json" -Raw -Encoding UTF8
    $template = (Get-Content -LiteralPath "$PSScriptRoot\text_flow.jsx" -Raw -Encoding UTF8).Trim().TrimEnd(';')
    $invoke = $template.Replace('__TEXT_FLOW_REQUEST__','args')
    $tag = [guid]::NewGuid().ToString('N')
    $change = [guid]::NewGuid().ToString('N')
    # All mutations take place in a fresh document. A rejected operation leaves
    # the target available for inspection and is never automatically retried.
    $code = @"
(function (test) {
    var s=stringIDToTypeID, name='PX-Flow-$tag';
    if(app.documents.length) throw Error("Expected empty workspace");
    var d=app.documents.add(UnitValue(480,'px'),UnitValue(200,'px'),72,name,NewDocumentMode.RGB,DocumentFill.WHITE);
    var docId=d.id;
    function state(index){
        var r=new ActionReference();
        if(index) r.putIndex(s('historyState'),index);
        else r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));
        return executeActionGet(r).getInteger(s('ID'));
    }
    function request(action, data, layer, history, id, previous) {
        if(app.documents.length!==1 || app.activeDocument.id!==docId) throw Error('Unexpected scratch document');
        var args={action:action,document:docId,name:name,layer:layer,history:history,id:id,
            source:data.source,frames:data.frames,overflow:data.overflow,previous:previous};
        return (
$invoke
        );
    }
    var a=test.before,b=test.after,first='$tag',second='$change';
    var outer=request('place',a,d.activeLayer.id,state(),first), h=state();
    a.ids=request('inspect',a,outer,h,first);
    if(request('update',b,outer,h,second,a)!==outer) throw Error('Changed parent ID');
    var next=state(), n=d.historyStates.length, changed=request('inspect',b,outer,next,second);
    if(changed===a.ids || n<2 || state(n)!==next || state(n-1)!==h) throw Error('Unverified linked-frame history');
    d.activeHistoryState=d.historyStates[n-2];
    if(state()!==h || request('inspect',a,outer,h,first)!==a.ids || d.layers.length!==2)
        throw Error('One undo did not restore the complete original group');
    d.close(SaveOptions.DONOTSAVECHANGES);
    return [docId,outer,h,next,a.ids,changed].join('|');
})($packet);
"@
    $proof = $com.DoJavaScript($code).Trim().Split('|')
    if ($proof.Count -ne 6 -or $com.Documents.Count -ne 0) { throw 'Missing flow proof or document still open' }
    $null = Wait-Idle
    return [ordered]@{document_id=$proof[0]; group_id=$proof[1]; restored_history=$proof[2]
        update_history=$proof[3]; before=$proof[4]; after=$proof[5]; undo_verified=$true}
}
