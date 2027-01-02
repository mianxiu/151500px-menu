#pragma once

// Caps input, hit testing, and release dispatch.
static void openGradientMapMenu() {
    if(stabilityInspection || gradientLaunching || !gradientMapMenuTarget())return;
    gradientLaunching=true;
    send("gradient.map.open");
}
static bool gradientStyleTarget() {
    return gradientInvitation=="style" && layerKind>=2 && layerKind<=7 && layerKind!=6 &&
        holdMode && panelKind==2 && layerAware && layerCount==1 && !layerLocked && !layerBackground &&
        !holdFinished && !gradientLaunching && !shapeEditor.dirty && !stabilityInspection && canExecute();
}
static void openGradientStyle() {
    if(!gradientStyleTarget())return;
    gradientLaunching=true;pinned=true;
    send("gradient.effect.open");
}
static bool quickDividerAt(int i,POINT point) {
    return (i!=0 && i!=3 && point.x<quickRows[i].left+scale) ||
        (i!=collapseQuickIndex && i!=6 && (i!=2 || panelKind==2) && point.x>=quickRows[i].right-scale);
}
static int holdActionAt(POINT point) {
    if(menuToolsVisible() || globalSettings.visible || clipboardChoice.active)return -1;
    if (shapeEyedropActive || !holdMode || !pieReady || holdFinished || pieAnimating || (!canExecute() && !shapeEditor.ready())) return -1;
    if(PointerSeam::transient(point))return -1;
    float dx=point.x-pieCenter.x,dy=point.y-pieCenter.y;
    float ox=static_cast<float>(point.x-holdOrigin.x),oy=static_cast<float>(point.y-holdOrigin.y);
    // Edge clamping may put the invocation point on top of a swatch. Protect
    // an untouched press, but don't leave an invisible hole after a gesture.
    if (ox*ox+oy*oy>=12*12*scale*scale) holdMoved=true;
    if (dx*dx+dy*dy<12*12*scale*scale || (!pinned && !holdMoved)) return -1;
    RECT bounds{};GetWindowRect(window,&bounds);
    if (!PtInRect(&bounds,point)) return -1;
    if(shapeToolsEnabled() && !shapeExclusiveEditor()){
        for(int i=0;i<int(shapeToolRows.size());++i)if(PtInRect(&shapeToolRows[i],point))
            return shapeToolHit(i,point)?shapeToolFirst+i:-1;
    }
    if(panelKind==1 && canExecute() && PtInRect(&newTextToolRow,point))return 103;
    if((panelKind==1 || panelKind==2) && canExecute() && PtInRect(&tableToolRow,point))return tableToolAction;
    if(panelKind==1 && canExecute() && PtInRect(&dimensionToolRow,point))return dimensionToolAction;
    if((panelKind==1 || panelKind==2) && canExecute() && PtInRect(&arrangeToolRow,point))return arrangeToolAction;
    if(toolEnabled(1) && PtInRect(&toolRow,point))return 71;
    if(gradientStyleTarget() && PtInRect(&gradientStyleRow,point))return gradientStyleToolAction;
    if(!gradientLaunching && gradientMapMenuTarget() && PtInRect(&gradientMapToolRow,point))return gradientMapToolAction;
    for(int i=showHeldShortcuts()?0:capsBottomCount();i<int(capsRows.size());++i)if(capsEnabled(i) && PtInRect(&capsRows[i],point)){
        if(capsDividerAt(i,point))return -1;
        return 40+i;
    }
    if(canExecute() && !shapeEditor.dirty && PtInRect(&gradientPasteBounds,point))return 101;
    if(shapeEditor.ready() && shapeEditor.hit(point))return 100;
    for(int i=0;i<int(quickRows.size());++i)if(quickEnabled(i) && PtInRect(&quickRows[i],point)) {
        if(quickDividerAt(i,point))return -1;
        return 32+i;
    }
    for (int i=0;i<labelCount;++i) if (!pieAnimating && rowVisible(1) && rowEnabled(1) && PtInRect(&labelRows[i],point)) return 4+i;
    if (panelKind==4 && recentReady && !pieAnimating) for (size_t i=0;i<recentRows.size();++i)
        if(shownPresets[i].available && PtInRect(&recentRows[i],point))return recentActionBase+static_cast<int>(i);
    for (int i=0;i<4;++i) if (rowVisible(i) && rowEnabled(i) && PtInRect(&holdRows[i],point)) {
        if(i==2 && point.x>=holdRows[2].right-scale || i==3 && (point.x<holdRows[3].left+scale || panelKind==2 && capsReady && layerAware && point.x>=holdRows[3].right-scale))return -1;
        return i==1?-1:i;
    }
    // Only visible cards/swatches commit. Blank radial sectors are neutral.
    return -1;
}
static void setHoldMode(bool enabled) {
    capsTrigger=false;
    gradientMapMenuEpoch=0;
    globalSettings.visible=globalSettings.pending=globalSettings.saved=false;
    gradientInvitation.clear();gradientStyleRow=gradientStyleGroup={};
    gradientOffered=gradientLaunching=gradientOfferFailed=false;
    busyMenuWake=enabled && taskBusy && supportsBusyWake();
    holdMode=enabled;holdFinished=false;pinned=false;holdMoved=false;resetMenu();focusSearch=false;
    if(ImGui::GetCurrentContext())ImGui::ClearActiveID();
    pieStarted=0;pieAnimating=enabled;
    stopShapeEyedrop();
    shapeMenuSurface.clear();
    ringAngleReady=false;shapeReturning=false;hoverReturnConfirmed=false;shapeHoverReady=false;shapeHoverBounds={};shapePanelOpen=shapeAutoExpanded=false;shapeModeBounds={};shapeModeRows={};
    shapeHoverEntry=shapeHoverMode=shapePressedEntry=-1;
    clipboardChoice={};
    shapeExpansion={};
    gradientPasteBounds={};
    shapeDirectHoverSince=0;
    shownPresets=recentPresets;
    // The compositor retains the last presented surface while hidden. Never
    // expose that old, fully expanded pie before the new zero-alpha frame.
    setOpacity(enabled || busyFeedback?0.f:1.f);
    if (enabled) GetCursorPos(&holdOrigin);
    updateCapsMenuKeys();
}
static void applyMenuOpenFlags(WPARAM wp,LPARAM lp) {
    pieAnchorX=static_cast<int>((wp>>40)&0xffff)-1;shapePanelRight=(wp&(1ull<<56))!=0;
    shapeDirectGradient=(wp&(1ull<<57))!=0;
    panelKind=(wp&32)?4:static_cast<int>(wp&3);inputFocused=(wp&4)!=0;
    layerAware=(wp&64)!=0;layerMask=(wp>>8)&15;layerKind=(wp>>12)&15;
    layerBackground=(wp&(1u<<16))!=0;layerCount=(wp>>17)&255;emptyCanvasSelection=(wp&(1ull<<27))!=0;
    layerLocked=(wp&(1u<<25))!=0;layerCrossParents=(wp&(1u<<26))!=0;
    textSourceLayer=(wp&(1ull<<58))!=0;
    tableSourceLayer=textSourceLayer && (wp&(1ull<<60))!=0;
    quickMask=static_cast<unsigned>((wp>>32)&255);
    contextMode=(wp&8)!=0;menuEpoch=lp;setHoldMode((wp&16)!=0);
    capsTrigger=(wp&(1ull<<61))!=0;
    if(wp&(1ull<<59)){
        clipboardChoice.waiting=true;
        shapeEditor.prepare(Json{{"available",false}});
        updateCapsMenuKeys();
    }
}
static void finishHold(POINT point,bool requireHighlight=false,const POINT* currentOverride=nullptr) {
    if (!holdMode || holdFinished || pinned) return;
    if(gradientLaunching || (gradientOffered && !shapeAutoExpanded && gradientInvitation!="style")){pinned=true;return;}
    int chosen=holdActionAt(point);
    const int frozenHit=chosen;
    if (requireHighlight && chosen!=renderedHit) chosen=-1;
    POINT current=point;int currentHit=-1;
    if (requireHighlight) {
        bool sampled=currentOverride!=nullptr;
        if (sampled) current=*currentOverride;
        else sampled=GetCursorPos(&current)!=0;
        if (sampled) currentHit=holdActionAt(current);
        // A late position may veto a frozen release, never select a new item.
        // Moving out while the release travels through IPC cancels immediately.
        if (!sampled || currentHit!=chosen) chosen=-1;
    }
    if (requireHighlight && !selfTest) std::cout<<Json({{"type","selection"},{"session",menuEpoch},
        {"cursor",{point.x,point.y}},{"frozen_hit",frozenHit},{"current_cursor",{current.x,current.y}},
        {"current_hit",currentHit},{"highlight",renderedHit},{"chosen",chosen}}).dump()<<std::endl;
    if(shapeEyedropActive){stopShapeEyedrop();chosen=-1;}
    if(chosen==103){pinned=true;pieReady=false;menuTools.open("new-text");return;}
    if(chosen==tableToolAction){pinned=true;pieReady=false;menuTools.open("table");return;}
    if(chosen==dimensionToolAction){pinned=true;pieReady=false;menuTools.open("dimension");return;}
    if(chosen==arrangeToolAction){pinned=true;pieReady=false;menuTools.open("arrange");return;}
    if(chosen==71){pinned=true;pieReady=false;menuTools.open("typeset");return;}
    if(chosen==gradientStyleToolAction){openGradientStyle();return;}
    if(chosen==gradientMapToolAction){pinned=true;openGradientMapMenu();return;}
    if(chosen==100){commitShapeDraft();holdFinished=true;pieReady=false;setOpacity(0.f);return;}
    holdFinished=true;pieReady=false;
    setOpacity(0.f);
    if(chosen==101)send("gradient.pasteLayers");
    else if(chosen>=shapeToolFirst && chosen<shapeToolFirst+int(shapeToolActions.size()))send(shapeToolActions[chosen-shapeToolFirst]);
    else if(chosen>=40 && chosen<40+int(capsRows.size()))send(capsActions[chosen-40]);
    else if (chosen>=32 && chosen<32+int(quickActions.size()))send(quickActions[chosen-32]);
    else if (chosen>=recentActionBase) send((std::string("document.recent.")+shownPresets.at(chosen-recentActionBase).id).c_str());
    else if (chosen>=4) send((std::string("label.")+labelColors[chosen-4].id).c_str());
    else send(chosen<0?"hide":rowAction(chosen));
}
