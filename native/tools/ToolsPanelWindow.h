#pragma once

// Native tools-window framing, pointer capture, cursors, and focus.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline POINT MenuToolsPanel::dragPosition(RECT own,RECT limit,POINT delta) {
    return {std::clamp(own.left+delta.x,limit.left,std::max(limit.left,limit.right-(own.right-own.left))),
            std::clamp(own.top+delta.y,limit.top,std::max(limit.top,limit.bottom-(own.bottom-own.top)))};
}

inline bool MenuToolsPanel::windowBounds(RECT& limit){
    HWND owner=menuWorkspace();
    RECT ownerRect{};
    MONITORINFO monitor{sizeof(MONITORINFO)};
    return owner && GetWindowRect(owner,&ownerRect)
        && GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&monitor)
        && IntersectRect(&limit,&ownerRect,&monitor.rcWork);
}

inline int MenuToolsPanel::windowEdges(RECT bounds,POINT pointer,LONG grip){
    if(!PtInRect(&bounds,pointer))return 0;
    return (pointer.x-bounds.left<grip?windowLeft:pointer.x>=bounds.right-grip?windowRight:0) |
        (pointer.y-bounds.top<grip?windowTop:pointer.y>=bounds.bottom-grip?windowBottom:0);
}

inline RECT MenuToolsPanel::typesetFrame(RECT bounds,float scale){
    const LONG inset=std::min(std::lround(menuFloatingInset*scale),
        std::max(0L,(std::min(bounds.right-bounds.left,bounds.bottom-bounds.top)-1)/2));
    InflateRect(&bounds,-inset,-inset);
    return bounds;
}

inline RECT MenuToolsPanel::resizedWindow(RECT bounds,RECT limit,POINT delta,int edge,SIZE minimum){
    minimum.cx=std::min(minimum.cx,limit.right-limit.left);
    minimum.cy=std::min(minimum.cy,limit.bottom-limit.top);
    if(edge&windowLeft)bounds.left=std::clamp(bounds.left+delta.x,limit.left,std::max(limit.left,bounds.right-minimum.cx));
    if(edge&windowRight)bounds.right=std::clamp(bounds.right+delta.x,std::min(limit.right,bounds.left+minimum.cx),limit.right);
    if(edge&windowTop)bounds.top=std::clamp(bounds.top+delta.y,limit.top,std::max(limit.top,bounds.bottom-minimum.cy));
    if(edge&windowBottom)bounds.bottom=std::clamp(bounds.bottom+delta.y,std::min(limit.bottom,bounds.top+minimum.cy),limit.bottom);
    return bounds;
}

inline HCURSOR MenuToolsPanel::canvasCursorHandle(ImGuiMouseCursor cursor){
    switch(cursor){
    case ImGuiMouseCursor_TextInput:return LoadCursorW(nullptr,IDC_IBEAM);
    case ImGuiMouseCursor_Hand:return LoadCursorW(nullptr,IDC_HAND);
    case ImGuiMouseCursor_ResizeEW:return LoadCursorW(nullptr,IDC_SIZEWE);
    case ImGuiMouseCursor_ResizeNS:return LoadCursorW(nullptr,IDC_SIZENS);
    case ImGuiMouseCursor_ResizeNWSE:return LoadCursorW(nullptr,IDC_SIZENWSE);
    case ImGuiMouseCursor_ResizeNESW:return LoadCursorW(nullptr,IDC_SIZENESW);
    case ImGuiMouseCursor_ResizeAll:return LoadCursorW(nullptr,IDC_SIZEALL);
    default:return nullptr;
    }
}

inline bool MenuToolsPanel::applyCanvasCursor(HWND hwnd){
    if(!active || mode!="typeset" || !IsWindowVisible(hwnd) ||
       (!nativeCanvasCursor && navigationPointer==CanvasPointer::normal && canvasCursor==ImGuiMouseCursor_None))return false;
    const HWND foreground=GetForegroundWindow();
    const HWND owner=menuWorkspace();
    POINT pointer{};RECT bounds{};
    if((foreground!=hwnd && (!owner || !IsWindowEnabled(owner) ||
       (foreground!=owner && GetAncestor(foreground,GA_ROOTOWNER)!=owner))) || !GetCursorPos(&pointer) ||
       (WindowFromPoint(pointer)!=hwnd && !(GetCapture()==hwnd && (resizeHandle || canvasZoomDragging || canvasRotating || canvasPanning)))){
        nativeCanvasCursor=false;
        return false;
    }
    const float dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    if(windowResize || (!maximized && !resizeHandle && GetWindowRect(hwnd,&bounds) &&
       windowEdges(typesetFrame(bounds,dpi),pointer,std::max(1L,std::lround(5*dpi))))){
        nativeCanvasCursor=false;
        return false;
    }
    HCURSOR cursor=canvasNavigationCursor(navigationPointer,UINT(std::lround(96*dpi)));
    if(!cursor)cursor=canvasCursorHandle(canvasCursor);
    if(!cursor && !nativeCanvasCursor)return false;
    SetCursor(cursor?cursor:LoadCursorW(nullptr,IDC_ARROW));
    nativeCanvasCursor=cursor!=nullptr;
    return true;
}

