#pragma once

// Incoming desktop/backend events and their host state updates.
static std::string shortcut(const std::string& raw) {
    std::string result;size_t start=0;
    while (start<raw.size()) {
        size_t end=raw.find('+',start); std::string word=raw.substr(start,end==std::string::npos?end:end-start);
        if (word=="capslock") word="CapsLock";
        else if (word=="ctrl") word="Ctrl";
        else if (word=="shift") word="Shift";
        else if (word=="alt") word="Alt";
        else if (!word.empty()) word[0]=static_cast<char>(toupper(static_cast<unsigned char>(word[0])));
        if (!result.empty()) result+=" + "; result+=word;
        if (end==std::string::npos) break;start=end+1;
    }
    return result;
}
static void acceptGradientWindowEvent(const Json& event,const std::string& type) {
    if(gradientPanel.mapMode() && type!="gradient.state")return;
    if(type=="gradient.offer" || type=="gradient.loading"){
        if(!gradientOwner.alive() || !gradientOwner.usable() || !IsWindowVisible(gradientAnchor)){
            DestroyWindow(window);return;
        }
        const auto epoch=event.at("epoch").get<LPARAM>();
        if(type=="gradient.offer" && !SendMessageW(gradientAnchor,WM_APP+36,0,epoch))return;
        if(type=="gradient.loading" && gradientLoadingEpoch==epoch && IsWindowVisible(window)){
            SetWindowLongPtrW(window,GWLP_HWNDPARENT,0);
            gradientAwaitingPointer=false;return;
        }
        gradientLoadingEpoch=epoch;
        gradientAwaitingPointer=type=="gradient.offer";
        if(gradientAwaitingPointer){
            gradientPanel.setInvitation(event);
            gradientPanel.offeredPaint=event.value("paint",Json());
            if(gradientPanel.offeredPaint.is_object() && !gradientPanel.offeredPaint.contains("opacity_stops"))
                gradientPanel.offeredPaint["opacity_stops"]=Json::array();
            gradientPanel.refreshBar=true;
        }else{
            // A loading message without a visible matching invitation must
            // never expose a swatch from an older menu.
            gradientPanel.offeredPaint=nullptr;
            gradientPanel.offeredStyle=nullptr;
        }
        // The invitation belongs to Caps until the pointer enters it.
        SetWindowLongPtrW(window,GWLP_HWNDPARENT,gradientAwaitingPointer?reinterpret_cast<LONG_PTR>(gradientAnchor):0);
        const auto nextTheme=event.value("theme",uiTheme),nextFont=event.value("font",uiFontSize);
        if(knownTheme(nextTheme))uiTheme=nextTheme;
        if(nextFont=="small" || nextFont=="medium" || nextFont=="large")uiFontSize=nextFont;
        theme();
        HWND workspace=gradientOwner.hwnd;
        const HWND active=GetForegroundWindow();
        if(gradientOwner.foreground(active) && GradientNavigation::windowClass(active,L"OWL.DocumentWindow"))workspace=active;
        const auto dpi=UINT(std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(workspace)));
        const auto frame=gradientOfferFrame(workspace,dpi);
        if(!SetWindowPos(window,HWND_TOP,frame.left,frame.top,frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE) ||
           !updateGradientDockRegion(false) || !SetTimer(window,gradientOwnerTimer,80,nullptr)){
            DestroyWindow(window);return;
        }
        ShowWindow(window,SW_SHOWNOACTIVATE);
        POINT cursor{};GetCursorPos(&cursor);
        gradientPointerWasOutside=WindowFromPoint(cursor)!=window;
    }else if(type=="gradient.open"){
        const bool map=event.value("map_mode",false);
        const auto mapOpenFailed=[](const char* stage){
            std::cerr<<"Gradient Map open rejected: "<<stage<<'\n';
            DestroyWindow(window);
        };
        if(map && (gradientPanel.ready() || !gradientOwner.hwnd || !IsWindowEnabled(gradientOwner.hwnd) ||
                !GradientMapDraft::generation(event) || !event.contains("draft") || !GradientMapDraft::valid(event.at("draft")) ||
                (event.contains("base") && !GradientMapDraft::valid(event.at("base"))))){
            mapOpenFailed("owner, generation or draft");return;
        }
        if(gradientOwner.hwnd){
            const HWND foreground=GetForegroundWindow();
            if(!gradientOwner.alive() || !gradientOwner.usable() ||
                (foreground!=gradientAnchor && !(map?gradientOwner.mapForeground(foreground,window):gradientOwner.foreground(foreground))) ||
               !SetTimer(window,gradientOwnerTimer,80,nullptr)){
                if(map)mapOpenFailed("workspace foreground or timer");
                else DestroyWindow(window);
                return;
            }
        }
        gradientPanel.open(event);
        gradientCanvasDegraded=false;
        gradientFocusRecovery={};
        if(gradientOwner.hwnd && !SetPropW(window,GradientNavigation::ownerProperty,gradientOwner.hwnd)){
            if(map)mapOpenFailed("owner property");
            else failGradientOverlay("画布输入保护未能启动");
            return;
        }
        const auto tint=event.value("layer_tint",std::string());
        if(tint.size()==7 && tint[0]=='#' && std::all_of(tint.begin()+1,tint.end(),[](unsigned char c){return std::isxdigit(c);})){
            const auto rgb=std::stoul(tint.substr(1),nullptr,16);
            gradientLayerColor=RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255);
        }
        gradientCanvas.vector=event.value("vector",false);
        gradientCanvas.legacyPreview=event.value("legacy_preview",false);
        const auto nextTheme=event.value("theme",uiTheme),nextFont=event.value("font",uiFontSize);
        if(knownTheme(nextTheme))uiTheme=nextTheme;
        if(nextFont=="small" || nextFont=="medium" || nextFont=="large")uiFontSize=nextFont;
        theme();
        if(map){
            if(!gradientPanel.ready() || !prepareGradientMapDock(gradientOwner.hwnd)){
                mapOpenFailed("dock layout");return;
            }
            ShowWindow(window,SW_SHOWNOACTIVATE);
            // The loading placeholder is already visible. Publish this exact
            // editor generation only after native Map setup has completed.
            const auto generation=reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(gradientPanel.mapGeneration));
            if(!IsWindowVisible(window) || !SetPropW(window,gradientMapReadyProperty,generation))
                mapOpenFailed("ready property");
            return;
        }
        if(!gradientLoadingEpoch && !updateGradientDockRegion(true)){failGradientOverlay("渐变叠加窗口无法显示");return;}
        ShowWindow(window,SW_SHOWNOACTIVATE);
        startGradientOverlay();
    }else if(type=="gradient.css.clipboard"){
        const HWND front=GetForegroundWindow();
        DWORD process=0;
        const HWND clipboardOwner=GetWindowThreadProcessId(window,&process) && process==GetCurrentProcessId()?window:nullptr;
        gradientPanel.receiveCssClipboard(event,front==window || gradientOwner.foreground(front) ||
            (front && GetAncestor(front,GA_ROOTOWNER)==window),clipboardOwner);
    }else if(type=="gradient.clipboard"){
        gradientPanel.clipboard=event.at("paint");
        gradientPanel.clipboardPending=false;
        gradientPanel.message=event.value("message","");
    }else if(type=="gradient.state"){
        if(!gradientPanel.acceptsState(event))return;
        const bool dismissed=gradientPanel.dismissRequested;
        gradientPanel.receive(event);
        gradientCanPauseRotation=event.value("pause_rotation",false) && gradientPanel.phase=="preview";
        if(event.value("live_view",false) && gradientPanel.phase=="preview")
            SetPropW(window,GradientNavigation::liveProperty,gradientOwner.hwnd);
        else {
            RemovePropW(window,GradientNavigation::liveProperty);
            RemovePropW(window,GradientNavigation::rotationHold);
            RemovePropW(window,GradientNavigation::rotationReady);
        }
        if(!gradientPanel.editable())gradientLayerTint.hide();
        if(gradientPanel.phase=="error")gradientRefreshAt=gradientNavigationUntil=gradientViewRetryUntil=0;
        if(gradientPanel.phase=="closed" || gradientPanel.phase=="closing")DestroyWindow(window);
        else if(dismissed && gradientPanel.phase=="error" && !IsWindowVisible(window)){
            ShowWindow(window,SW_SHOWNOACTIVATE);
        }
    }else if(type=="gradient.layer"){
        gradientLayerVerifiedUntil=event.at("verified")==true?GetTickCount64()+850:0;
        if(!gradientLayerVerifiedUntil)gradientLayerTint.hide();
    }else if(type=="gradient.focus" && gradientPanel.overlay){
        gradientFocusing=event.at("active").get<bool>();
        // F supersedes the outstanding navigation read on the service side.
        if(gradientFocusing && gradientPanel.viewWaiting){
            ++gradientViewSerial;
            gradientPanel.viewWaiting=gradientPassiveView=false;
        }
        invalidateGradientView();
        if(gradientFocusing)gradientFitInterrupted=false;
        // The focus transaction has already finished. No need to simulate
        // a new pan and block the timeline until two more owner ticks.
        if(!gradientFocusing && gradientPanel.editable() && !gradientOwner.hidden &&
           gradientOwner.alive() && gradientOwner.usable() && gradientOwner.foreground(GetForegroundWindow()) &&
           !gradientGestureHeld() && !gradientPanel.viewWaiting){
            gradientNavigationUntil=0;
            GradientCanvasPanel::View fitted;
            if(!gradientFitInterrupted && event.contains("view") && gradientCanvas.view.current() &&
               fitted.bind(event.at("view"),gradientOwner.hwnd) && fitted.image==gradientCanvas.view.image &&
               EqualRect(&fitted.clip,&gradientCanvas.view.clip)){
                gradientCanvas.updateView(fitted);
                gradientGeometryCheck=gradientViewDirty=false;
                gradientRefreshAt=0;
                frameDirty=true;
            }else requestGradientView(true);
        }
    }else if(type=="gradient.navigation"){
        GradientCanvasPanel::View next;
        if(gradientPanel.phase=="preview" && gradientPanel.overlay && !gradientViewDirty &&
           !gradientPanel.viewWaiting && gradientCanvas.view.current() && next.bind(event.at("view"),gradientOwner.hwnd))
        {
            gradientCanvas.updateView(next);
            const auto rotate=event.value("rotate_ready",0u);
            if(rotate && reinterpret_cast<ULONG_PTR>(GetPropW(window,GradientNavigation::rotationHold))==rotate)
                SetPropW(window,GradientNavigation::rotationReady,reinterpret_cast<HANDLE>(ULONG_PTR(rotate)));
            else RemovePropW(window,GradientNavigation::rotationReady);
        }
    }else if(type=="gradient.view" && event.at("serial")==gradientViewSerial){
        gradientPanel.viewWaiting=false;
        const bool passive=std::exchange(gradientPassiveView,false);
        if(event.value("tracking",false)){
            const auto ready=event.value("native_rotate_ready",0u);
            if(ready && ready==gradientPausedRotation && gradientPanel.phase=="editing" &&
               !gradientPanel.terminal && gradientPanel.overlay && !gradientOwner.hidden &&
               !GetPropW(window,GradientNavigation::liveProperty) &&
               GetPropW(window,GradientNavigation::rotationPause)==reinterpret_cast<HANDLE>(ULONG_PTR(ready)) &&
               gradientOwner.foreground(GetForegroundWindow()) && gradientCanvas.view.current())
                SetPropW(window,GradientNavigation::nativeRotation,reinterpret_cast<HANDLE>(ULONG_PTR(ready)));
            return;
        }
        if(gradientOwner.hidden || gradientPanel.terminal || (gradientRefreshAt && !gradientPanel.overlay))return;
        if(event.value("tool_changed",false)){cancelGradientEditor();return;}
        const auto& view=event.at("view");
        const auto now=GetTickCount64();
        const bool retry=view.is_null() && event.value("retry",false) && now<gradientViewRetryUntil;
        GradientCanvasPanel::View updated;
        if(!view.is_null() && updated.bind(view,gradientOwner.hwnd) &&
            gradientCanvas.create(window,gradientPanel)){
            gradientCanvas.updateView(updated);
            const bool entering=!gradientPanel.overlay;
            const auto& clip=updated.clip;
            const UINT dpi=std::lround(updated.dpi*96);
            const auto work=gradientWorkArea(clip);
            auto next=GradientPanel::dockBounds(clip,dpi,work,!gradientPanel.overlayStack.empty());
            RECT current{};GetWindowRect(window,&current);
            if(gradientDockMoved)positionGradientDock(next,{current.left,current.top},work);
            if(next.top<work.top || next.right>work.right || next.bottom>work.bottom){
                failGradientOverlay("画布空间不足，请扩大 Photoshop 工作区后重新打开渐变");return;
            }
            gradientLoadingEpoch=0;
            if(!EqualRect(&current,&next)){
                const bool resize=current.right-current.left!=next.right-next.left || current.bottom-current.top!=next.bottom-next.top;
                if(resize){
                    gradientFramePresented=false;setOpacity(0.f);
                    if(!updateGradientDockRegion(true)){failGradientOverlay("画布叠加窗口无法显示");return;}
                }
                if(!SetWindowPos(window,HWND_TOP,next.left,next.top,next.right-next.left,next.bottom-next.top,
                    SWP_NOACTIVATE|(entering?0:SWP_NOZORDER)|(resize?0:SWP_NOSIZE))){
                    failGradientOverlay("画布叠加窗口无法显示");return;
                }
            }
            gradientPanel.overlay=true;
            gradientCanvasDegraded=false;
            if(!SetPropW(window,GradientNavigation::imageProperty,updated.image)){
                cancelGradientEditor();return;
            }
            gradientGeometryCheck=gradientViewDirty=false;
            gradientPanel.message="空格平移，Z 缩放，R 旋转视图，Esc 退出";
        }else if(passive && !gradientViewDirty && gradientCanvas.view.current()){
            // A foreground refresh can race a transient Photoshop focus
            // change. The checked geometry remains sufficient to draw.
            gradientPanel.message="空格平移，Z 缩放，R 旋转视图，Esc 退出";
        }else{
            if(gradientPanel.overlay){
                gradientViewDirty=true;
                gradientCanvas.hide();
            }
            if(retry){
                gradientRefreshAt=now+250;
                gradientPanel.message="等待 Photoshop 更新画布位置";
            }else if(gradientPanel.overlay){
                gradientRefreshAt=0;
                gradientCanvasDegraded=true;
                gradientViewDirty=false;
                gradientPanel.message="画布控制柄暂不可用，可直接在下方编辑渐变";
            }else{
                // Fall back to bottom panel-only editing anchored to Photoshop's
                // main window instead of aborting the whole gradient editor.
                RECT ownerBounds{},current{};
                const bool haveOwner=gradientOwner.hwnd && GetWindowRect(gradientOwner.hwnd,&ownerBounds) &&
                    GetWindowRect(window,&current);
                bool dockedFallback=false;
                if(haveOwner){
                    const UINT dpi=std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(gradientOwner.hwnd));
                    const auto work=gradientWorkArea(ownerBounds);
                    auto next=GradientPanel::dockBounds(ownerBounds,dpi,work,!gradientPanel.overlayStack.empty());
                    if(gradientDockMoved)positionGradientDock(next,{current.left,current.top},work);
                    if(next.left>=work.left && next.top>=work.top && next.right<=work.right && next.bottom<=work.bottom){
                        gradientLoadingEpoch=0;
                        gradientCanvasDegraded=true;
                        gradientViewDirty=false;
                        gradientGeometryCheck=false;
                        gradientDockRegion=-1;
                        const bool resize=current.right-current.left!=next.right-next.left || current.bottom-current.top!=next.bottom-next.top;
                        if(resize){gradientFramePresented=false;setOpacity(0.f);}
                        if(updateGradientDockRegion(false) &&
                            SetWindowPos(window,HWND_TOP,next.left,next.top,next.right-next.left,next.bottom-next.top,
                                SWP_NOACTIVATE|(resize?0:SWP_NOSIZE))){
                            gradientPanel.overlay=true;
                            gradientCanvas.hide();
                            gradientPanel.message="画布控制柄暂不可用，可直接在下方编辑渐变";
                            dockedFallback=true;
                        }
                    }
                }
                if(!dockedFallback){
                    failGradientOverlay(event.value("message",std::string("当前画布窗口无法安全对齐")));
                }
            }
        }
    }
}

