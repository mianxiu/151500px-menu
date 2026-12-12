#pragma once
#include <optional>

// Window focus, navigation, and the Caps Win32 message procedure.
static bool focusRequestCurrent(LPARAM packet,LPARAM epoch,DWORD now) {
    const auto value=static_cast<uint64_t>(packet);const DWORD remaining=DWORD(value)-now;
    return packet>0 && (value>>32)==static_cast<uint64_t>(epoch) && remaining>0 && remaining<=500;
}
static bool cutMoveFocusCurrent(LPARAM packet,LPARAM epoch,DWORD now,HWND menu,HWND foreground,bool visible,bool editing) {
    return menu && foreground==menu && !visible && !editing && focusRequestCurrent(packet,epoch,now);
}
static constexpr DWORD gradientStyle=WS_POPUP|WS_SYSMENU;
static constexpr DWORD gradientExStyle=WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE;

static void checkGradientCanvasFocus(HWND front,ULONGLONG now){
    if(!gradientFocusRecovery.due(now))return;
    const auto owner=gradientOwner.hwnd;
    const auto canvas=GradientNavigation::keyboardCanvas(window,owner);
    if(!canvas || canvas!=gradientCanvas.view.canvas || !gradientCanvas.view.current() ||
        GetAncestor(canvas,GA_ROOT)!=front || !gradientOwner.alive())return;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(GetWindowThreadProcessId(front,nullptr),&info) || info.hwndActive!=front)return;
    if(info.hwndCaret || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize || (info.flags&0x1e)){
        gradientFocusRecovery.observe(nullptr,nullptr);return;
    }
    const HWND focus=info.hwndFocus;
    if(focus==canvas || (focus && IsChild(canvas,focus))){
        // Even an unchanged focus HWND can have a new IME context after editing a field.
        if(gradientFocusRecovery.canvas==canvas && gradientFocusRecovery.focus==focus && gradientFocusRecovery.attempts)return;
    }
    gradientFocusRecovery.observe(canvas,focus);
    const auto control=static_cast<HWND>(GetPropW(owner,L"PhotoshopMenu.InputContext.Window.v1"));
    if(!control || !GradientNavigation::windowClass(control,L"PhotoshopMenu.InputContext.v1") ||
        reinterpret_cast<ULONG_PTR>(GetPropW(control,L"PhotoshopMenu.InputContext.Owner.v1"))!=backendParent)return;
    const auto nonce=reinterpret_cast<ULONG_PTR>(GetPropW(control,L"PhotoshopMenu.InputContext.Nonce.v1"));
    if(!nonce || !gradientFocusRecovery.request(now))return;
    static const UINT message=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Control.v1");
    // The Photoshop thread revalidates foreground, editor identity and input
    // before changing focus. Waiting here would also hold up overlay drawing.
    if(!message || !PostMessageW(control,message,(nonce<<8)|GradientNavigation::focusCanvasOperation,reinterpret_cast<LPARAM>(window)))
        --gradientFocusRecovery.attempts;
}

