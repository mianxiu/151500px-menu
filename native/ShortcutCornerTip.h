#pragma once

// A compact, non-activating, click-through corner tip shown while holding CapsLock.
class ShortcutCornerTip {
    inline static HWND tip=nullptr,owner=nullptr;
    inline static HFONT font=nullptr;
    inline static int fontPixels=0;
    inline static int stroke=1,diameter=0;
    inline static std::vector<RECT> cells;
    inline static COLORREF surface=0,border=0,ink=0;
    inline static std::vector<std::wstring> items;
    static std::wstring toWide(const std::string& text){
        if(text.empty())return {};
        int count=MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),nullptr,0);
        if(count<=0)return {};
        std::wstring out(size_t(count),L'\0');
        MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),out.data(),count);
        return out;
    }
    static std::vector<std::wstring> parseItems(const Json& event){
        std::vector<std::wstring> result;
        if(event.contains("items") && event.at("items").is_array()){
            for(const auto& entry:event.at("items")){
                if(!entry.is_string())continue;
                auto wide=toWide(entry.get<std::string>());
                if(!wide.empty())result.push_back(std::move(wide));
            }
            if(!result.empty())return result;
        }
        const std::wstring fallback=toWide(event.value("text",std::string()));
        if(fallback.empty())return result;
        size_t start=0;
        while(start<=fallback.size()){
            const size_t pos=fallback.find(L" | ",start);
            const std::wstring part=pos==std::wstring::npos?fallback.substr(start):fallback.substr(start,pos-start);
            if(!part.empty())result.push_back(part);
            if(pos==std::wstring::npos)break;
            start=pos+3;
        }
        return result;
    }
    static COLORREF color(ImGuiCol slot){
        return ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(slot))&0xffffff;
    }
    static bool foreground(){return owner && GetAncestor(GetForegroundWindow(),GA_ROOTOWNER)==owner && IsWindowEnabled(owner);}
    static void place(bool refresh=false){
        if(!tip)return;
        if(!foreground() || items.empty()){ShowWindow(tip,SW_HIDE);return;}
        RECT canvas{};
        EnumChildWindows(owner,[](HWND child,LPARAM data)->BOOL{
            RECT surface{};
            if(IsWindowVisible(child) && GradientNavigation::windowClass(child,L"PSViewC") && GetWindowRect(child,&surface) &&
               GradientNavigation::findImage(child,surface,*reinterpret_cast<RECT*>(data)))return FALSE;
            return TRUE;
        },reinterpret_cast<LPARAM>(&canvas));
        if(IsRectEmpty(&canvas)){
            if(!GetWindowRect(owner,&canvas) || IsRectEmpty(&canvas)){ShowWindow(tip,SW_HIDE);return;}
        }
        const float scale=ImGui_ImplWin32_GetDpiScaleForHwnd(owner);
        const int dpi=int(std::lround(scale*96));
        const int margin=int(std::lround(MenuControls::PanelStyle::padding(scale)));
        const int maxWidth=std::max(1,int(canvas.right-canvas.left)-2*margin);
        const int em=menuShortcutTipFontPixels(dpi);
        if(!font || em!=fontPixels){
            if(font)DeleteObject(font);
            fontPixels=em;font=createMenuTipFont(em);
        }
        const int pad=std::max(margin,int(std::lround(menuShortcutTextInset*scale)));
        const int minimum=int(std::lround(menuShortcutMinWidth*scale));
        const int line=std::max(1,int(std::lround(menuControlBorder*scale)));
        const int round=int(std::lround(2*figmaCornerRadius*scale));
        const auto bg=color(ImGuiCol_Button),edge=color(ImGuiCol_Border),fg=color(ImGuiCol_Text);
        static int previousWidth=0,previousDpi=0,previousEm=0;
        if(refresh || maxWidth!=previousWidth || dpi!=previousDpi || em!=previousEm ||
           surface!=bg || border!=edge || ink!=fg){
            surface=bg;border=edge;ink=fg;stroke=line;diameter=round;
            previousWidth=maxWidth;previousDpi=dpi;previousEm=em;
            cells.clear();
            HDC dc=GetDC(tip);auto old=SelectObject(dc,font);
            int height=int(std::lround(menuShortcutHeight*scale));
            for(const auto& item:items){
                SIZE sz{};
                GetTextExtentPoint32W(dc,item.c_str(),int(item.size()),&sz);
                height=std::max(height,int(sz.cy)+2*stroke);
                cells.push_back({0,0,std::min(maxWidth,std::max(minimum,int(sz.cx)+2*pad)),0});
            }
            SelectObject(dc,old);ReleaseDC(tip,dc);
            int x=0,y=0;
            for(auto& cell:cells){
                if(x+cell.right>maxWidth){x=0;y+=height;}
                cell.left=x;cell.top=y;cell.right+=x;cell.bottom=y+height;
                x=cell.right;
            }
            refresh=true;
        }
        int w=0;
        for(const auto& cell:cells)w=std::max(w,int(cell.right));
        const int h=cells.back().bottom;
        const int x=int(canvas.right)-w-margin;
        const int y=std::max(int(canvas.top)+margin,int(canvas.bottom)-h-margin);
        RECT rect{};GetWindowRect(tip,&rect);
        if(refresh){
            HRGN region=CreateRoundRectRgn(0,0,w+1,h+1,diameter,diameter);
            if(!SetWindowRgn(tip,region,FALSE))DeleteObject(region);
        }
        if(refresh || x!=rect.left || y!=rect.top || !IsWindowVisible(tip))
            SetWindowPos(tip,HWND_TOP,x,y,w,h,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        if(refresh)InvalidateRect(tip,nullptr,FALSE);
    }
    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        switch(msg){
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_NCHITTEST:return HTTRANSPARENT;
        case WM_TIMER:place();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{
            PAINTSTRUCT ps{};auto dc=BeginPaint(hwnd,&ps);RECT r{};GetClientRect(hwnd,&r);
            auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc,surface);FillRect(dc,&r,brush);
            SetDCBrushColor(dc,border);
            HRGN region=CreateRoundRectRgn(0,0,r.right+1,r.bottom+1,diameter,diameter);
            FrameRgn(dc,region,brush,stroke,stroke);DeleteObject(region);
            auto old=SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,ink);
            for(size_t i=0;i<items.size() && i<cells.size();++i){
                RECT cell=cells[i];
                if(cell.left){
                    RECT rule{cell.left,cell.top,cell.left+stroke,cell.bottom};FillRect(dc,&rule,brush);
                }else if(cell.top){
                    RECT rule{0,cell.top,r.right,cell.top+stroke};FillRect(dc,&rule,brush);
                }
                if(i+1==cells.size() || !cells[i+1].left)cell.right=r.right;
                DrawTextW(dc,items[i].c_str(),-1,&cell,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
            }
            SelectObject(dc,old);EndPaint(hwnd,&ps);return 0;
        }}
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
public:
    static void clear(){
        items.clear();
        if(tip){KillTimer(tip,1);DestroyWindow(tip);tip=nullptr;}
        owner=nullptr;
        if(font){DeleteObject(font);font=nullptr;fontPixels=0;}
    }
    static void update(const Json& event){
        const bool visible=event.value("visible",false);
        const HWND nextOwner=reinterpret_cast<HWND>(event.value("owner",uintptr_t(0)));
        auto nextItems=parseItems(event);
        if(!visible || !IsWindow(nextOwner) || nextItems.empty()){
            if(tip){KillTimer(tip,1);ShowWindow(tip,SW_HIDE);}
            items.clear();
            return;
        }
        if(tip && owner!=nextOwner){DestroyWindow(tip);tip=nullptr;}
        owner=nextOwner;
        items=std::move(nextItems);
        if(!tip){
            WNDCLASSW wc{};wc.lpfnWndProc=procedure;wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=L"PhotoshopMenuShortcutCornerTip";RegisterClassW(&wc);
            tip=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED,
                wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,nullptr);
            if(tip)SetLayeredWindowAttributes(tip,0,255,LWA_ALPHA);
        }
        if(tip){place(true);SetTimer(tip,1,300,nullptr);}
    }
};
