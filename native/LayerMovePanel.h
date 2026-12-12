#pragma once

// Owned tool windows stay outside the Layers row and never activate the menu.
class LayerMovePanel {
    inline static HWND owner=nullptr, capsule=nullptr, choices=nullptr, line=nullptr;
    inline static GradientLayerTint locator;
    inline static RECT row{};
    inline static POINT fallback{};
    inline static Json targets=Json::array();
    inline static std::wstring caption, reasons[2];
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
    static void resetInteraction(){
        pressed=hover=-1;
        overClose=false;
        pressedAt=0;
        choicePress={};
        if(choices)KillTimer(choices,choiceCaptureTimer);
        const HWND capture=GetCapture();
        if(capture && (capture==choices || capture==capsule))ReleaseCapture();
    }
    static void hide(){
        resetInteraction();
        for(auto hwnd:{capsule,choices,line})if(hwnd)ShowWindow(hwnd,SW_HIDE);
    }
    static bool preserveChoiceAnchor(bool reanchor,bool visible,RECT placed,POINT cursor,bool overChoices,bool captured){
        return !reanchor && visible && (captured || (overChoices && PtInRect(&placed,cursor)));
    }
    static void layout(bool reanchor=false){
        if(!foreground() || submitted){hide();return;}
        RECT bounds{},panel{};GetWindowRect(owner,&bounds);
        HMONITOR monitor=MonitorFromPoint(fallback,MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if(GetMonitorInfoW(monitor,&info)){
            RECT clipped{};
            if(IntersectRect(&clipped,&bounds,&info.rcWork))bounds=clipped;
        }
        const float scale=ImGui_ImplWin32_GetDpiScaleForHwnd(owner);
        const int dpi=int(std::lround(96*scale));
        const int gap=std::max(1,int(MenuControls::PanelStyle::padding(scale)));
        const int textPx=MulDiv(int(std::lround(menuFontEms[menuFontIndex(MenuTextRole::Control)])),dpi,96);
        if(!font || textPx!=pixels){
            if(font)DeleteObject(font);
            font=createMenuTipFont(textPx);pixels=textPx;
        }
        border=std::max(1,int(std::lround(menuControlBorder*scale)));
        iconSize=int(std::lround(figmaBasicIconSize*scale));
        iconGap=int(std::lround(figmaBasicIconGap*scale));
        HDC dc=GetDC(capsule);auto old=SelectObject(dc,font);
        SIZE size{},button{};GetTextExtentPoint32W(dc,caption.c_str(),int(caption.size()),&size);
        for(int i=0;i<2;++i){
            SIZE measured{};
            GetTextExtentPoint32W(dc,labels[i],lstrlenW(labels[i]),&measured);
            button.cx=std::max(button.cx,measured.cx);
            if(target && !allowed[i] && !reasons[i].empty()){
                GetTextExtentPoint32W(dc,reasons[i].c_str(),int(reasons[i].size()),&measured);
                size.cx=std::max(size.cx,measured.cx);
            }
        }
        SelectObject(dc,old);ReleaseDC(capsule,dc);
        height=std::max(int(std::ceil(menuControlHeight*scale)),int(size.cy)+2*gap);
        const int available=int(bounds.right-bounds.left)-2*gap;
        const int textLimit=target?int(std::ceil(menuPanelWidth*scale)):available;
        const int capWidth=std::min(available,std::min(int(size.cx),textLimit)+3*gap+height);
        if(capWidth<=height || bounds.bottom-bounds.top<2*height+gap){hide();return;}
        if(!target){
            place(capsule,bounds.left+gap,bounds.top+height+gap,capWidth,height);
            ShowWindow(choices,SW_HIDE);ShowWindow(line,SW_HIDE);return;
        }
        row=targets.size()==1?locator.row(owner,uiTheme,false,panel):RECT{};
        const int width=button.cx+iconSize+iconGap+int(std::ceil((figmaBasicLeftPadding+figmaBasicRightPadding)*scale));
        if(width>bounds.right-bounds.left || bounds.bottom-bounds.top<3*height+gap){hide();return;}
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
        if(y-height-gap<bounds.top && y+3*height+gap>bounds.bottom)y=bounds.top+height+gap;
        RECT placed{},withinWorkspace{};POINT cursor{};
        const bool visible=IsWindowVisible(choices) && GetWindowRect(choices,&placed) && IntersectRect(&withinWorkspace,&bounds,&placed);
        if(!visible && GetCapture()==choices)resetInteraction();
        const bool overChoices=visible && GetCursorPos(&cursor) && WindowFromPoint(cursor)==choices;
        // A row sample can become available between mouse down and mouse up.
        // Keep the visible hit area in place while drawing the current row cue.
        const bool hold=GetCapture()==choices || GetCapture()==capsule || overClose;
        if(!preserveChoiceAnchor(reanchor,visible,placed,cursor,overChoices,hold))
            place(choices,x,y,width,2*height);
        GetWindowRect(choices,&placed);
        const bool onRight=!IsRectEmpty(&row) && placed.left>=panel.right;
        const int capX=std::clamp(onRight?int(placed.left):int(placed.right)-capWidth,int(bounds.left),int(bounds.right)-capWidth);
        int capY=placed.top-height-gap;
        if(capY<bounds.top)capY=placed.bottom+gap;
        if(capY+height>bounds.bottom)capY=bounds.top;
        place(capsule,capX,capY,capWidth,height);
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
        if(hwnd==capsule){
            InflateRect(&bounds,-border,-border);
            return PtInRect(&bounds,point) && point.x>=bounds.right-height?2:-1;
        }
        if(hwnd==choices)for(int i=0;i<2;++i){
            const RECT area=segment(bounds,i,border);
            if(PtInRect(&area,point))return i;
        }
        return -1;
    }
    static void hoverAt(int next){
        if(next==hover)return;
        hover=next;layout();InvalidateRect(choices,nullptr,FALSE);InvalidateRect(capsule,nullptr,FALSE);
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
        case WM_NCHITTEST:if(hwnd==line)return HTTRANSPARENT;break;
        case WM_TIMER:
            if(hwnd==choices && wp==choiceCaptureTimer){
                if(choicePress.down && GetTickCount64()-choicePress.down<=100 &&
                        (GetAsyncKeyState(VK_LBUTTON)&0x8000))observeChoiceCapture(hwnd,true);
                else KillTimer(hwnd,choiceCaptureTimer);
                if(!choicePress.down || choicePress.captured)KillTimer(hwnd,choiceCaptureTimer);
            }else layout();
            return 0;
        case WM_MOUSEMOVE:
            if(hwnd==choices || hwnd==capsule){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                if(hwnd==choices)hoverAt(hit(hwnd,p));
                else if(const bool next=hit(hwnd,p)==2;next!=overClose){overClose=next;InvalidateRect(hwnd,nullptr,FALSE);}
            }
            return 0;
        case WM_MOUSELEAVE:
            if(hwnd==choices)hoverAt(-1);
            if(hwnd==capsule && overClose){overClose=false;InvalidateRect(hwnd,nullptr,FALSE);}
            return 0;
        case WM_RBUTTONUP:
            if((hwnd==choices || hwnd==capsule) && foreground() && !submitted && pressed<0){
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
            if(hwnd==line){fill(dc,r,color(ImGuiCol_NavCursor));EndPaint(hwnd,&paint);return 0;}
            fill(dc,r,color(ImGuiCol_Border));
            auto old=SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
            if(hwnd==capsule){
                InflateRect(&r,-border,-border);fill(dc,r,color(ImGuiCol_WindowBg));
                RECT close=r;close.left=close.right-height;r.left+=height/4;r.right=close.left-border;
                const bool warning=hover>=0 && !allowed[hover] && !reasons[hover].empty();
                const auto& label=warning?reasons[hover]:caption;
                SetTextColor(dc,color(warning?MenuControls::warningText:ImGuiCol_Text));
                DrawTextW(dc,label.c_str(),-1,&r,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
                if(overClose)fill(dc,close,color(pressed==2?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered));
                SetTextColor(dc,color(ImGuiCol_Text));DrawTextW(dc,L"×",-1,&close,DT_CENTER|DT_SINGLELINE|DT_VCENTER);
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
        for(auto hwnd:{line,choices,capsule})if(hwnd)DestroyWindow(hwnd);
        line=choices=capsule=owner=nullptr;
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
        if(nextOwner!=owner || !capsule){
            clear();
            if(!IsWindow(nextOwner))return;
            owner=nextOwner;
            WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
            wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=name;RegisterClassW(&wc);
            capsule=make(false);choices=make(false);line=make(true);
            if(!capsule || !choices || !line){clear();return;}
            SetLayeredWindowAttributes(line,0,255,LWA_ALPHA);SetTimer(capsule,1,300,nullptr);
        }
        const int nextEpoch=event.at("epoch");
        const bool nextTarget=phase=="target",before=event.value("can_before",false),after=event.value("can_after",false);
        const auto nextTargets=event.value("target_ids",Json::array());
        const bool reanchor=submitted || nextEpoch!=epoch || nextTarget!=target || nextTargets!=targets ||
            before!=allowed[0] || after!=allowed[1];
        if(reanchor){resetInteraction();locator.sampledAt=0;GetCursorPos(&fallback);}
        submitted=false;epoch=nextEpoch;target=nextTarget;targets=nextTargets;
        allowed[0]=before;allowed[1]=after;
        reasons[0]=wide(event.value("reason_before",std::string()));
        reasons[1]=wide(event.value("reason_after",std::string()));
        const auto count=std::to_wstring(event.at("count").get<int>());
        const auto destination=targets.size()>1?std::to_wstring(targets.size())+L" 个目标图层":
            L"「"+wide(event.value("target_name",std::string()))+L"」";
        caption=target?L"移动 "+count+L" 层到 "+destination:L"已标记 "+count+L" 层 · 选目标层 · Esc 取消";
        layout(reanchor);
        InvalidateRect(capsule,nullptr,FALSE);InvalidateRect(choices,nullptr,FALSE);
    }
};