// A MenuHost process owns one main HWND. Protect its input context while
// navigating and return the same context to the next editable field.
static void windowNavigationIme(HWND hwnd,bool browsing){
    static InputContextTsf ime;
    static HIMC previous=nullptr;
    static bool checking=false;
    static bool engaged=false;
    static ULONGLONG nextCheck=0;
    if(checking || (!browsing && !engaged))return;
    checking=true;
    if(browsing){
        if(GetFocus()==hwnd && GetForegroundWindow()==hwnd){
            engaged=true;
            if(GetTickCount64()>=nextCheck){
                nextCheck=GetTickCount64()+100;
                if(!ime.currentDisabled() && ime.restore())ime.start();
            }
            if(HIMC current=ImmGetContext(hwnd)){
                ImmReleaseContext(hwnd,current);
                if(auto detached=ImmAssociateContext(hwnd,nullptr))previous=detached;
            }
        }
    }else{
        const bool restoredTsf=ime.restore();nextCheck=0;
        if(previous){
            if(auto current=ImmGetContext(hwnd)){ImmReleaseContext(hwnd,current);previous=nullptr;}
            else{
                ImmAssociateContext(hwnd,previous);
                if(auto restored=ImmGetContext(hwnd)){ImmReleaseContext(hwnd,restored);previous=nullptr;}
            }
        }
        engaged=!restoredTsf || previous!=nullptr;
    }
    checking=false;
}
static void gradientKeyboardFocus(){
    static bool previousInput=false;
    static ULONGLONG returnAt=0;
    const auto now=GetTickCount64();
    const bool input=GImGui->PlatformImeData.WantTextInput;
    windowNavigationIme(window,!input);
    const HWND front=GetForegroundWindow();
    const bool idle=!input && !ImGui::IsAnyMouseDown() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    if(idle && gradientCanvas.view.current() && !gradientLoadingEpoch && !gradientDockMoving){
        if(GetPropW(window,GradientNavigation::editorIdleProperty)!=gradientOwner.hwnd)
            SetPropW(window,GradientNavigation::editorIdleProperty,gradientOwner.hwnd);
    }else RemovePropW(window,GradientNavigation::editorIdleProperty);
    if(previousInput && !input)returnAt=0;
    const bool returnToHost=idle && front==window && IsWindowEnabled(gradientOwner.hwnd);
    if(input && !previousInput && front!=window && gradientOwner.foreground(front) &&
       GetAncestor(front,GA_ROOTOWNER)==gradientOwner.hwnd){
        SetForegroundWindow(window);
    }else if(returnToHost && now>=returnAt && gradientOwner.usable() && gradientOwner.alive()){
        const auto workspace=GetAncestor(gradientCanvas.view.canvas,GA_ROOT);
        SetForegroundWindow(workspace && gradientOwner.foreground(workspace)?workspace:gradientOwner.hwnd);
        returnAt=now+350;
    }
    if(idle && !gradientFocusing && !GradientNavigation::held() && front!=window && gradientOwner.foreground(front))
        checkGradientCanvasFocus(front,now);
    else gradientFocusRecovery={};
    if(!returnToHost)returnAt=0;
    previousInput=input;
}
static SIZE gradientMinimum(UINT dpi){
    return {MulDiv(GradientPanel::minWidth+GradientPanel::pickerWidth+int(menuPanelGap),dpi,96),
        MulDiv(std::max(GradientPanel::overlayHeight,GradientPanel::pickerHeight),dpi,96)};
}
static RECT gradientWindowBounds(RECT work,UINT dpi) {
    const LONG inset=MulDiv(int(2*menuPanelGap),dpi,96);
    const auto minimum=gradientMinimum(dpi);
    const LONG width=std::max(minimum.cx,std::min<LONG>(MulDiv(604,dpi,96),work.right-work.left-2*inset));
    const LONG height=minimum.cy;
    const LONG x=work.left+std::max(0L,(work.right-work.left-width)/2),y=work.top+std::max(0L,(work.bottom-work.top-height)/2);
    return {x,y,x+width,y+height};
}
// A type click can still own capture when the first key-down is delivered.
// Once the preview acknowledges it, yield to a still-held canvas gesture.
// Never synthesize a key or change focus from the timer.
static bool heldGradientCanvasNavigation(HWND hwnd,HWND front){
    if(!gradientCanvas.legacyPreview || gradientFocusing ||
       gradientViewDirty || gradientPanel.viewWaiting || !gradientPanel.overlay ||
       GetPropW(hwnd,GradientNavigation::editorIdleProperty)!=gradientOwner.hwnd ||
       !GradientNavigation::held() || (GetAsyncKeyState(VK_SHIFT)&0x8000) ||
       ((GetAsyncKeyState(VK_MENU)|GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_LWIN)|
         GetAsyncKeyState(VK_RWIN)|GetAsyncKeyState(VK_CAPITAL))&0x8000))return false;
    const auto canvas=GradientNavigation::keyboardCanvas(hwnd,gradientOwner.hwnd);
    if(!canvas || GetAncestor(canvas,GA_ROOT)!=front)return false;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    return GetGUIThreadInfo(GetWindowThreadProcessId(front,nullptr),&info) &&
        info.hwndActive==front && !(info.flags&0x1e) && !info.hwndCaret && !info.hwndMenuOwner &&
        !info.hwndCapture && !info.hwndMoveSize &&
        (info.hwndFocus==canvas || info.hwndFocus==gradientCanvas.view.image);
}
static std::optional<LRESULT> gradientWindowMessage(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_KILLFOCUS ||
       (msg==WM_KEYDOWN && wp==VK_TAB))RemovePropW(hwnd,GradientNavigation::editorIdleProperty);
    if(msg==WM_SETFOCUS && gradientPanel.overlay && ImGui::GetCurrentContext())
        windowNavigationIme(hwnd,!GImGui->PlatformImeData.WantTextInput);
    if(gradientAwaitingPointer && (msg==WM_MOUSEMOVE || (msg==WM_TIMER && wp==gradientOwnerTimer))){
        const HWND front=GetForegroundWindow();
        DWORD_PTR valid=0;
        if(!IsWindowVisible(gradientAnchor) || (front!=gradientAnchor && !gradientOwner.foreground(front)) ||
           !SendMessageTimeoutW(gradientAnchor,WM_APP+36,0,gradientLoadingEpoch,SMTO_ABORTIFHUNG,100,&valid) || !valid){
            gradientAwaitingPointer=false;gradientLoadingEpoch=0;
            KillTimer(hwnd,gradientOwnerTimer);ShowWindow(hwnd,SW_HIDE);
            SetWindowLongPtrW(hwnd,GWLP_HWNDPARENT,0);return 0;
        }
        POINT at{};GetCursorPos(&at);
        if(WindowFromPoint(at)!=hwnd)gradientPointerWasOutside=true;
        else if(gradientPointerWasOutside && !((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000) &&
                SendMessageW(gradientAnchor,WM_APP+37,0,gradientLoadingEpoch)){
            gradientAwaitingPointer=false;
            frameDirty=true;
        }
        return 0;
    }
    if(msg==WM_SETCURSOR && gradientPanel.overlay && LOWORD(lp)==HTCLIENT){
        POINT at{};if(GetCursorPos(&at) && ScreenToClient(hwnd,&at) && PtInRect(&gradientPanel.moveGrip,at)){
            SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));return TRUE;
        }
    }
    if(gradientAwaitingPointer && msg==WM_SETCURSOR && LOWORD(lp)==HTCLIENT){
        SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;
    }
    const bool localKey=msg>=GradientNavigation::editKeyFirst && msg<GradientNavigation::editKeyFirst+GradientNavigation::EditKeyCount;
    if(msg==GradientNavigation::editKeyFirst+GradientNavigation::CompareUp && gradientOwner.hwnd==reinterpret_cast<HWND>(wp)){
        gradientPanel.compare(false);return 0;
    }
    const bool navigation=msg==GradientNavigation::navigationDown;
    if(localKey || navigation || msg==GradientNavigation::applyOverlay || msg==GradientNavigation::deleteStops){
        const HWND front=GetForegroundWindow();
        if(front==reinterpret_cast<HWND>(lp) && gradientOwner.hwnd==reinterpret_cast<HWND>(wp) &&
           (front==hwnd || gradientOwner.foreground(front)) && IsWindowVisible(hwnd) &&
           gradientPanel.overlay && !gradientViewDirty && !gradientPanel.viewWaiting && !gradientLoadingEpoch &&
           !gradientDockMoving && gradientCanvas.active<0 && gradientPanel.gesture==GradientPanel::none &&
           !GetCapture() && !GradientNavigation::sampling(hwnd) && (navigation || !GradientNavigation::held()) &&
           ImGui::GetCurrentContext() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
           !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)){
            if(navigation){
                // The hook can notify us before GetAsyncKeyState reflects
                // the down. Give the first drag directly to Photoshop.
                gradientCanvas.suspendPointer();
                if(gradientCanvas.legacyPreview && (gradientPanel.phase=="preview" ||
                   (gradientPanel.phase=="editing" && gradientPanel.pending)) && !gradientFocusing &&
                   GetPropW(hwnd,GradientNavigation::editorIdleProperty)==gradientOwner.hwnd &&
                   GetAncestor(GradientNavigation::keyboardCanvas(hwnd,gradientOwner.hwnd),GA_ROOT)==front){
                    invalidateGradientView();
                    startGradientTracking();
                }
            }else if(localKey && gradientPanel.editable()){
                switch(msg-GradientNavigation::editKeyFirst){
                case GradientNavigation::Undo:gradientPanel.undoDraft(-1);break;
                case GradientNavigation::Redo:gradientPanel.undoDraft(1);break;
                case GradientNavigation::SelectAll:gradientPanel.selectAll();break;
                case GradientNavigation::Left:gradientPanel.nudge(-4);break;
                case GradientNavigation::Right:gradientPanel.nudge(4);break;
                case GradientNavigation::CoarseLeft:gradientPanel.nudge(-41);break;
                case GradientNavigation::CoarseRight:gradientPanel.nudge(41);break;
                case GradientNavigation::CompareDown:gradientPanel.compare(true);break;
                }
            }else if(msg==GradientNavigation::applyOverlay)gradientPanel.finish(true);
            else if(gradientPanel.editable()){gradientPanel.remove();gradientPanel.flush(true);}
        }
        return 0;
    }
    if(msg==GradientNavigation::cancelSample || (GradientNavigation::sampling(hwnd) &&
        ((msg==WM_KEYDOWN && wp==VK_ESCAPE) || msg==WM_RBUTTONDOWN))){stopGradientSample();return 0;}
    if(msg==WM_APP+33 && gradientWindow){
        invalidateGradientView();
        if(wp && gradientPanel.overlay)SetTimer(hwnd,gradientReleaseTimer,20,nullptr);
        return 0;
    }
    if(msg==GradientNavigation::navigationUp){
        if(gradientPanel.overlay && gradientOwner.hwnd==reinterpret_cast<HWND>(wp) &&
           GetForegroundWindow()==reinterpret_cast<HWND>(lp))
            SetTimer(hwnd,gradientReleaseTimer,20,nullptr);
        return 0;
    }
    if(msg==WM_TIMER && wp==gradientReleaseTimer){
        // Let Photoshop process the release first. Re-check the live state:
        // a new pan, a held mouse button or a focus change cancels the shortcut.
        KillTimer(hwnd,gradientReleaseTimer);
        if(!gradientFocusing && !gradientOwner.hidden && gradientPanel.overlay &&
           gradientPanel.editable() && !gradientLoadingEpoch && !gradientGestureHeld() &&
           gradientOwner.foreground(GetForegroundWindow()) && gradientOwner.alive() &&
           gradientOwner.usable() && !GradientNavigation::sampling(hwnd) && !GetCapture()){
            frameDirty=true;
            if(gradientViewDirty && !gradientGeometryCheck && gradientRefreshAt){
                gradientNavigationUntil=0;
                gradientRefreshAt=GetTickCount64();
                if(!gradientPanel.viewWaiting)requestGradientView(true);
            }
        }
        return 0;
    }
    if(msg==WM_CAPTURECHANGED)gradientDockMoving=false;
    if(gradientPanel.overlay && (msg==WM_LBUTTONDOWN || msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP)){
        POINT at{short(LOWORD(lp)),short(HIWORD(lp))};
        if(msg==WM_LBUTTONDOWN && PtInRect(&gradientPanel.moveGrip,at)){
            gradientDockOffset=at;SetCapture(hwnd);gradientDockMoving=GetCapture()==hwnd;return 0;
        }
        if(gradientDockMoving){
            if(msg==WM_LBUTTONUP){ReleaseCapture();gradientDockMoving=false;return 0;}
            if(GetCursorPos(&at)){
                RECT frame{};GetWindowRect(hwnd,&frame);
                positionGradientDock(frame,{at.x-gradientDockOffset.x,at.y-gradientDockOffset.y},gradientWorkArea(gradientCanvas.view.clip));
                if(SetWindowPos(hwnd,nullptr,frame.left,frame.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE))gradientDockMoved=true;
            }
            return 0;
        }
    }
    if(gradientLoadingEpoch && !gradientPanel.ready() &&
       (msg==WM_CLOSE || (msg==WM_KEYDOWN && wp==VK_ESCAPE) ||
        (msg==WM_TIMER && wp==gradientOwnerTimer && (!IsWindowVisible(gradientAnchor) || !gradientOwner.alive())))){
        if(msg!=WM_TIMER)PostMessageW(gradientAnchor,WM_APP+35,0,gradientLoadingEpoch);
        DestroyWindow(hwnd);return 0;
    }
    if(msg==WM_TIMER && wp==gradientOwnerTimer){
        if(!gradientPanel.dismissRequested && (!gradientLoadingEpoch || gradientPanel.ready())){
            if(gradientPanel.phase=="preview" || gradientPanel.phase=="editing"){
                const auto front=GetForegroundWindow();
                if(heldGradientCanvasNavigation(hwnd,front))
                    gradientWindowMessage(hwnd,GradientNavigation::navigationDown,
                        reinterpret_cast<WPARAM>(gradientOwner.hwnd),reinterpret_cast<LPARAM>(front));
            }
            gradientOwner.update(hwnd);
        }
        return 0;
    }
    if(msg==WM_CLOSE && gradientPanel.ready()){cancelGradientEditor();return 0;}
    if(msg==WM_KEYDOWN && wp==VK_ESCAPE && gradientPanel.ready() &&
        (!ImGui::GetCurrentContext() || !ImGui::GetIO().WantTextInput)){
        cancelGradientEditor();return 0;
    }
    if(msg==WM_MOUSEACTIVATE && gradientPanel.overlay && LOWORD(lp)==HTCLIENT &&
        gradientOwner.foreground(GetForegroundWindow()))return MA_NOACTIVATE;
    if(msg==WM_APP+32){DestroyWindow(hwnd);return 0;}
    if(msg==WM_NCCALCSIZE || msg==WM_NCPAINT)return 0;
    if(msg==WM_NCACTIVATE)return DefWindowProcW(hwnd,msg,wp,-1);
    if(msg==WM_NCHITTEST){
        POINT point={short(LOWORD(lp)),short(HIWORD(lp))};
        RECT client{};
        if(ScreenToClient(hwnd,&point) && GetClientRect(hwnd,&client))
            return HTCLIENT;
    }
    if(msg==WM_GETMINMAXINFO){
        auto* limits=reinterpret_cast<MINMAXINFO*>(lp);
        const auto minimum=gradientMinimum(UINT(std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd))));
        limits->ptMinTrackSize={minimum.cx,minimum.cy};
        return 0;
    }
    return std::nullopt;
}

