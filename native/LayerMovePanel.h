#pragma once

// Owned tool windows stay outside the Layers row and never activate the menu.
class LayerMovePanel {
    inline static HWND owner=nullptr, modeTip=nullptr, tip=nullptr, choices=nullptr, line=nullptr;
    inline static GradientLayerTint locator;
    inline static RECT row{};
    inline static POINT fallback{};
    inline static Json targets=Json::array();
    inline static std::string reasons[2];
    inline static std::wstring sourceLabel;
    inline static HWND marker=nullptr,sourceView=nullptr,sourceBar=nullptr;
    inline static RECT sourcePanel{},sourceScroll{};
    inline static SCROLLINFO sourceInfo{};
    inline static std::vector<GradientLayerTint::Band> sourceRows;
    inline static int markerLeft=0,markerDpi=0,markerOffset=0;
    inline static HFONT tipFont=nullptr;
    inline static int tipPixels=0,dpi=96,pad=0;
    inline static RECT work{},group{},avoid{},lastOwner{};
    inline static HoverTipState timing;
    inline static TipVisual visual;
    inline static HFONT font=nullptr;
    inline static SIZE button{},labelSize[2]{};
    inline static int epoch=0,hover=-1,pressed=-1,pixels=0,height=0;
    inline static int border=1,iconSize=0,iconGap=0;
    inline static std::wstring modeLabel;
    inline static ULONGLONG lastModeLayout=0;
    static constexpr const wchar_t* labels[2]={L"移到上方",L"移到下方"};
    struct ChoiceFocus {
        HWND focus;
        HKL layout;
        DWORD pid,thread;
        bool matches(const ChoiceFocus& other) const {
            return focus==other.focus && layout==other.layout && pid==other.pid && thread==other.thread;
        }
    };
    struct ChoicePress {
        ChoiceFocus focus;
        ULONGLONG down,captured;
    };
    inline static ULONGLONG pressedAt=0;
    inline static ChoicePress choicePress{};
    inline static bool allowed[2]={},target=false,submitted=false;
    static constexpr wchar_t name[]=L"PhotoshopMenuLayerMove";
    static constexpr UINT_PTR choiceCaptureTimer=2;
    static std::wstring wide(const std::string& s){
        const int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
        std::wstring result(size,L' ');
        if(size)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),result.data(),size);
        return result;
    }
    static bool foreground(){
        return IsWindow(owner) && IsWindowEnabled(owner) && GetAncestor(GetForegroundWindow(),GA_ROOTOWNER)==owner;
    }
    static bool choiceMouseMessage(HWND hwnd,bool down){
        INPUT_MESSAGE_SOURCE source{};
        POINT cursor{};
        return hwnd==choices && GetCurrentInputMessageSource(&source) && source.deviceType==IMDT_MOUSE &&
            (source.originId==IMO_HARDWARE || source.originId==IMO_INJECTED) &&
            bool(GetAsyncKeyState(VK_LBUTTON)&0x8000)==down &&
            GetCursorPos(&cursor) && WindowFromPoint(cursor)==hwnd;
    }
    static ULONGLONG messageTick(){
        const ULONGLONG now=GetTickCount64();
        const DWORD elapsed=DWORD(now)-DWORD(GetMessageTime());
        return elapsed<=200 && elapsed<=now?now-elapsed:0;
    }
    static bool sampleChoiceFocus(HWND hwnd,ChoiceFocus& focus,HWND& capture){
        const HWND front=GetForegroundWindow();
        if(hwnd!=choices || !foreground() || GetWindow(hwnd,GW_OWNER)!=owner)return false;
        DWORD pid=0,frontPid=0,focusPid=0;
        const DWORD thread=GetWindowThreadProcessId(owner,&pid);
        if(!thread || !pid || GetWindowThreadProcessId(front,&frontPid)!=thread || frontPid!=pid)return false;
        GUITHREADINFO info{sizeof(info)};
        if(!GetGUIThreadInfo(thread,&info) || !info.hwndFocus || info.hwndCaret || info.hwndMenuOwner ||
                info.hwndMoveSize || (info.flags&(GUI_INMENUMODE|GUI_SYSTEMMENUMODE|GUI_POPUPMENUMODE|GUI_INMOVESIZE)) ||
                GetWindowThreadProcessId(info.hwndFocus,&focusPid)!=thread || focusPid!=pid ||
                GetAncestor(info.hwndFocus,GA_ROOT)!=owner)return false;
        wchar_t name[64]{};
        if(!GetClassNameW(info.hwndFocus,name,64) || lstrcmpiW(name,L"Edit")==0 || lstrcmpiW(name,L"RichEdit20W")==0 ||
                lstrcmpiW(name,L"RichEdit50W")==0 || lstrcmpiW(name,L"ComboBox")==0)return false;
        const HKL layout=GetKeyboardLayout(thread);
        if(!layout || GetForegroundWindow()!=front)return false;
        focus={info.hwndFocus,layout,pid,thread};
        capture=info.hwndCapture;
        return true;
    }
    static void observeChoiceCapture(HWND hwnd,bool held){
        ChoiceFocus focus{};
        HWND capture=nullptr;
        if(GetCapture()!=hwnd || !sampleChoiceFocus(hwnd,focus,capture) || GetCapture()!=hwnd ||
                !choicePress.focus.matches(focus) || (capture && capture!=hwnd)){
            choicePress={};
            return;
        }
        // The Photoshop thread may not reflect SetCapture immediately. The
        // owned HWND must still be confirmed there before its capture is released.
        if(capture==hwnd && held && (GetAsyncKeyState(VK_LBUTTON)&0x8000) && !choicePress.captured)
            choicePress.captured=GetTickCount64();
    }
    static COLORREF color(ImGuiCol slot){return ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(slot))&0xffffff;}
    static void fill(HDC dc,RECT r,COLORREF ink){
        SetDCBrushColor(dc,ink);FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    static HWND make(bool transparent){
        return CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|(transparent?WS_EX_TRANSPARENT|WS_EX_LAYERED:0),
            name,L"",WS_POPUP,0,0,1,1,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    }
    static RECT placement(RECT bounds,POINT anchor,int width,int height,int gap,RECT selected={}) {
        if(!IsRectEmpty(&selected) && width<=bounds.right-bounds.left){
            // Keep the three-pixel sampling strip to the right of the row clear.
            const LONG right=std::min(bounds.right,selected.right);
            const LONG top=selected.top-gap-height,bottom=selected.bottom+gap+height;
            if(right-width>=bounds.left && top>=bounds.top && bottom<=bounds.bottom){
                const LONG x=std::clamp(anchor.x-width/2,bounds.left,right-width);
                return {x,top,x+width,bottom};
            }
        }
        // The centre is a real hole in the window region. Reserve a full button
        // height on either side of the pointer for the selected layer.
        const int space=int(bounds.bottom-bounds.top);
        if(width>bounds.right-bounds.left || space<2*height+2*gap)return {};
        const int half=std::min(height,(space-2*height)/2);
        const int extent=height+half;
        const LONG y=std::clamp(anchor.y,bounds.top+extent,bounds.bottom-extent);
        LONG x=std::clamp(anchor.x-width/2,bounds.left,bounds.right-width);
        // At a screen corner the stack can no longer straddle the cursor.
        // Move it sideways rather than put an action under the initial click.
        if(std::abs(y-anchor.y)>=half && anchor.x>=x && anchor.x<x+width){
            if(anchor.x+gap+width<=bounds.right)x=anchor.x+gap;
            else if(anchor.x-gap-width>=bounds.left)x=anchor.x-gap-width;
            else return {};
        }
        return {x,y-extent,x+width,y+extent};
    }
    static RECT segment(RECT bounds,int index,int edge,int itemHeight){
        if(index)bounds.top=bounds.bottom-itemHeight;
        else bounds.bottom=bounds.top+itemHeight;
        InflateRect(&bounds,-edge,-edge);
        return bounds;
    }
    static HRGN buttonRegion(int w,int h,int itemHeight,int diameter){
        HRGN upper=CreateRoundRectRgn(0,0,w+1,itemHeight+1,diameter,diameter);
        HRGN lower=CreateRoundRectRgn(0,h-itemHeight,w+1,h+1,diameter,diameter);
        const bool ok=upper && lower && CombineRgn(upper,upper,lower,RGN_OR)!=ERROR;
        if(lower)DeleteObject(lower);
        if(!ok && upper)DeleteObject(upper);
        return ok?upper:nullptr;
    }
    // One transparent region for the entire cut selection, including gaps.
    // Sample the source once, never infer it from the next highlighted target.
    static bool scrollState(HWND bar,SCROLLINFO& info){
        info={sizeof(SCROLLINFO),SIF_RANGE|SIF_PAGE|SIF_POS};
        DWORD_PTR read=0;
        return SendMessageTimeoutW(bar,SBM_GETSCROLLINFO,0,reinterpret_cast<LPARAM>(&info),
            SMTO_ABORTIFHUNG|SMTO_BLOCK,16,&read) && read && info.nPage;
    }
    static bool offsetForScroll(const SCROLLINFO& initial,const SCROLLINFO& current,int pixels,int& offset){
        if(!initial.nPage || current.nMin!=initial.nMin || current.nMax!=initial.nMax ||
                current.nPage!=initial.nPage || pixels<=0)return false;
        offset=MulDiv(initial.nPos-current.nPos,pixels,int(initial.nPage));
        return true;
    }
    static void hideMarker(){
        if(marker && IsWindowVisible(marker))ShowWindow(marker,SW_HIDE);
    }
    static void positionMarker(int offset,bool moved=false){
        if(!marker || (!moved && offset==markerOffset && IsWindowVisible(marker)))return;
        const int width=std::max(2,MulDiv(3,markerDpi,96));
        const int inset=std::max(1,MulDiv(4,markerDpi,96));
        const int extent=sourcePanel.bottom-sourcePanel.top;
        HRGN region=CreateRectRgn(0,0,0,0);
        if(!region){hideMarker();return;}
        bool any=false;
        for(const auto& band:sourceRows){
            const int top=std::max(0,band.top+offset+inset),bottom=std::min(extent,band.bottom+offset-inset);
            if(bottom-top<width)continue;
            HRGN piece=CreateRoundRectRgn(0,top,width+1,bottom+1,width,width);
            const bool ok=piece && CombineRgn(region,region,piece,RGN_OR)!=ERROR;
            if(piece)DeleteObject(piece);
            if(!ok){any=false;break;}
            any=true;
        }
        if(!any || !SetWindowRgn(marker,region,FALSE)){DeleteObject(region);hideMarker();return;}
        markerOffset=offset;
        SetWindowPos(marker,HWND_TOP,markerLeft-width,sourcePanel.top,width,extent,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        InvalidateRect(marker,nullptr,FALSE);
    }
    static void captureSource(size_t count){
        hideMarker();sourceRows.clear();
        if(!count || count>512)return;
        const auto selected=locator.row(owner,uiTheme,false,sourcePanel,count,&sourceRows,true);
        if(IsRectEmpty(&selected) || sourceRows.size()!=count || !GetWindowRect(locator.bar,&sourceScroll) ||
           !scrollState(locator.bar,sourceInfo)){
            sourceRows.clear();return;
        }
        sourceView=locator.view;sourceBar=locator.bar;
        markerLeft=selected.left;markerDpi=dpi;
        if(!marker){
            marker=make(true);
            if(!marker){sourceRows.clear();return;}
            SetWindowTextW(marker,L"PhotoshopMenu.LayerMove.Source");
            SetLayeredWindowAttributes(marker,0,255,LWA_ALPHA);
        }
        positionMarker(0);
    }
    static void refreshSource(){
        if(sourceRows.empty())return;
        RECT scroll{};POINT origin{};SCROLLINFO current{};int offset=0;
        if(markerDpi!=dpi || !IsWindowVisible(sourceView) || GetAncestor(sourceView,GA_ROOTOWNER)!=owner ||
           GetParent(sourceBar)!=sourceView || !GetWindowRect(sourceBar,&scroll) || !ClientToScreen(sourceView,&origin)){
            hideMarker();sourceRows.clear();return;
        }
        if(!scrollState(sourceBar,current)){hideMarker();return;}
        if(!offsetForScroll(sourceInfo,current,sourceScroll.bottom-sourceScroll.top,offset)){
            hideMarker();sourceRows.clear();return;
        }
        const bool moved=!EqualRect(&scroll,&sourceScroll) || origin.x!=sourcePanel.left;
        markerLeft+=origin.x-sourcePanel.left;
        sourcePanel={origin.x,scroll.top,scroll.left,scroll.bottom};
        sourceScroll=scroll;
        positionMarker(offset,moved);
    }
    static void showMode(){
        RECT canvas{};
        EnumChildWindows(owner,[](HWND child,LPARAM data)->BOOL{
            RECT surface{};
            if(IsWindowVisible(child) && GradientNavigation::windowClass(child,L"PSViewC") && GetWindowRect(child,&surface) &&
               GradientNavigation::findImage(child,surface,*reinterpret_cast<RECT*>(data)))return FALSE;
            return TRUE;
        },reinterpret_cast<LPARAM>(&canvas));
        if(IsRectEmpty(&canvas))GetWindowRect(owner,&canvas);
        MONITORINFO monitor{sizeof(monitor)};
        if(GetMonitorInfoW(MonitorFromRect(&canvas,MONITOR_DEFAULTTONEAREST),&monitor)){
            RECT clipped{};
            if(IntersectRect(&clipped,&canvas,&monitor.rcWork))canvas=clipped;
        }
        HDC dc=GetDC(modeTip);auto old=SelectObject(dc,tipFont);SIZE size{};
        GetTextExtentPoint32W(dc,modeLabel.c_str(),int(modeLabel.size()),&size);
        SelectObject(dc,old);ReleaseDC(modeTip,dc);
        const int w=std::min(int(canvas.right-canvas.left)-2*pad,int(size.cx)+2*pad);
        const int h=std::max(int(size.cy)+2*pad,MulDiv(int(menuControlHeight),dpi,96));
        if(w<=2*pad || h+2*pad>canvas.bottom-canvas.top){ShowWindow(modeTip,SW_HIDE);return;}
        place(modeTip,(canvas.left+canvas.right-w)/2,canvas.bottom-h-pad,w,h);
    }
    static void place(HWND hwnd,int x,int y,int w,int h){
        RECT old{};GetWindowRect(hwnd,&old);
        if(IsWindowVisible(hwnd) && old.left==x && old.top==y && old.right-x==w && old.bottom-y==h)return;
        if(hwnd!=line && (old.right-old.left!=w || old.bottom-old.top!=h)){
            const int diameter=std::max(2,int(std::lround(2*figmaCornerRadius*ImGui_ImplWin32_GetDpiScaleForHwnd(owner))));
            HRGN region=hwnd==choices?buttonRegion(w,h,height,diameter):CreateRoundRectRgn(0,0,w+1,h+1,diameter,diameter);
            if(!region || !SetWindowRgn(hwnd,region,FALSE)){
                if(region)DeleteObject(region);
                ShowWindow(hwnd,SW_HIDE);return;
            }
        }
        SetWindowPos(hwnd,HWND_TOP,x,y,w,h,SWP_SHOWWINDOW|SWP_NOACTIVATE);
    }
    static RECT hoverBounds(RECT group,RECT work,RECT panel,int w,int h,int gap){
        const LONG x=(group.left+group.right-w)/2,y=(group.top+group.bottom-h)/2;
        if(work.right-work.left<w || work.bottom-work.top<h)return {};
        for(POINT origin:{POINT{x,group.top-gap-h},POINT{group.right+gap,y},
                POINT{group.left-gap-w,y},POINT{x,group.bottom+gap}}){
            const LONG left=std::clamp(origin.x,work.left,work.right-w);
            const LONG top=std::clamp(origin.y,work.top,work.bottom-h);
            RECT r{left,top,left+w,top+h},overlap{},keep=group;
            InflateRect(&keep,gap,gap);
            if(IntersectRect(&overlap,&r,&keep))continue;
            if(!IsRectEmpty(&panel) && IntersectRect(&overlap,&r,&panel)){
                // A late row read can leave the frozen button group inside the panel.
                // Slide the hint to the nearer clear edge without moving the hit target.
                const LONG before=panel.left-gap-w,after=panel.right+gap;
                const bool preferLeft=std::abs(left-before)<=std::abs(left-after);
                for(const LONG edge:{preferLeft?before:after,preferLeft?after:before}){
                    RECT shifted{edge,top,edge+w,top+h};
                    if(edge>=work.left && shifted.right<=work.right && !IntersectRect(&overlap,&shifted,&keep))
                        return shifted;
                }
                continue;
            }
            return r;
        }
        return {};
    }
    static void resetTip(){
        timing.reset();visual.reset();
        if(tip){KillTimer(tip,1);ShowWindow(tip,SW_HIDE);}
    }
    static void updateTip(){
        if(!tip)return;
        const auto now=GetTickCount64();
        if(!target || !foreground() || submitted || pressed>=0 || (GetAsyncKeyState(VK_LBUTTON)&0x8000)){
            resetTip();return;
        }
        int part=-1;
        {
            POINT cursor{};ChoiceFocus current{};HWND capture=nullptr;
            if(!IsWindowVisible(choices) || !GetCursorPos(&cursor) || WindowFromPoint(cursor)!=choices ||
               !sampleChoiceFocus(choices,current,capture) || capture){resetTip();return;}
            ScreenToClient(choices,&cursor);
            const int index=hit(choices,cursor);
            if(index<0 || allowed[index] || reasons[index].empty()){resetTip();return;}
            part=timing.update(index,1,now,false,true);
            if(part<0){
                visual.reset();ShowWindow(tip,SW_HIDE);
                if(index<0)KillTimer(tip,1);
                else SetTimer(tip,1,USER_TIMER_MINIMUM,nullptr);
                return;
            }
        }
        const auto& label=reasons[part];
        const auto value=wide(label);
        HDC dc=GetDC(tip);auto prior=SelectObject(dc,tipFont);SIZE size{};
        GetTextExtentPoint32W(dc,value.c_str(),int(value.size()),&size);
        SelectObject(dc,prior);ReleaseDC(tip,dc);
        const int w=std::min({int(size.cx)+2*pad,MulDiv(300,dpi,96),int(work.right-work.left)});
        const int h=std::max(int(size.cy)+2*pad,MulDiv(int(menuControlHeight),dpi,96));
        if(w<=2*pad || h>work.bottom-work.top){resetTip();return;}
        RECT area=hoverBounds(group,work,avoid,w,h,pad);
        if(IsRectEmpty(&area)){resetTip();return;}
        // Never animate through the buttons when a screen edge changes the preferred side.
        if(visual.ready && (visual.to.y!=area.top || visual.to.w!=area.bottom ||
            (visual.to.z<=group.left && area.left>=group.right) ||
            (visual.to.x>=group.right && area.right<=group.left)))visual.reset();
        visual.update(label,{float(area.left),float(area.top),float(area.right),float(area.bottom)},1,now);
        const auto r=visual.bounds;
        place(tip,int(std::lround(r.x)),int(std::lround(r.y)),int(std::lround(r.z-r.x)),h);
        InvalidateRect(tip,nullptr,FALSE);
        if(timing.shown!=timing.pending || visual.blend<1)SetTimer(tip,1,USER_TIMER_MINIMUM,nullptr);
        else KillTimer(tip,1);
    }
    static void drawTip(HDC dc,RECT r){
        const COLORREF bg=menuTipBackground&0xffffff,fg=menuTipText&0xffffff;
        fill(dc,r,bg);InflateRect(&r,-pad,0);
        auto old=SelectObject(dc,tipFont);SetBkMode(dc,TRANSPARENT);
        auto draw=[&](const std::string& str,float alpha){
            if(str.empty() || alpha<=0)return;
            const auto mix=[&](int a,int b){return BYTE(std::lround(a+(b-a)*alpha));};
            SetTextColor(dc,RGB(mix(GetRValue(bg),GetRValue(fg)),mix(GetGValue(bg),GetGValue(fg)),mix(GetBValue(bg),GetBValue(fg))));
            DrawTextW(dc,wide(str).c_str(),-1,&r,DT_CENTER|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        };
        draw(visual.previous,1-visual.blend);draw(visual.text,visual.blend);
        SelectObject(dc,old);
    }
    static void resetInteraction(){
        resetTip();
        pressed=hover=-1;
        pressedAt=0;
        choicePress={};
        if(choices)KillTimer(choices,choiceCaptureTimer);
        const HWND capture=GetCapture();
        if(capture && capture==choices)ReleaseCapture();
    }
    static void hide(){
        resetInteraction();
        hideMarker();
        for(auto hwnd:{modeTip,choices,line})if(hwnd)ShowWindow(hwnd,SW_HIDE);
    }
    static bool preserveChoiceAnchor(bool reanchor,bool visible,RECT placed,POINT cursor,bool overChoices,bool captured,bool rowMoved=false){
        return !reanchor && visible && (captured || (!rowMoved && overChoices && PtInRect(&placed,cursor)));
    }
    static void layout(bool reanchor=false){
        if(!foreground() || submitted){hide();return;}
        RECT bounds{},panel{};GetWindowRect(owner,&bounds);
        if(!reanchor && !IsRectEmpty(&lastOwner) && !EqualRect(&bounds,&lastOwner)){
            fallback.x+=bounds.left-lastOwner.left;
            fallback.y+=bounds.top-lastOwner.top;
            lastModeLayout=0;
        }
        lastOwner=bounds;
        HMONITOR monitor=MonitorFromPoint(fallback,MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if(GetMonitorInfoW(monitor,&info)){
            RECT clipped{};
            if(IntersectRect(&clipped,&bounds,&info.rcWork))bounds=clipped;
        }
        const float scale=ImGui_ImplWin32_GetDpiScaleForHwnd(owner);
        dpi=int(std::lround(96*scale));
        pad=menuTipPaddingPixels(dpi);
        work=bounds;
        const int em=menuTipFontPixels(dpi);
        if(!tipFont || tipPixels!=em){
            if(tipFont)DeleteObject(tipFont);
            tipFont=createMenuTipFont(em);tipPixels=em;
        }
        const int gap=std::max(1,int(MenuControls::PanelStyle::padding(scale)));
        const int textPx=MulDiv(int(std::lround(menuFontEms[menuFontIndex(MenuTextRole::Control)])),dpi,96);
        if(!font || textPx!=pixels){
            if(font)DeleteObject(font);
            font=createMenuTipFont(textPx);pixels=textPx;button={};
        }
        border=std::max(1,int(std::lround(menuControlBorder*scale)));
        iconSize=int(std::lround(figmaBasicIconSize*scale));
        iconGap=int(std::lround(figmaBasicIconGap*scale));
        const auto now=GetTickCount64();
        if(!IsWindowVisible(modeTip) || now-lastModeLayout>=600){
            showMode();lastModeLayout=now;
        }
        if(!target){
            ShowWindow(choices,SW_HIDE);ShowWindow(line,SW_HIDE);
            updateTip();return;
        }
        if(!button.cx){
            HDC dc=GetDC(choices);auto old=SelectObject(dc,font);
            SIZE measured{};
            for(int i=0;i<2;++i){
                if(!GetTextExtentPoint32W(dc,labels[i],lstrlenW(labels[i]),&labelSize[i])){
                    measured={};break;
                }
                measured.cx=std::max(measured.cx,labelSize[i].cx);
                measured.cy=std::max(measured.cy,labelSize[i].cy);
            }
            SelectObject(dc,old);ReleaseDC(choices,dc);
            button=measured;
        }
        height=std::max(int(std::ceil(menuControlHeight*scale)),int(button.cy)+2*gap);
        row=locator.row(owner,uiTheme,false,panel,targets.size(),nullptr,true);
        const int width=button.cx+iconSize+iconGap+int(std::ceil((figmaBasicLeftPadding+figmaBasicRightPadding)*scale));
        const int rowGap=std::max(1,int(std::lround(menuCompactGap*scale)));
        const auto stack=placement(bounds,fallback,width,height,IsRectEmpty(&row)?gap:rowGap,row);
        if(IsRectEmpty(&stack)){ShowWindow(choices,SW_HIDE);ShowWindow(line,SW_HIDE);resetTip();return;}
        RECT placed{},withinWorkspace{};POINT cursor{};
        const bool visible=IsWindowVisible(choices) && GetWindowRect(choices,&placed) && IntersectRect(&withinWorkspace,&bounds,&placed);
        if(!visible && GetCapture()==choices)resetInteraction();
        const bool overChoices=visible && GetCursorPos(&cursor) && WindowFromPoint(cursor)==choices;
        // A newly resolved row replaces the pointer fallback even on hover.
        // While pressed, defer the correction until mouse capture ends.
        const bool moved=!IsRectEmpty(&row) && !EqualRect(&stack,&placed);
        if(!preserveChoiceAnchor(reanchor,visible,placed,cursor,overChoices,GetCapture()==choices,moved)){
            place(choices,stack.left,stack.top,width,stack.bottom-stack.top);
            if(moved)InvalidateRect(choices,nullptr,FALSE);
            if(moved && hover>=0){
                hover=-1;resetTip();
            }
        }
        GetWindowRect(choices,&group);
        avoid=IsRectEmpty(&row)?RECT{}:panel;
        updateTip();
        if(hover>=0 && allowed[hover] && !IsRectEmpty(&row)){
            const int thick=std::max(1,int(std::lround(2*scale)));
            place(line,row.left,hover?row.bottom-thick:row.top,row.right-row.left,thick);
        }else ShowWindow(line,SW_HIDE);
    }
    static int hit(HWND hwnd,POINT point){
        RECT bounds{};GetClientRect(hwnd,&bounds);
        if(!PtInRect(&bounds,point))return -1;
        if(hwnd==choices)for(int i=0;i<2;++i){
            const RECT area=segment(bounds,i,border,height);
            if(PtInRect(&area,point))return i;
        }
        return -1;
    }
    static void hoverAt(int next){
        if(next==hover){if(next<0)updateTip();return;}
        hover=next;layout();InvalidateRect(choices,nullptr,FALSE);
    }
    static void drawChoice(HDC dc,RECT area,int index){
        const bool active=hover==index && allowed[index];
        const auto ink=color(!allowed[index]?ImGuiCol_TextDisabled:active?MenuControls::primaryText:ImGuiCol_Text);
        const auto surface=color(active?(pressed==index?MenuControls::primaryActive:MenuControls::primaryFill):ImGuiCol_Button);
        const int diameter=std::max(2,MulDiv(int(figmaCornerRadius*2),dpi,96)-2*border);
        SetDCBrushColor(dc,surface);
        auto oldBrush=SelectObject(dc,GetStockObject(DC_BRUSH)),oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,area.left,area.top,area.right,area.bottom,diameter,diameter);
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);
        SIZE size=labelSize[index];
        if(!button.cx)GetTextExtentPoint32W(dc,labels[index],lstrlenW(labels[index]),&size);
        const int x=(area.left+area.right-size.cx-iconSize-iconGap)/2;
        const int y=(area.top+area.bottom-iconSize)/2;
        const float unit=iconSize/figmaIconSize;
        auto pen=CreatePen(PS_SOLID,std::max(1,int(std::lround(menuIconStroke(1.f,unit)))),ink);
        const auto old=SelectObject(dc,pen);
        // Use the same two open paths as the Caps layer movement controls.
        const auto stroke=[&](const auto& path){
            POINT points[sizeof(path)/sizeof(path[0])]{};
            for(size_t i=0;i<std::size(path);++i)
                points[i]={x+std::lround(path[i].x*unit),y+std::lround(path[i].y*unit)};
            Polyline(dc,points,int(std::size(path)));
        };
        if(index){stroke(styledPath10_0);stroke(styledPath10_1);}
        else {stroke(styledPath9_0);stroke(styledPath9_1);}
        SelectObject(dc,old);DeleteObject(pen);
        area.left=x+iconSize+iconGap;
        SetTextColor(dc,ink);
        DrawTextW(dc,labels[index],-1,&area,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
    }
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        const POINT p={short(LOWORD(lp)),short(HIWORD(lp))};
        switch(msg){
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_NCHITTEST:if(hwnd==modeTip || hwnd==line || hwnd==marker || hwnd==tip)return HTTRANSPARENT;break;
        case WM_TIMER:
            if(hwnd==tip){updateTip();return 0;}
            if(hwnd==choices && wp==choiceCaptureTimer){
                if(choicePress.down && GetTickCount64()-choicePress.down<=100 &&
                        (GetAsyncKeyState(VK_LBUTTON)&0x8000))observeChoiceCapture(hwnd,true);
                else KillTimer(hwnd,choiceCaptureTimer);
                if(!choicePress.down || choicePress.captured)KillTimer(hwnd,choiceCaptureTimer);
            }else{
                layout();
                if(hwnd==modeTip && !submitted && foreground())refreshSource();
            }
            return 0;
        case WM_MOUSEMOVE:
            if(hwnd==choices){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                hoverAt(hit(hwnd,p));
            }
            return 0;
        case WM_MOUSELEAVE:
            if(hwnd==choices){hoverAt(-1);resetTip();}
            return 0;
        case WM_RBUTTONUP:
            if((hwnd==choices) && foreground() && !submitted && pressed<0){
                submitted=true;hide();
                std::cout<<Json{{"type","action"},{"action","layer.move.cancel"},{"params",{{"epoch",epoch}}}}.dump()<<std::endl;
            }
            return 0;
        case WM_LBUTTONDOWN:
            if(foreground() && !submitted){
                if(pressed>=0){resetInteraction();return 0;}
                pressedAt=0;
                choicePress={};
                pressed=hit(hwnd,p);
                if(pressed>=0 && pressed<2 && !allowed[pressed])pressed=-1;
                resetTip();
                if(pressed>=0){
                    InvalidateRect(hwnd,nullptr,FALSE);
                    HWND capture=nullptr;
                    if(!GetCapture() && choiceMouseMessage(hwnd,true) &&
                            sampleChoiceFocus(hwnd,choicePress.focus,capture) && !capture)
                        choicePress.down=messageTick();
                    SetCapture(hwnd);
                    if(hwnd==choices && GetCapture()==hwnd){
                        pressedAt=GetTickCount64();
                        if(choicePress.down){
                            observeChoiceCapture(hwnd,true);
                            if(choicePress.down && !choicePress.captured)
                                SetTimer(hwnd,choiceCaptureTimer,USER_TIMER_MINIMUM,nullptr);
                        }
                    }
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            pressed=-1;pressedAt=0;choicePress={};
            InvalidateRect(hwnd,nullptr,FALSE);
            if(hwnd==choices)KillTimer(hwnd,choiceCaptureTimer);
            return 0;
        case WM_LBUTTONUP:{
            const int part=hit(hwnd,p);
            const bool fire=part>=0 && part==pressed && !submitted && foreground() && allowed[part];
            const auto pressedTick=pressedAt;
            ULONGLONG up=0;
            if(fire && choicePress.captured && choiceMouseMessage(hwnd,false)){
                up=messageTick();
                observeChoiceCapture(hwnd,false);
            }
            if(hwnd==choices)KillTimer(hwnd,choiceCaptureTimer);
            const auto releasedTick=hwnd==choices && GetCapture()==hwnd?GetTickCount64():0;
            const auto proof=choicePress;
            pressed=-1;
            pressedAt=0;
            choicePress={};
            if(GetCapture()==hwnd)ReleaseCapture();
            if(fire){
                submitted=true;layout();
                Json params={{"epoch",epoch}};
                {
                    params["placement"]=part?"after":"before";params["target_ids"]=targets;
                    if(pressedTick && releasedTick){
                        auto& choice=params["choice"]={{"hwnd",reinterpret_cast<uintptr_t>(hwnd)},
                            {"pressed",pressedTick},{"released",releasedTick}};
                        if(!GetCapture() && proof.down && proof.down<=pressedTick && pressedTick<releasedTick &&
                                pressedTick<=proof.captured && proof.captured<=up && up<=releasedTick &&
                                releasedTick-proof.down<=200){
                            choice["native"]={{"root",reinterpret_cast<uintptr_t>(owner)},
                                {"focus",reinterpret_cast<uintptr_t>(proof.focus.focus)},
                                {"layout",reinterpret_cast<uintptr_t>(proof.focus.layout)},
                                {"pid",proof.focus.pid},{"thread",proof.focus.thread},
                                {"down",proof.down},{"observed",proof.captured},{"up",up}};
                        }
                    }
                }
                std::cout<<Json{{"type","action"},{"action","layer.move.execute"},{"params",params}}.dump()<<std::endl;
            }else if(hwnd==choices)layout();
            return 0;
        }
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{
            PAINTSTRUCT paint{};HDC dc=BeginPaint(hwnd,&paint);
            RECT r{};GetClientRect(hwnd,&r);
            if(hwnd==tip){drawTip(dc,r);EndPaint(hwnd,&paint);return 0;}
            if(hwnd==marker){fill(dc,r,menuTipBackground&0xffffff);EndPaint(hwnd,&paint);return 0;}
            if(hwnd==line){fill(dc,r,color(ImGuiCol_NavCursor));EndPaint(hwnd,&paint);return 0;}
            fill(dc,r,color(ImGuiCol_Border));
            auto old=SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
            if(hwnd==modeTip){
                fill(dc,r,menuTipBackground&0xffffff);
                SelectObject(dc,tipFont);SetTextColor(dc,menuTipText&0xffffff);InflateRect(&r,-pad,0);
                DrawTextW(dc,modeLabel.c_str(),-1,&r,DT_CENTER|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
            }else for(int i=0;i<2;++i)drawChoice(dc,segment(r,i,border,height),i);
            SelectObject(dc,old);EndPaint(hwnd,&paint);return 0;
        }}
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
public:
    static bool selfTestChoiceAnchor(){
        for(int edge:{1,2,3}){
            const int h=24*edge,w=96*edge;
            const RECT bounds{0,0,w,4*h};
            const RECT upper=segment(bounds,0,edge,h),lower=segment(bounds,1,edge,h);
            const POINT mid{w/2,h*2};
            HRGN region=buttonRegion(w,4*h,h,8*edge);
            if(!region)return false;
            const bool good=!PtInRegion(region,mid.x,mid.y) && !PtInRegion(region,0,0) &&
                PtInRegion(region,w/2,h/2) && PtInRegion(region,w/2,h*3+h/2);
            DeleteObject(region);
            if(!good || PtInRect(&upper,mid) || PtInRect(&lower,mid) ||
               !PtInRect(&upper,{w/2,h/2}) || !PtInRect(&lower,{w/2,h*3+h/2}))return false;
            const RECT work{-1920,0,0,1080};
            const RECT selected{-600,400,-10,400+37*edge};
            const auto aboveRow=placement(work,{-450,selected.top+1},w,h,4*edge,selected);
            const auto belowRow=placement(work,{-450,selected.bottom-1},w,h,4*edge,selected);
            if(!EqualRect(&aboveRow,&belowRow) || aboveRow.top+h!=selected.top-4*edge ||
               aboveRow.bottom-h!=selected.bottom+4*edge || aboveRow.left+w/2!=-450)return false;
            const RECT scrolled{-600,300,-10,300+37*edge};
            const auto shifted=placement(work,{-12,515},w,h,4*edge,scrolled);
            if(shifted.right>scrolled.right || shifted.top!=aboveRow.top-100 || shifted.bottom!=aboveRow.bottom-100)return false;
            const RECT centred=placement(work,{-450,515},w,h,6*edge);
            if(centred.left+w/2!=-450 || centred.top+2*h!=515)return false;
            for(POINT corner:{POINT{-1,0},POINT{-1920,1079}}){
                const auto box=placement(work,corner,w,h,6*edge);
                if(IsRectEmpty(&box) || PtInRect(&box,corner) || box.left<work.left || box.right>0 ||
                   box.top<0 || box.bottom>work.bottom)return false;
            }
        }
        const RECT desktop{-1920,0,0,1080},buttons{-500,300,-300,420},panel{-280,0,0,1080};
        const auto above=hoverBounds(buttons,desktop,panel,160,40,6);
        const auto wide=hoverBounds(buttons,desktop,panel,440,40,6);
        const auto side=hoverBounds({-500,0,-300,120},desktop,panel,160,40,6);
        const auto held=hoverBounds({-236,400,-16,510},desktop,panel,240,55,12);
        if(held.right!=panel.left-12 || held.bottom!=388)return false;
        const auto below=hoverBounds({0,0,180,60},{0,0,180,150},{},150,40,6);
        if(above.left!=-480 || above.bottom!=294 || wide.right>panel.left-6 ||
           side.right>-506 || below.top!=66 || below.left!=15)return false;
        SCROLLINFO first{},next{};int delta=0;
        first.nPage=800;first.nMax=2400;first.nPos=100;next=first;next.nPos=141;
        if(!offsetForScroll(first,next,1600,delta) || delta!=-82)return false;
        next.nMax--;
        if(offsetForScroll(first,next,1600,delta))return false;
        const RECT fallbackArea{3430,1416,3631,1610};
        const POINT pressedAt{3530,1464},outside{2700,1190};
        return preserveChoiceAnchor(false,true,fallbackArea,pressedAt,true,false) &&
            !preserveChoiceAnchor(false,true,fallbackArea,pressedAt,true,false,true) &&
            preserveChoiceAnchor(false,true,fallbackArea,pressedAt,true,true,true) &&
            preserveChoiceAnchor(false,true,fallbackArea,outside,false,true) &&
            !preserveChoiceAnchor(false,true,fallbackArea,outside,false,false) &&
            !preserveChoiceAnchor(false,true,fallbackArea,pressedAt,false,false) &&
            !preserveChoiceAnchor(false,false,fallbackArea,pressedAt,true,true) &&
            !preserveChoiceAnchor(true,true,fallbackArea,pressedAt,true,true);
    }
    static void clear(){
        resetInteraction();submitted=target=false;
        for(auto hwnd:{tip,line,choices,modeTip,marker})if(hwnd)DestroyWindow(hwnd);
        tip=line=choices=modeTip=owner=nullptr;
        marker=sourceBar=sourceView=nullptr;sourceRows.clear();sourceLabel.clear();
        if(tipFont){DeleteObject(tipFont);tipFont=nullptr;}
        if(font){DeleteObject(font);font=nullptr;}
        for(auto pixels:{&locator.strip,&locator.edge}){
            pixels->reset();if(pixels->dc){DeleteDC(pixels->dc);pixels->dc=nullptr;}
        }
        locator.sampledAt=0;row={};lastOwner={};
    }
    static void update(const Json& event){
        const auto phase=event.at("phase").get<std::string>();
        if(phase=="idle"){clear();return;}
        const auto nextOwner=reinterpret_cast<HWND>(event.at("owner").get<uintptr_t>());
        if(nextOwner!=owner || !modeTip){
            clear();
            if(!IsWindow(nextOwner))return;
            owner=nextOwner;
            WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
            wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=name;RegisterClassW(&wc);
            modeTip=make(true);choices=make(false);line=make(true);tip=make(true);
            if(!modeTip || !choices || !line || !tip){clear();return;}
            SetWindowTextW(modeTip,L"PhotoshopMenu.LayerMove.Mode");
            SetLayeredWindowAttributes(modeTip,0,BYTE(menuTipBackground>>IM_COL32_A_SHIFT),LWA_ALPHA);
            SetLayeredWindowAttributes(tip,0,BYTE(menuTipBackground>>IM_COL32_A_SHIFT),LWA_ALPHA);
            SetLayeredWindowAttributes(line,0,255,LWA_ALPHA);
        }
        const int nextEpoch=event.at("epoch");
        const bool nextTarget=phase=="target",before=event.value("can_before",false),after=event.value("can_after",false);
        const auto nextTargets=event.value("target_ids",Json::array());
        const bool reanchor=submitted || !epoch || nextEpoch!=epoch || nextTarget!=target || nextTargets!=targets ||
            before!=allowed[0] || after!=allowed[1];
        if(reanchor){
            resetInteraction();locator.sampledAt=0;row={};lastModeLayout=0;
            RECT rect{};GetWindowRect(owner,&rect);
            if(!GetCursorPos(&fallback) || !PtInRect(&rect,fallback))
                fallback={(rect.left+rect.right)/2,(rect.top+rect.bottom)/2};
        }
        submitted=false;epoch=nextEpoch;target=nextTarget;targets=nextTargets;
        SetTimer(modeTip,1,300,nullptr);
        allowed[0]=before;allowed[1]=after;
        reasons[0]=event.value("reason_before",std::string());
        reasons[1]=event.value("reason_after",std::string());
        if(event.contains("source_count")){
            sourceLabel=L"已标记 "+std::to_wstring(event.at("count").get<int>())+L" 层";
            auto text=wide(event.value("source_name",std::string()));
            if(text.size()>14){
                text.resize(IS_HIGH_SURROGATE(text[13])?13:14);
                text+=L"…";
            }
            if(!text.empty())sourceLabel+=L"「"+text+L"」";
        }
        modeLabel=L"移动模式 · "+sourceLabel+(target?L" · 选择上方或下方":L" · 请选择目标图层")+L" · 右键取消";
        layout(reanchor);
        if(event.contains("source_count") && foreground())captureSource(event.at("source_count").get<size_t>());
        InvalidateRect(modeTip,nullptr,FALSE);InvalidateRect(choices,nullptr,FALSE);
    }
};
