#pragma once

// Native management window lifetime and message loop.
static HANDLE managerParent=nullptr;
static LRESULT CALLBACK managerWindowProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_KILLFOCUS || msg==WM_CANCELMODE || msg==WM_CLOSE || (msg==WM_ACTIVATEAPP && !wp))
        ManagerPanel::shortcutRecorder.clear();
    if(msg==WM_TIMER && wp==1 && managerParent && WaitForSingleObject(managerParent,0)!=WAIT_TIMEOUT)
        msg=WM_CLOSE;
    if(msg==WM_CLOSE){ManagerPanel::cancelDialog();DestroyWindow(hwnd);return 0;}
    if(msg==WM_DESTROY){PostQuitMessage(0);return 0;}
    if(msg==WM_GETMINMAXINFO){
        const int dpi=std::lround(96.f*ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd));
        auto* info=reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize={MulDiv(int(ManagerPanel::minWidth),dpi,96),MulDiv(int(ManagerPanel::minHeight),dpi,96)};
        return 0;
    }
    if(msg==WM_DPICHANGED){
        const auto& rect=*reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd,nullptr,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,SWP_NOZORDER|SWP_NOACTIVATE);
        frameDirty=true;return 0;
    }
    if(msg==WM_ERASEBKGND)return 1;
    if(msg==WM_PAINT){PAINTSTRUCT ps{};BeginPaint(hwnd,&ps);EndPaint(hwnd,&ps);frameDirty=true;return 0;}
    if(msg==WM_SIZE && wp!=SIZE_MINIMIZED)resizeTargets(LOWORD(lp),HIWORD(lp));
    if(msg!=WM_TIMER && msg!=WM_NCHITTEST && msg!=WM_SETCURSOR && msg!=WM_GETMINMAXINFO && msg!=WM_GETICON)frameDirty=true;
    if(ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd,msg,wp,lp))return 1;
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static void applyManagerTitleBarTheme(HWND hwnd){
    const BOOL dark=(uiTheme!="light" && uiTheme!="medium-light")?TRUE:FALSE;
    constexpr DWORD darkModeAttr=20; // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(hwnd,darkModeAttr,&dark,sizeof(dark));
}

static int runManagerWindow(DWORD parent,const std::function<void()>& loadFont){
    if(GetFileType(GetStdHandle(STD_INPUT_HANDLE))!=FILE_TYPE_PIPE ||
        GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))!=FILE_TYPE_PIPE || !SetTimer(window,1,250,nullptr))return 2;
    ManagerPanel::Panel panel(window,parent);
    auto& io=ImGui::GetIO();
    SetWindowTextW(window,ManagerPanel::title);
    applyManagerTitleBarTheme(window);
    ShowWindow(window,SW_SHOW);
    setOpacity(1.f);
    int settleFrames=0;
    while(WaitForSingleObject(managerParent,0)==WAIT_TIMEOUT){
        MSG message;
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
            if(message.message==WM_QUIT)return 0;
            if(message.hwnd==window && message.message==WM_APP+129){
                panel.showUpdates();frameDirty=true;continue;
            }
            if(panel.recordShortcutMessage(message)){frameDirty=true;continue;}
            TranslateMessage(&message);DispatchMessageW(&message);
        }
        if(!IsWindow(window))return 0;
        const bool visible=!IsIconic(window) && IsWindowVisible(window);
        if(panel.tick(visible))frameDirty=true;
        if(frameDirty)settleFrames=1;
        else if(settleFrames>0){--settleFrames;frameDirty=true;}
        if(visible && frameDirty){
            const auto nextTheme=panel.currentTheme(),nextFont=panel.fontSize();
            const float dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(window);
            const bool dpiChanged=std::abs(dpi-scale)>.01f;
            const bool fontChanged=(nextFont=="small" || nextFont=="medium" || nextFont=="large") && uiFontSize!=nextFont;
            const bool themeChanged=knownTheme(nextTheme) && uiTheme!=nextTheme;
            if(themeChanged)uiTheme=nextTheme;
            if(fontChanged)uiFontSize=nextFont;
            if(dpiChanged || themeChanged){
                scale=dpi;theme();
                if(themeChanged)applyManagerTitleBarTheme(window);
            }
            if(dpiChanged || fontChanged || fontDirty){
                ImGui_ImplDX11_InvalidateDeviceObjects();
                loadFont();
                if(!prepareRendererResources() && !recoverRenderer())return 1;
                setOpacity(1.f);
            }
            io.FontDefault=menuFont(MenuTextRole::Body);
            if((!hostSurface.target || FAILED(device->GetDeviceRemovedReason())) && !recoverRenderer())return 1;
            setOpacity(1.f);
            frameDirty=false;
            ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();ImGui::NewFrame();
            panel.render(io.DisplaySize,scale);
            ImGui::Render();
            if(!IsWindow(window))return 0;
            const auto& bg=ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
            const float clear[]={bg.x,bg.y,bg.z,1.f};
            context->OMSetRenderTargets(1,&hostSurface.target,nullptr);
            context->ClearRenderTargetView(hostSurface.target,clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if(hostSurface.frameLatency)WaitForSingleObject(hostSurface.frameLatency,50);
            if(FAILED(hostSurface.swapChain->Present(1,0))){
                if(!recoverRenderer())return 1;
                frameDirty=true;continue;
            }
            // A real input may request glyphs or advance a visible caret.
            frameDirty=frameDirty || fontDirty || ImGui::IsAnyItemActive();
        }
        const DWORD delay=visible?(frameDirty || settleFrames>0?16:30):250;
        const DWORD wake=MsgWaitForMultipleObjectsEx(1,&managerParent,delay,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(wake==WAIT_FAILED)return 1;
    }
    return 0;
}