static bool routeSharedMapPipe(const Json& event,const std::string& type);

static void accept(const Json& event) {
    std::string type=event.value("type","");
    if(routeSharedMapPipe(event,type))return;
    if(type=="canvas.shape.style"){canvasShape.receive(event);return;}
    if(type=="pattern.thumbnails"){
        if(menuEpoch==event.value("epoch",LPARAM(-1)) && patternThumbnails::request==event.value("request",-1))
            patternThumbnails::load(event.at("tiles"));
        return;
    }
    if(type=="menu.settings.result"){
        if(globalSettings.pending && menuEpoch==event.value("epoch",LPARAM(-1))){
            globalSettings.pending=false;globalSettings.saved=event.value("ok",false);
            if(globalSettings.saved)shapeDirectGradient=globalSettings.draft.at("gradient_direct_overlay").get<bool>();
            else globalSettings.error=event.value("message","设置保存失败");
        }
        return;
    }
    if(type=="gradient.offer.shared"){
        if(!gradientWindow)sharedGradientOffer.queueOffer(event);
        return;
    }
    if(gradientWindow){acceptGradientWindowEvent(event,type);return;}
    if(type=="gradient.open.failed"){
        if(event.value("epoch",LPARAM(0))==menuEpoch){
            if(shapeDirectGradient && shapeHoverMode==1){shapePanelOpen=false;gradientOfferFailed=true;}
            else if(shapeDirectHoverSince)shapePanelOpen=true;
            gradientOffered=gradientLaunching=false;shapeDirectHoverSince=0;notice=event.value("message","");
        }
        return;
    }
    if(type=="menu.tools.opened" || type=="menu.tools.result" || type=="menu.tools.preview.result" || type=="menu.tools.styles" || type=="menu.tools.progress"){
        const bool current=event.value("epoch",LPARAM(-1))==menuEpoch && IsWindowVisible(window);
        const bool pending=menuTools.previewPending;menuTools.receive(event);
        // A fresh editor owns this window even if it opened while layers.focus was
        // still busy. Its old completion must not take over the first editor frame.
        if(current && type=="menu.tools.opened")
            retainTypesetOnCompletion=event.value("ok",true) && menuTools.ready && menuTools.mode=="typeset";
        // The backend has verified the new selected layer in this document and epoch.
        // Its transaction can finish while a separate native read is still loading.
        if(current && type=="menu.tools.result" && menuTools.active && menuTools.mode=="typeset" &&
           !menuTools.standaloneTable && !menuTools.standaloneDimension && event.value("ok",false) && event.contains("result") &&
           event.at("result").is_object() && event.at("result").value("continue_editing",false))
            retainTypesetOnCompletion=true;
        if(type=="menu.tools.preview.result" && pending && !menuTools.previewPending && !taskBusy)busyFeedback=false;
        return;
    }
    if(type=="preview.pending") {
        PreviewPendingHint::update(event,window,ImGui::GetStyle());return;
    }
    if(type=="preview.progress") {
        if(event.value("epoch",LPARAM(-1))!=menuEpoch)return;
        previewProgress.update(event);requireText(previewProgress.label());
        if(event.value("compact",false) && IsWindowVisible(window)) {maskPreviewStarted=false;updateBusy(true);holdFinished=false;holdMode=true;pinned=true;pieReady=false;hoverTip.reset();tipVisual.reset();}
        return;
    }
    if(type=="preview.menu.confirmed") {
        if(shapeReturning && event.value("epoch",LPARAM(-1))==menuEpoch){shapeEditor.prepare(Json{{"available",false}});shapeReturning=false;hoverReturnConfirmed=true;}
        return;
    }
    if(type=="mask.preview") {
        maskPreviewStarted=event.value("active",false);
        if(!maskPreviewStarted){
            previewProgress.clear();
            shapeEditor.lastPreview=Json();
            if(event.value("failed",false)){
                const auto msg=event.value("message",std::string());
                if(!msg.empty()){interactionError=msg;requireText(interactionError);}
                if(shapeEditor.available){
                    shapeEditor.livePreview=false;
                    shapeDraftOnly=true;
                }
            }
        }
        return;
    }
    if (type=="diagnostic.progress") {DiagnosticHint::update(event);return;}
    if (type=="layer.move.state") {LayerMovePanel::update(event);return;}
    if (type=="isolation.tip") {IsolationHintPanel::update(event);return;}
    if (type=="shortcut.tip") {
        if(!dimensionWorkspace.current())ShortcutCornerTip::update(event);
        return;
    }
    if (type=="menu.context.state") {
        if (event.value("epoch",LPARAM(-1))==menuEpoch && window && IsWindowVisible(window)) {
            menuSyncPhase=event.value("phase",std::string());
            menuSyncMessage=event.value("message",std::string());
            menuSyncRetryable=event.value("retryable",false);
            if (!menuSyncMessage.empty()) requireText(menuSyncMessage);
            requireText("正在读取 Photoshop 图层状态…重新读取");
            frameDirty=true;
        }
        return;
    }
    if(type=="clipboard.chooser"){
        if(event.value("epoch",LPARAM(-1))==menuEpoch && holdMode && IsWindowVisible(window) &&
           taskRecovery.empty() && !maskPreviewStarted){
            clipboardChoice.open(event);
            if(!clipboardChoice.active)return;
            busyMenuWake=false;
            pinned=true;holdFinished=false;ringAngleReady=false;
            renderedHit=pendingHit=-1;hoverTip.reset();tipVisual.reset();
        }
        return;
    }
    if (type=="document") {
        if (event.contains("name") && event["name"].is_string()) document=event["name"].get<std::string>();
    } else if (type=="status") {
        const auto& data=event.at("data"); const auto& ps=data.at("photoshop");
        labelCount=supportedLabelCount(ps);
        const auto palette=data.value("label_colors",Json());
        if(!applyLabelColors(palette) || palette.size()!=12)labelCount=8;
        {int major=0,minor=0,patch=0;std::sscanf(ps.value("uxp_version",std::string()).c_str(),"%d.%d.%d",&major,&minor,&patch);documentSortReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=64);individualSmartReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=65);capsReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=16);}
        {int major=0,minor=0,patch=0;std::sscanf(ps.value("uxp_version",std::string()).c_str(),"%d.%d.%d",&major,&minor,&patch);layerSearchReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=57);textSplitReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=59);shapeToolsReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=107);
         shapeStyleReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=257);
         emptyCanvasReady=ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=263);}
        canvasPatterns=ps.contains("tool_patterns") && ps.at("tool_patterns").is_array()?ps.at("tool_patterns"):Json::array();
        recentReady=ps.value("uxp_ready",false) && ps.value("uxp_version",std::string())!="0.3.1";
        {int major=0,minor=0,patch=0;std::sscanf(ps.value("uxp_version",std::string()).c_str(),"%d.%d.%d",&major,&minor,&patch);
            gradientClipboardAvailable=data.value("gradient_clipboard",false) && ps.value("uxp_ready",false) && (major>0 || minor>3 || minor==3 && patch>=144);}
        layerPreviewReady=layerPixelPreviewReady(ps);
        if (data.contains("recent_documents")) {
            recentPresets.clear();const auto& recent=data["recent_documents"];
            recentMessage=recent.value("message","");
            for (const auto& item:recent.value("items",Json::array())) {
                recentPresets.push_back({item.value("id",""),item.value("name",""),item.value("size",""),item.value("detail",""),item.value("available",true)});
                requireText(recentPresets.back().name);requireText(recentPresets.back().size);requireText(recentPresets.back().detail);
                if (recentPresets.size()>=9) break;
            }
        }
        const std::string nextTheme=ps.value("ui_theme",uiTheme);
        if (knownTheme(nextTheme) && nextTheme!=uiTheme) {uiTheme=nextTheme;theme();}
        const std::string nextFont=ps.value("ui_font_size",uiFontSize);
        if ((nextFont=="small" || nextFont=="medium" || nextFont=="large") && nextFont!=uiFontSize) {
            uiFontSize=nextFont;
        }
        capable=ps.value("connected",capable) && data.at("settings").value("enabled",true);
        homepageCapable=data.at("settings").value("enabled",true);
        if (ps.contains("document")) capable=capable && ps["document"].is_string();
        updateBusy(ps.value("busy",false),ps.value("queue_ready",false),ps.value("queue_count",0));
        taskRecovery=ps.contains("uxp_recovery")?ps["uxp_recovery"].value("message",std::string()):std::string();
        if (!taskRecovery.empty()) {taskError.clear();taskFailed=false;requireText(taskRecovery);}
        document=ps.contains("document") && ps["document"].is_string()?ps["document"].get<std::string>():ps.value("message","Photoshop 未连接");
        const auto& settings=data.at("settings");rightHide=settings.value("right_click_hide",false);
        globalSettings.receive(settings);
        const std::string nextMode=settings.value("render_mode",std::string("cpu"));
        if((nextMode=="auto" || nextMode=="gpu" || nextMode=="cpu") && nextMode!=renderMode){renderMode=nextMode;rendererDirty=true;}
        for (int i=0;i<4;++i) shortcuts[i]=shortcut(settings.at("shortcuts").value(actions[i],""));
    } else if (type=="operation") {
        if (event.value("busy",false) && event.contains("action")) {
            retainTypesetOnCompletion=false;
            std::string action=event.value("action","");taskName=action;
            for (int i=0;i<4;++i) if (action==actions[i]) taskName=labels[i];
            if (action=="document.recent")taskName="按最近预设新建文档";
            if (action=="shape.paint")taskName="调整形状填充与描边";
            if (action=="shape.copyPaint")taskName="复制形状填充与描边";
            if (action=="shape.pastePaint")taskName="粘贴形状填充与描边";
            for (const auto& label:labelColors) if (action==std::string("label.")+label.id) taskName=std::string(label.name)+"标签";
            for(int i=0;i<int(quickActions.size());++i)if(action==quickActions[i])taskName=quickLabels[i];
            for(int i=0;i<int(capsRows.size());++i)if(action==capsActions[i])taskName=capsLabels[i];
            if(action=="extendAbove")taskName="向上扩展图层多选";
            if(action=="extendBelow")taskName="向下扩展图层多选";
            if(action=="convertSmartObject")taskName="转换为智能对象";
            if(action=="renameLayer")taskName="重命名图层";
            if(action=="dimension.apply")taskName="写入尺寸标注图层组";
            if(action=="arrange.apply")taskName="生成混合与阵列";
            notice.clear();interactionError.clear();taskError.clear();taskRecovery.clear();taskFailed=false;taskHasResult=false;completionStarted=0;
        }
        updateBusy(event.value("busy",false),event.value("queue_ready",false),event.value("queue_count",0));
    }
    else if (type=="notice") {
        notice=event.value("message","");
        if (event.value("scope","")=="operation") {
            previewProgress.clear();
            interactionError.clear();
            taskFailed=!event.value("ok",true);taskHasResult=true;
            taskError=taskFailed?notice:"";
            completionStarted=taskFailed?0:GetTickCount64();
        } else if (event.value("scope","")=="interaction" && !event.value("ok",true) && !notice.empty()) {
            interactionError=notice;requireText(interactionError);
        }
    }
    else if (type=="popup.prepare") { previewProgress.clear();contextMode=event.value("mode","quick")=="context";resetMenu(); }
}

static void readEvents(DWORD uiThread) {
    try {
        std::string line;
        while (std::getline(std::cin,line)) {
            auto event=std::make_unique<Json>(Json::parse(line));
            if (GetWindowThreadProcessId(window,nullptr)!=uiThread ||
                !PostMessageW(window,WM_APP,0,reinterpret_cast<LPARAM>(event.get()))) break;
            event.release();
        }
    } catch (...) {}
    // An owner can disappear before the backend closes our input pipe.
    if(GetWindowThreadProcessId(window,nullptr)!=uiThread ||
       !PostMessageW(window,gradientWindow?WM_APP+32:WM_CLOSE,0,0))
        PostThreadMessageW(uiThread,WM_QUIT,0,0);
}
