#pragma once

// Validated action publication before loading the individual host views.
static void send(const char* action,const Json& params=Json()) {
    if(stabilityInspection)return;
    if(std::string_view(action)=="gradient.map.open" && (!gradientMapMenuTarget() || !params.is_null()))return;
    for(int i:{9,10})if(std::string(action)==capsActions[i] && !capsEnabled(i))return;
    if((panelKind==0 || panelKind==1) && (std::string(action)=="moveToTop" || std::string(action)=="moveToBottom" ||
                       std::string(action)=="moveUp" || std::string(action)=="moveDown" || std::string(action)=="moveDocumentTop" || std::string(action)=="moveDocumentBottom"))return;
    for(int i=0;i<int(quickActions.size());++i)if(std::string_view(action)==quickActions[i] && !quickEnabled(i))return;
    for(const char* tool:shapeToolActions)if(std::string_view(action)==tool && !shapeToolsEnabled())return;
    if(layerAware && panelKind!=4) {
        int row=std::string(action).rfind("label.",0)==0?1:-1;
        for(int i=0;i<4;++i)if(std::string(action)==actions[i])row=i;
        if(row>=0 && !rowEnabled(row))return;
    }
    if (selfTest) {testedActions.emplace_back(action);if(!params.is_null())testedGradientOpen=params;return;}
    // The foreground menu grants its own backend permission to return focus
    // to PS when it hides. Do not loosen foreground restrictions globally.
    if (backendParent) AllowSetForegroundWindow(backendParent);
    Json event={{"type","action"},{"action",action},{"session",menuEpoch}};
    if(!params.is_null())event["params"]=params;
    std::cout<<event.dump()<<std::endl;
}