static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(menuToolsVisible() && (msg==WM_LBUTTONUP || msg==WM_CAPTURECHANGED))menuTools.finishTableColumnDrag();
    const bool inspection=msg==WM_APP+11 || msg==WM_APP+18 || msg==WM_APP+19 || msg==WM_APP+24 ||
        msg==WM_APP+27 || msg==WM_APP+28 || msg==WM_APP+29 || msg==WM_APP+36;
    if((msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST) || (msg>=WM_KEYFIRST && msg<=WM_KEYLAST) ||
       (msg>=WM_IME_STARTCOMPOSITION && msg<=WM_IME_COMPOSITION)){
        frameDirty=true;
        inputAnimationUntil=GetTickCount64()+120;
    }else if((msg>=WM_APP && !inspection) || msg==WM_SHOWWINDOW || msg==WM_SIZE || msg==WM_MOVE ||
             msg==WM_DPICHANGED || msg==WM_PAINT || msg==WM_ACTIVATE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS ||
             msg==WM_CAPTURECHANGED || msg==WM_DISPLAYCHANGE || msg==WM_SETTINGCHANGE){
        frameDirty=true;
    }
    if(msg==WM_KILLFOCUS || msg==WM_DESTROY || (msg==WM_SHOWWINDOW && !wp))windowNavigationIme(hwnd,false);
    if(gradientWindow){
        if(const auto result=gradientWindowMessage(hwnd,msg,wp,lp))return *result;
    }
    if(msg==WM_APP+31){
        if(IsWindowVisible(hwnd) && GetForegroundWindow()==hwnd && lp==menuEpoch)return AllowSetForegroundWindow(static_cast<DWORD>(wp));
        return FALSE;
    }
    // Own both halves even when cancellation hides the window before the up.
    // The global hook normally handles this, but client blank space must also
    // work when the hook is being renewed or the menu receives input directly.
    static bool rightCancelOwned=false;
    if(stabilityInspection && ((msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST) || (msg>=WM_KEYFIRST && msg<=WM_KEYLAST)))return 0;
    if(msg==WM_RBUTTONUP && rightCancelOwned){rightCancelOwned=false;return 0;}
    if(!gradientWindow && editorColors.sampleWindow &&
       editorColors.message(hwnd,msg,wp,lp,menuTools.active && !holdFinished && !taskBusy && !busyFeedback &&
           !menuTools.composingText() && editorColors.sampleTarget.epoch==menuEpoch &&
           editorColors.sampleTarget.revision==menuTools.revision)){
        frameDirty=true;
        if(msg==WM_RBUTTONDOWN)rightCancelOwned=true;
        return 0;
    }
    if(ImGui::GetCurrentContext() && shapeEyedropMessage(msg,wp,lp)){
        if(msg==WM_RBUTTONDOWN)rightCancelOwned=true;
        return 0;
    }
    if(!gradientWindow && msg==WM_SETCURSOR && LOWORD(lp)==HTCLIENT && shapeEditor.ready() &&
       !pieAnimating && !gradientLaunching && !globalSettings.visible && !menuToolsVisible()){
        POINT point{};GetCursorPos(&point);
        for(int i=0;i<int(shapeModeRows.size());++i){
            const auto& row=shapeModeRows[i];
            if(PtInRect(&row,point) && (row.top==shapeModeBounds.top || point.y>=row.top+scale) &&
               (shapeEditor.vector || shapeEditor.current().at("kind")==shapePaintKinds[i])){
                SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;
            }
        }
    }
    if(msg==WM_RBUTTONDOWN && IsWindowVisible(hwnd) && (holdMode || taskBusy || busyFeedback)){
        POINT point{short(LOWORD(lp)),short(HIWORD(lp))};
        const bool draftMenu=!taskBusy && !busyFeedback && ClientToScreen(hwnd,&point) && menuTools.ownsDraftContext(point);
        if(!draftMenu){
            rightCancelOwned=true;
            // A later Caps release must not commit during asynchronous cancellation.
            holdFinished=true;pieReady=false;renderedHit=pendingHit=-1;
            hoverTip.reset();tipVisual.reset();
            if(GetCapture()==hwnd)ReleaseCapture();
            if(ImGui::GetCurrentContext())ImGui::ClearActiveID();
            setOpacity(0.f);send("hide");return 0;
        }
    }
    if(msg==WM_WINDOWPOSCHANGED && (reinterpret_cast<WINDOWPOS*>(lp)->flags&SWP_HIDEWINDOW))stopShapeEyedrop();
    if(msg==WM_DISPLAYCHANGE || (msg==WM_WINDOWPOSCHANGED && !(reinterpret_cast<WINDOWPOS*>(lp)->flags&SWP_NOMOVE)))
        updateMenuIconContent(hwnd);
    // SetWindowPos can restore the HWND without sending WM_SHOWWINDOW.
    if(gradientWindow && msg==WM_WINDOWPOSCHANGED){
        if(!IsWindowVisible(hwnd))gradientFramePresented=false;
        setOpacity(gradientFramePresented?1.f:0.f);
    }
    if(msg==WM_APP+23){holdOrigin={static_cast<LONG>(wp),static_cast<LONG>(lp)};holdMoved=false;return 0;}
    if(msg==WM_APP+26){stabilityInspection=wp!=0;stabilityObserveBusy=wp==2;if(stabilityInspection && !stabilityObserveBusy){taskBusy=busyFeedback=taskHasResult=false;taskRecovery.clear();allowed=capable=true;}return 0;}
    if(msg==WM_APP+27){
        if(!stabilityInspection || static_cast<LPARAM>(wp)!=menuEpoch)return 0;
        return (layerMask&15)|((quickMask&127)<<4)|(canExecute()?1<<11:0)|
            (lastVisibleVertices>0?1<<12:0)|(hostSurface.opacity>.05f?1<<13:0)|(panelKind==2?1<<14:0)|(rowEnabled(1)?1<<15:0);
    }
    if(msg==WM_COPYDATA){
        auto* data=reinterpret_cast<COPYDATASTRUCT*>(lp);
        // 128 pattern names of 128 characters may exceed 64KiB after JSON
        // escaping. Keep a bound that covers the validated editor schema.
        constexpr ULONG_PTR openTag=0x4d4f504e;
        if(!data || (data->dwData!=0x53485045 && data->dwData!=0x4d435458 && data->dwData!=openTag) ||
           !data->lpData || data->cbData<2 || data->cbData>256*1024)return FALSE;
        try {auto* text=static_cast<const char*>(data->lpData);const auto value=Json::parse(text,text+data->cbData-1);
            if(data->dwData==openTag){
                if(text[data->cbData-1]!='\0' || !value.is_object() ||
                   !value.at("flags").is_number_unsigned() || !value.at("epoch").is_number_unsigned())return FALSE;
                const auto flags=value.at("flags").get<WPARAM>();
                const auto epoch=value.at("epoch").get<uint64_t>();
                if(epoch<=static_cast<uint64_t>(menuEpoch) || epoch>INT64_MAX)return FALSE;
                const bool clipboard=(flags&(1ull<<59))!=0;
                if(!clipboard && !value.at("shape").is_object())return FALSE;
                const auto origin=value.find("origin");
                POINT at{};
                if(origin!=value.end()){
                    if(clipboard || !(flags&16) || !origin->is_array() || origin->size()!=2 ||
                       !(*origin)[0].is_number_integer() || !(*origin)[1].is_number_integer())return FALSE;
                    for(const auto& coordinate:*origin)
                        if(coordinate.is_number_unsigned() && coordinate.get<uint64_t>()>INT32_MAX)return FALSE;
                    const auto x=(*origin)[0].get<int64_t>(),y=(*origin)[1].get<int64_t>();
                    if(x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX)return FALSE;
                    at={static_cast<LONG>(x),static_cast<LONG>(y)};
                }
                applyMenuOpenFlags(flags,static_cast<LPARAM>(epoch));
                if(origin!=value.end())holdOrigin=at;
                if(!clipboard){
                    try{shapeEditor.prepare(value.at("shape"));expandCurrentShapeFill();}
                    catch(...){shapeEditor.prepare(Json{{"available",false}});}
                }
                frameDirty=true;
                return TRUE;
            }
            if(data->dwData==0x4d435458){
                const bool resume=value.value("resume",false);
                const bool hoverReturn=value.value("hover_return",false);
                const bool busyWake=value.value("busy_wake",false);
                if(!IsWindowVisible(hwnd) || value.value("epoch",0)!=menuEpoch || taskBusy)return FALSE;
                if(busyWake && (hoverReturn || !busyMenuWake || !completionReady() || !returnInputsIdle() ||
                    value.value("next_epoch",LPARAM(0))!=menuEpoch+1))return FALSE;
                if(hoverReturn && (!(shapeReturning || hoverReturnConfirmed) || !completionReady() || inputFocused || panelKind!=2 ||
                    maskPreviewStarted || (GetAsyncKeyState(VK_CAPITAL)&0x8000) || (GetAsyncKeyState(VK_LBUTTON)&0x8000) ||
                    (GetAsyncKeyState(VK_RBUTTON)&0x8000) || value.value("next_epoch",LPARAM(0))!=menuEpoch+1))return FALSE;
                // Success feedback now closes; old restore packets cannot reopen it.
                if(resume || (!hoverReturn && !busyWake && (shapeEditor.dirty || holdFinished || busyFeedback)))return FALSE;
                const auto flags=value.value("flags",uint64_t(0));
                layerAware=true;layerMask=(flags>>8)&15;layerKind=(flags>>12)&15;
                layerBackground=(flags&(1u<<16))!=0;layerCount=(flags>>17)&255;
                layerLocked=(flags&(1u<<25))!=0;layerCrossParents=(flags&(1u<<26))!=0;quickMask=(flags>>32)&127;
                textSourceLayer=(flags&(1ull<<58))!=0;
                tableSourceLayer=textSourceLayer && (flags&(1ull<<60))!=0;
                shapeEditor.prepare(value.at("shape"));hoverTip.reset();tipVisual.reset();renderedHit=pendingHit=-1;pieReady=false;
                if(hoverReturn || busyWake){menuEpoch=value.at("next_epoch").get<LPARAM>();shapeReturning=hoverReturnConfirmed=busyMenuWake=false;
                    busyFeedback=taskHasResult=taskFailed=false;completionStarted=0;notice.clear();taskError.clear();previewProgress.clear();
                    shapePanelOpen=shapeAutoExpanded=false;shapeExpansion={};shapeHoverReady=false;holdFinished=false;pinned=true;allowed=capable&&!taskBusy;}
                const bool mapReported=value.contains("gradient_map") && value.at("gradient_map")==true;
                gradientMapMenuEpoch=!hoverReturn && !busyWake && mapReported && panelKind==2 && !inputFocused &&
                    layerKind==7 && layerCount==1 && !layerLocked && !layerBackground?menuEpoch:0;
                if(!shapePanelOpen && !shapeExpansion.epoch)expandCurrentShapeFill();
            }else {shapeEditor.prepare(value);expandCurrentShapeFill();}
        }
        catch(...) {
            if(data->dwData==openTag)return FALSE;
            if(data->dwData==0x4d435458)gradientMapMenuEpoch=0;
            shapeEditor.prepare(Json{{"available",false}});
        }
        frameDirty=true;
        return TRUE;
    }
    if(msg==WM_APP+22){
        if(IsWindowVisible(hwnd) && !holdFinished){commitShapeDraft();holdFinished=true;pieReady=false;setOpacity(0.f);}
        return 0;
    }
    if (msg==WM_APP+21) {
        if (IsWindowVisible(hwnd)) finishHold({static_cast<LONG>(wp),static_cast<LONG>(lp)},true);
        return 0;
    }
    if (msg==WM_APP+11) return renderedFrames;
    // Read-only diagnostic used by the real SetWindowPos lifecycle regression.
    if (msg==WM_APP+18) return static_cast<LRESULT>(std::lround(hostSurface.opacity*1000));
    if (msg==WM_APP+19) return (busyFeedback?1:0)|(taskBusy?2:0);
    // Read-only success feedback expiry. The backend waits for preview/guard
    // release, then hides this window without querying Photoshop or replaying actions.
    if (msg==WM_APP+24) return IsWindowVisible(hwnd) && !gradientLaunching && completionReady() && (!busyMenuWake || returnInputsIdle());
    if (msg==WM_APP+28) return (shapeReturning || hoverReturnConfirmed)?2:busyMenuWake?1:0;
    if(msg==WM_APP+29)return (menuTools.active?1:0)|(menuTools.ready?2:0)|(menuTools.pending?4:0)|
        (menuTools.mode=="split"?8:0)|(!menuTools.revision.empty()?16:0)|(!menuTools.error.empty()?32:0)|(menuTools.split.count<<8);
    if(msg==WM_APP+35){
        if(gradientLaunching && menuEpoch==lp && IsWindowVisible(hwnd)){setOpacity(0.f);send("hide");}
        return 0;
    }
    if(msg==WM_APP+36 || msg==WM_APP+37){
        if(!gradientOffered || menuEpoch!=lp || !IsWindowVisible(hwnd) || !shapeGradientReady() ||
           shapeHoverMode!=1 || shapeEditor.current().at("kind")!="gradient" || shapeEditor.dirty || maskPreviewStarted)return FALSE;
        if(msg==WM_APP+37)openShapeGradient();
        return TRUE;
    }
    if(msg==WM_APP+42){frameDirty=true;return 0;}
    if (msg==WM_APP+25 || msg==WM_APP+41) {
        // The foreground menu process can hand activation back to its owner;
        // the backend process often cannot, especially after a native script.
        HWND target=reinterpret_cast<HWND>(wp),owner=GetWindow(hwnd,GW_OWNER),fg=GetForegroundWindow();
        if(msg==WM_APP+41){
            if(!cutMoveFocusCurrent(lp,menuEpoch,GetTickCount(),hwnd,fg,IsWindowVisible(hwnd)!=FALSE,menuTools.active))return FALSE;
        }else if(lp && (!focusRequestCurrent(lp,menuEpoch,GetTickCount()) || !menuTools.active || !IsWindowVisible(hwnd)))return FALSE;
        DWORD pid=0;GetWindowThreadProcessId(fg,&pid);wchar_t name[64]{};GetClassNameW(target,name,64);
        if(target!=owner || !IsWindow(target) || !IsWindowEnabled(target) || IsIconic(target) ||
           wcscmp(name,L"Photoshop")!=0 || pid!=GetCurrentProcessId())return FALSE;
        SetForegroundWindow(target);
        return GetForegroundWindow()==target;
    }
    if (msg==WM_APP+17) {applyMenuOpenFlags(wp,lp);return 0;}
    if (msg==WM_APP+13) {pieAnchorX=-1;shapePanelRight=false;shapeDirectGradient=true;menuEpoch=lp;setHoldMode(wp!=0);return 0;}
    if (msg==WM_APP+16) {pinned=wp!=0;return 0;}
    if (msg==WM_APP+14) {
        POINT point{};
        if (IsWindowVisible(hwnd) && GetCursorPos(&point)) finishHold(point);
        return 0;
    }
    if (msg==WM_APP+12) {gradientMapMenuEpoch=0;panelKind=wp<=4?static_cast<int>(wp):0;inputFocused=lp!=0;resetMenu();return 0;}
    if (msg==WM_APP) {
        std::unique_ptr<Json> event(reinterpret_cast<Json*>(lp));
        try { accept(*event); } catch (const std::exception& error) { notice=error.what(); }
        if(!gradientWindow)updateCapsMenuKeys();
        return 0;
    }
    if (msg==WM_APP+10) { contextMode=wp!=0;resetMenu();return 0; }
    if(msg==WM_NCHITTEST && !gradientWindow && menuTools.active && menuTools.mode=="typeset" && !menuTools.maximized &&
       !menuTools.windowResize){
        RECT bounds{};
        const POINT point={short(LOWORD(lp)),short(HIWORD(lp))};
        if(GetWindowRect(hwnd,&bounds)){
            const RECT frame=MenuToolsPanel::typesetFrame(bounds,ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd));
            if(!PtInRect(&frame,point))return HTTRANSPARENT;
        }
    }
    if (msg==WM_SHOWWINDOW) {
        opened=wp!=0;
        if(!opened)gradientMapMenuEpoch=0;
        const bool keepTypeset=menuTools.active && menuTools.mode=="typeset" && !holdFinished;
        if(!opened)menuTools.closeFontSamples();
        if(gradientWindow){
            setOpacity(opened && gradientFramePresented?1.f:0.f);
            if(!opened){
                gradientFramePresented=false;
                gradientCanvas.hide();
                gradientPanel.gesture=GradientPanel::none;
                closePopups();
                if(GetCapture()==hwnd)ReleaseCapture();
            }
        }
        else if (keepTypeset) {
            if(!opened)closePopups();
            setOpacity(opened?1.f:0.f);
        } else if (opened) {
            resetMenu();pieStarted=0;setOpacity(holdMode?0.f:1.f);
        } else {
            shapeEditor.rememberChanges();
            stopShapeEyedrop();
            busyMenuWake=false;
            // Keep the composition surface attached while the HWND hides.
            // The next frame selects transparent pie or opaque regular mode.
            holdFinished=true;pieReady=false;holdRows={};labelRows={};quickRows={};closePopups();
            // Closing during a slider drag must not leave an invisible window
            // owning mouse capture. WM_CAPTURECHANGED clears the Win32 backend's
            // tracked buttons; no input is synthesized or sent to Photoshop.
            if(GetCapture()==hwnd)ReleaseCapture();
            if(ImGui::GetCurrentContext())ImGui::ClearActiveID();
            setOpacity(0.f);
        }
    }
    if (!gradientWindow && menuTools.windowResizeMessage(hwnd,msg,wp)) return true;
    if (!gradientWindow && msg==WM_SETCURSOR && LOWORD(lp)==HTCLIENT &&
        menuToolsVisible() && menuTools.applyCanvasCursor(hwnd))return TRUE;
    if(!gradientWindow && ImGui::GetCurrentContext() && (msg==WM_SETFOCUS || msg==WM_INPUTLANGCHANGE)){
        if(msg==WM_SETFOCUS && menuTools.mode=="typeset" && GImGui->PlatformImeData.WantTextInput){
            if(const auto ime=ImmGetContext(hwnd))ImmReleaseContext(hwnd,ime);
            else ImmAssociateContextEx(hwnd,nullptr,IACE_DEFAULT);
        }
        windowNavigationIme(hwnd,!GImGui->PlatformImeData.WantTextInput);
    }
    if(!gradientWindow && menuTools.mode=="typeset" && ImGui::GetCurrentContext()){
        if(msg==WM_KILLFOCUS || msg==WM_IME_ENDCOMPOSITION)menuTools.imeComposing=false;
        if(GetFocus()==hwnd && GImGui->PlatformImeData.WantTextInput){
            if(msg==WM_IME_STARTCOMPOSITION)menuTools.imeComposing=true;
            if(msg==WM_IME_CHAR && IsWindowUnicode(hwnd)){
                ImGui::GetIO().AddInputCharacterUTF16(static_cast<ImWchar16>(wp));
                return 0;
            }
            if(msg==WM_IME_COMPOSITION && (lp&GCS_RESULTSTR)){
                if(const auto ime=ImmGetContext(hwnd)){
                    const LONG size=ImmGetCompositionStringW(ime,GCS_RESULTSTR,nullptr,0);
                    std::wstring committed;
                    if(size>0 && size<=80000 && size%sizeof(wchar_t)==0){
                        committed.resize(size/sizeof(wchar_t));
                        if(ImmGetCompositionStringW(ime,GCS_RESULTSTR,committed.data(),size)!=size)committed.clear();
                    }
                    ImmReleaseContext(hwnd,ime);
                    if(!committed.empty()){
                        for(const auto unit:committed)ImGui::GetIO().AddInputCharacterUTF16(unit);
                        return 0;
                    }
                }
            }
        }
    }
    if(!gradientWindow && (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK))publishCapsMenuKeys(false);
    // D-3: Handle Esc directly on our own menu window when pinned & not editing text (resilient if LL hook drops).
    if(!gradientWindow && msg==WM_KEYDOWN && wp==VK_ESCAPE && (lp&0x40000000L)==0 &&
       IsWindowVisible(hwnd) && !menuTools.active &&
       (!ImGui::GetCurrentContext() || (!ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)))) {
        send("hide");
        return 0;
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd,msg,wp,lp)) return true;
    switch (msg) {
    case WM_SIZE:
        if(wp==SIZE_MINIMIZED)queuedTypesetResize={};
        else if(!gradientWindow && menuToolsVisible() && menuTools.mode=="typeset")
            queuedTypesetResize={LOWORD(lp),HIWORD(lp)};
        else {queuedTypesetResize={};resizeTargets(LOWORD(lp),HIWORD(lp));}
        return 0;
    case WM_DPICHANGED: {
        if(gradientWindow){
            if(gradientPanel.mapMode())gradientDockRegion=-1;
            else if(gradientPanel.overlay)invalidateGradientView();
            return 0;
        }
        const auto* rect=reinterpret_cast<const RECT*>(lp);
        const auto minimum=gradientWindow?gradientMinimum(LOWORD(wp)):SIZE{};
        SetWindowPos(hwnd,nullptr,rect->left,rect->top,std::max(rect->right-rect->left,minimum.cx),
            std::max(rect->bottom-rect->top,minimum.cy),SWP_NOZORDER|SWP_NOACTIVATE); return 0;
    }
    case WM_SYSCOMMAND: if ((wp&0xfff0)==SC_KEYMENU) return 0;break;
    case WM_CLOSE: DestroyWindow(hwnd);return 0;
    case WM_DESTROY:
        if(gradientWindow){endGradientNavigation();gradientCanvas.hide();}
        running=false;PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
