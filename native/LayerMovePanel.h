#pragma once

// Owned tool windows stay outside the Layers row and never activate the menu.
class LayerMovePanel {
    inline static HWND owner=nullptr, cancelButton=nullptr, tip=nullptr, choices=nullptr, line=nullptr;
    inline static GradientLayerTint locator;
    inline static RECT row{};
    inline static POINT fallback{};
    inline static Json targets=Json::array();
    inline static std::string caption, reasons[2];
    inline static HFONT tipFont=nullptr;
    inline static int tipPixels=0,dpi=96,pad=0;
    inline static RECT work{},group{},avoid{};
    inline static HoverTipState timing;
    inline static TipVisual visual;
    inline static ULONGLONG markedAt=0;
    inline static HFONT font=nullptr;
    inline static int epoch=0,hover=-1,pressed=-1,pixels=0,height=0;
    inline static int border=1,iconSize=0,iconGap=0;
    inline static bool overClose=false;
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
    static void place(HWND hwnd,int x,int y,int w,int h){
        RECT old{};GetWindowRect(hwnd,&old);
        if(IsWindowVisible(hwnd) && old.left==x && old.top==y && old.right-x==w && old.bottom-y==h)return;
        if(hwnd!=line && (old.right-old.left!=w || old.bottom-old.top!=h)){
            const int diameter=std::max(2,int(std::lround(2*figmaCornerRadius*ImGui_ImplWin32_GetDpiScaleForHwnd(owner))));
            HRGN region=CreateRoundRectRgn(0,0,w+1,h+1,diameter,diameter);
            if(region && !SetWindowRgn(hwnd,region,FALSE))DeleteObject(region);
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
        if(!foreground() || submitted || pressed>=0 || (GetAsyncKeyState(VK_LBUTTON)&0x8000)){
            if(!target)markedAt=0;
            resetTip();return;
        }
        int part=-1;
        if(target){
            POINT cursor{};ChoiceFocus current{};HWND capture=nullptr;
            if(!IsWindowVisible(choices) || !GetCursorPos(&cursor) || WindowFromPoint(cursor)!=choices ||
               !sampleChoiceFocus(choices,current,capture) || capture){resetTip();return;}
            ScreenToClient(choices,&cursor);
            RECT client{};GetClientRect(choices,&client);
            const int index=hit(choices,cursor);
            const bool divider=index<0 && cursor.x>=border && cursor.x<client.right-border &&
                cursor.y>=segment(client,0,border).bottom && cursor.y<segment(client,1,border).top;
            part=timing.update(index,1,now,divider,true);
            if(part<0){
                visual.reset();ShowWindow(tip,SW_HIDE);
                if(index<0)KillTimer(tip,1);
                else SetTimer(tip,1,USER_TIMER_MINIMUM,nullptr);
                return;
            }
        }else if(!markedAt || now-markedAt>=menuFeedbackDurationMs){
            resetTip();return;
        }
        const std::string label=part<0?caption:(!allowed[part] && !reasons[part].empty())?
            reasons[part]:caption+(part?"下方":"上方");
        const auto value=wide(label);
        HDC dc=GetDC(tip);auto prior=SelectObject(dc,tipFont);SIZE size{};
        GetTextExtentPoint32W(dc,value.c_str(),int(value.size()),&size);
        SelectObject(dc,prior);ReleaseDC(tip,dc);
        const int w=std::min({int(size.cx)+2*pad,MulDiv(300,dpi,96),int(work.right-work.left)});
        const int h=std::max(int(size.cy)+2*pad,MulDiv(int(menuControlHeight),dpi,96));
        if(w<=2*pad || h>work.bottom-work.top){resetTip();return;}
        RECT area=target?hoverBounds(group,work,avoid,w,h,pad):menuFeedbackBounds(fallback,work,w,h,dpi);
        if(IsRectEmpty(&area)){resetTip();return;}
        // Never animate through the buttons when a screen edge changes the preferred side.
        if(visual.ready && (visual.to.y!=area.top || visual.to.w!=area.bottom ||
            (visual.to.z<=group.left && area.left>=group.right) ||
            (visual.to.x>=group.right && area.right<=group.left)))visual.reset();
        visual.update(label,{float(area.left),float(area.top),float(area.right),float(area.bottom)},1,now);
        const auto r=visual.bounds;
        place(tip,int(std::lround(r.x)),int(std::lround(r.y)),int(std::lround(r.z-r.x)),h);
        InvalidateRect(tip,nullptr,FALSE);
        if(!target)SetTimer(tip,1,UINT(std::min<ULONGLONG>(150,menuFeedbackDurationMs-(now-markedAt))),nullptr);
        else if(timing.shown!=timing.pending || visual.blend<1)SetTimer(tip,1,USER_TIMER_MINIMUM,nullptr);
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
        overClose=false;
        pressedAt=0;
        choicePress={};
        if(choices)KillTimer(choices,choiceCaptureTimer);
        const HWND capture=GetCapture();
        if(capture && (capture==choices || capture==cancelButton))ReleaseCapture();
    }
    static void hide(){
        resetInteraction();
        for(auto hwnd:{cancelButton,choices,line})if(hwnd)ShowWindow(hwnd,SW_HIDE);
    }
    static bool preserveChoiceAnchor(bool reanchor,bool visible,RECT placed,POINT cursor,bool overChoices,bool captured){
        return !reanchor && visible && (captured || (overChoices && PtInRect(&placed,cursor)));
    }
    static void layout(bool reanchor=false){
        if(!foreground() || submitted){markedAt=0;hide();return;}
        RECT bounds{},panel{};GetWindowRect(owner,&bounds);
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
            font=createMenuTipFont(textPx);pixels=textPx;
        }
        border=std::max(1,int(std::lround(menuControlBorder*scale)));
        iconSize=int(std::lround(figmaBasicIconSize*scale));
        iconGap=int(std::lround(figmaBasicIconGap*scale));
        if(!target){
            ShowWindow(cancelButton,SW_HIDE);ShowWindow(choices,SW_HIDE);ShowWindow(line,SW_HIDE);
            updateTip();return;
        }
        HDC dc=GetDC(choices);auto old=SelectObject(dc,font);
        SIZE button{};
        for(int i=0;i<2;++i){
            SIZE measured{};
            GetTextExtentPoint32W(dc,labels[i],lstrlenW(labels[i]),&measured);
            button.cx=std::max(button.cx,measured.cx);
            button.cy=std::max(button.cy,measured.cy);
        }
        SelectObject(dc,old);ReleaseDC(choices,dc);
        height=std::max(int(std::ceil(menuControlHeight*scale)),int(button.cy)+2*gap);
        row=targets.size()==1?locator.row(owner,uiTheme,false,panel):RECT{};
        const int width=button.cx+iconSize+iconGap+int(std::ceil((figmaBasicLeftPadding+figmaBasicRightPadding)*scale));
        if(width>bounds.right-bounds.left || bounds.bottom-bounds.top<2*height){hide();return;}
        int x=fallback.x+2*gap,y=fallback.y+2*gap;
        if(!IsRectEmpty(&row)){
            x=panel.left-width-gap;y=(row.top+row.bottom)/2-height;
            if(x<bounds.left)x=panel.right+gap;
            if(x+width>bounds.right && panel.left-width-gap<bounds.left){
                row={};x=fallback.x+2*gap;y=fallback.y+2*gap;
            }
        }
        x=std::clamp(x,int(bounds.left),std::max(int(bounds.left),int(bounds.right)-width));
        y=std::clamp(y,int(bounds.top),std::max(int(bounds.top),int(bounds.bottom)-2*height));
        RECT placed{},withinWorkspace{};POINT cursor{};
        const bool visible=IsWindowVisible(choices) && GetWindowRect(choices,&placed) && IntersectRect(&withinWorkspace,&bounds,&placed);
        if(!visible && GetCapture()==choices)resetInteraction();
        const bool overChoices=visible && GetCursorPos(&cursor) && WindowFromPoint(cursor)==choices;
        // A row sample can become available between mouse down and mouse up.
        // Keep the visible hit area in place while drawing the current row cue.
        const bool hold=GetCapture()==choices || GetCapture()==cancelButton || overClose;
        if(!preserveChoiceAnchor(reanchor,visible,placed,cursor,overChoices,hold))
            place(choices,x,y,width,2*height);
        GetWindowRect(choices,&placed);
        const bool onRight=!IsRectEmpty(&row) && placed.left>=panel.right;
        // Only the independent close button accepts clicks. The tip is always transparent to input.
        const int side=MulDiv(int(menuShortcutHeight),dpi,96);
        const int closeX=onRight?placed.right+gap:placed.left-gap-side;
        group=placed;
        avoid=IsRectEmpty(&row)?RECT{}:panel;
        if(closeX>=bounds.left && closeX+side<=bounds.right){
            place(cancelButton,closeX,placed.top,side,side);
            group.left=std::min(group.left,LONG(closeX));
            group.right=std::max(group.right,LONG(closeX+side));
        }else ShowWindow(cancelButton,SW_HIDE);
        updateTip();
        if(hover>=0 && allowed[hover] && !IsRectEmpty(&row)){
            const int thick=std::max(1,int(std::lround(2*scale)));
            place(line,row.left,hover?row.bottom-thick:row.top,row.right-row.left,thick);
        }else ShowWindow(line,SW_HIDE);
    }
    static RECT segment(RECT bounds,int index,int edge){
        const LONG mid=bounds.bottom/2;
        InflateRect(&bounds,-edge,-edge);
        if(index)bounds.top=mid+edge-edge/2;
        else bounds.bottom=mid-edge/2;
        return bounds;
    }
    static int hit(HWND hwnd,POINT point){
        RECT bounds{};GetClientRect(hwnd,&bounds);
        if(!PtInRect(&bounds,point))return -1;
        if(hwnd==cancelButton){
            InflateRect(&bounds,-border,-border);
            return PtInRect(&bounds,point)?2:-1;
        }
        if(hwnd==choices)for(int i=0;i<2;++i){
            const RECT area=segment(bounds,i,border);
            if(PtInRect(&area,point))return i;
        }
        return -1;
    }
    static void hoverAt(int next){
        if(next==hover){if(next<0)updateTip();return;}
        hover=next;layout();InvalidateRect(choices,nullptr,FALSE);InvalidateRect(cancelButton,nullptr,FALSE);
    }
    static void drawChoice(HDC dc,RECT area,int index){
        const bool active=hover==index && allowed[index];
        const auto ink=color(!allowed[index]?ImGuiCol_TextDisabled:active?MenuControls::primaryText:ImGuiCol_Text);
        fill(dc,area,color(active?(pressed==index?MenuControls::primaryActive:MenuControls::primaryFill):ImGuiCol_Button));
        SIZE size{};GetTextExtentPoint32W(dc,labels[index],lstrlenW(labels[index]),&size);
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
        case WM_NCHITTEST:if(hwnd==line || hwnd==tip)return HTTRANSPARENT;break;
        case WM_TIMER:
            if(hwnd==tip){updateTip();return 0;}
            if(hwnd==choices && wp==choiceCaptureTimer){
                if(choicePress.down && GetTickCount64()-choicePress.down<=100 &&
                        (GetAsyncKeyState(VK_LBUTTON)&0x8000))observeChoiceCapture(hwnd,true);
                else KillTimer(hwnd,choiceCaptureTimer);
                if(!choicePress.down || choicePress.captured)KillTimer(hwnd,choiceCaptureTimer);
            }else layout();
            return 0;
        case WM_MOUSEMOVE:
            if(hwnd==choices || hwnd==cancelButton){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                if(hwnd==choices)hoverAt(hit(hwnd,p));
                else if(const bool next=hit(hwnd,p)==2;next!=overClose){overClose=next;InvalidateRect(hwnd,nullptr,FALSE);}
            }
            return 0;
        case WM_MOUSELEAVE:
            if(hwnd==choices){hoverAt(-1);resetTip();}
            if(hwnd==cancelButton && overClose){overClose=false;InvalidateRect(hwnd,nullptr,FALSE);}
            return 0;
        case WM_RBUTTONUP:
            if((hwnd==choices || hwnd==cancelButton) && foreground() && !submitted && pressed<0){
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
            const bool fire=part>=0 && part==pressed && !submitted && foreground() && (part==2 || allowed[part]);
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
                if(part!=2){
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
                std::cout<<Json{{"type","action"},{"action",part==2?"layer.move.cancel":"layer.move.execute"},{"params",params}}.dump()<<std::endl;
            }else if(hwnd==choices)layout();
            return 0;
        }
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{
            PAINTSTRUCT paint{};HDC dc=BeginPaint(hwnd,&paint);
            RECT r{};GetClientRect(hwnd,&r);
            if(hwnd==tip){drawTip(dc,r);EndPaint(hwnd,&paint);return 0;}
            if(hwnd==line){fill(dc,r,color(ImGuiCol_NavCursor));EndPaint(hwnd,&paint);return 0;}
            fill(dc,r,color(ImGuiCol_Border));
            auto old=SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
            if(hwnd==cancelButton){
                InflateRect(&r,-border,-border);
                fill(dc,r,color(overClose?(pressed==2?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered):ImGuiCol_Button));
                SetTextColor(dc,color(ImGuiCol_Text));DrawTextW(dc,L"×",-1,&r,DT_CENTER|DT_SINGLELINE|DT_VCENTER);
            }else{
                for(int i=0;i<2;++i)drawChoice(dc,segment(r,i,border),i);
            }
            SelectObject(dc,old);EndPaint(hwnd,&paint);return 0;
        }}
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
public:
    static bool selfTestChoiceAnchor(){
        for(int edge:{1,2,3}){
            const RECT bounds{0,0,96*edge,48*edge};
            const RECT upper=segment(bounds,0,edge),lower=segment(bounds,1,edge);
            const POINT mid{48*edge,24*edge};
            if(PtInRect(&upper,mid) || PtInRect(&lower,mid) || lower.top-upper.bottom!=edge ||
                !PtInRect(&upper,{mid.x,12*edge}) || !PtInRect(&lower,{mid.x,36*edge}))return false;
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
        const auto mark=menuFeedbackBounds({-10,1060},desktop,180,40,192);
        if(mark.right!=0 || mark.bottom!=1080)return false;
        const RECT fallbackArea{3430,1416,3631,1610};
        const POINT pressedAt{3530,1464},outside{2700,1190};
        return preserveChoiceAnchor(false,true,fallbackArea,pressedAt,true,false) &&
            preserveChoiceAnchor(false,true,fallbackArea,outside,false,true) &&
            !preserveChoiceAnchor(false,true,fallbackArea,outside,false,false) &&
            !preserveChoiceAnchor(false,true,fallbackArea,pressedAt,false,false) &&
            !preserveChoiceAnchor(false,false,fallbackArea,pressedAt,true,true) &&
            !preserveChoiceAnchor(true,true,fallbackArea,pressedAt,true,true);
    }
    static void clear(){
        resetInteraction();submitted=target=false;
        for(auto hwnd:{tip,line,choices,cancelButton})if(hwnd)DestroyWindow(hwnd);
        tip=line=choices=cancelButton=owner=nullptr;
        markedAt=0;
        if(tipFont){DeleteObject(tipFont);tipFont=nullptr;}
        if(font){DeleteObject(font);font=nullptr;}
        for(auto pixels:{&locator.strip,&locator.edge}){
            pixels->reset();if(pixels->dc){DeleteDC(pixels->dc);pixels->dc=nullptr;}
        }
        locator.sampledAt=0;
    }
    static void update(const Json& event){
        const auto phase=event.at("phase").get<std::string>();
        if(phase=="idle"){clear();return;}
        const auto nextOwner=reinterpret_cast<HWND>(event.at("owner").get<uintptr_t>());
        if(nextOwner!=owner || !cancelButton){
            clear();
            if(!IsWindow(nextOwner))return;
            owner=nextOwner;
            WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
            wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=name;RegisterClassW(&wc);
            cancelButton=make(false);choices=make(false);line=make(true);tip=make(true);
            if(!cancelButton || !choices || !line || !tip){clear();return;}
            SetLayeredWindowAttributes(tip,0,BYTE(menuTipBackground>>IM_COL32_A_SHIFT),LWA_ALPHA);
            SetLayeredWindowAttributes(line,0,255,LWA_ALPHA);
        }
        const int nextEpoch=event.at("epoch");
        const bool nextTarget=phase=="target",before=event.value("can_before",false),after=event.value("can_after",false);
        const auto nextTargets=event.value("target_ids",Json::array());
        const bool reanchor=submitted || !epoch || nextEpoch!=epoch || nextTarget!=target || nextTargets!=targets ||
            before!=allowed[0] || after!=allowed[1];
        if(reanchor){
            resetInteraction();locator.sampledAt=0;markedAt=GetTickCount64();
            RECT rect{};GetWindowRect(owner,&rect);
            if(!GetCursorPos(&fallback) || !PtInRect(&rect,fallback))
                fallback={(rect.left+rect.right)/2,(rect.top+rect.bottom)/2};
        }
        submitted=false;epoch=nextEpoch;target=nextTarget;targets=nextTargets;
        if(target)SetTimer(cancelButton,1,300,nullptr);
        else KillTimer(cancelButton,1);
        allowed[0]=before;allowed[1]=after;
        reasons[0]=event.value("reason_before",std::string());
        reasons[1]=event.value("reason_after",std::string());
        const auto count=std::to_string(event.at("count").get<int>());
        const auto destination=targets.size()>1?std::to_string(targets.size())+" 个目标图层":
            "「"+event.value("target_name",std::string())+"」";
        caption=target?"移动 "+count+" 层到 "+destination:"已标记 "+count+" 层 · 请选择目标图层";
        layout(reanchor);
        InvalidateRect(cancelButton,nullptr,FALSE);InvalidateRect(choices,nullptr,FALSE);
    }
};
