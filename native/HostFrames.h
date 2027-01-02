#pragma once

static void drawGradientWindowFrame(bool continuation=false) {
    const bool moving=gradientPanel.overlay && (gradientFocusing || gradientRefreshAt || gradientPanel.viewWaiting);
    const bool map=gradientPanel.mapMode();
    if(!continuation && gradientPanel.docked() && !updateGradientDockRegion(false)){
        if(map)cancelGradientEditor();
        else failGradientOverlay("画布叠加窗口无法显示");
    }
    const bool blocked=map?gradientOwner.hidden || !gradientOwner.alive() || !gradientOwner.usable() ||
        !IsWindowEnabled(gradientOwner.hwnd) || !gradientOwner.mapForeground(GetForegroundWindow(),window) ||
        !IsWindowVisible(window):moving || gradientViewDirty;
    gradientPanel.draw(false,blocked,gradientLoadingEpoch!=0,gradientAwaitingPointer);
    if(gradientPanel.dismissRequested)hideGradientEditor();
    if(gradientPanel.editingOpacity())stopGradientSample();
}

// The layered canvas is independent of ImGui. Rasterize the handles only
// once for the presented state, never for intermediate numeric input frames.
static void drawGradientCanvasFrame() {
    const bool moving=gradientFocusing || gradientRefreshAt || gradientPanel.viewWaiting;
    if(gradientPanel.overlay && !gradientCanvasDegraded && !gradientViewDirty && !gradientOwner.hidden && gradientPanel.editable() &&
       !GetPropW(window,GradientNavigation::rotationHold)){
        if(!gradientCanvas.draw(!moving && gradientOwner.foreground(GetForegroundWindow())) &&
            gradientCanvas.view.current() && gradientPanel.editable()){
            gradientCanvas.hide();
        }
    }
    else if(!gradientGeometryCheck && gradientCanvas.visual && IsWindowVisible(gradientCanvas.visual))gradientCanvas.hide();
}

static void pollSharedMapPipe();
static void stopSharedMapPipe();

