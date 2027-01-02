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
    // After Rotate View, PS 24 can defer activation until the interactive
    // modal exits. Keep the idle editor as the input owner in this case.
    // Its navigation hook, canvas handles and Enter/Esc already support it.
    const bool rotatedPreview=gradientCanvas.legacyPreview && gradientCanvas.view.rotated() &&
        GetPropW(window,GradientNavigation::liveProperty)==gradientOwner.hwnd;
    // On a normal canvas, give the worker a chance to receive the edit
    // before transitioning to the PS window. Never wait for a slow redraw.
    const bool dispatching=gradientCanvas.legacyPreview && gradientPanel.phase=="preview" &&
        gradientPanel.pending && now-gradientPanel.lastSent<80;
    const bool returnToHost=idle && !rotatedPreview && !dispatching &&
        front==window && IsWindowEnabled(gradientOwner.hwnd);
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
    if((!gradientCanvas.legacyPreview && (GetPropW(hwnd,GradientNavigation::liveProperty)==gradientOwner.hwnd ||
       (gradientPanel.phase!="preview" && !gradientPanel.pending))) || gradientFocusing ||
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
// The PS 24 interactive modal accepts changes through its rotation field,
// even when the canvas never captures the mouse. No focus or injected keys.
// Called on the editor thread, never from a low-level mouse hook.
struct GradientRotationField {
    HWND field=nullptr,label=nullptr;
    HWND endpoint=nullptr;
    WPARAM gesture=0;
    POINT origin{};
    int start=0,last=0;
    static bool send(HWND h,UINT msg,WPARAM a,LPARAM b){
        DWORD_PTR result=0;
        return SendMessageTimeoutW(h,msg,a,b,SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,420,&result)!=0;
    }
    static std::wstring text(HWND h){
        wchar_t value[48]{};
        return send(h,WM_GETTEXT,48,reinterpret_cast<LPARAM>(value))?value:L"";
    }
    static bool rotationCaption(HWND caption){
        const auto name=text(caption);
        return GradientNavigation::rotationLabel(name.c_str());
    }
    static HWND localEndpoint(const GradientCanvasPanel::View& view){
        HWND h=static_cast<HWND>(GetPropW(view.owner,L"PhotoshopMenu.InputContext.Window.v1"));
        DWORD pid=0;
        if(!h || GetWindowThreadProcessId(h,&pid)!=GetWindowThreadProcessId(view.canvas,nullptr) ||
           pid!=view.pid || GetPropW(h,GradientNavigation::rotationEndpoint)!=view.owner ||
           !GradientNavigation::windowClass(h,L"PhotoshopMenu.InputContext.v1") ||
           !backendParent || reinterpret_cast<ULONG_PTR>(GetPropW(h,L"PhotoshopMenu.InputContext.Owner.v1"))!=backendParent)return nullptr;
        return h;
    }
    bool replaceLocal(HWND editor,int angle,const GradientCanvasPanel::View& view) const{
        using namespace GradientNavigation;
        static const UINT message=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Control.v1");
        const auto nonce=reinterpret_cast<ULONG_PTR>(GetPropW(endpoint,L"PhotoshopMenu.InputContext.Nonce.v1"));
        const auto pair=angles(last,angle);
        if(!message || !nonce || !pair || localEndpoint(view)!=endpoint ||
           !SetPropW(editor,rotationRequest,reinterpret_cast<HANDLE>(pair)))return false;
        DWORD_PTR result=0;
        const bool ok=SendMessageTimeoutW(endpoint,message,(nonce<<8)|rotateFieldOperation,
            reinterpret_cast<LPARAM>(editor),SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,420,&result)!=0;
        RemovePropW(editor,rotationRequest);
        // A timeout is not evidence that the field was untouched. Never
        // repeat the same update via the cross-process path.
        return ok && result==1;
    }
    // A toolbar read can span several mouse samples. Use the latest point
    // before replacing the selection, without crossing a release or a new drag.
    static void latestPoint(HWND editor,WPARAM serial,POINT& point,bool& end){
        using namespace GradientNavigation;
        MSG next{};
        for(int i=0;!end && i<64;++i){
            if(!PeekMessageW(&next,editor,liveRotate,rotationEnd,PM_NOREMOVE) ||
               next.hwnd!=editor || next.wParam!=serial ||
               (next.message!=rotationMove && next.message!=rotationEnd))break;
            if(!PeekMessageW(&next,editor,next.message,next.message,PM_REMOVE))break;
            point={short(LOWORD(next.lParam)),short(HIWORD(next.lParam))};
            end=next.message==rotationEnd;
        }
    }
    static BOOL CALLBACK find(HWND h,LPARAM ptr){
        if(!IsWindowVisible(h) || !GradientNavigation::windowClass(h,L"Edit"))return TRUE;
        const HWND panel=GetParent(h);
        if(!GradientNavigation::windowClass(panel,L"PSViewC") ||
           !GradientNavigation::windowClass(GetParent(panel),L"OWL.ControlBar"))return TRUE;
        const HWND caption=FindWindowExW(panel,nullptr,L"Static",nullptr);
        if(!caption || !IsWindowVisible(caption))return TRUE;
        if(!rotationCaption(caption))return TRUE;
        auto& self=*reinterpret_cast<GradientRotationField*>(ptr);
        if(self.field){self.field=nullptr;return FALSE;}
        self.field=h;self.label=caption;return TRUE;
    }
    bool valid(HWND editor,WPARAM serial,const GradientCanvasPanel::View& view) const{
        DWORD pid=0;
        const auto thread=GetWindowThreadProcessId(endpoint?endpoint:field,&pid);
        GUITHREADINFO info{sizeof(info)};
        return serial && gesture==serial && (endpoint || field) && pid==view.pid && thread && GetGUIThreadInfo(thread,&info) &&
            !info.hwndCapture && info.hwndFocus==view.canvas && GetForegroundWindow()==view.owner &&
            view.current() && GetPropW(editor,GradientNavigation::liveProperty)==view.owner &&
            GetPropW(editor,GradientNavigation::rotationHold)==reinterpret_cast<HANDLE>(serial) &&
            GetPropW(editor,GradientNavigation::rotationReady)==reinterpret_cast<HANDLE>(serial) &&
            IsWindowEnabled(view.owner) && (endpoint?localEndpoint(view)==endpoint:
            GetAncestor(field,GA_ROOT)==view.owner && GetParent(field)==GetParent(label) &&
            GradientNavigation::windowClass(field,L"Edit") && IsWindowVisible(field) && IsWindowEnabled(field) &&
            IsWindowEnabled(GetParent(field)));
    }
    void update(HWND editor,UINT msg,WPARAM serial,POINT p,const GradientCanvasPanel::View& view){
        const double x=(view.clip.left+view.clip.right)*.5,y=(view.clip.top+view.clip.bottom)*.5;
        if(msg==GradientNavigation::rotationStart){
            *this={};
            if(!serial || !PtInRect(&view.clip,p) || std::hypot(p.x-x,p.y-y)<4 || !view.current() ||
               GetPropW(editor,GradientNavigation::rotationReady)!=reinterpret_cast<HANDLE>(serial))return;
            endpoint=localEndpoint(view);
            if(!endpoint)EnumChildWindows(view.owner,find,reinterpret_cast<LPARAM>(this));
            gesture=serial;origin=p;
            start=last=int(std::round(std::atan2(-view.m[1],view.m[0])*180.0/3.141592653589793));
            if(!valid(editor,serial,view))gesture=0;
            return;
        }
        if(!valid(editor,serial,view)){gesture=0;return;}
        bool end=msg==GradientNavigation::rotationEnd;
        const auto degrees=[&]{
            if(!PtInRect(&view.clip,p) || std::hypot(p.x-x,p.y-y)<4)return last;
            return GradientNavigation::viewDegrees(p.x-x,p.y-y,origin.x-x,origin.y-y,start);
        };
        latestPoint(editor,serial,p,end);
        if(endpoint){
            const int angle=degrees();
            if(angle!=last){
                if(!replaceLocal(editor,angle,view)){gesture=0;return;}
                last=angle;
            }
        }else if(degrees()!=last){
            if(!rotationCaption(label) || text(field)!=std::to_wstring(last)+L"°" ||
               !valid(editor,serial,view) || !send(field,EM_SETSEL,0,-1)){
                gesture=0;return;
            }
            latestPoint(editor,serial,p,end);
            const int angle=degrees();
            if(angle!=last){
                const auto value=std::to_wstring(angle)+L"°";
                if(!valid(editor,serial,view) ||
                   !send(field,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(value.c_str()))){
                    gesture=0;return;
                }
                last=angle;
            }
        }
        if(end)gesture=0;
    }
};

static std::optional<LRESULT> gradientWindowMessage(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_KILLFOCUS ||
       (msg==WM_KEYDOWN && wp==VK_TAB))RemovePropW(hwnd,GradientNavigation::editorIdleProperty);
    if(msg==WM_CHAR && gradientPanel.overlay && ImGui::GetCurrentContext() &&
       GImGui->TempInputId && GImGui->ActiveId==GImGui->TempInputId)
        gradientPanel.numericTick=DWORD(GetMessageTime());
    if(msg==WM_SETFOCUS && gradientPanel.overlay && ImGui::GetCurrentContext())
        windowNavigationIme(hwnd,!GImGui->PlatformImeData.WantTextInput);
    if(gradientAwaitingPointer && msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
    if(gradientAwaitingPointer && (msg==WM_LBUTTONDOWN || msg==WM_MOUSEMOVE || (msg==WM_TIMER && wp==gradientOwnerTimer))){
        const HWND front=GetForegroundWindow();
        DWORD_PTR valid=0;
        if(!IsWindowVisible(gradientAnchor) || (front!=gradientAnchor && !gradientOwner.foreground(front)) ||
           !SendMessageTimeoutW(gradientAnchor,WM_APP+36,0,gradientLoadingEpoch,SMTO_ABORTIFHUNG,100,&valid) || !valid){
            gradientAwaitingPointer=false;gradientLoadingEpoch=0;
            KillTimer(hwnd,gradientOwnerTimer);ShowWindow(hwnd,SW_HIDE);
            SetWindowLongPtrW(hwnd,GWLP_HWNDPARENT,0);return 0;
        }
        const bool click=msg==WM_LBUTTONDOWN;
        POINT at{short(LOWORD(lp)),short(HIWORD(lp))};
        if(click){
            if(!ClientToScreen(hwnd,&at))return 0;
        }else if(!GetCursorPos(&at))return 0;
        if(!click && PointerSeam::transient(at)){gradientPanel.pendingInvitation=-1;return 0;}
        if(WindowFromPoint(at)!=hwnd){gradientPointerWasOutside=true;gradientPanel.pendingInvitation=-1;return 0;}
        if(!ScreenToClient(hwnd,&at))return 0;
        const int route=gradientPanel.invitationHit(at,click,GetTickCount64());
        if(route>=0 && gradientPointerWasOutside && !(GetAsyncKeyState(VK_RBUTTON)&0x8000) &&
                (click || !(GetAsyncKeyState(VK_LBUTTON)&0x8000)) &&
                SendMessageW(gradientAnchor,WM_APP+37,route,gradientLoadingEpoch)){
            gradientPanel.acceptInvitation(route);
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
    static GradientRotationField rotation;
    if(msg==GradientNavigation::rotationStart || msg==GradientNavigation::rotationMove || msg==GradientNavigation::rotationEnd){
        if(!gradientViewDirty && gradientPanel.editable() && !gradientPanel.viewWaiting)
            rotation.update(hwnd,msg,wp,{short(LOWORD(lp)),short(HIWORD(lp))},gradientCanvas.view);
        else rotation={};
        return 0;
    }
    if(msg==GradientNavigation::liveRotate){
        rotation={};
        if(!lp && gradientPausedRotation){
            if(wp!=gradientPausedRotation)return 0;
            gradientPausedRotation=0;
            RemovePropW(hwnd,GradientNavigation::rotationPause);
            RemovePropW(hwnd,GradientNavigation::nativeRotation);
            gradientRefreshAt=GetTickCount64()+20;
            SetTimer(hwnd,gradientReleaseTimer,20,nullptr);
            return 0;
        }
        RemovePropW(hwnd,GradientNavigation::rotationReady);
        if(!lp)RemovePropW(hwnd,GradientNavigation::rotationHold);
        if(GetPropW(hwnd,GradientNavigation::liveProperty)!=gradientOwner.hwnd ||
           !gradientPanel.overlay || !gradientPanel.editable() || !wp)return 0;
        if(lp && (!gradientCanvas.view.current() || gradientViewDirty || gradientPanel.viewWaiting ||
            !gradientOwner.foreground(GetForegroundWindow()) && GetForegroundWindow()!=hwnd))return 0;
        if(lp && gradientCanPauseRotation){
            if(!SetPropW(hwnd,GradientNavigation::rotationPause,reinterpret_cast<HANDLE>(wp)))return 0;
            gradientPausedRotation=unsigned(wp);
            invalidateGradientView();
            startGradientTracking();
            return 0;
        }
        if(lp)SetPropW(hwnd,GradientNavigation::rotationHold,reinterpret_cast<HANDLE>(wp));
        gradientCanvas.hide();
        std::cout<<Json{{"type","gradient.navigate"},{"gesture",unsigned(wp)},{"rotate",true},{"end",!lp},
            {"zoom",false},{"dx",0},{"dy",0},{"dpi",gradientCanvas.view.dpi}}.dump()<<std::endl;
        return 0;
    }
    if(msg==GradientNavigation::liveDrag){
        static POINT origin{};
        static int tool=0;
        static unsigned gestureId=0;
        POINT p{short(LOWORD(lp)),short(HIWORD(lp))};
        if(GetPropW(hwnd,GradientNavigation::liveProperty)!=gradientOwner.hwnd ||
           (GetForegroundWindow()!=hwnd && !gradientOwner.foreground(GetForegroundWindow())) || !gradientCanvas.view.current() ||
           !gradientPanel.overlay || !gradientPanel.editable() || gradientViewDirty ||
           (gradientPanel.viewWaiting && !(gradientPassiveView && (wp=='Z' || (tool=='Z' && wp<=1))))){
            tool=0;return 0;
        }
        // A focus-only read may still be in flight when the first Z click
        // arrives. The live receipt carries a newer verified transform.
        if(gradientPanel.viewWaiting){
            ++gradientViewSerial;
            gradientPanel.viewWaiting=gradientPassiveView=false;
        }
        if(wp=='F'){
            tool=0;
            std::cout<<Json{{"type","gradient.navigate"},{"gesture",++gestureId},{"fit",true},{"zoom",false},
                {"dx",0},{"dy",0},{"end",true},{"dpi",gradientCanvas.view.dpi}}.dump()<<std::endl;
        }else if(wp==VK_SPACE || wp=='Z'){
            origin=p;tool=int(wp);++gestureId;gradientCanvas.suspendPointer();
        }else if(tool && wp<=1){
            const auto& view=gradientCanvas.view;
            std::cout<<Json{{"type","gradient.navigate"},{"gesture",gestureId},{"zoom",tool=='Z'},
                {"dx",p.x-origin.x},{"dy",p.y-origin.y},{"end",wp==1},{"dpi",view.dpi}}.dump()<<std::endl;
            if(wp)tool=0;
        }
        return 0;
    }
    const bool navigation=msg==GradientNavigation::navigationDown;
    if(localKey || navigation || msg==GradientNavigation::applyOverlay || msg==GradientNavigation::deleteStops){
        const HWND front=GetForegroundWindow();
        if(front==reinterpret_cast<HWND>(lp) && gradientOwner.hwnd==reinterpret_cast<HWND>(wp) &&
           (front==hwnd || gradientOwner.foreground(front)) && IsWindowVisible(hwnd) &&
           gradientPanel.overlay && !gradientViewDirty && (!gradientPanel.viewWaiting ||
               (navigation && gradientPassiveView && gradientCanvas.view.current())) && !gradientLoadingEpoch &&
           !gradientDockMoving && gradientCanvas.active<0 && gradientPanel.gesture==GradientPanel::none &&
           !GetCapture() && !GradientNavigation::sampling(hwnd) && (navigation || !GradientNavigation::held()) &&
           ImGui::GetCurrentContext() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
           !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)){
            if(navigation){
                if(gradientPanel.viewWaiting){
                    ++gradientViewSerial;
                    gradientPanel.viewWaiting=gradientPassiveView=false;
                }
                // The hook can notify us before GetAsyncKeyState reflects
                // the down. Give the first drag directly to Photoshop.
                gradientCanvas.suspendPointer();
                // A held rotation key alone has not changed the view. In a live
                // session the first real canvas gesture sends WM_APP+33.
                if(GetPropW(hwnd,GradientNavigation::liveProperty)==gradientOwner.hwnd)return 0;
                // An interactive redrawDocument preview also owns modal history.
                // Hand it back on key-down, before Photoshop can dispatch the
                // first canvas drag to the tool that was active before Z/Space/R.
                if((gradientPanel.phase=="preview" ||
                   (gradientPanel.phase=="editing" && (gradientCanvas.legacyPreview || gradientPanel.pending))) && !gradientFocusing &&
                   GetPropW(hwnd,GradientNavigation::editorIdleProperty)==gradientOwner.hwnd &&
                   GetAncestor(GradientNavigation::keyboardCanvas(hwnd,gradientOwner.hwnd),GA_ROOT)==front){
                    // After a previous gesture has ended the preview, a bare
                    // R can change tools without changing any canvas geometry.
                    // Schedule the release read even in that idle interval.
                    invalidateGradientView();
                    if(gradientPanel.phase=="preview" || gradientPanel.pending)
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
    static ULONGLONG zoomTapUntil=0;
    if(msg==GradientNavigation::navigationUp || msg==GradientNavigation::zoomTapUp){
        if(gradientPanel.overlay && gradientOwner.hwnd==reinterpret_cast<HWND>(wp) &&
           GetForegroundWindow()==reinterpret_cast<HWND>(lp)){
            zoomTapUntil=msg==GradientNavigation::zoomTapUp?GetTickCount64()+100:0;
            SetTimer(hwnd,gradientReleaseTimer,20,nullptr);
        }
        return 0;
    }
    if(msg==WM_TIMER && wp==gradientReleaseTimer){
        // Let Photoshop process the release first. Re-check the live state:
        // a new pan, a held mouse button or a focus change cancels the shortcut.
        KillTimer(hwnd,gradientReleaseTimer);
        const bool zoomTap=std::exchange(zoomTapUntil,0ULL)>GetTickCount64();
        if(!gradientFocusing && !gradientOwner.hidden && gradientPanel.overlay &&
           gradientPanel.editable() && !gradientLoadingEpoch && !gradientGestureHeld() &&
           gradientOwner.foreground(GetForegroundWindow()) && gradientOwner.alive() &&
           gradientOwner.usable() && !GradientNavigation::sampling(hwnd) && !GetCapture()){
            frameDirty=true;
            if(gradientViewDirty && !gradientGeometryCheck && gradientRefreshAt){
                gradientNavigationUntil=0;
                gradientRefreshAt=GetTickCount64();
                if(!gradientPanel.viewWaiting)requestGradientView(true,false,zoomTap);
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

// A button may arrive without a preceding WM_MOUSEMOVE (cursor warp,
// coalescing or a no-activate overlay). Queue its own signed coordinates
// before ImGui consumes the edge. Captured drags may finish outside.
static void queueButtonPosition(HWND hwnd,UINT msg,LPARAM lp){
    if(!((msg>=WM_LBUTTONDOWN && msg<=WM_MBUTTONDBLCLK) ||
         (msg>=WM_XBUTTONDOWN && msg<=WM_XBUTTONDBLCLK)) || !ImGui::GetCurrentContext())return;
    auto& io=ImGui::GetIO();
    POINT at{short(LOWORD(lp)),short(HIWORD(lp))};
    if(io.ConfigFlags&ImGuiConfigFlags_ViewportsEnable){
        RECT client{};
        const bool inside=GetClientRect(hwnd,&client) && PtInRect(&client,at);
        if(!ClientToScreen(hwnd,&at))return;
        if(inside && hwnd==window && !GetCapture())
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
    }
    io.AddMousePosEvent(float(at.x),float(at.y));
}

static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    // Read-only client geometry for the offline VM's pointer acceptance test.
    // Querying a hidden window or a control from a previous frame yields no target.
    if(msg==WM_APP+38){
        static const bool enabled=[]{
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"PX_MENU_QA_GEOMETRY",value,2)==1 && value[0]==L'1';
        }();
        if(!enabled || hwnd!=window || !IsWindowVisible(hwnd) || (lp!=0 && lp!=1))return 0;
        RECT r{};
        if(!gradientWindow && shapeEditor.ready() && !holdFinished && !taskBusy && !busyFeedback){
            if(wp==1)r=shapeEditor.featherBounds;
            if(wp==2)r=shapeEditor.densityBounds;
            if(wp==17)r=shapeEditor.gradientKindBounds;
            if(wp==18)r=shapeEditor.strokeRowBounds;
            if(wp==19)r=shapeEditor.fillRowBounds;
        }
        if(!gradientWindow && wp==35 && !menuToolsVisible() && pieReady && !pieAnimating &&
           !holdFinished && canExecute())r=dimensionToolRow;
        if(!gradientWindow && wp>=20 && wp<20+menuTools.dimensionQA.size() &&
           menuToolsVisible() && menuTools.standaloneDimension && !menuTools.pending &&
           !menuTools.revision.empty() && !taskBusy && !busyFeedback)
            r=menuTools.dimensionQA[wp-20];
        if(gradientWindow && !gradientPanel.terminal){
            if(wp==3 && gradientLoadingEpoch)r=gradientPanel.invitationBounds;
            if(!gradientLoadingEpoch && gradientPanel.editable()){
                if(wp==4)r=gradientPanel.colorRailBounds;
                if(wp==5)r=gradientPanel.applyBounds;
                if(wp>=6 && wp-6<gradientPanel.styleRowBounds.size())
                    r=gradientPanel.styleRowBounds[wp-6];
                if(wp==16 && !gradientPanel.overlayOrder.empty()){
                    const auto pos=gradientPanel.overlayPosition();
                    if(pos>=0 && size_t(pos)<gradientPanel.styleRowBounds.size())
                        r=gradientPanel.styleRowBounds[pos];
                }
            }
        }
        if(IsRectEmpty(&r))return 0;
        return MAKELRESULT(lp?r.right:r.left,lp?r.bottom:r.top);
    }
    if(menuTools.canvasEditor()){
        const bool lost=msg==WM_CANCELMODE || msg==WM_KILLFOCUS ||
            (msg==WM_ACTIVATEAPP && !wp) || (msg==WM_CAPTURECHANGED && lp);
        if(lost){
            menuTools.interruptCanvasGesture();
            if(msg!=WM_CAPTURECHANGED && GetCapture()==hwnd)ReleaseCapture();
        }
        // Activation can arrive as a sent message during an idle wait.
        // Queue one real wake to render the transition even without a mouse move.
        if(msg==WM_ACTIVATEAPP || msg==WM_ACTIVATE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS || lost){
            frameDirty=true;
            inputAnimationUntil=GetTickCount64()+120;
            PostMessageW(hwnd,WM_APP+42,0,0);
        }
        // A fresh press can itself reactivate the editor. It must not be
        // discarded while waiting for the release of an older gesture.
        if(menuTools.standaloneDimension && menuTools.dimensionWaitRelease && GetForegroundWindow()==hwnd &&
           (msg==WM_LBUTTONDOWN || msg==WM_MBUTTONDOWN || msg==WM_RBUTTONDOWN) &&
           !GetCapture())menuTools.dimensionWaitRelease=false;
    }
    if(menuToolsVisible() && (msg==WM_LBUTTONUP || msg==WM_CAPTURECHANGED))menuTools.finishTableColumnDrag();
    const bool inspection=msg==WM_APP+11 || msg==WM_APP+18 || msg==WM_APP+19 || msg==WM_APP+24 ||
        msg==WM_APP+27 || msg==WM_APP+28 || msg==WM_APP+29 || msg==WM_APP+36;
    if((msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST) || msg==WM_MOUSELEAVE ||
       (msg>=WM_KEYFIRST && msg<=WM_KEYLAST) ||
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
    if(msg==shapeExitPress){
        const auto fg=GetForegroundWindow();
        if(!gradientWindow && IsWindowVisible(hwnd) && LPARAM(wp)==menuEpoch &&
           GetPropW(hwnd,shapeExitEpoch)==reinterpret_cast<HANDLE>(wp))
            canvasShape.leave({short(LOWORD(lp)),short(HIWORD(lp))},false,fg==hwnd || fg==GetWindow(hwnd,GW_OWNER),true);
        return 0;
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
    static PointerSeam::MenuWarp warp;
    if(msg==WM_SHOWWINDOW || msg==WM_KILLFOCUS || msg==WM_CAPTURECHANGED ||
       (msg>=WM_LBUTTONDOWN && msg<=WM_MOUSELAST))warp={};
    if(msg==WM_MOUSEMOVE && !selfTest && !gradientWindow){
        POINT at{short(LOWORD(lp)),short(HIWORD(lp))};
        if(!wp && hwnd==window && menuEpoch && pinned && holdMode && pieReady && !holdFinished &&
           !taskBusy && !busyFeedback && !menuTools.active && !globalSettings.visible && !clipboardChoice.active &&
           !canvasShape.active() && !shapeEyedropActive && !shapePanelOpen && !gradientLaunching &&
           GetForegroundWindow()==hwnd && ClientToScreen(hwnd,&at))
            warp.observe(hwnd,menuEpoch,holdOrigin,at);
        else warp={};
    }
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
        const bool local=!taskBusy && !busyFeedback && ClientToScreen(hwnd,&point);
        if(local && canvasShape.begin(point)){
            rightCancelOwned=true;frameDirty=true;
            return 0;
        }
        const bool draftMenu=(local && menuTools.ownsDraftContext(point)) || (menuTools.active && menuTools.standaloneDimension);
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
                menuOpenedAt=GetTickCount64();
                menuSyncPhase.clear();menuSyncMessage.clear();menuSyncRetryable=false;menuSyncRetryBounds={};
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
                menuSyncPhase.clear();menuSyncMessage.clear();menuSyncRetryable=false;menuSyncRetryBounds={};
                layerBackground=(flags&(1u<<16))!=0;layerCount=(flags>>17)&255;emptyCanvasSelection=(flags&(1ull<<27))!=0;
                layerLocked=(flags&(1u<<25))!=0;layerCrossParents=(flags&(1u<<26))!=0;quickMask=(flags>>32)&255;
                textSourceLayer=(flags&(1ull<<58))!=0;
                tableSourceLayer=textSourceLayer && (flags&(1ull<<60))!=0;
                shapeEditor.prepare(value.at("shape"));hoverTip.reset();tipVisual.reset();renderedHit=pendingHit=-1;pieReady=false;
                if(hoverReturn || busyWake){menuEpoch=value.at("next_epoch").get<LPARAM>();shapeReturning=hoverReturnConfirmed=busyMenuWake=false;
                    busyFeedback=taskHasResult=taskFailed=false;completionStarted=0;notice.clear();taskError.clear();previewProgress.clear();
                    shapePanelOpen=shapeAutoExpanded=false;shapeExpansion={};shapeHoverReady=false;holdFinished=false;pinned=true;allowed=capable&&!taskBusy;}
                gradientInvitation=holdMode && panelKind==2 && !inputFocused && layerCount==1 && !layerLocked &&
                    !layerBackground && layerKind>=2 && layerKind<=7?value.value("gradient_invitation",""):"";
                const bool mapReported=value.contains("gradient_map") && value.at("gradient_map")==true;
                gradientMapMenuEpoch=!hoverReturn && !busyWake && mapReported && panelKind==2 && !inputFocused &&
                    layerKind==7 && layerCount==1 && !layerLocked && !layerBackground?menuEpoch:0;
                if(!shapePanelOpen && !shapeExpansion.epoch)expandCurrentShapeFill();
            }else {shapeEditor.prepare(value);expandCurrentShapeFill();}
        }
        catch(...) {
            if(data->dwData==openTag)return FALSE;
            if(data->dwData==0x4d435458){gradientMapMenuEpoch=0;gradientInvitation.clear();}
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
        if(!gradientOffered || menuEpoch!=lp || !IsWindowVisible(hwnd) || shapeEditor.dirty || maskPreviewStarted ||
           !holdMode || panelKind!=2 || inputFocused || layerCount!=1 || layerLocked || layerBackground || gradientLaunching)return FALSE;
        const bool style=layerKind==6 && gradientInvitation=="style" && !shapeEditor.channel;
        if(style?!canExecute() || holdFinished:!shapeGradientReady() || shapeHoverMode!=1 ||
           shapeEditor.current().at("kind")!="gradient")return FALSE;
        if(msg==WM_APP+37){
            if(wp==0 && !style)openShapeGradient();
            else if(!shapeEditor.channel && ((wp==1 && (style || gradientInvitation=="split")) ||
                    (wp==2 && gradientInvitation=="convert"))){
                gradientOffered=false;gradientLaunching=true;pinned=true;
                send("gradient.effect.open",wp==2?Json{{"convert_fill",true}}:Json());
            }else return FALSE;
        }
        return TRUE;
    }
    if(msg==WM_APP+42){frameDirty=true;return 0;}
    if (msg==WM_APP+25 || msg==WM_APP+41) {
        // The foreground menu process can hand activation back to its owner;
        // the backend process often cannot, especially after a native script.
        HWND target=reinterpret_cast<HWND>(wp),owner=menuWorkspace(),fg=GetForegroundWindow();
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
        if(!opened){
            editorWorkspace.restore();
            gradientMapMenuEpoch=0;
        }
        const bool keepTypeset=menuTools.active && menuTools.mode=="typeset" && !holdFinished;
        if(opened && keepTypeset && !selfTest)editorWorkspace.separate();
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
            shapeMenuSurface.clear();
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
    // Apply all Tab edits on unmodified Enter when not editing a text/number input or popup.
    if(!gradientWindow && msg==WM_KEYDOWN && wp==VK_RETURN && (lp&0x40000000L)==0 &&
       IsWindowVisible(hwnd) && holdMode && !menuTools.active &&
       !(GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_MENU)&0x8000) &&
       !(GetKeyState(VK_SHIFT)&0x8000) && !(GetKeyState(VK_LWIN)&0x8000) && !(GetKeyState(VK_RWIN)&0x8000) &&
       ImGui::GetCurrentContext() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
       !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)) {
        if(holdFinished || canvasShape.applyByEnter() || applyShapeByEnter())return 0;
    }
    queueButtonPosition(hwnd,msg,lp);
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