inline bool MenuToolsPanel::windowResizeMessage(HWND hwnd,UINT message,WPARAM wp){
    if(message==WM_CAPTURECHANGED){windowResize=0;return false;}
    const bool sizingMessage=message==WM_SETCURSOR || message==WM_LBUTTONDOWN || message==WM_MOUSEMOVE;
    if(!windowResize && (!sizingMessage || !active || mode!="typeset" || maximized))return false;
    const HWND foreground=GetForegroundWindow();
    const bool available=active && mode=="typeset" && !maximized && IsWindowVisible(hwnd) &&
        (foreground==hwnd || foreground==menuWorkspace());
    if(windowResize && (!available || message==WM_CANCELMODE || (message==WM_SHOWWINDOW && !wp) || message==WM_LBUTTONUP)){
        windowResize=0;
        if(GetCapture()==hwnd)ReleaseCapture();
        return message==WM_LBUTTONUP;
    }
    if(!available || !sizingMessage)return false;
    POINT pointer{};RECT bounds{};
    if(!GetCursorPos(&pointer) || !GetWindowRect(hwnd,&bounds))return false;
    const float dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    const int edge=windowResize?windowResize:windowEdges(typesetFrame(bounds,dpi),pointer,std::max(1L,std::lround(5*dpi)));
    if(!edge)return false;
    if(message==WM_SETCURSOR){
        const bool horizontal=(edge&(windowLeft|windowRight))!=0,vertical=(edge&(windowTop|windowBottom))!=0;
        const bool diagonal=(edge==(windowLeft|windowTop) || edge==(windowRight|windowBottom));
        SetCursor(LoadCursorW(nullptr,horizontal&&vertical?(diagonal?IDC_SIZENWSE:IDC_SIZENESW):horizontal?IDC_SIZEWE:IDC_SIZENS));
        return true;
    }
    if(message==WM_LBUTTONDOWN){
        SetCapture(hwnd);
        if(GetCapture()!=hwnd)return false;
        windowResize=edge;windowResizeStart=pointer;windowResizeRect=bounds;dragging=false;
        return true;
    }
    if(!windowResize || GetCapture()!=hwnd)return false;
    RECT limit{};
    if(windowBounds(limit)){
        const auto sized=resizedWindow(windowResizeRect,limit,{pointer.x-windowResizeStart.x,pointer.y-windowResizeStart.y},
            edge,{std::lround(520*dpi),std::lround(360*dpi)});
        if(!EqualRect(&bounds,&sized))SetWindowPos(hwnd,nullptr,sized.left,sized.top,sized.right-sized.left,sized.bottom-sized.top,
            SWP_NOZORDER|SWP_NOACTIVATE);
    }
    return true;
}

inline void MenuToolsPanel::toggleMaximized(){
    RECT limit{};
    if(!windowBounds(limit))return;
    RECT bounds=limit;
    if(maximized){
        auto at=dragPosition(restoredRect,limit,{});
        bounds={at.x,at.y,std::min(limit.right,at.x+restoredRect.right-restoredRect.left),
                         std::min(limit.bottom,at.y+restoredRect.bottom-restoredRect.top)};
    }else if(!GetWindowRect(window,&restoredRect))return;
    if(SetWindowPos(window,nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
                    SWP_NOZORDER|SWP_NOACTIVATE)){
        maximized=!maximized;dragging=false;
    }
}

inline bool MenuToolsPanel::canReturnFocus(HWND owner,HWND front){
    return owner && IsWindowEnabled(owner) && !IsIconic(owner) && (front==owner ||
        (front && GetAncestor(front,GA_ROOTOWNER)==owner && (GradientNavigation::windowClass(front,L"OWL.Dock") ||
            GradientNavigation::windowClass(front,L"OWL.DocumentWindow"))));
}

inline void MenuToolsPanel::focusFromPhotoshop() const {
    const HWND front=GetForegroundWindow();
    if(!selfTest && IsWindowVisible(window) && front!=window && canReturnFocus(menuWorkspace(),front))
        SetForegroundWindow(window);
}
