R"JSX((function(deadline){
    var s=stringIDToTypeID, clock=function(){return new Date().getTime();};
    var doc, active, ids, before, history, elapsed=0, attempted=false;
    var entered=clock(), started=entered;
    function prop(kind,name){
        var r=new ActionReference();
        r.putProperty(s('property'),s(name));
        r.putEnumerated(s(kind),s('ordinal'),s('targetEnum'));
        return executeActionGet(r);
    }
    function selection(){
        var list=prop('document','targetLayersIDs').getList(s('targetLayersIDs')), a=[];
        for(var i=0;i<list.count;i++)a.push(list.getReference(i).getIdentifier());
        return a.sort(function(a,b){return a-b;});
    }
    function identity(){
        return app.activeDocument.id===doc.id && doc.activeLayer.id===active && selection().join()===ids.join();
    }
    function reply(code){
        return [code,doc.id,active,ids.join(),elapsed,entered-deadline+500,started-entered,clock()-started-elapsed].join('|');
    }
    function snapshot(){
        var seen={}, structure=[prop('document','numberOfLayers').getInteger(s('numberOfLayers'))], fx=[], group=false;
        function row(id,selected,depth){
            if(depth>64)throw 'invalid';
            if(!selected && seen[id])return;
            var ref=new ActionReference();
            ref.putIdentifier(s('layer'),id);
            var v=executeActionGet(ref), locks=v.getObjectValue(s('layerLocking'));
            var parent=v.getInteger(s('parentLayerID')), index=v.getInteger(s('itemIndex'));
            var section=v.getEnumerationValue(s('layerSection'));
            if(id<=0 || v.getInteger(s('layerID'))!==id || index<1 || index>structure[0]+1 ||
                (section!==s('layerSectionContent') && section!==s('layerSectionStart')))throw 'invalid';
            if((v.hasKey(s('background')) && v.getBoolean(s('background'))) || locks.getBoolean(s('protectAll')) ||
                (selected && (locks.getBoolean(s('protectPosition')) || locks.getBoolean(s('protectComposite')) ||
                locks.getBoolean(s('protectTransparency')))))throw 'locked';
            structure.push(id,index,parent,section,v.getBoolean(s('visible')));
            if(selected){
                if(section===s('layerSectionStart'))group=true;
                fx.push(v.hasKey(s('layerEffects'))?v.getObjectValue(s('layerEffects')):null);
            }
            if(parent>0)row(parent,false,depth+1);
            seen[id]=true;
        }
        for(var j=0;j<ids.length;j++)row(ids[j],true,0);
        if(!identity())throw 'changed';
        return {structure:structure.join(),fx:fx,group:group};
    }
    function matches(state,original){
        if(state.structure!==before.structure || state.group)return false;
        for(var j=0;j<ids.length;j++){
            var v=state.fx[j], was=before.fx[j];
            if(original ? (was ? !v || !was.isEqual(v) : !!v) : !v)return false;
        }
        return true;
    }
    try{
        if(!app.documents.length || clock()>deadline)return 'expired';
        doc=app.activeDocument; active=doc.activeLayer.id; ids=selection();
        if(!ids.length)return 'invalid';
        var found=false;
        for(var i=0;i<ids.length;i++){
            if(ids[i]<=0 || (i && ids[i]===ids[i-1]))return 'invalid';
            if(ids[i]===active)found=true;
        }
        if(!found)return 'invalid';
        if(ids.length>128)return reply('legacy');
        try{before=snapshot();}
        catch(e){
            if(e==='locked')return reply('locked');
            return identity()?reply('legacy'):'changed';
        }
        // Group paste needs allowPasteFXOnLayerSet and a full descendant check.
        if(before.group)return reply('legacy');
        history=doc.activeHistoryState;
        var descriptor=new ActionDescriptor(), command=s('pasteEffects');
        if(clock()>deadline || !identity())return 'expired';
        started=clock();
        // Reading targetLayersIDs in identity() may itself stall the host.
        if(started>deadline)return 'expired';
        attempted=true;
        executeAction(command,descriptor,DialogModes.NO);
        elapsed=clock()-started;
        if(matches(snapshot(),false))return reply('verified');
    }catch(error){if(!attempted)return 'invalid';}
    // Only this synchronous, single history operation can be rolled back here.
    try{
        if(!identity())return 'unknown';
        if(doc.activeHistoryState!=history)doc.activeHistoryState=history;
        if(doc.activeHistoryState==history && matches(snapshot(),true))return reply('restored');
    }catch(ignored){}
    return 'unknown';
})(__DEADLINE__))JSX"