static int runHostFrames(ImGuiIO& io,POINT testOrigin,HostFontAtlas& fontAtlas) {
    int frames=0;
    LPARAM presentedEpoch=0;
    ULONGLONG hiddenSince=0;
    bool idleTrimmed=false;
    std::string scannedDocument,scannedNotice,scannedTask,scannedSearch,scannedGradientMessage;
    decltype(shortcuts) scannedShortcuts{};
    const auto requireChangedText=[](std::string& previous,const std::string& current){
        if(previous==current)return;
        requireText(current);
        previous=current;
    };
    IdleQueueGuard idleQueue;
    FrameSlotDeadline frameSlot;
    HWND editorForeground=nullptr;
    ULONGLONG editorCheck=0;
    bool releasedCapture=false;
    const auto waitIdle=[&](DWORD timeout)->DWORD{
        if(!idleQueue.burst(GetTickCount64()))
            return MsgWaitForMultipleObjectsEx(0,nullptr,timeout,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        // Recheck pending input before switching to new-message notifications.
        // A bounded wait also covers sent messages processed inside PeekMessage.
        MSG next{};
        if(PeekMessageW(&next,nullptr,0,0,PM_NOREMOVE) || !running ||
           (frameDirty && IsWindowVisible(window) && !IsIconic(window)))return WAIT_OBJECT_0;
        const auto bounded=std::min<DWORD>(timeout,32);
        const auto wake=MsgWaitForMultipleObjectsEx(0,nullptr,bounded,QS_ALLINPUT,0);
        return wake==WAIT_TIMEOUT && bounded<timeout?WAIT_OBJECT_0:wake;
    };
    const auto activeAnimation=[&]{
        return !preview.empty() || pieAnimating || canvasShape.active() || busyFeedback || GetCapture()==window ||
               GetTickCount64()<inputAnimationUntil || GImGui->InputEventsQueue.Size!=0 ||
               (!menuToolsVisible() && (hoverTip.pending!=hoverTip.shown || (tipVisual.ready && tipVisual.blend<1.f))) ||
               (gradientWindow && (gradientFocusing || gradientViewDirty || gradientPanel.dirty));
    };
    try {
        while (running) {
            const ULONGLONG frameT0=GetTickCount64();
            if(!pumpMessages() || !running || !IsWindow(window))break;
            const ULONGLONG frameT1=GetTickCount64();
            sharedGradientOffer.poll();
            if(!gradientWindow && !selfTest && canvasShape.active())canvasShape.positionDock();
            if(queuedTypesetResize.cx){
                const auto size=queuedTypesetResize;queuedTypesetResize={};
                resizeTargets(size.cx,size.cy);
            }
            if ((selfTest || previewLifecycle) && frames==14) {
                RECT rect;GetWindowRect(window,&rect);
                SetWindowPos(window,nullptr,0,0,rect.right-rect.left+40,rect.bottom-rect.top+40,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                SetWindowPos(window,nullptr,0,0,rect.right-rect.left,rect.bottom-rect.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                if (previewLifecycle) {ShowWindow(window,SW_MINIMIZE);ShowWindow(window,SW_HIDE);ShowWindow(window,SW_RESTORE);}
            }
            float dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(window);
            requireChangedText(scannedDocument,document);requireChangedText(scannedNotice,notice);
            requireChangedText(scannedTask,taskName);requireChangedText(scannedSearch,search);
            if(gradientWindow)requireChangedText(scannedGradientMessage,gradientPanel.message);
            for(size_t i=0;i<shortcuts.size();++i)requireChangedText(scannedShortcuts[i],shortcuts[i]);
            if (selfTest && frames>=1 && frames<=3) {
                uiFontSize=frames==1?"large":frames==2?"medium":"small";
                if (frames==2) requireText("\xE9\xBE\x98"); // Rare document-name glyph U+9F98.
            }
            const ULONGLONG frameT2=GetTickCount64();
            if (fabsf(dpi-scale)>.01f || fontDirty) {
                stopSharedMapPipe();
                sharedGradientOffer.invalidateGraphics();
                ImGui_ImplDX11_InvalidateDeviceObjects();scale=dpi;theme();fontAtlas.load();
                // Inject an early GPU creation failure into the native test.
                bool uploaded=!(selfTest && frames==2) && prepareRendererResources();
                if (!uploaded && !recoverRenderer())
                    throw std::runtime_error("Unable to restore renderer after font update");
            }
            if (io.FontDefault!=menuFont(MenuTextRole::Body)) {
                io.FontDefault=menuFont(MenuTextRole::Body);
                std::cerr<<"Font selection ready: "<<uiFontSize<<", cached\n";
            }
            if (selfTest && frames>=1 && frames<=3) {
                if (fontBuilds!=(frames==1?1u:2u))
                    throw std::runtime_error("Cached size switch unexpectedly rebuilt fonts");
                if (frames>=2) for (auto* cached:menuFonts)
                    if (!cached->GetFontBaked(cached->LegacySize)->FindGlyphNoFallback(0x9F98))
                        throw std::runtime_error("Dynamic Chinese glyph missing from a cached size");
            }
            // Prepare pending fonts while hidden, on receipt of PS status.
            const ULONGLONG frameT3=GetTickCount64();
            if(rendererDirty && !IsWindowVisible(window)) {
                stopSharedMapPipe();
                sharedGradientOffer.invalidateGraphics();
                if(!recoverRenderer())throw std::runtime_error("Unable to switch menu graphics device");
                rendererDirty=false;
                std::cout<<Json{{"type","graphics"},{"graphics",graphicsInfo()}}.dump()<<std::endl;
            }
            pollSharedMapPipe();
            // Deferring this until ShowWindow blocked the first CapsLock frame.
            // Preserve an acquired slot if a hide arrived during the wait.
            // Dropping it without Present can strand the next reopen.
            if ((!IsWindowVisible(window) || IsIconic(window)) && !selfTest) {
                frameSlot.reset();
                frameDirty=true;
                if(!idleTrimmed && !gradientWindow && !menuToolsVisible()){
                    if(!hiddenSince)hiddenSince=GetTickCount64();
                    const ULONGLONG elapsed=GetTickCount64()-hiddenSince;
                    if(elapsed>=20000){
                        trimIdleMemory();
                        // If dynamic text/typeset sessions expanded the RGBA32 font atlas
                        // beyond 1024x1024, compact it back to the lightweight baseline.
                        if(io.Fonts->TexData && (int64_t(io.Fonts->TexData->Width)*io.Fonts->TexData->Height)>=2048LL*1024LL){
                            ImGui_ImplDX11_InvalidateDeviceObjects();
                            fontAtlas.load();
                            prepareRendererResources();
                        }
                        idleTrimmed=true;
                        // Don't sleep past an already-queued close/quit after PS changes owner.
                        waitIdle(INFINITE);
                    }else{
                        waitIdle(DWORD(20000-elapsed));
                    }
                    continue;
                }
                waitIdle(INFINITE);continue;
            }
            hiddenSince=0;
            idleTrimmed=false;
            // Sent activation messages and coalesced queue notifications can
            // leave the visible editor asleep after an application switch.
            // Check ownership on a bounded deadline without redrawing at rest.
            const bool watchEditor=!selfTest && menuTools.canvasEditor();
            if(watchEditor){
                const auto now=GetTickCount64();
                if(frameDirty || now>=editorCheck){
                    const auto front=GetForegroundWindow();
                    if(front==window && (front!=editorForeground || now>=editorCheck) &&
                       editorWorkspace.repairOrder())frameDirty=true;
                    if(front!=editorForeground){
                        frameDirty=true;
                        editorForeground=front;
                    }
                    if(now>=editorCheck){
                        editorCheck=now+100;
                        // Switching out of a VM viewer need not deactivate any guest
                        // window. Cancel a stranded grab only after two up samples,
                        // never by synthesizing a click or replaying an input event.
                        const bool released=GetCapture()==window && !GImGui->InputEventsQueue.Size &&
                            !((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON)|
                               GetAsyncKeyState(VK_MBUTTON)|GetAsyncKeyState(VK_XBUTTON1)|
                               GetAsyncKeyState(VK_XBUTTON2))&0x8000);
                        if(released && releasedCapture){
                            menuTools.interruptCanvasGesture();
                            io.ClearInputMouse();
                            ReleaseCapture();
                            frameDirty=true;
                        }
                        releasedCapture=released;
                    }
                }
            }else {editorForeground=nullptr;releasedCapture=false;}
            if(!selfTest && !frameDirty && !activeAnimation()){
                frameSlot.reset();
                // Debounced controls and the caret can advance without more input.
                const bool shapeHoverWaiting=shapeDirectHoverSince && !gradientOffered && !gradientOfferFailed &&
                    ImGui::GetTime()-shapeDirectHoverSince<.15;
                const bool syncHintWaiting=menuLayerSyncWaiting() && menuSyncPhase.empty() &&
                    menuOpenedAt && GetTickCount64()-menuOpenedAt<450;
                const bool heartbeat=GImGui->PlatformImeData.WantTextInput || shapeHoverWaiting || syncHintWaiting ||
                    (menuToolsVisible() && menuTools.needsIdleTick()) ||
                    (gradientWindow && GetForegroundWindow()==window && ImGui::IsAnyItemActive());
                const bool shapePreviewPending=!gradientWindow && shapeEditor.ready() && shapeEditor.livePreview &&
                    !pieAnimating && !gradientLaunching && shapeEditor.valid() &&
                    (shapeEditor.dirty || maskPreviewStarted) && shapeEditor.draft!=shapeEditor.lastPreview;
                // While the Tab color editor is open and uncaptured, the pointer
                // may leave our popup for another screen location without
                // delivering WM_MOUSEMOVE. Poll cursor eligibility at 16ms and
                // only re-render when eyedropper state actually transitions.
                const bool canvasSampleWatch=!gradientWindow && ((!shapeEyedropActive && shapeCanvasSampleEligible()) || shapeSampleAfterRedraw);
                const DWORD timeout=(canvasSampleWatch || shapePreviewPending)?16:(heartbeat?125:INFINITE);
                const auto now=GetTickCount64();
                const DWORD wait=watchEditor && timeout==INFINITE?
                    DWORD(editorCheck>now?editorCheck-now:0):timeout;
                const DWORD wake=waitIdle(wait);
                if(wake==WAIT_FAILED)throw std::runtime_error("Idle menu wait failed");
                if(wake==WAIT_TIMEOUT && wait==timeout){
                    if(shapePreviewPending)frameDirty=true;
                    if(canvasSampleWatch){
                        syncShapeCanvasSample();
                        if(heartbeat)frameDirty=true;
                    }else frameDirty=true;
                }
                continue;
            }
            if (FAILED(device->GetDeviceRemovedReason()) || !hostSurface.target) {
                stopSharedMapPipe();
                sharedGradientOffer.invalidateGraphics();
                if (!recoverRenderer()) throw std::runtime_error("Unable to recover removed graphics device");
                continue;
            }
            // Only acquire a presentation slot for a needed frame. Input and
            // IPC still wake this wait without queuing behind v-sync.
            bool nonblockingPresent=false;
            if(!selfTest && hostSurface.frameLatency && !hostSurface.frameGranted){
                const auto now=GetTickCount64();
                const DWORD left=frameSlot.remaining(now);
                // Never restart the deadline on mouse, focus or owner queue traffic.
                // Poll the handle alone at the deadline to catch a late grant.
                const DWORD wake=left?
                    MsgWaitForMultipleObjectsEx(1,&hostSurface.frameLatency,left,QS_ALLINPUT,MWMO_INPUTAVAILABLE):
                    WaitForSingleObject(hostSurface.frameLatency,0);
                if(wake==WAIT_OBJECT_0){
                    hostSurface.frameGranted=true;
                    frameSlot.reset();
                    continue;
                }
                if(left && wake!=WAIT_FAILED)continue; // Pump any messages before touching the surface.
                if(frameSlot.allowRepair(now)){
                    context->OMSetRenderTargets(0,nullptr,nullptr);
                    canvasGlyphTarget.detach();
                    const bool renewed=hostSurface.renewChain(device);
                    std::cerr<<"MenuHost frame wait "<<(wake==WAIT_FAILED?"failed":"expired")
                             <<" after "<<FrameSlotDeadline::limitMs<<" ms, renewed="<<renewed
                             <<" frame="<<renderedFrames<<"\n";
                    if(renewed){
                        frameSlot.reset();frameDirty=true;
                        continue;
                    }
                }
                // If the compositor stays unavailable, rate-limit allocations
                // and keep processing input without blocking inside Present.
                nonblockingPresent=true;
            }
            frameSlot.reset();
            idleQueue.reset();
            frameDirty=false;hostSurface.frameGranted=false;
            ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();
            if (io.Fonts->Fonts.empty() || !io.Fonts->TexData || io.Fonts->TexData->Width<=0)
                throw std::runtime_error("Prepared CPU font data unavailable");
            if (selfTest) {
                io.AddFocusEvent(true);
                if (frames==4 || frames==5) io.AddKeyEvent(ImGuiKey_DownArrow,frames==4);
                if (frames==6 || frames==7) io.AddKeyEvent(ImGuiKey_Enter,frames==6);
                if (frames>=10 && frames<=12) {
                    io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
                    io.AddMousePosEvent(bottomRow.x,bottomRow.y);
                    if (frames==10 || frames==11) io.AddMouseButtonEvent(ImGuiMouseButton_Left,frames==10);
                }
                if (frames==22 || frames==23) {
                    auto r=labelRows[1];
                    io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
                    io.AddMousePosEvent((r.left+r.right)*.5f,(r.top+r.bottom)*.5f);
                    io.AddMouseButtonEvent(ImGuiMouseButton_Left,frames==22);
                }
            }
            if(!preview.empty() && previewShapeHover>=0 && previewShapeHover<shapeTipCount && frames>=2){
                const auto r=shapeTipRows[previewShapeHover];
                const ImVec2 point=previewShapeHover>=25 && previewShapeHover<shapeModeTipBase?perceptualPicker.points[previewShapeHover-25]:ImVec2{(r.left+r.right)*.5f,(r.top+r.bottom)*.5f};
                io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(point.x,point.y);io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);
            }
            if(!preview.empty() && previewShape && frames>=2 && (previewExitEditor || previewShapeHover<0 && !previewOrdinary)){
                const auto r=shapeEditor.batchMask?shapeEditor.maskBounds:shapeEditor.bounds;
                io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
                io.AddMousePosEvent(previewExitEditor?pieCenter.x:float(r.left+3*scale),previewExitEditor?pieCenter.y:float(r.top+3*scale));
            }
            if(!preview.empty() && previewOwningEditor && frames>=2)maskPreviewStarted=true;
            if(gradientWindow && gradientPanel.overlay && gradientOwner.foreground(GetForegroundWindow())){
                io.AddKeyEvent(ImGuiMod_Ctrl,(GetAsyncKeyState(VK_CONTROL)&0x8000)!=0);
                io.AddKeyEvent(ImGuiMod_Shift,(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0);
            }
            const ULONGLONG drawT0=GetTickCount64();
            ImGui::NewFrame();
            if(gradientWindow){
                drawGradientWindowFrame();
                // Drain a bounded burst of numeric key events before presenting.
                // Preserve ImGui's input ordering, IME and platform frame lifetime.
                // Yield to pointer/focus messages and never spin on a stalled queue.
                int remaining=GImGui->InputEventsQueue.Size;
                for(int pass=0;pass<12 && gradientPanel.queuedNumericInput(*GImGui) &&
                    GetForegroundWindow()==window && !gradientViewDirty && !gradientOwner.hidden &&
                    GetTickCount64()-drawT0<16;++pass){
                    // Preserve input ordering without rendering discarded geometry
                    // or presenting secondary windows for intermediate digits.
                    ImGui::EndFrame();finishPlatformFrame(false);
                    ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();ImGui::NewFrame();
                    drawGradientWindowFrame(true);
                    if(GImGui->InputEventsQueue.Size>=remaining)break;
                    remaining=GImGui->InputEventsQueue.Size;
                }
                if(gradientPanel.overlay && !gradientPanel.terminal)gradientKeyboardFocus();
                drawGradientCanvasFrame();
            }else {
                drawMenu();updateCapsMenuKeys();
                windowNavigationIme(window,IsWindowVisible(window) && !GImGui->PlatformImeData.WantTextInput);
            }
            ImGui::Render();
            lastVisibleVertices=ImGui::GetDrawData()->TotalVtxCount;
            ++renderedFrames;
            if (!hostSurface.target) throw std::runtime_error("DX11 render target lost after window resize");
            auto bg=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            const bool transparent=holdMode || gradientWindow;
            float clear[]={transparent?0.f:bg.x,transparent?0.f:bg.y,transparent?0.f:bg.z,transparent?0.f:1.f};context->OMSetRenderTargets(1,&hostSurface.target,nullptr);context->ClearRenderTargetView(hostSurface.target,clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            ++frames;
            if (selfTest && frames==20) {
                if (testedActions!=std::vector<std::string>{"color","moveToBottom"}) throw std::runtime_error("ImGui keyboard/click dispatch self-test failed: "+Json(testedActions).dump());
                SetWindowPos(window,nullptr,testOrigin.x,testOrigin.y,static_cast<int>(620*scale),static_cast<int>(440*scale),SWP_NOZORDER|SWP_NOACTIVATE);
                setHoldMode(true);
            }
            if (selfTest && frames==21) {
                holdOrigin={static_cast<LONG>(pieCenter.x),static_cast<LONG>(pieCenter.y)};
                auto point=[&](float x,float y){return POINT{static_cast<LONG>(pieCenter.x+x*scale),static_cast<LONG>(pieCenter.y+y*scale)};};
                const POINT selectCenter={(holdRows[0].left+holdRows[0].right)/2,(holdRows[0].top+holdRows[0].bottom)/2};
                if(footerBounds.w>footerBounds.y && (footerBounds.y<=std::max(holdRows[1].bottom,holdRows[3].bottom) || footerBounds.w>ImGui::GetMainViewport()->Pos.y+ImGui::GetMainViewport()->Size.y ||
                   holdActionAt({LONG((footerBounds.x+footerBounds.z)*.5f),LONG((footerBounds.y+footerBounds.w)*.5f)})!=-1))
                    throw std::runtime_error("Footer overlaps actions, clips or commits a gesture");
                if(std::abs((holdRows[1].left+holdRows[1].right)*.5f-pieCenter.x)>scale || holdRows[1].top<=pieCenter.y+19*scale ||
                   holdRows[2].top!=holdRows[3].top || holdRows[2].right!=holdRows[3].left || holdRows[3].bottom>=pieCenter.y-19*scale ||
                   std::abs((holdRows[2].left+(panelKind==2 && capsReady && layerAware?capsRows[6].right:holdRows[3].right))*.5f-pieCenter.x)>scale)
                    throw std::runtime_error("Palette below ring; two distinct sort buttons aligned above");
                const float ideal=menuRadialRadius*scale;
                if(std::abs(std::hypot(selectCenter.x-pieCenter.x,selectCenter.y-pieCenter.y)-ideal)>2.f ||
                    std::abs((holdRows[1].top+holdRows[1].bottom)*.5f-pieCenter.y-ideal)>1.f ||
                    std::abs((holdRows[2].top+holdRows[2].bottom)*.5f-pieCenter.y+ideal)>1.f)
                    throw std::runtime_error("Caps primary groups do not share a radius");
                for (const auto& entry:std::array<std::pair<POINT,int>,11>{{{point(-110,0),-1},{point(30,0),-1},{selectCenter,0},{point(-50,-menuRadialRadius),2},{point(50,-menuRadialRadius),3},{point(0,-menuRadialRadius),-1},{point(0,menuRadialRadius+7),10},{point(0,0),-1},{point(20,10),-1},{point(150,150),-1},{{-100,-100},-1}}})
                    if (holdActionAt(entry.first)!=entry.second) throw std::runtime_error("Pie direction/dead-zone hit test failed");
                for (int i=0;i<4;++i) {
                    if (i==1) continue; // The palette commits only an explicit swatch.
                    POINT middle={(holdRows[i].left+holdRows[i].right)/2,(holdRows[i].top+holdRows[i].bottom)/2};
                    if (holdActionAt(middle)!=i) throw std::runtime_error("Pie card hit test failed");
                }
                holdOrigin=selectCenter;holdMoved=false;
                if (holdActionAt(holdOrigin)!=-1) throw std::runtime_error("Clamped invocation must cancel");
                holdOrigin=point(0,0);
                if (holdActionAt(point(0,11))!=-1 || holdActionAt(point(0,20))!=-1)
                    throw std::runtime_error("Blender 12-unit centre threshold failed");
                panelKind=1;
                if (std::string(panelTitle())!="画布操作" || !rowVisible(0) || !rowVisible(1) || rowVisible(2) || rowVisible(3) ||
                    holdActionAt(point(-50,-menuRadialRadius))!=-1 || holdActionAt(point(50,-menuRadialRadius))!=-1 || holdActionAt(point(0,menuRadialRadius+7))!=10)
                    throw std::runtime_error("Canvas pie leaked hidden layer-sort actions");
                panelKind=2;
                if (std::string(panelTitle())!="图层操作" || holdActionAt(point(-50,-menuRadialRadius))!=2 || holdActionAt(point(50,-menuRadialRadius))!=3 || holdActionAt(point(0,menuRadialRadius+7))!=10)
                    throw std::runtime_error("Layer pie lost sorting actions");
                panelKind=3;
                if (rowVisible(0) || rowVisible(1) || holdActionAt(selectCenter)!=-1)
                    throw std::runtime_error("Input context exposed pie actions");
                panelKind=4;
                const bool previousAllowed=allowed,previousCapable=capable;
                const std::string previousDocument=document;
                // A real native dialog rejects COM reads. Returning to a
                // verified Home must work on the first frame, without waiting
                // for the next 1-second status read / 3-second broadcast.
                Json homeSettings={{"enabled",true},{"shortcuts",Json::object()}};
                accept({{"type","status"},{"data",{{"photoshop",{{"connected",false},{"document",nullptr}}},{"settings",homeSettings}}}});
                if (!canExecute()) throw std::runtime_error("Home New entry waits for COM reconnect");
                panelKind=0;
                if (canExecute()) throw std::runtime_error("Disconnected layer operations became executable");
                panelKind=4;inputFocused=true;
                if (canExecute()) throw std::runtime_error("Home input protection lost");
                inputFocused=false;homeSettings["enabled"]=false;
                accept({{"type","status"},{"data",{{"photoshop",Json::object()},{"settings",homeSettings}}}});
                if (canExecute()) throw std::runtime_error("Disabled Home entry became executable");
                homepageCapable=true;allowed=previousAllowed;capable=previousCapable;document=previousDocument;
                if (!rowVisible(0) || rowVisible(1) || rowVisible(2) || rowVisible(3) ||
                    std::string(rowAction(0))!="document.new" || !matches(0,"new document") ||
                    holdActionAt(point(0,-menuRadialRadius))!=-1 || holdActionAt(point(-110,0))!=-1)
                    throw std::runtime_error("Home menu leaked layer actions");
                auto homeActionCount=testedActions.size();
                finishHold(selectCenter);
                if (testedActions.size()!=homeActionCount+1 || testedActions.back()!="document.new")
                    throw std::runtime_error("Home release did not request the New dialog");
                testedActions.pop_back();holdFinished=false;pieReady=true;
                shownPresets={{"test-preset","剪贴板","690 × 929 px","72 ppi · RGB"}};
                recentReady=true;
                // Exercise genuinely distinct widths even when a fallback font
                // fits short dimensions into the minimum column width.
                for(int i=1;i<9;++i)shownPresets.push_back({"test-"+std::to_string(i),"自定",i%2?"123456.78 × 234567.89 px":"64 × 32 px","72 ppi · RGB"});
                // Clipboard above the ring, eight presets in two columns and four rows.
                const auto previousLabelRows=labelRows;
                const auto previousHoldRows=holdRows;
                const auto previousPieCenter=pieCenter;
                finishPlatformFrame();
                SetWindowPos(window,nullptr,testOrigin.x,testOrigin.y,static_cast<int>(820*scale),static_cast<int>(440*scale),SWP_NOZORDER|SWP_NOACTIVATE);
                ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();
                const ULONGLONG drawT0=GetTickCount64();
            ImGui::NewFrame();drawMenu();ImGui::Render();
                if(recentRows.size()!=9)throw std::runtime_error("Recent preset grid count failed");
                HoverTipState timed;
                if(timed.update(13,12,1000,false,true)!=-1 || timed.update(14,12,1080,false,true)!=-1 ||
                    timed.update(14,12,1229,false,true)!=-1 || timed.update(14,12,1230,false,true)!=14)
                    throw std::runtime_error("Tooltip initial hover must settle before showing");
                if(timed.update(-1,-1,1260,true,true)!=14 || timed.update(15,12,1270,false,true)!=14 ||
                    timed.update(15,12,1329,false,true)!=14 || timed.update(15,12,1330,false,true)!=15)
                    throw std::runtime_error("Tooltip gap / sibling switch flickered");
                if(timed.update(-1,-1,1421,true,true)!=-1 || timed.update(15,12,1500,false,true)!=-1 ||
                    timed.update(15,12,1650,false,true)!=15 || timed.update(-1,-1,1651,false,true)!=-1)
                    throw std::runtime_error("Tooltip gap expiry / centre exit did not hide");
                timed.update(13,12,2000,false,true);timed.update(13,12,2150,false,true);
                if(timed.update(32,32,2151,false,true)!=-1 || timed.update(32,32,2301,false,true)!=32 ||
                    timed.update(32,32,2302,false,false)!=-1)
                    throw std::runtime_error("Tooltip crossed groups or survived input/task disable");
                if(tipFamily(recentActionBase)==tipFamily(recentActionBase+1))throw std::runtime_error("Clipboard tooltip shares the preset family");
                TipVisual morph;
                const ImVec4 shortBox={100,100,200,130},longBox={0,100,300,130};
                morph.update("short",shortBox,32,3000);
                morph.update("long",longBox,32,3010);
                if(morph.bounds.x!=shortBox.x || morph.bounds.z!=shortBox.z || morph.blend!=0)
                    throw std::runtime_error("Tooltip width jumped on retarget");
                morph.sample(3070);
                if(morph.bounds.z<=shortBox.z || morph.bounds.z>=longBox.z || morph.blend<=0 || morph.blend>=1)
                    throw std::runtime_error("Tooltip width / text did not ease continuously");
                const auto interrupted=morph.bounds;
                morph.update("short",shortBox,32,3070);
                if(morph.bounds.x!=interrupted.x || morph.bounds.z!=interrupted.z)
                    throw std::runtime_error("Rapid tooltip reversal jumped");
                morph.sample(3190);
                if(morph.bounds.x!=shortBox.x || morph.bounds.z!=shortBox.z || !morph.previous.empty())
                    throw std::runtime_error("Tooltip did not settle to exact padded width");
                const auto stableTip=actionTipBounds(recentActionBase+1);
                for(int action=recentActionBase+2;action<recentActionBase+9;++action) {
                    const auto bounds=actionTipBounds(action);
                    if(std::abs((bounds.x+bounds.z)-(stableTip.x+stableTip.z))>scale || bounds.y!=stableTip.y)
                        throw std::runtime_error("Sibling preset tooltip anchor changed");
                }

                auto gridWindow=ImGui::GetMainViewport();
                if(std::abs((recentRows[1].top+recentRows[1].bottom)*.5f-pieCenter.y)>scale)
                    throw std::runtime_error("First preset row must align to ring, not centre the panel");
                if(footerBounds.w>footerBounds.y && (footerBounds.z>=recentRows[1].left || footerBounds.w>gridWindow->Pos.y+gridWindow->Size.y))
                    throw std::runtime_error("Home footer overlaps presets or clips");
                for(size_t i=0;i<recentRows.size();++i) {
                    const auto r=recentRows[i];POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
                    if(r.right<=r.left || r.bottom<=r.top || r.left<gridWindow->Pos.x || r.top<gridWindow->Pos.y ||
                       r.right>gridWindow->Pos.x+gridWindow->Size.x || r.bottom>gridWindow->Pos.y+gridWindow->Size.y ||
                       holdActionAt(middle)!=recentActionBase+int(i))throw std::runtime_error("Recent grid button clipped or unreachable");
                    if(i>1 && (i-1)%2 && (r.top!=recentRows[i-1].top || r.left<=recentRows[i-1].right))
                        throw std::runtime_error("Recent grid column order failed");
                    if(i>=3 && r.top<=recentRows[i-2].bottom)throw std::runtime_error("Recent grid row order failed");
                    if(i==0 && (r.bottom>recentRows[1].top-32*scale || std::abs(middle.x-pieCenter.x)>scale))
                        throw std::runtime_error("Clipboard was not centered above the menu");
                }
                if(recentRows[1].right-recentRows[1].left<=recentRows[2].right-recentRows[2].left ||
                    recentRows[0].right-recentRows[0].left>=recentRows[1].right-recentRows[1].left)
                    throw std::runtime_error("Preset columns / clipboard did not fit their own content");
                if(recentPanelBounds.bottom-recentPanelBounds.top>=224*scale)
                    throw std::runtime_error("Preset panel retained the old title / excess row spacing");
                if(menuFont(MenuTextRole::PresetDimension)->LegacySize<=menuFont(MenuTextRole::PresetTag)->LegacySize)
                    throw std::runtime_error("Preset dimensions must lead the metadata badges");
                for(int action=recentActionBase;action<recentActionBase+9;++action) {
                    const auto tip=actionTipBounds(action);
                    if(tip.z<=tip.x || holdActionAt({LONG((tip.x+tip.z)*.5f),LONG((tip.y+tip.w)*.5f)})!=-1)
                        throw std::runtime_error("Preset tooltip missing or has a gesture hit");
                    for(auto r:recentRows)if(tipOverlaps(tip,r))throw std::runtime_error("Preset tooltip overlaps a card");
                    if(action>recentActionBase && tip.w>recentPanelBounds.top)throw std::runtime_error("Preset tooltip must prefer above the grid");
                }
                auto recentRect=recentRows[0];POINT recentPoint={(recentRect.left+recentRect.right)/2,(recentRect.top+recentRect.bottom)/2};
                shownPresets[0].available=false;
                if(holdActionAt(recentPoint)!=-1)throw std::runtime_error("Unavailable clipboard preset became selectable");
                auto redrawPresets=[&] {
                    finishPlatformFrame();ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();
                    const ULONGLONG drawT0=GetTickCount64();
            ImGui::NewFrame();drawMenu();ImGui::Render();
                };
                redrawPresets();
                if(!IsRectEmpty(&recentRows[0]) || holdActionAt(recentPoint)!=-1)
                    throw std::runtime_error("Unavailable clipboard still drawn or selectable");
                for(size_t i=1;i<recentRows.size();++i) {
                    const auto r=recentRows[i];POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
                    if(holdActionAt(middle)!=recentActionBase+int(i))throw std::runtime_error("Clipboard visibility moved recent actions");
                }
                shownPresets[0].available=true;redrawPresets();
                POINT neutral={LONG(pieCenter.x),LONG(pieCenter.y)};
                holdFinished=false;pieReady=true;renderedHit=recentActionBase;
                finishHold(recentPoint,true,&neutral);
                if(testedActions.back()!="hide")throw std::runtime_error("Recent preset exit committed");
                testedActions.pop_back();holdFinished=false;pieReady=true;renderedHit=recentActionBase;
                finishHold(recentPoint,true,&recentPoint);
                if(testedActions.back()!="document.recent.test-preset")throw std::runtime_error("Recent preset stable release failed");
                auto submitted=testedActions.size();finishHold(recentPoint,true,&recentPoint);
                if(testedActions.size()!=submitted)throw std::runtime_error("Recent preset release replayed");
                testedActions.pop_back();shownPresets.clear();recentRows.clear();recentReady=false;
                labelRows=previousLabelRows;holdRows=previousHoldRows;
                pieCenter=previousPieCenter;
                SetWindowPos(window,nullptr,testOrigin.x,testOrigin.y,static_cast<int>(620*scale),static_cast<int>(440*scale),SWP_NOZORDER|SWP_NOACTIVATE);
                holdFinished=false;pieReady=true;renderedHit=-1;
                panelKind=2;
                for(const auto& host: {"","22.0","24.0.1","25.0","25.1","25.2","25.10","26.0","27.0"}) {
                    Json state={{"photoshop_version",host},{"uxp_version","0.3.79"},{"uxp_ready",true},{"extended_label_colors",true}};
                    if(supportedLabelCount(state)!=12)throw std::runtime_error("Confirmed label capability hidden");
                    state.erase("extended_label_colors");if(supportedLabelCount(state)!=8)throw std::runtime_error("Missing label capability enabled controls");
                    state["extended_label_colors"]=false;if(supportedLabelCount(state)!=8)throw std::runtime_error("Rejected label capability enabled controls");
                    state["extended_label_colors"]=true;state["uxp_version"]="0.3.78";
                    if(supportedLabelCount(state)!=8)throw std::runtime_error("Old executor enabled extended labels");
                }
                Json labelCapability={{"uxp_ready",true},{"capabilities",{{"extended_label_colors",true}}}};
                if(supportedLabelCount(labelCapability)!=12)throw std::runtime_error("Matrix-confirmed extended labels hidden");
                labelCapability["uxp_ready"]=false;
                if(supportedLabelCount(labelCapability)!=8)throw std::runtime_error("Unavailable UXP enabled matrix labels");
                labelCapability.update(Json{{"uxp_ready",true},{"photoshop_version","26.0"},{"uxp_version","0.3.174"},{"extended_label_colors",true}});
                for(const auto& disabled: {Json(false),Json("true"),Json()}){
                    labelCapability["capabilities"]["extended_label_colors"]=disabled;
                    if(supportedLabelCount(labelCapability)!=8)throw std::runtime_error("Unconfirmed matrix extended labels enabled");
                }
                labelCapability["capabilities"]=Json::object();
                if(supportedLabelCount(labelCapability)!=8)throw std::runtime_error("Missing matrix extended-label capability enabled");
                Json previewCapability={{"uxp_ready",true},{"uxp_version","0.3.69"},{"layer_preview_available",true}};
                if(layerPixelPreviewReady(previewCapability))throw std::runtime_error("Old executor enabled search preview");
                previewCapability["uxp_version"]="0.3.70";
                if(!layerPixelPreviewReady(previewCapability))throw std::runtime_error("Legacy search preview status lost its capability");
                previewCapability["layer_preview_available"]=false;
                if(layerPixelPreviewReady(previewCapability))throw std::runtime_error("Host without imaging enabled search preview");
                previewCapability["capabilities"]={{"layer_pixel_preview",true}};
                if(!layerPixelPreviewReady(previewCapability))throw std::runtime_error("Matrix-confirmed search preview hidden");
                previewCapability["uxp_ready"]=false;
                if(layerPixelPreviewReady(previewCapability))throw std::runtime_error("Disabled executor enabled search preview");
                previewCapability.update(Json{{"uxp_ready",true},{"layer_preview_available",true}});
                for(const auto& disabled: {Json(false),Json("true"),Json()}) {
                    previewCapability["capabilities"]["layer_pixel_preview"]=disabled;
                    if(layerPixelPreviewReady(previewCapability))throw std::runtime_error("Unconfirmed matrix enabled search preview");
                }
                previewCapability["capabilities"]=Json::object();
                if(layerPixelPreviewReady(previewCapability))throw std::runtime_error("Missing matrix field enabled search preview");
                {
                    const bool oldCaps=capsReady,oldAware=layerAware;capsReady=layerAware=true;
                    capsTrigger=true;
                    labelCount=8;redrawPresets();const auto legacy=holdRows[1],bar=capsRows[0];
                    labelCount=12;redrawPresets();
                    if(holdRows[1].left!=legacy.left || holdRows[1].right!=legacy.right || std::abs(holdRows[1].top+holdRows[1].bottom-legacy.top-legacy.bottom)>1 ||
                       labelRows[8].left!=labelRows[0].left || labelRows[8].top!=labelRows[4].bottom || labelRows[11].right!=labelRows[3].right ||
                       capsRows[0].top<=bar.top || capsRows[0].top<holdRows[1].bottom+menuControlPadding*scale-1 || (footerBounds.w>footerBounds.y && footerBounds.y<=capsRows[0].bottom) ||
                       holdRows[1].right+menuControlPadding*scale>quickRows[0].left)
                        throw std::runtime_error("Three-row palette overlaps controls or moves its existing anchor: "+Json{{"bounds",{holdRows[1].top,holdRows[1].bottom,legacy.top,legacy.bottom}},{"bar",{capsRows[0].top,bar.top,capsRows[0].bottom}},{"footer",footerBounds.y},{"side",{holdRows[1].right,quickRows[0].left}},{"scale",scale}}.dump());
                    capsTrigger=false;capsReady=oldCaps;layerAware=oldAware;
                }
                labelCount=12;redrawPresets();pinned=true;
                for(int i=0;i<labelCount;++i) {
                    holdFinished=false;pieReady=true;
                    const auto r=labelRows[i];POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
                    if(holdActionAt(middle)!=4+i || r.right<=r.left || r.bottom<=r.top || r.left<holdRows[1].left || r.right>holdRows[1].right || r.bottom>holdRows[1].bottom)
                        throw std::runtime_error("Modern label swatch not visible/hittable inside palette: index="+std::to_string(i)+", hit="+std::to_string(holdActionAt(middle)));
                    holdFinished=false;pieReady=true;commitLabel(i);
                    if(testedActions.back()!=std::string("label.")+labelColors[i].id)throw std::runtime_error("Modern label enum dispatch mismatch");
                    testedActions.pop_back();
                }
                labelCount=8;holdFinished=false;pinned=false;redrawPresets();
                for (int i=0;i<8;++i) {
                    auto r=labelRows[i];POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
                    if (holdActionAt(middle)!=4+i) throw std::runtime_error("Label swatch hit test failed");
                }
                for (int origin=0;origin<8;++origin) {
                    auto r=labelRows[origin];
                    holdOrigin={(r.left+r.right)/2,(r.top+r.bottom)/2};holdMoved=false;
                    if (holdActionAt(holdOrigin)!=-1)
                        throw std::runtime_error("Unmoved clamped press must cancel");
                    holdActionAt(point(0,0)); // Deliberately leave the invocation area.
                    for (int i=0;i<8;++i) {
                        auto cell=labelRows[i];
                        for (LONG y=cell.top;y<cell.bottom;++y)
                            for (LONG x=cell.left;x<cell.right;++x)
                                if (holdActionAt({x,y})!=4+i)
                                    throw std::runtime_error("Invocation dead zone masks a swatch pixel");
                    }
                    holdMoved=false;pinned=true;
                    if (holdActionAt(holdOrigin)!=4+origin)
                        throw std::runtime_error("Pinned swatch must ignore invocation dead zone");
                    pinned=false;
                }
                holdOrigin=point(0,0);holdMoved=false;
                POINT rowPoint=point(50,-menuRadialRadius);
                pinned=true;auto beforePin=testedActions.size();finishHold(rowPoint);
                if (testedActions.size()!=beforePin || holdFinished)
                    throw std::runtime_error("Pinned menu must ignore key release");
                pinned=false;
                pieAnimating=true;
                auto animLabel=labelRows[1];
                if (holdActionAt({(animLabel.left+animLabel.right)/2,(animLabel.top+animLabel.bottom)/2})!=-1 ||
                    holdActionAt(selectCenter)!=-1)
                    throw std::runtime_error("Animation must cancel card and palette releases");
                pieAnimating=false;
                allowed=false;
                if (holdActionAt(rowPoint)!=-1) throw std::runtime_error("Disabled hold action executed");
                allowed=true;finishHold(rowPoint);finishHold(rowPoint);
                if (testedActions.back()!="moveToBottom" || testedActions.size()!=3) throw std::runtime_error("Hold release must execute exactly once");
                holdFinished=false;pieReady=true;finishHold(point(0,0));
                if (testedActions.back()!="hide") throw std::runtime_error("Empty hold release must cancel");
                // The last visible action must never become the fallback when
                // release lands on the title, an empty area or the invocation.
                const auto expectCancel=[&](POINT frozen,POINT current,bool moved){
                    holdFinished=false;pieReady=true;holdMoved=moved;renderedHit=3;
                    const auto before=testedActions.size();
                    finishHold(frozen,true,&current);
                    finishHold(rowPoint,true,&rowPoint);
                    if(!holdFinished || testedActions.size()!=before+1 || testedActions.back()!="hide")
                        throw std::runtime_error("Release outside the highlighted action did not cancel once");
                };
                holdOrigin=rowPoint;
                expectCancel(rowPoint,rowPoint,false);
                holdOrigin=point(0,0);
                const auto titlePoint=point(0,-34),gapPoint=point(30,0);
                for(const auto neutral:{holdOrigin,titlePoint,gapPoint}){
                    expectCancel(neutral,neutral,true);
                    expectCancel(neutral,rowPoint,true);
                    expectCancel(rowPoint,neutral,true);
                }
                renderedHit=-1;
                holdFinished=false;pieReady=false;finishHold(rowPoint);
                if (testedActions.back()!="hide") throw std::runtime_error("Release before first render must cancel");
                for (int i=0;i<8;++i) {
                    holdFinished=false;pieReady=true;auto r=labelRows[i];
                    POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
                    auto before=testedActions.size();finishHold(middle);finishHold(middle);
                    if (testedActions.size()!=before+1 || testedActions.back()!=std::string("label.")+labelColors[i].id)
                        throw std::runtime_error("Label release did not dispatch exactly once");
                    holdFinished=false;pieReady=true;before=testedActions.size();commitLabel(i);finishHold(middle);
                    if (testedActions.size()!=before+1) throw std::runtime_error("Click plus release dispatched twice");
                }
                auto swatch=labelRows[1];POINT swatchPoint={(swatch.left+swatch.right)/2,(swatch.top+swatch.bottom)/2};
                // Production releases use a frozen key-up point and require
                // the same candidate to have appeared in a submitted frame.
                holdFinished=false;pieReady=true;renderedHit=5;
                auto blankPoint=point(0,0);
                finishHold(blankPoint,true,&blankPoint);
                if (testedActions.back()!="hide") throw std::runtime_error("Blank release selected a later swatch");
                holdFinished=false;pieReady=true;renderedHit=-1;
                finishHold(swatchPoint,true,&swatchPoint);
                if (testedActions.back()!="hide") throw std::runtime_error("Unhighlighted release executed");
                holdFinished=false;pieReady=true;renderedHit=4;
                finishHold(swatchPoint,true,&swatchPoint);
                if (testedActions.back()!="hide") throw std::runtime_error("Different highlighted swatch executed");
                holdFinished=false;pieReady=true;renderedHit=5;
                finishHold(swatchPoint,true,&swatchPoint);
                if (testedActions.back()!="label.red") throw std::runtime_error("Highlighted frozen swatch failed");
                for (int i=0;i<8;++i) {
                    auto cell=labelRows[i];POINT from={(cell.left+cell.right)/2,(cell.top+cell.bottom)/2};
                    auto next=labelRows[(i+1)%8];POINT other={(next.left+next.right)/2,(next.top+next.bottom)/2};
                    for (POINT now:{blankPoint,other}) {
                        holdFinished=false;pieReady=true;renderedHit=4+i;
                        finishHold(from,true,&now);
                        if (testedActions.back()!="hide") throw std::runtime_error("Fast swatch exit committed");
                    }
                    holdFinished=false;pieReady=true;renderedHit=4+i;
                    finishHold(blankPoint,true,&from);
                    if (testedActions.back()!="hide") throw std::runtime_error("Late cursor selected a new swatch");
                    holdFinished=false;pieReady=true;renderedHit=4+i;
                    finishHold(from,true,&from);auto before=testedActions.size();finishHold(from,true,&from);
                    if (testedActions.back()!=std::string("label.")+labelColors[i].id || testedActions.size()!=before)
                        throw std::runtime_error("Stable release did not commit exactly once");
                }
                labelTestActionCount=testedActions.size();holdFinished=false;pieReady=true;
            }
            if (selfTest && frames==25) {
                runHostInteractionSelfTest(io,fontAtlas);
                break;
            }
            if (!preview.empty() && frames==20) {
                screenshot(preview);
                if(previewShapeHover>=0){
                    Json draws=Json::array();auto* data=ImGui::GetDrawData();
                    for(int n=0;n<data->CmdListsCount;++n){const auto* list=data->CmdLists[n];Json commands=Json::array();
                        for(const auto& cmd:list->CmdBuffer)commands.push_back({{"elements",cmd.ElemCount},{"clip",{cmd.ClipRect.x,cmd.ClipRect.y,cmd.ClipRect.z,cmd.ClipRect.w}}});
                        Json vertices=Json::array();for(int j=0;j<list->VtxBuffer.Size;++j){const auto& v=list->VtxBuffer[j];if(j%40==0)vertices.push_back({v.pos.x,v.pos.y,v.uv.x,v.uv.y,double(v.col)});}
                        draws.push_back({{"vertices",list->VtxBuffer.Size},{"commands",commands},{"sample",vertices},{"display",{data->DisplayPos.x,data->DisplayPos.y,data->DisplaySize.x,data->DisplaySize.y}}});}
                    auto path=std::filesystem::path(preview);path+=L".draw.json";std::ofstream(path)<<draws.dump();
                }
                if(previewShapeHover>=0){auto report=std::filesystem::path(preview);report+=L".tooltip.json";
                    std::ofstream(report)<<Json{{"candidate",shapeTipCandidate},{"visible",tipVisual.ready},{"text",tipVisual.text},
                        {"bounds",{tipVisual.bounds.x,tipVisual.bounds.y,tipVisual.bounds.z,tipVisual.bounds.w}},
                        {"editor_visible",shapePanelVisible()},{"mode_bounds",{shapeModeBounds.left,shapeModeBounds.top,shapeModeBounds.right,shapeModeBounds.bottom}},{"preview_running",maskPreviewStarted},{"other_actions_enabled",canExecute()},{"preview_moves_enabled",false},
                        {"anchor",previewShapeHover<shapeTipCount?Json({shapeTipRows[previewShapeHover].left,shapeTipRows[previewShapeHover].top,shapeTipRows[previewShapeHover].right,shapeTipRows[previewShapeHover].bottom}):Json()},
                        {"hue_bounds",{perceptualPicker.hueBounds.left,perceptualPicker.hueBounds.top,perceptualPicker.hueBounds.right,perceptualPicker.hueBounds.bottom}},
                        {"square_bounds",{perceptualPicker.squareBounds.left,perceptualPicker.squareBounds.top,perceptualPicker.squareBounds.right,perceptualPicker.squareBounds.bottom}}}.dump();}
                if (!previewLive) break;
            }
            const ULONGLONG presentT0=GetTickCount64();
            const auto presented=nonblockingPresent?hostSurface.swapChain->Present(0,DXGI_PRESENT_DO_NOT_WAIT):
                hostSurface.swapChain->Present(1,0);
            if(nonblockingPresent && presented!=S_OK)frameDirty=true;
            if (presented==S_OK){
                if(!gradientWindow && (holdMode || busyFeedback))
                    setOpacity(IsWindowVisible(window) && !holdFinished?pieFrameOpacity:0.f);
                renderedHit=holdFinished?-1:pendingHit;
                if(!selfTest && !gradientWindow && menuEpoch && menuEpoch!=presentedEpoch && IsWindowVisible(window)){
                    presentedEpoch=menuEpoch;
                    std::cout<<Json{{"type","menu.first_frame"},{"epoch",menuEpoch},{"tick_ms",GetTickCount64()}}.dump()<<std::endl;
                }
                if(gradientWindow && (gradientPanel.docked() && gradientDockRegion==2 || gradientLoadingEpoch && gradientDockRegion==1)){
                    gradientFramePresented=true;
                    setOpacity(1.f);
                }
            }
            finishPlatformFrame();
            const ULONGLONG frameEnd=GetTickCount64();
            const ULONGLONG pumpMs=frameT1>=frameT0?frameT1-frameT0:0;
            const ULONGLONG fontMs=frameT3>=frameT2?frameT3-frameT2:0;
            const ULONGLONG drawMs=presentT0>=drawT0?presentT0-drawT0:0;
            const ULONGLONG presentMs=frameEnd>=presentT0?frameEnd-presentT0:0;
            const ULONGLONG activeMs=pumpMs+fontMs+drawMs+presentMs;
            if(!selfTest && activeMs>200){
                const char* phase=(drawMs>=presentMs && drawMs>=fontMs && drawMs>=pumpMs)?
                    (gradientWindow?"gradient":menuToolsVisible()?"typeset":"draw"):
                    (presentMs>=fontMs && presentMs>=pumpMs?"present":(fontMs>=pumpMs?"font":"pump"));
                std::cerr<<"MenuHost UI stall: total="<<activeMs<<"ms pump="<<pumpMs<<"ms font="<<fontMs
                         <<"ms draw="<<drawMs<<"ms present="<<presentMs<<"ms phase="<<phase<<"\n";
                std::cout<<Json{{"type","menu.stall"},{"total_ms",activeMs},{"pump_ms",pumpMs},
                                {"font_ms",fontMs},{"draw_ms",drawMs},{"present_ms",presentMs},
                                {"phase",phase}}.dump()<<std::endl;
            }
        }
    } catch (const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
    return 0;
}
