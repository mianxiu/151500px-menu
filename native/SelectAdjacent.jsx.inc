R"JSX((function(deadline,up,extend){
    var s=stringIDToTypeID, clock=function(){return new Date().getTime();};
    var entered=clock(),started=entered,elapsed=0,doc,source,before,collapsed=false,attempted=false;
    var layer=s('layer'),property=s('property'),layerID=s('layerID'),ordinal=s('ordinal'),target=s('targetEnum');
    function prop(kind,name){
        var r=new ActionReference();
        r.putProperty(property,s(name));
        r.putEnumerated(s(kind),ordinal,target);
        return executeActionGet(r);
    }
    function selection(){
        if(app.activeDocument.id!==doc.id)throw 'changed';
        var list=prop('document','targetLayersIDs').getList(s('targetLayersIDs')),ids=[],seen={};
        var active=prop('layer','layerID').getInteger(layerID);
        for(var i=0;i<list.count;i++){
            var id=list.getReference(i).getIdentifier();
            if(id<=0 || seen[id])throw 'invalid';
            ids.push(id);seen[id]=true;
        }
        if(!seen[active])throw 'invalid';
        return {active:active,ids:ids.sort(function(a,b){return a-b;}),seen:seen};
    }
    function same(a,b){return a.active===b.active && a.ids.join()===b.ids.join();}
    function reply(code,state){
        return [code,doc.id,state.active,state.ids.join(),elapsed,entered-deadline+500,started-entered,clock()-started-elapsed].join('|');
    }
    // Read just the IDs including group boundary records. No layer objects,
    // effects, previews or sibling lists need to be materialized.
    function order(state){
        var last=prop('document','numberOfLayers').getInteger(s('numberOfLayers')),first=1;
        if(last<0 || last>4096)throw 'unsupported';
        try{if(doc.backgroundLayer)first=0;}catch(noBackground){}
        var seen={},rows=[],i;
        for(i=first;i<=last;i++){
            var r=new ActionReference();
            r.putProperty(property,layerID);
            r.putIndex(layer,i);
            var id=executeActionGet(r).getInteger(layerID);
            if(id<=0 || seen[id])throw 'unsupported';
            seen[id]=true;rows.push(id);
        }
        for(i=0;i<state.ids.length;i++)if(!seen[state.ids[i]])throw 'unsupported';
        return rows.join();
    }
    function select(id,add){
        var q=new ActionDescriptor(),r=new ActionReference();
        if(id)r.putIdentifier(layer,id);
        else r.putEnumerated(layer,ordinal,s(up?'forwardEnum':'backwardEnum'));
        q.putReference(s('null'),r);
        q.putBoolean(s('makeVisible'),false);
        if(add)q.putEnumerated(s('selectionModifier'),s('selectionModifierType'),s('addToSelection'));
        executeAction(s('select'),q,DialogModes.NO);
    }
    try{
        if(!app.documents.length || clock()>deadline)return 'expired';
        doc=app.activeDocument;source=selection();
        try{before=order(source);}
        catch(e){return same(source,selection())?reply('legacy',source):'changed';}
        if(!same(source,selection()) || clock()>deadline)return 'expired';
        started=clock();attempted=true;
        if(!extend && source.ids.length>1){
            select(source.active,false);
            collapsed=true;
        }
        select(0,extend);
        elapsed=clock()-started;
        var after=selection();
        if(order(after)!==before)return 'unknown';
        if(extend){
            if(after.ids.length>source.ids.length+1)return 'unknown';
            for(var i=0;i<source.ids.length;i++)if(!after.seen[source.ids[i]])return 'unknown';
        }else if(after.ids.length!==1)return 'unknown';
        return reply('verified',after);
    }catch(error){
        if(!attempted)return 'invalid';
        try{
            var current=selection();
            if(order(current)!==before)return 'unknown';
            if(!same(current,source)){
                if(!collapsed || current.ids.length!==1 || current.active!==source.active)return 'unknown';
                var add=false;
                for(var j=0;j<source.ids.length;j++)if(source.ids[j]!==source.active){
                    select(source.ids[j],add);add=true;
                }
                select(source.active,true);
                if(!same(source,selection()) || order(source)!==before)return 'unknown';
            }
            return reply('restored',source);
        }catch(ignored){return 'unknown';}
    }
})(__DEADLINE__,__UP__,__EXTEND__))JSX"
