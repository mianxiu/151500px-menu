#pragma once

// Gradient editor docking, focus, and overlay lifetime.
static bool gradientWindow=false;
static bool gradientLaunching=false;
static bool gradientOffered=false,gradientAwaitingPointer=false,gradientPointerWasOutside=false;
static bool gradientOfferFailed=false;
static std::string gradientInvitation;
static GradientPanel gradientPanel;
static GradientCanvasPanel gradientCanvas;
static GradientLayerTint gradientLayerTint;
static COLORREF gradientLayerColor=CLR_INVALID;
static ULONGLONG gradientLayerVerifiedUntil=0;
static HWND gradientAnchor=nullptr;
static constexpr UINT_PTR gradientOwnerTimer=1;
static constexpr UINT_PTR gradientReleaseTimer=92;
static constexpr wchar_t gradientMapReadyProperty[]=L"PhotoshopMenu.GradientMap.ReadyGeneration.v1";
static int gradientDockRegion=-1;
static bool gradientFramePresented=false;
static LPARAM gradientLoadingEpoch=0;
static bool gradientDockMoving=false,gradientDockMoved=false;
static POINT gradientDockOffset{};
static RECT gradientWorkArea(RECT clip){
    MONITORINFO monitor{sizeof(monitor)};
    if(GetMonitorInfoW(MonitorFromRect(&clip,MONITOR_DEFAULTTONEAREST),&monitor))return monitor.rcWork;
    return clip;
}
static RECT gradientOfferFrame(HWND workspace,UINT dpi){
    RECT clip{};
    GetWindowRect(workspace,&clip);
    EnumChildWindows(workspace,[](HWND child,LPARAM data)->BOOL{
        RECT surface{},image{};
        if(IsWindowVisible(child) && GradientNavigation::windowClass(child,L"PSViewC") &&
           GetWindowRect(child,&surface) && GradientNavigation::findImage(child,surface,image)){
            *reinterpret_cast<RECT*>(data)=image;return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&clip));
    return GradientPanel::dockBounds(clip,dpi,gradientWorkArea(clip));
}
static void positionGradientDock(RECT& frame,POINT point,RECT work){
    const LONG x=std::clamp(point.x,work.left,std::max(work.left,work.right-(frame.right-frame.left)));
    const LONG y=std::clamp(point.y,work.top,std::max(work.top,work.bottom-(frame.bottom-frame.top)));
    OffsetRect(&frame,x-frame.left,y-frame.top);
}
static bool gradientCanvasDegraded=false;
static bool updateGradientDockRegion(bool hide){
    const int visible=hide?0:gradientLoadingEpoch?1:2;
    if(gradientDockRegion==visible)return true;
    RECT client{};
    if(!GetClientRect(window,&client))return false;
    const UINT dpi=std::lround(96*(gradientLoadingEpoch || gradientPanel.mapMode() || gradientCanvasDegraded?
        ImGui_ImplWin32_GetDpiScaleForHwnd(window):gradientCanvas.view.dpi));
    const RECT bottom=hide?RECT{}:GradientPanel::dockTimeline(client,dpi,visible==1);
    HRGN region=CreateRectRgnIndirect(&bottom);
    if(!region)return false;
    if(visible==2){
        const RECT picker=GradientPanel::dockPicker(client,dpi);
        HRGN above=CreateRectRgnIndirect(&picker);
        const bool joined=above && CombineRgn(region,region,above,RGN_OR)!=ERROR;
        if(above)DeleteObject(above);
        if(!joined){DeleteObject(region);return false;}
    }
    if(!SetWindowRgn(window,region,TRUE)){DeleteObject(region);return false;}
    gradientDockRegion=visible;
    return true;
}
static bool positionGradientMapDock(HWND workspace){
    RECT owner{},current{};
    if(!GetWindowRect(workspace,&owner) || !GetWindowRect(window,&current))return false;
    const auto work=gradientWorkArea(owner);
    const UINT dpi=std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(workspace));
    const auto frame=GradientPanel::dockBounds(owner,dpi,work);
    if(frame.left<work.left || frame.top<work.top || frame.right>work.right || frame.bottom>work.bottom)return false;
    if(EqualRect(&frame,&current))return true;
    gradientDockRegion=-1;
    return SetWindowPos(window,HWND_TOP,frame.left,frame.top,frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE)!=FALSE;
}
static bool prepareGradientMapDock(HWND workspace){
    const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
    SetLastError(NO_ERROR);
    if(!SetWindowLongPtrW(window,GWL_EXSTYLE,style&~WS_EX_NOACTIVATE) && GetLastError()!=NO_ERROR)return false;
    if(!SetWindowPos(window,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE))return false;
    gradientLoadingEpoch=0;gradientAwaitingPointer=false;gradientDockRegion=-1;
    return positionGradientMapDock(workspace) && updateGradientDockRegion(false);
}
static int gradientViewSerial=0;
static ULONGLONG gradientRefreshAt=0;
static ULONGLONG gradientNavigationUntil=0;
static ULONGLONG gradientViewRetryUntil=0;
static constexpr ULONGLONG gradientViewRetryWindow=8000;
static bool gradientViewDirty=false;
static bool gradientCanPauseRotation=false;
static unsigned gradientPausedRotation=0;
static bool gradientGeometryCheck=false;
static bool gradientPassiveView=false;
static bool gradientFocusing=false,gradientFitInterrupted=false;
static GradientNavigation::FocusRecovery gradientFocusRecovery;
static void stopGradientSample();
static void endGradientNavigation(){
    gradientCanPauseRotation=false;
    gradientPausedRotation=0;
    RemovePropW(window,GradientNavigation::rotationPause);
    RemovePropW(window,GradientNavigation::nativeRotation);
    KillTimer(window,gradientReleaseTimer);
    RemovePropW(window,gradientMapReadyProperty);
    RemovePropW(window,GradientNavigation::ownerProperty);
    RemovePropW(window,GradientNavigation::imageProperty);
    RemovePropW(window,GradientNavigation::editorIdleProperty);
    gradientFocusRecovery={};
}
static void requestGradientView(bool refresh,bool tracking=false,bool zoomTap=false){
    if(gradientPanel.mapMode() || gradientPanel.viewWaiting || gradientPanel.terminal)return;
    gradientRefreshAt=0;
    gradientPanel.viewWaiting=true;
    gradientPassiveView=refresh && !tracking && gradientPanel.overlay && !gradientViewDirty;
    std::cout<<Json{{"type","gradient.view"},{"serial",++gradientViewSerial},{"refresh",refresh},
        {"rotate_gesture",tracking?gradientPausedRotation:0u},
        {"tracking",tracking},{"entering",!gradientPanel.overlay},
        {"zoom_tap",zoomTap},{"focus_return",gradientPassiveView}}.dump()<<std::endl;
}
// A verified key-down must release a modal preview before the first mouse
// gesture. The 80 ms owner tick is only needed for subsequent tracking.
static void startGradientTracking(){
    requestGradientView(true,true);
    gradientRefreshAt=GetTickCount64()+80;
}
static bool gradientGestureHeld(){
    return gradientPausedRotation || GradientNavigation::held() ||
        ((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_MBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000);
}
static void hideGradientEditor(){
    gradientLayerTint.hide();
    stopGradientSample();
    gradientCanvas.hide();
    gradientRefreshAt=gradientNavigationUntil=gradientViewRetryUntil=0;
    endGradientNavigation();
    ShowWindow(window,SW_HIDE);
}
static void cancelGradientEditor(){
    gradientPanel.finish(false);
    hideGradientEditor();
}
static void failGradientOverlay(const std::string& message){
    if(gradientPanel.terminal)return;
    gradientPanel.message=message;
    gradientLayerTint.hide();stopGradientSample();gradientCanvas.hide();endGradientNavigation();
    gradientRefreshAt=gradientNavigationUntil=gradientViewRetryUntil=0;
    gradientPanel.terminal=true;
    std::cout<<Json{{"type","gradient.unavailable"},{"message",message},{"draft",gradientPanel.draft}}.dump()<<std::endl;
}
static void startGradientOverlay(){
    gradientViewRetryUntil=GetTickCount64()+gradientViewRetryWindow;
    requestGradientView(gradientViewDirty);
}
static void invalidateGradientView(bool geometryOnly=false){
    if(gradientFocusing)gradientFitInterrupted=true;
    if(gradientPanel.mapMode() || gradientPanel.terminal || gradientPanel.phase=="error")return;
    stopGradientSample();
    gradientViewDirty=true;
    gradientGeometryCheck=geometryOnly;
    if(gradientPanel.overlay || gradientPanel.viewWaiting){
        if(gradientPanel.overlay){
            if(geometryOnly)gradientCanvas.suspendPointer();
            else gradientCanvas.hide();
            gradientPanel.gesture=GradientPanel::none;
            if(GetCapture()==window)ReleaseCapture();
            if(ImGui::GetCurrentContext())ImGui::ClearActiveID();
        }
        const auto now=GetTickCount64();
        gradientNavigationUntil=now+120;
        gradientViewRetryUntil=now+gradientViewRetryWindow;
        if(!gradientPanel.terminal && (!gradientRefreshAt || !geometryOnly))
            gradientRefreshAt=now+(geometryOnly?120:20);
    }
}
// Photoshop can raise the document again during focus handoff without
// changing its previous neighbour. Owned handles stay above their editor.
static bool gradientBehindWorkspace(HWND editor,HWND workspace){
    if(!editor || !workspace || editor==workspace || !IsWindowVisible(editor))return false;
    if((GetWindowLongPtrW(editor,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
       !(GetWindowLongPtrW(workspace,GWL_EXSTYLE)&WS_EX_TOPMOST))return false;
    HWND at=editor;
    for(int i=0;i<128 && (at=GetWindow(at,GW_HWNDPREV))!=nullptr;++i)
        if(at==workspace)return true;
    return false;
}
static void stackGradientWindows(HWND editor,HWND workspace,HWND visual,HWND hit,bool active,
    const std::vector<GradientCanvasPanel::FloatingPanel>& panels={}){
    const auto externalAbove=[editor](HWND group){
        HWND above=GetWindow(group,GW_HWNDPREV);
        const auto topmost=GetWindowLongPtrW(group,GWL_EXSTYLE)&WS_EX_TOPMOST;
        while(above){
            if((GetWindowLongPtrW(above,GWL_EXSTYLE)&WS_EX_TOPMOST)!=topmost)return static_cast<HWND>(nullptr);
            if(IsWindowVisible(above) && !IsIconic(above) && GetAncestor(above,GA_ROOTOWNER)!=editor)break;
            above=GetWindow(above,GW_HWNDPREV);
        }
        return above;
    };
    const HWND above=externalAbove(workspace);
    const bool topmost=(GetWindowLongPtrW(workspace,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
    constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER;
    // Photoshop raises its document repeatedly while regaining focus. Keep the active
    // editor above ordinary windows but below existing topmost windows and dialogs.
    if(active && !topmost){
        RECT dock{},canvas{},overlap{};
        GetWindowRect(editor,&dock);if(visual)GetWindowRect(visual,&canvas);
        bool covered=false;
        for(HWND at=GetWindow(workspace,GW_HWNDPREV);at;at=GetWindow(at,GW_HWNDPREV)){
            RECT bounds{};
            if(GetAncestor(at,GA_ROOTOWNER)!=editor && IsWindowVisible(at) && !IsIconic(at) &&
               GetWindowRect(at,&bounds) && (IntersectRect(&overlap,&bounds,&dock) || IntersectRect(&overlap,&bounds,&canvas))){
                DWORD cloaked=0;DwmGetWindowAttribute(at,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
                if(cloaked)continue;
                // Only the canvas is clipped around Photoshop palettes. An overlap
                // with the editor itself must still keep the group below the palette.
                if(!IntersectRect(&overlap,&bounds,&dock) &&
                   std::find(panels.begin(),panels.end(),GradientCanvasPanel::FloatingPanel{at,bounds})!=panels.end())continue;
                covered=true;break;
            }
        }
        if(!covered){
            for(HWND member:{editor,visual,hit})
                if(member && IsWindowVisible(member) && !(GetWindowLongPtrW(member,GWL_EXSTYLE)&WS_EX_TOPMOST))
                    SetWindowPos(member,HWND_TOPMOST,0,0,0,0,flags);
            return;
        }
    }
    if(bool(GetWindowLongPtrW(editor,GWL_EXSTYLE)&WS_EX_TOPMOST)!=topmost)
        SetWindowPos(editor,topmost?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,flags);
    // Keep the group above Photoshop and beneath the windows covering it.
    for(HWND member:{editor,visual,hit}){
        if(!member || !IsWindowVisible(member))continue;
        const bool memberTopmost=(GetWindowLongPtrW(member,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
        if(memberTopmost==topmost && externalAbove(member)==above)continue;
        const HWND after=above?above:topmost?HWND_TOPMOST:memberTopmost?HWND_NOTOPMOST:HWND_TOP;
        SetWindowPos(member,after,0,0,0,0,flags);
    }
}
static struct GradientOwner {
    HWND hwnd=nullptr;
    HWND previousForeground=nullptr;
    HWND stackedWorkspace=nullptr,workspaceAbove=nullptr;
    RECT stackedWorkArea{},stackedWorkspaceBounds{},stackedDock{};
    unsigned stackedVisibility=0;
    bool stackedActive=false;
    HANDLE process=nullptr;
    HWINEVENTHOOK foregroundHook=nullptr;
    DWORD pid=0;
    bool hidden=false,closeRequested=false;
    ULONGLONG noForegroundSince=0;

    ~GradientOwner(){if(foregroundHook)UnhookWinEvent(foregroundHook);if(process)CloseHandle(process);}
    static void CALLBACK foregroundChanged(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD){
        if(window && gradientPanel.docked() && !gradientPanel.terminal)
            PostMessageW(window,WM_TIMER,gradientOwnerTimer,0);
    }
    bool bind(){
        if(!hwnd)return true;
        wchar_t name[32]{};
        if(!GetClassNameW(hwnd,name,32) || std::wstring_view(name)!=L"Photoshop")return false;
        GetWindowThreadProcessId(hwnd,&pid);
        if(!pid || !(process=OpenProcess(SYNCHRONIZE,FALSE,pid)))return false;
        foregroundHook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,
            foregroundChanged,0,0,WINEVENT_OUTOFCONTEXT);
        return true; // The owner timer also reconciles foreground and stacking.
    }
    bool alive() const{
        DWORD current=0;GetWindowThreadProcessId(hwnd,&current);
        return current==pid && WaitForSingleObject(process,0)==WAIT_TIMEOUT;
    }
    bool usable() const{return !IsIconic(hwnd) && IsWindowVisible(hwnd);}
    bool foreground(HWND foreground) const{
        DWORD foregroundPid=0;GetWindowThreadProcessId(foreground,&foregroundPid);
        if(foregroundPid==GetCurrentProcessId())return true;
        if(foregroundPid!=pid)return false;
        const HWND top=GetAncestor(foreground,GA_ROOT);
        if(top==hwnd)return true;
        wchar_t name[32]{};
        GetClassNameW(top,name,32);
        const std::wstring_view kind(name);
        return (kind==L"OWL.DocumentWindow" || kind==L"OWL.Dock") && GetAncestor(top,GA_ROOTOWNER)==hwnd;
    }
    bool mapForeground(HWND front,HWND editor) const{
        if(!front)return false;
        DWORD current=0;GetWindowThreadProcessId(front,&current);
        if(current==pid)return foreground(front);
        return current==GetCurrentProcessId() && (front==editor || GetAncestor(front,GA_ROOTOWNER)==editor);
    }
    bool returningToWorkspace(HWND front) const{
        // The initial owner tick can land just after the first verified
        // view. Only a real departure should suspend the newly drawn rail.
        return (previousForeground || hidden) && front!=previousForeground &&
            foreground(front) && !foreground(previousForeground);
    }
    void update(HWND editor){
        const HWND front=GetForegroundWindow();
        const auto now=GetTickCount64();
        if(front!=previousForeground)frameDirty=true;
        if(!alive()){
            gradientLayerTint.hide();
            gradientCanvas.hide();
            if(IsWindowVisible(editor))ShowWindow(editor,SW_HIDE);
            if(!closeRequested && !gradientPanel.terminal){
                closeRequested=true;cancelGradientEditor();
            }
            return;
        }
        if(gradientLayerColor!=CLR_INVALID && now<gradientLayerVerifiedUntil && gradientPanel.overlay &&
           gradientPanel.editable() && !gradientFocusing &&
           usable() && foreground(front))
            gradientLayerTint.update(editor,hwnd,uiTheme,gradientLayerColor,gradientPanel.phase=="preview");
        else gradientLayerTint.hide();
        const bool map=gradientPanel.mapMode();
        const bool workspaceVisible=usable() && (!map || IsWindowEnabled(hwnd));
        const bool active=map?mapForeground(front,editor):foreground(front);
        // Windows can briefly report no foreground during activation. Suspend
        // hit testing immediately but let one owner timer elapse before hiding.
        if(!front && workspaceVisible && !hidden && gradientPanel.overlay && foreground(previousForeground)){
            if(!noForegroundSince)noForegroundSince=now;
            if(now-noForegroundSince<80){gradientCanvas.suspendPointer();return;}
        }else noForegroundSince=0;
        if(!workspaceVisible || gradientPanel.docked() && !active){
            if(!hidden){
                hidden=true;
                if(!workspaceVisible)invalidateGradientView();
                stopGradientSample();gradientPanel.compare(false);
                gradientCanvas.hide();
                if(IsWindowVisible(editor))ShowWindow(editor,SW_HIDE);
            }
            // The backend saves this draft before checking its foreground write guard.
            gradientPanel.flush();
        }else if(!gradientPanel.terminal){
            const bool returned=returningToWorkspace(front);
            if(hidden){
                hidden=false;
                SetWindowPos(editor,nullptr,0,0,0,0,
                    SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER|SWP_SHOWWINDOW);
            }
            if(returned &&
               gradientPanel.overlay && !gradientViewDirty && !gradientPanel.viewWaiting && !gradientRefreshAt){
                gradientViewRetryUntil=now+gradientViewRetryWindow;
                gradientRefreshAt=now+120;
            }
            if(!active){
                stopGradientSample();
                gradientCanvas.suspendPointer();
                if(front!=previousForeground)gradientPanel.flush(true);
            }
            {
                HWND workspace=gradientPanel.overlay?GetAncestor(gradientCanvas.view.canvas,GA_ROOT):hwnd;
                if(!workspace)workspace=hwnd;
                RECT workspaceBounds{},dock{};
                GetWindowRect(workspace,&workspaceBounds);GetWindowRect(editor,&dock);
                const RECT workArea=gradientWorkArea(workspaceBounds);
                const bool stackActive=gradientPanel.docked() && active && IsWindowEnabled(hwnd);
                const bool panelsChanged=gradientCanvas.updateFloatingPanels(
                    gradientPanel.overlay && stackActive?workspace:nullptr,hwnd,pid);
                if(panelsChanged)frameDirty=true;
                const unsigned visibility=unsigned(IsWindowVisible(gradientCanvas.visual)!=0) |
                    (unsigned(IsWindowVisible(gradientCanvas.hit)!=0)<<1) | (unsigned(IsWindowVisible(editor)!=0)<<2);
                if(panelsChanged || front!=previousForeground || stackedWorkspace!=workspace || stackedActive!=stackActive ||
                   stackedVisibility!=visibility || workspaceAbove!=GetWindow(workspace,GW_HWNDPREV) ||
                   !EqualRect(&stackedWorkArea,&workArea) || !EqualRect(&stackedWorkspaceBounds,&workspaceBounds) ||
                   !EqualRect(&stackedDock,&dock) || (stackActive && gradientBehindWorkspace(editor,workspace))){
                    if(map && !positionGradientMapDock(workspace)){cancelGradientEditor();return;}
                    if(map)GetWindowRect(editor,&dock);
                    stackGradientWindows(editor,workspace,gradientCanvas.visual,gradientCanvas.hit,stackActive,gradientCanvas.floatingPanels);
                    stackedWorkspace=workspace;stackedActive=stackActive;stackedVisibility=visibility;
                    workspaceAbove=GetWindow(workspace,GW_HWNDPREV);
                    stackedWorkArea=workArea;stackedWorkspaceBounds=workspaceBounds;stackedDock=dock;
                }
            }
        }
        previousForeground=front;
        if(!hidden && gradientPanel.overlay && !gradientCanvasDegraded){
            const bool current=gradientCanvas.view.current();
            if(gradientGeometryCheck && current){
                gradientGeometryCheck=gradientViewDirty=false;
                gradientRefreshAt=0;
                frameDirty=true;
            }else if(!gradientViewDirty && !current){
                invalidateGradientView(true);
            }
        }
        if(!hidden && !gradientFocusing && foreground(front) && gradientRefreshAt && now>=gradientRefreshAt && gradientPanel.editable() && !gradientPanel.viewWaiting){
            const bool tracking=gradientPanel.overlay && (now<gradientNavigationUntil || gradientGestureHeld());
            if(tracking && gradientPanel.phase!="preview"){
                gradientRefreshAt=now+80;return;
            }
            gradientGeometryCheck=false;
            requestGradientView(true,tracking);
            if(tracking)gradientRefreshAt=now+80;
        }
    }
} gradientOwner;
