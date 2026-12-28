#pragma once

struct GradientCanvasPanel {
    bool legacyPreview=false;
    struct Point {
        double x=0,y=0;
        Point operator+(Point p) const{return {x+p.x,y+p.y};}
        Point operator-(Point p) const{return {x-p.x,y-p.y};}
        Point operator*(double n) const{return {x*n,y*n};}
        double dot(Point p) const{return x*p.x+y*p.y;}
        double length() const{return std::hypot(x,y);}
    };
    struct View {
        std::array<double,6> m{};
        std::array<double,4> layer{};
        RECT surface{},nativeSurface{},clip{};
        Point document;
        HWND canvas=nullptr;
        HWND image=nullptr;
        HWND owner=nullptr;
        DWORD pid=0;
        bool ambiguous=false;
        double dpi=1;
        bool haveLayer=false;
        bool rotated() const{
            return std::abs(m[1])>1e-8 || std::abs(m[2])>1e-8 || m[0]<0 || m[3]<0;
        }
        Point fromScreen(Point p) const{
            p=(p-Point{double(surface.left),double(surface.top)})*(1/dpi);
            return {m[0]*p.x+m[2]*p.y+m[4],m[1]*p.x+m[3]*p.y+m[5]};
        }
        Point toScreen(Point p) const{
            p=p-Point{m[4],m[5]};
            const double q=dpi/(m[0]*m[3]-m[1]*m[2]);
            return {surface.left+q*(m[3]*p.x-m[2]*p.y),surface.top+q*(-m[1]*p.x+m[0]*p.y)};
        }
        static RECT rect(const Json& v){
            return {std::lround(v.at(0).get<double>()),std::lround(v.at(1).get<double>()),
                std::lround(v.at(2).get<double>()),std::lround(v.at(3).get<double>())};
        }
        static bool equal(RECT a,RECT b){return EqualRect(&a,&b)!=0;}
        static bool viewportMatch(RECT a,RECT b){
            return std::abs(int64_t(a.left)-b.left)<=6 && std::abs(int64_t(a.top)-b.top)<=6 &&
                   std::abs(int64_t(a.right)-b.right)<=6 && std::abs(int64_t(a.bottom)-b.bottom)<=6;
        }
        static BOOL CALLBACK match(HWND h,LPARAM data){
            auto& view=*reinterpret_cast<View*>(data);
            RECT actual{};
            if(IsWindowVisible(h) && GradientNavigation::windowClass(h,L"PSViewC") &&
                GetWindowRect(h,&actual) && viewportMatch(actual,view.surface)){
                RECT clip{};
                if(const HWND image=GradientNavigation::findImage(h,actual,clip)){
                    if(view.canvas){view.ambiguous=true;return FALSE;}
                    view.canvas=h;view.image=image;view.clip=clip;view.nativeSurface=actual;
                }
            }
            return TRUE;
        }
        bool bind(const Json& value,HWND owner){
            *this={};
            m=value.at("matrix").get<decltype(m)>();
            if(!std::isfinite(m[0]*m[3]-m[1]*m[2]) || std::abs(m[0]*m[3]-m[1]*m[2])<1e-8)return false;
            const auto dimensions=value.at("document").get<std::array<double,2>>();
            document={dimensions[0],dimensions[1]};
            surface=rect(value.at("viewport"));
            this->owner=owner;GetWindowThreadProcessId(owner,&pid);
            if(!value.at("layer").is_null()){
                layer=value.at("layer").get<decltype(layer)>();
                haveLayer=layer[2]>layer[0] && layer[3]>layer[1];
            }
            EnumChildWindows(owner,match,reinterpret_cast<LPARAM>(this));
            if(!ambiguous){
                EnumWindows([](HWND h,LPARAM data)->BOOL{
                    auto& v=*reinterpret_cast<View*>(data);
                    if(h==v.owner || GetAncestor(h,GA_ROOTOWNER)!=v.owner)return TRUE;
                    wchar_t name[32]{};
                    if(!GetClassNameW(h,name,32) || wcscmp(name,L"OWL.DocumentWindow"))return TRUE;
                    EnumChildWindows(h,match,data);
                    return !v.ambiguous;
                },reinterpret_cast<LPARAM>(this));
            }
            if(!canvas || ambiguous)return false;
            dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(canvas);
            const LONG width=clip.right-clip.left,height=clip.bottom-clip.top;
            return dpi>0 && width>0 && height>0 && int64_t(width)*height<=24000000;
        }
        bool current() const{
            RECT bounds{},actual{};
            DWORD currentPid=0;GetWindowThreadProcessId(canvas,&currentPid);
            return currentPid==pid && canvas && IsWindowVisible(canvas) &&
                GetAncestor(canvas,GA_ROOTOWNER)==owner && image && GetParent(image)==canvas &&
                GradientNavigation::windowClass(image,L"Static") && IsWindowVisible(image) &&
                ImGui_ImplWin32_GetDpiScaleForHwnd(canvas)==dpi && GetWindowRect(canvas,&bounds) && equal(bounds,nativeSurface) &&
                GetWindowRect(image,&actual) && equal(actual,clip);
        }
    };
    struct Axis {
        Point origin,size,center,unit;
        double span=0,length=0,angle=0;
        bool linear=false,angular=false,radial=false,reflected=false,diamond=false,reverse=false;
        static constexpr double pi=3.14159265358979323846;
        bool read(const View& view,const Json& value,bool vector,double radialAngle) {
            const auto& o=value.at("options");
            if(!o.contains("offset_x") || !o.contains("offset_y"))return false;
            if(vector && o.at("align").get<bool>() && view.haveLayer){
                origin={view.layer[0],view.layer[1]};size={view.layer[2]-view.layer[0],view.layer[3]-view.layer[1]};
            }else{origin={};size=view.document;}
            const auto type=o.at("style").get<std::string>();
            linear=type=="linear";angular=type=="angle";radial=type=="radial";reflected=type=="reflected";diamond=type=="diamond";
            reverse=o.at("reverse");
            angle=(radial?radialAngle:o.at("angle").get<double>())*pi/180;
            unit={std::cos(angle),-std::sin(angle)};
            center=origin+Point{size.x*(.5+o.at("offset_x").get<double>()/100),size.y*(.5+o.at("offset_y").get<double>()/100)};
            span=radial||diamond?std::max(size.x,size.y)/2:
                (size.x*std::abs(unit.x)+size.y*std::abs(unit.y))/2;
            length=span*o.at("scale").get<double>()/100;
            return span>0 && length>0;
        }
        Point at(double t) const{return center+unit*(length*(linear?2*t-1:t));}
        struct LinearPlacement {Point offset;double angle=0,scale=0;};
        bool pinOppositeEndpoint(Point moving,bool movingEnd,LinearPlacement& result) const {
            const Point fixed=at(movingEnd?0.:1.);
            const Point travel=moving-fixed;
            const double distance=travel.length();
            if(!std::isfinite(distance) || distance<.0001)return false;
            const Point outward=travel*(1/distance),direction=outward*(movingEnd?1.:-1.);
            const double fullSpan=size.x*std::abs(direction.x)+size.y*std::abs(direction.y);
            if(!(fullSpan>0))return false;
            const double scale=std::clamp(distance*100/fullSpan,1.,1000.);
            const Point midpoint=fixed+outward*(fullSpan*scale/200);
            const Point offset{100*((midpoint.x-origin.x)/size.x-.5),100*((midpoint.y-origin.y)/size.y-.5)};
            if(std::abs(offset.x)>1000 || std::abs(offset.y)>1000)return false;
            result={offset,std::atan2(-direction.y,direction.x)*180/pi,scale};
            return true;
        }
        Point arc(double t,double radius) const {
            const double a=angle+t*2*pi;return center+Point{std::cos(a),-std::sin(a)}*radius;
        }
    };
    enum Kind {center,range,direction,color,midpoint};
    struct Handle { Point p;Kind kind;int index;ImU32 fill;double radius;int lane=1; };
    View view;
    Axis axis;
    std::vector<Handle> handles;
    GradientPanel* panel=nullptr;
    HWND visual=nullptr,hit=nullptr,editor=nullptr;
    HWND returnFocus=nullptr;
    HCURSOR eyedropper=nullptr;
    static HCURSOR makeEyedropper(COLORREF sample=CLR_INVALID,COLORREF previous=CLR_INVALID){
        using namespace Gdiplus;
        const bool ring=sample!=CLR_INVALID && previous!=CLR_INVALID;
        const int size=ring?96:32;
        Bitmap bitmap(size,size,PixelFormat32bppARGB);
        {
            Graphics g(&bitmap);g.SetSmoothingMode(SmoothingModeAntiAlias);
            if(ring){
                // A cursor is not part of the sampled screen DC. No overlay
                // window, clipping at the popup edge or click-through needed.
                Pen edge(Color(230,30,30,30),14.f),border(Color::White,12.f);
                Pen top(Color(GetRValue(sample),GetGValue(sample),GetBValue(sample)),10.f);
                Pen bottom(Color(GetRValue(previous),GetGValue(previous),GetBValue(previous)),10.f);
                g.DrawEllipse(&edge,9,9,78,78);g.DrawEllipse(&border,9,9,78,78);
                g.DrawArc(&top,9,9,78,78,180.f,180.f);
                g.DrawArc(&bottom,9,9,78,78,0.f,180.f);
                g.TranslateTransform(45,18);
            }
            g.TranslateTransform(1,1);g.ScaleTransform(3.4f,3.4f);
            GraphicsPath body,cap;
            const auto path=[](GraphicsPath& path,const auto& commands){
                PointF last{};
                for(const auto& cmd:commands){
                    if(cmd.op=='M')path.StartFigure();
                    if(cmd.op=='L')path.AddLine(last,PointF(cmd.x,cmd.y));
                    if(cmd.op=='C'){
                        path.AddBezier(last,PointF(cmd.x,cmd.y),PointF(cmd.x2,cmd.y2),PointF(cmd.x3,cmd.y3));
                        last=PointF(cmd.x3,cmd.y3);
                    }else last=PointF(cmd.x,cmd.y);
                    if(cmd.op=='Z')path.CloseFigure();
                }
            };
            path(body,styledPath34_0);path(cap,styledPath34_2);
            Pen light(Color::White,1.15f),dark(Color::Black,0.55f);SolidBrush fill(Color::White),rubber(Color::Black);
            g.DrawPath(&light,&body);g.DrawPath(&light,&cap);g.FillPath(&fill,&body);
            g.DrawPath(&dark,&body);g.FillPath(&rubber,&cap);g.DrawPath(&dark,&cap);
        }
        HICON icon=nullptr;ICONINFO info{};HCURSOR cursor=nullptr;
        if(bitmap.GetHICON(&icon)==Ok && GetIconInfo(icon,&info)){
            info.fIcon=FALSE;info.xHotspot=ring?48:3;info.yHotspot=ring?48:30;
            cursor=CreateIconIndirect(&info);DeleteObject(info.hbmMask);DeleteObject(info.hbmColor);
        }
        if(icon)DestroyIcon(icon);
        return cursor;
    }
    ULONG_PTR graphics=0;
    HCURSOR sampleCursor(){
        if(!graphics){
            Gdiplus::GdiplusStartupInput input;
            if(Gdiplus::GdiplusStartup(&graphics,&input,nullptr)!=Gdiplus::Ok)return LoadCursorW(nullptr,IDC_CROSS);
        }
        if(!eyedropper)eyedropper=makeEyedropper();
        return eyedropper?eyedropper:LoadCursorW(nullptr,IDC_CROSS);
    }
    int active=-1,channel=-1,appliedDelta=0,hoveredHandle=-1;
    bool deleteWarning=false,axisPan=false;
    Handle pressedHandle{};
    // Legacy canvas input forwards down/up pairs. Posted messages don't generate WM_LBUTTONDBLCLK.
    struct RangeClick {
        Point point;
        DWORD time=0;
        int index=-1,channel=-1,overlay=-1;
        uint64_t revision=0;
        bool released=false;
        bool matches(Point p,DWORD now,int end,const GradientPanel& model) const {
            return released && index==end && channel==model.channel && overlay==model.overlayIndex &&
                revision==model.paintRevision && DWORD(now-time)<=GetDoubleClickTime() &&
                2*std::abs(p.x-point.x)<=GetSystemMetrics(SM_CXDOUBLECLK) &&
                2*std::abs(p.y-point.y)<=GetSystemMetrics(SM_CYDOUBLECLK);
        }
    } rangeClick;
    double dragAngle=0,previousAngle=0;
    enum Click { noClick, addStop, addOpacity, sampleColor, fitLine } click=noClick;
    bool vector=false;
    double radialAngle=0;
    Point pressed{},pressedScreen{},fitTail{};
    Axis startAxis;
    Json startPaint;
    uint64_t lastPaintRevision=0;
    Json rampTracks=Json::array();
    std::array<ImU32,129> rampSamples{};
    HDC surfaceDC=nullptr;
    HBITMAP surfaceBitmap=nullptr;
    HGDIOBJ oldBitmap=nullptr;
    void* surfaceBits=nullptr;
    SIZE surfaceCapacity{};
    RECT lastEditor{};
    struct FloatingPanel {
        HWND window;
        RECT bounds;
        bool operator==(const FloatingPanel& other)const{
            return window==other.window && View::equal(bounds,other.bounds);
        }
    };
    std::vector<FloatingPanel> floatingPanels;
    bool updateFloatingPanels(HWND workspace,HWND owner,DWORD pid){
        std::vector<FloatingPanel> panels;
        if(workspace && owner && pid && !IsRectEmpty(&view.clip)){
            HWND at=workspace;
            for(int i=0;i<128 && (at=GetWindow(at,GW_HWNDPREV))!=nullptr;++i){
                DWORD process=0,cloaked=0;
                RECT bounds{},overlap{};
                if(GetAncestor(at,GA_ROOTOWNER)!=owner || !IsWindowVisible(at) || IsIconic(at) ||
                   !GetWindowThreadProcessId(at,&process) || process!=pid ||
                   !(GradientNavigation::windowClass(at,L"OWL.Dock") || GradientNavigation::windowClass(at,L"OWL.ShadowView")) ||
                   !GetWindowRect(at,&bounds) || !IntersectRect(&overlap,&bounds,&view.clip))continue;
                DwmGetWindowAttribute(at,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
                if(!cloaked)panels.push_back({at,bounds});
            }
        }
        if(panels==floatingPanels)return false;
        floatingPanels=std::move(panels);
        lastEditor={};pickerInput=false;
        return true;
    }
    RECT pickerInputClip{},pickerInputEditor{};
    bool pickerInput=false;
    std::array<uint32_t,2> lastSelection{};
    int lastColorTarget=-1,lastActiveLane=-1;
    static constexpr const wchar_t* hitClass=L"PhotoshopGradientHandles";
    bool foreground() const{
        const HWND front=GetForegroundWindow();
        if(front && (front==editor || front==hit))return true;
        const HWND root=GetAncestor(view.canvas,GA_ROOT);
        if(root==front)return true;
        return front==view.owner && root==view.owner;
    }
    static bool navigationKeyHeld(){
        return GradientNavigation::held();
    }

    void suspendPointer(){
        rangeClick={};
        if(hit && IsWindowVisible(hit))ShowWindow(hit,SW_HIDE);
        if(hit && GetCapture()==hit)ReleaseCapture();
        active=-1;click=noClick;axisPan=false;
    }
    void hide(){
        suspendPointer();
        if(visual)ShowWindow(visual,SW_HIDE);
        lastPaintRevision=0;handles.clear();
    }
    void updateView(const View& updated){
        if(view.m!=updated.m || view.layer!=updated.layer || view.haveLayer!=updated.haveLayer ||
            view.dpi!=updated.dpi || view.document.x!=updated.document.x || view.document.y!=updated.document.y ||
            !View::equal(view.surface,updated.surface) || !View::equal(view.clip,updated.clip))
            lastPaintRevision=0;
        view=updated;
    }
    ~GradientCanvasPanel(){shutdown();}
    void shutdown(){
        if(eyedropper)DestroyCursor(eyedropper);
        if(editor && hit && GetPropW(editor,GradientNavigation::hitProperty)==hit)
            RemovePropW(editor,GradientNavigation::hitProperty);
        hide();if(hit)DestroyWindow(hit);if(visual)DestroyWindow(visual);
        if(surfaceBitmap){SelectObject(surfaceDC,oldBitmap);DeleteObject(surfaceBitmap);}
        if(surfaceDC)DeleteDC(surfaceDC);
        if(graphics)Gdiplus::GdiplusShutdown(graphics);
        hit=visual=editor=nullptr;eyedropper=nullptr;
        surfaceBitmap=nullptr;surfaceDC=nullptr;oldBitmap=nullptr;surfaceBits=nullptr;
        surfaceCapacity={};graphics=0;
    }
    bool prepareSurface(int width,int height){
        if(!surfaceDC)surfaceDC=CreateCompatibleDC(nullptr);
        if(!surfaceDC)return false;
        const bool oversize=int64_t(surfaceCapacity.cx)*surfaceCapacity.cy>4*int64_t(width)*height &&
            int64_t(surfaceCapacity.cx)*surfaceCapacity.cy>1000000;
        if(surfaceBitmap && !oversize && surfaceCapacity.cx>=width && surfaceCapacity.cy>=height)return true;
        if(surfaceBitmap){SelectObject(surfaceDC,oldBitmap);DeleteObject(surfaceBitmap);surfaceBitmap=nullptr;}
        if(oversize)surfaceCapacity={};
        surfaceCapacity={std::max(surfaceCapacity.cx,LONG((width+63)&~63)),std::max(surfaceCapacity.cy,LONG((height+63)&~63))};
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),surfaceCapacity.cx,-surfaceCapacity.cy,1,32,BI_RGB};
        surfaceBitmap=CreateDIBSection(surfaceDC,&info,DIB_RGB_COLORS,&surfaceBits,nullptr,0);
        if(!surfaceBitmap)return false;
        oldBitmap=SelectObject(surfaceDC,surfaceBitmap);
        return true;
    }
    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_NCCREATE){
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,LPARAM(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        }
        auto* self=reinterpret_cast<GradientCanvasPanel*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(self){
            if(msg==WM_MOUSEACTIVATE){
                if(HIWORD(lp)!=WM_LBUTTONDOWN || !self->foreground() || !self->view.current() ||
                    !self->panel->editable() || navigationKeyHeld())return MA_NOACTIVATE;
                self->returnFocus=GetForegroundWindow();
                // Keep Photoshop focused; activating a layered hit surface can leave no foreground window.
                return MA_NOACTIVATE;
            }
            if(msg==WM_KEYDOWN && wp==VK_ESCAPE){PostMessageW(self->editor,WM_CLOSE,0,0);return 0;}
            if(msg==WM_SETCURSOR && LOWORD(lp)==HTCLIENT && self->foreground() && !navigationKeyHeld()){
                POINT p{};
                if(GetCursorPos(&p)){
                    const Point point{double(p.x),double(p.y)};
                    const auto action=self->clickAt(point);
                    if(action==sampleColor || action==fitLine)SetCursor(self->sampleCursor());
                    else if(action!=noClick)SetCursor(LoadCursorW(nullptr,IDC_HAND));
                    else if(self->panel->editable() && self->at(point)>=0)SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
                    else return DefWindowProcW(hwnd,msg,wp,lp);
                    return TRUE;
                }
            }
            if(msg==WM_MOUSELEAVE){self->panel->handleHint.clear();self->hoveredHandle=-1;self->lastPaintRevision=0;return 0;}
            if(msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE){
                if(msg==WM_CANCELMODE || self->active>=0)self->rangeClick={};
                self->active=-1;self->click=noClick;self->axisPan=false;self->deleteWarning=false;self->lastPaintRevision=0;
                if(msg==WM_CANCELMODE && GetCapture()==hwnd)ReleaseCapture();
                return 0;
            }
            if(msg==WM_LBUTTONDBLCLK){
                self->rangeClick={};
                POINT point{short(LOWORD(lp)),short(HIWORD(lp))};ClientToScreen(hwnd,&point);
                if(self->foreground() && self->view.current() && self->panel->editable() && !navigationKeyHeld()){
                    const int hit=self->at({double(point.x),double(point.y)});
                    if(hit>=0 && self->handles[hit].kind==range && self->channel==self->panel->channel &&
                        !GradientNavigation::sampling(self->editor) && !self->panel->fitArmed){
                        self->panel->resetScale();
                        return 0;
                    }
                    if(hit>=0 && self->handles[hit].kind==midpoint){
                        const auto& h=self->handles[hit];
                        auto& stop=self->panel->track(h.lane)[h.index];
                        if(stop.value("midpoint",50)!=50){
                            stop["midpoint"]=50;
                            self->panel->paintChanged();self->panel->checkpoint();self->panel->flush(true);
                            self->panel->showNotice("已重置中点为 50%");
                        }
                        return 0;
                    }
                }
                return 0;
            }
            if(msg==WM_LBUTTONDOWN || msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP){
                POINT point{short(LOWORD(lp)),short(HIWORD(lp))};ClientToScreen(hwnd,&point);
                if(msg==WM_MOUSEMOVE && self->active<0){
                    int hover=self->at({double(point.x),double(point.y)});
                    if(hover!=self->hoveredHandle){
                        self->hoveredHandle=hover;self->lastPaintRevision=0;self->panel->handleHint.clear();
                        if(hover>=0){
                            const auto& h=self->handles[hover];
                            self->panel->handleHint=h.kind==center?"拖动移动渐变中心":h.kind==range?
                                (self->axis.linear?"拖动独立端点 · Alt 对称缩放 · 双击恢复 100%":"拖动调整渐变范围 · 双击恢复 100%"):
                                h.kind==direction?"拖动调整方向 · Shift 吸附 15°":h.kind==midpoint?"拖动调整中点 · 双击重置为 50%":
                                h.lane?"颜色标 · Alt 拖动复制":"透明度 · Alt 拖动复制";
                        }
                    }
                    TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                }
                if(msg==WM_LBUTTONDOWN)self->begin({double(point.x),double(point.y)});
                else if(self->active>=0 || self->click!=noClick){
                    const Point at{double(point.x),double(point.y)};
                    if(self->active>=0){
                        self->drag(at);const bool warning=self->dropRemovesStop(at);
                        if(warning!=self->deleteWarning){self->deleteWarning=warning;self->lastPaintRevision=0;}
                    }
                    if(self->click==addStop && self->startAxis.linear)self->panTrack(at);
                    if(self->click==fitLine){self->fitTail=at;self->lastPaintRevision=0;}
                    if(msg==WM_LBUTTONUP){
                        if(self->active>=0 && self->rangeClick.index>=0 &&
                            self->pressedHandle.kind==range && GetCapture()==hwnd &&
                            self->panel->paint()==self->startPaint)self->rangeClick.released=true;
                        if(self->dropRemovesStop(at))self->panel->remove();
                        if(!self->axisPan)self->finishClick(at);
                        if(self->active>=0 || self->axisPan)self->panel->flush(true);
                        self->click=noClick;self->axisPan=false;
                        self->active=-1;if(GetCapture()==hwnd)ReleaseCapture();
                        if(GetForegroundWindow()==hwnd && IsWindowVisible(self->returnFocus))
                            SetForegroundWindow(self->returnFocus);
                    }
                }
                return 0;
            }
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
    bool create(HWND host,GradientPanel& model){
        if(hit && visual)return true;
        sampleCursor();
        if(!graphics)return false;
        WNDCLASSW wc{};wc.style=CS_DBLCLKS;wc.lpfnWndProc=procedure;wc.hInstance=GetModuleHandleW(nullptr);
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=hitClass;
        if(!RegisterClassW(&wc))return false;
        constexpr DWORD style=WS_EX_LAYERED|WS_EX_TOOLWINDOW;
        editor=host;panel=&model;
        // Keeping the window group on this thread prevents Photoshop's modal tool from blocking its cleanup.
        visual=CreateWindowExW(style|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE,hitClass,L"",WS_POPUP,0,0,0,0,host,nullptr,wc.hInstance,nullptr);
        hit=CreateWindowExW(style|WS_EX_NOACTIVATE,hitClass,L"",WS_POPUP,0,0,0,0,host,nullptr,wc.hInstance,this);
        if(hit && visual && SetLayeredWindowAttributes(hit,0,1,LWA_ALPHA)){
            if(legacyPreview && SetPropW(hit,GradientNavigation::canvasInputProperty,editor))
                SetPropW(editor,GradientNavigation::hitProperty,hit);
            return true;
        }
        if(hit)DestroyWindow(hit);if(visual)DestroyWindow(visual);
        hit=visual=nullptr;
        UnregisterClassW(hitClass,wc.hInstance);
        Gdiplus::GdiplusShutdown(graphics);graphics=0;
        return false;
    }
    double touchRadius(const Handle& h) const {return h.radius+((h.kind==color || h.kind==midpoint)?3.5*view.dpi:0);}
    int at(Point p) const {
        int index=-1;double closest=1e10;
        for(int i=0;i<int(handles.size());++i){
            const double d=(p-handles[i].p).length();
            if(d<=touchRadius(handles[i]) && d<closest){closest=d;index=i;}
        }
        return index;
    }
    double opacityOffset() const{
        return -(menuGradientBarHeight*.25+menuGradientHandleSize*.4+menuPanelGap)*view.dpi;
    }
    Point railPoint(double t,double offset=0) const{
        if(axis.angular){
            const auto base=view.toScreen(axis.arc(t,std::min(axis.size.x,axis.size.y)/3));
            const auto outward=base-view.toScreen(axis.center);
            return base+outward*(offset/std::max(.001,outward.length()));
        }
        const Point delta=view.toScreen(axis.at(1))-view.toScreen(axis.at(0));
        const Point unit=delta*(1/std::max(.001,delta.length()));
        return view.toScreen(axis.at(t))+Point{-unit.y,unit.x}*offset;
    }
    Point stopPoint(double location,int lane,bool middle=false) const{
        const double raw=location/GradientPanel::end,t=axis.reverse?1-raw:raw;
        const double radius=menuGradientHandleSize*.4*view.dpi;
        double side=(lane==0?-1.:1.)*(menuGradientBarHeight*.25*view.dpi+radius+(middle?0:menuPanelGap*view.dpi));
        // Separate the angular endpoints along their own rail while keeping both lanes on one ray.
        if(axis.angular && location==GradientPanel::end && !middle)side+=(lane==0?-1.:1.)*2*radius;
        return railPoint(t,side);
    }
    int stripLocation(Point p,int lane=1) const {
        double t=0;
        if(axis.angular){
            const Point radial=view.fromScreen(p)-axis.center;
            t=std::fmod((std::atan2(-radial.y,radial.x)-axis.angle)/(2*Axis::pi)+2,1.);
        }else{
            const Point from=view.toScreen(axis.at(0)),delta=view.toScreen(axis.at(1))-from;
            const double length=delta.dot(delta);
            if(length<.001)return -1;
            t=std::clamp((p-from).dot(delta)/length,0.,1.);
        }
        const double distance=(p-railPoint(t,lane==0?opacityOffset():0)).length();
        const double tolerance=(lane==0?menuGradientHandleSize*.4:menuGradientBarHeight*.25+1)*view.dpi;
        if(distance>tolerance)return -1;
        return int(std::lround((axis.reverse?1-t:t)*GradientPanel::end));
    }
    Click clickAt(Point p) {
        if(!panel->editable() || panel->channel!=channel)return noClick;
        const POINT screen{std::lround(p.x),std::lround(p.y)};
        if(!PtInRect(&view.clip,screen))return noClick;
        if(GradientNavigation::sampling(editor) && panel->canSampleColor())return panel->fitArmed?fitLine:sampleColor;
        if(at(p)>=0)return noClick;
        if(stripLocation(p)>=0)return addStop;
        if(stripLocation(p,0)>=0)return addOpacity;
        return panel->canSampleColor()?sampleColor:noClick;
    }
    static COLORREF screenPixel(POINT p){
        const HDC dc=GetDC(nullptr);
        if(!dc)return CLR_INVALID;
        const auto value=GetPixel(dc,p.x,p.y);
        ReleaseDC(nullptr,dc);
        return value;
    }
    bool paintedPixel(POINT p) const{
        RECT bounds{};
        if(!surfaceBits || !IsWindowVisible(visual) || !GetWindowRect(visual,&bounds) || !PtInRect(&bounds,p))
            return false;
        const auto* pixels=static_cast<const uint32_t*>(surfaceBits);
        return (pixels[(p.y-bounds.top)*surfaceCapacity.cx+p.x-bounds.left]>>24)!=0;
    }
    void fitScreenLine(Point first,Point last){
        if(!foreground() || !view.current() || !panel->editable() || channel!=panel->channel ||
           !panel->canSampleColor() || navigationKeyHeld() || (last-first).length()<12*view.dpi)return;
        const Point delta=last-first;
        const int steps=std::clamp(int(std::lround(delta.length()/(4*view.dpi))),16,64);
        std::vector<perceptual::Color> colors;
        colors.reserve(steps+1);
        ShowWindow(hit,SW_HIDE);ShowWindow(visual,SW_HIDE);lastPaintRevision=0;
        DwmFlush();
        if(const HDC screen=GetDC(nullptr)){
            for(int step=0;step<=steps;++step){
                const Point at=first+delta*(double(step)/steps);
                const POINT point{std::lround(at.x),std::lround(at.y)};
                if(!foreground() || !PtInRect(&view.clip,point))break;
                const HWND underneath=WindowFromPoint(point);
                if(underneath!=view.canvas && underneath!=view.image && !IsChild(view.canvas,underneath))break;
                const COLORREF pixel=GetPixel(screen,point.x,point.y);
                if(pixel==CLR_INVALID)break;
                colors.push_back({double(GetRValue(pixel)),double(GetGValue(pixel)),double(GetBValue(pixel))});
            }
            ReleaseDC(nullptr,screen);
        }
        if(int(colors.size())!=steps+1 || !foreground() || !view.current() || channel!=panel->channel){
            panel->showNotice("请沿可见的 Photoshop 画布取样");
            return;
        }
        SendMessageW(editor,GradientNavigation::cancelSample,0,0);
        panel->applyFittedColors(colors);
    }
    void finishClick(Point p){
        if(click==fitLine){fitScreenLine(pressedScreen,p);return;}
        if(click==noClick || (p-pressedScreen).length()>4*view.dpi || !foreground() || !view.current() ||
           navigationKeyHeld() || clickAt(p)!=click)return;
        POINT screen{std::lround(p.x),std::lround(p.y)};
        if(WindowFromPoint(screen)!=hit)return;
        if(click==addStop || click==addOpacity){
            const int lane=click==addOpacity?0:1;
            const int location=stripLocation(p,lane);
            if(panel->add(lane,location))panel->cursor=location;
        }else{
            // Suppress our painted guide only when it would contribute to the sample.
            const bool guide=paintedPixel(screen);
            if(guide){ShowWindow(visual,SW_HIDE);DwmFlush();}
            const COLORREF rgb=screenPixel(screen);
            if(guide)ShowWindow(visual,SW_SHOWNOACTIVATE);
            if(GradientNavigation::sampling(editor))SendMessageW(editor,GradientNavigation::cancelSample,0,0);
            if(rgb!=CLR_INVALID){
                const auto color=Json::array({GetRValue(rgb),GetGValue(rgb),GetBValue(rgb)});
                panel->applyRgb(color);panel->checkpoint();panel->showNotice("已取色 "+shapeHex(color));
            }
        }
    }
    void begin(Point p){
        const auto previous=rangeClick;
        rangeClick={};
        if(!IsWindowVisible(hit) || !panel->editable() || !foreground() || !view.current())return;
        if(navigationKeyHeld())return;
        const int index=GradientNavigation::sampling(editor)?-1:at(p);
        if(index<0){
            click=clickAt(p);
            if(click==noClick)return;
            pressedScreen=p;
            if(click==fitLine){
                fitTail=p;lastPaintRevision=0;
                SetCapture(hit);
                if(GetCapture()!=hit)click=noClick;
            }
            if(click==addStop && axis.linear){
                pressed=view.fromScreen(p);startPaint=panel->paint();startAxis=axis;
            }else startAxis={};
            return;
        }
        const auto handle=handles[index];
        if(legacyPreview && handle.kind==range && channel==panel->channel && !panel->fitArmed &&
            GradientNavigation::canvasInput(hit,editor)){
            const DWORD time=DWORD(GetMessageTime());
            if(previous.matches(p,time,handle.index,*panel)){
                panel->resetScale();
                return;
            }
            rangeClick={p,time,handle.index,channel,panel->overlayIndex,panel->paintRevision};
        }
        pressedScreen=p;pressed=view.fromScreen(p);startPaint=panel->paint();startAxis=axis;
        active=index;appliedDelta=0;pressedHandle=handle;
        dragAngle=0;previousAngle=std::atan2(startAxis.center.y-pressed.y,pressed.x-startAxis.center.x);
        if(handle.kind==color){
            panel->select(handle.lane,handle.index,(GetAsyncKeyState(VK_CONTROL)&0x8000)!=0,
                (GetAsyncKeyState(VK_SHIFT)&0x8000)!=0);
            panel->beginStopDrag(handle.lane,handle.index,(GetAsyncKeyState(VK_MENU)&0x8000)!=0);
            panel->cursor=panel->track(handle.lane)[handle.index]["location"];
            panel->picker.key.clear();
        }
        if(GetCapture()!=hit)SetCapture(hit);
        if(GetCapture()!=hit)active=-1;
    }
    bool excludeDock(HRGN region,RECT bounds,RECT timeline,RECT picker)const{
        const auto subtract=[&](RECT r){
            if(IsRectEmpty(&r))return true;
            OffsetRect(&r,-bounds.left,-bounds.top);
            HRGN panelRegion=CreateRectRgnIndirect(&r);
            if(!panelRegion)return false;
            const int result=CombineRgn(region,region,panelRegion,RGN_DIFF);
            DeleteObject(panelRegion);
            return result!=ERROR;
        };
        for(const auto& p:floatingPanels)if(!subtract(p.bounds))return false;
        return subtract(timeline) && subtract(picker);
    }
    bool showPickerInput(RECT editorRect,RECT timeline,RECT picker){
        const auto clip=view.clip;
        const int width=clip.right-clip.left,height=clip.bottom-clip.top;
        if(!pickerInput || !View::equal(clip,pickerInputClip) || !View::equal(editorRect,pickerInputEditor)){
            HRGN region=CreateRectRgn(0,0,width,height);
            if(!region)return false;
            if(!excludeDock(region,clip,timeline,picker)){DeleteObject(region);suspendPointer();return false;}
            if(!SetWindowRgn(hit,region,FALSE)){DeleteObject(region);return false;}
            if(!SetWindowPos(hit,visual,clip.left,clip.top,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW)){
                pickerInput=false;return false;
            }
            pickerInput=true;pickerInputClip=clip;pickerInputEditor=editorRect;
        }
        if(!IsWindowVisible(hit))ShowWindow(hit,SW_SHOWNOACTIVATE);
        return IsWindowVisible(hit);
    }
    bool selectedStop(const Handle& h)const{return h.kind==color && panel->selected(h.lane,h.index);}
    bool dropRemovesStop(Point point) const {
        const POINT screen{std::lround(point.x),std::lround(point.y)};
        if(active<0 || pressedHandle.kind!=color ||
           !foreground() || !view.current() || !panel->editable() || channel!=panel->channel ||
           !panel->canDropStops() || GetCapture()!=hit || !PtInRect(&view.clip,screen))return false;
        return beyondStopRail(point);
    }
    bool beyondStopRail(Point point) const {
        const auto travel=point-pressedScreen;
        const double threshold=2*menuGradientHandleSize*view.dpi;
        if(axis.angular){
            const auto origin=view.fromScreen(pressedScreen)-startAxis.center;
            const auto now=view.fromScreen(point)-startAxis.center;
            const auto unit=now*(1/std::max(.001,now.length()));
            return (view.toScreen(startAxis.center+unit*origin.length())-point).length()>threshold;
        }
        // Measure from the grabbed lane, including past its endpoints. Both lanes can be offset from the ramp.
        const double raw=GradientPanel::track(startPaint,pressedHandle.lane).at(pressedHandle.index).at("location").get<double>()/GradientPanel::end;
        const Point a=view.toScreen(startAxis.at(0)),b=view.toScreen(startAxis.at(1)),axisVector=b-a;
        const double length2=axisVector.dot(axisVector);
        if(length2<.001)return false;
        const double t=std::clamp((startAxis.reverse?1-raw:raw)+travel.dot(axisVector)/length2,0.,1.);
        const Point nearest=pressedScreen+axisVector*(t-(startAxis.reverse?1-raw:raw));
        return (point-nearest).length()>threshold;
    }
    void translateCenter(Point delta){
        auto& options=panel->paint()["options"];
        const auto& baseline=startPaint["options"];
        const double x=std::clamp(baseline["offset_x"].get<double>()+delta.x*100/startAxis.size.x,-1000.,1000.);
        const double y=std::clamp(baseline["offset_y"].get<double>()+delta.y*100/startAxis.size.y,-1000.,1000.);
        if(options["offset_x"]!=x || options["offset_y"]!=y){
            options["offset_x"]=x;options["offset_y"]=y;panel->paintChanged(false);
        }
    }
    void panTrack(Point p){
        if(!foreground() || !view.current() || !panel->editable() || panel->channel!=channel || navigationKeyHeld()){
            suspendPointer();return;
        }
        if(!axisPan){
            if((p-pressedScreen).length()<=4*view.dpi)return;
            SetCapture(hit);
            if(GetCapture()!=hit){click=noClick;return;}
            axisPan=true;
        }
        translateCenter(view.fromScreen(p)-pressed);
    }
    void drag(Point p){
        if(!foreground() || !view.current() || !panel->editable() || channel!=panel->channel){hide();return;}
        if(active<0)return;
        const auto h=pressedHandle;const Point now=view.fromScreen(p),delta=now-pressed;
        auto& paint=panel->paint();
        bool changed=false;
        const auto set=[&](Json& target,double value){
            if(target!=value){target=value;changed=true;}
        };
        auto& o=paint["options"];
        const auto& a=startAxis;
        const double sign=a.reverse?-1:1;
        if(h.kind==center){
            translateCenter(delta);
            return;
        }else if(h.kind==range){
            // A click preceding WM_LBUTTONDBLCLK must not recalculate the angle or center.
            if(p.x==pressedScreen.x && p.y==pressedScreen.y && paint==startPaint)return;
            if(a.radial){
                const Point at=a.unit*a.length+delta;
                if(at.length()>.001){
                    const double next=std::atan2(-at.y,at.x)*180/Axis::pi;
                    if(next!=radialAngle){radialAngle=next;lastPaintRevision=0;}
                }
                set(o["scale"],std::clamp(at.length()*100/a.span,1.,1000.));
            }else if(a.linear && !(GetAsyncKeyState(VK_MENU)&0x8000)){
                const bool movingEnd=h.index==0;
                Axis::LinearPlacement geometry;
                if(a.pinOppositeEndpoint(a.at(movingEnd?1.:0.)+delta,movingEnd,geometry)){
                    set(o["offset_x"],geometry.offset.x);
                    set(o["offset_y"],geometry.offset.y);
                    set(o["angle"],geometry.angle);
                    set(o["scale"],geometry.scale);
                }
            }else{
                if(a.linear)for(const char* key:{"offset_x","offset_y","angle"})
                    set(o[key],startPaint["options"][key].get<double>());
                const auto grabbed=view.fromScreen(h.p)-a.center;
                const auto outward=grabbed*(1/std::max(.001,grabbed.length()));
                set(o["scale"],std::clamp((a.length+delta.dot(outward))*100/a.span,1.,1000.));
            }
        }else if(h.kind==direction){
            const Point before=pressed-a.center,after=now-a.center;
            if(after.length()>.001 && before.length()>.001){
                double angle=std::remainder(startPaint["options"]["angle"].get<double>()+
                    (std::atan2(-after.y,after.x)-std::atan2(-before.y,before.x))*180/Axis::pi,360.);
                set(o["angle"],GradientPanel::editedAngle(angle,(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0));
            }
        }else if(a.length>0){
            const Point before=pressed-a.center,after=now-a.center;
            if(a.angular && after.length()<.001)return;
            if(a.angular){
                const double nowAngle=std::atan2(-after.y,after.x);
                dragAngle+=std::remainder(nowAngle-previousAngle,2*Axis::pi);previousAngle=nowAngle;
            }
            const double shift=a.angular?sign*dragAngle*GradientPanel::end/(2*Axis::pi):
                sign*delta.dot(a.unit)*GradientPanel::end/(a.length*(a.linear?2:1));
            if(h.kind==color){
                if(panel->selection[h.lane])panel->dragStops(int(std::clamp(std::round(shift),-4096.,4096.)),
                    (GetAsyncKeyState(VK_SHIFT)&0x8000)!=0);
            }else{
                auto& stops=panel->track(h.lane);
                if(h.index<=0 || h.index>=int(stops.size()))return;
                const int gap=stops[h.index]["location"].get<int>()-stops[h.index-1]["location"].get<int>();
                const auto& prior=GradientPanel::track(startPaint,h.lane);
                if(gap>0){
                    const int left=prior[h.index-1].at("location");
                    const double pos=left+prior[h.index]["midpoint"].get<int>()*gap/100.+shift;
                    const double snapped=(GetAsyncKeyState(VK_SHIFT)&0x8000)?panel->snapStop(startPaint,h.lane,int(std::lround(pos))):pos;
                    const int midpoint=int(std::clamp(std::round((snapped-left)*100/gap),0.,100.));
                    if(stops[h.index]["midpoint"]!=midpoint){stops[h.index]["midpoint"]=midpoint;changed=true;panel->refreshBar=true;}
                }
            }
        }
        if(changed)panel->paintChanged(false);
    }
    bool draw(bool allowPointer){
        if(!view.current() || !panel->editable()){hide();return false;}
        const bool focused=foreground();
        allowPointer=allowPointer && focused && !navigationKeyHeld();
        if(!allowPointer && IsWindowVisible(hit))suspendPointer();
        RECT editorRect{};GetWindowRect(editor,&editorRect);
        const bool canvasPicker=panel->hasRgbPicker();
        const int colorTarget=panel->colorTarget();
        if(channel==panel->channel && lastPaintRevision==panel->paintRevision && lastSelection==panel->selection && lastColorTarget==colorTarget && lastActiveLane==panel->activeLane &&
            View::equal(editorRect,lastEditor) && (!allowPointer || IsWindowVisible(hit) || (!canvasPicker && !IsWindowVisible(visual))))return true;
        MenuControls::PanelStyle style(float(view.dpi));
        if(channel!=panel->channel && GetCapture()==hit)ReleaseCapture();
        lastActiveLane=panel->activeLane;channel=panel->channel;lastEditor=editorRect;lastSelection=panel->selection;lastColorTarget=colorTarget;
        lastPaintRevision=panel->paintRevision;
        if(!axis.read(view,panel->paint(),vector,radialAngle)){hide();return false;}
        using namespace Gdiplus;
        const auto clip=view.clip;
        const UINT dpi=std::lround(view.dpi*96);
        auto timeline=panel->dockTimeline(editorRect,dpi);
        auto picker=panel->dockPicker(editorRect,dpi);
        const auto dockTimeline=timeline,dockPicker=picker;
        const auto radius=menuGradientHandleSize*.4*view.dpi,gap=menuPanelGap*view.dpi;
        const auto c=view.toScreen(axis.center),from=view.toScreen(axis.at(0)),to=view.toScreen(axis.at(1));
        const Point delta=to-from;
        const double pixelLength=std::max(.001,delta.length());
        const Point unit=delta*(1/pixelLength),normal={-unit.y,unit.x};
        const double arcRadius=std::min(axis.size.x,axis.size.y)/3;
        const double halfWidth=menuGradientBarHeight*.25*view.dpi;
        const Point end=axis.angular?view.toScreen(axis.arc(0,arcRadius)):to;
        const auto border=ImGui::GetColorU32(ImGuiCol_Border),text=ImGui::GetColorU32(ImGuiCol_Text),
                   accent=ImGui::GetColorU32(ImGuiCol_CheckMark),surface=ImGui::GetColorU32(ImGuiCol_Button);
        const auto ink=[](ImU32 color){return Color(BYTE(color>>24),BYTE(color),BYTE(color>>8),BYTE(color>>16));};
        handles.clear();
        const auto add=[&](Point p,Kind kind,int index,ImU32 fill,double size,int lane=1){handles.push_back({p,kind,index,fill,size,lane});};
        add(c,center,0,accent,radius+view.dpi);
        if(!axis.angular)add(to,range,0,surface,radius);
        if(axis.linear || axis.reflected)add(c-(to-c),range,1,surface,radius);
        if(axis.diamond)for(int corner=1;corner<4;++corner)
            add(view.toScreen(axis.arc(double(corner)/4,axis.length)),range,corner,surface,radius);
        const double directionRadius=menuGradientDirectionRadius*view.dpi;
        if(!axis.radial){
            const auto turn=axis.angular?c+(end-c)*.65:c+unit*(3*gap)+normal*(halfWidth+directionRadius+3*gap);
            add(turn,direction,0,accent,directionRadius);
        }
        for(int lane:{0,1}){
            const auto& stops=panel->track(lane);
            for(int i=0;i<int(stops.size());++i){
                const double where=stops[i]["location"];
                auto at=stopPoint(where,lane);
                const auto fill=lane==0?GradientPanel::opacitySwatch(stops[i]):GradientPanel::swatch(stops[i],surface);
                add(at,color,i,fill,radius,lane);
                if(i+1<int(stops.size())){
                    const double next=stops[i+1]["location"];
                    if(next>where)add(stopPoint(where+(next-where)*stops[i+1]["midpoint"].get<double>()/100,lane,true),midpoint,i+1,surface,radius*.72,lane);
                }
            }
        }
        Point low=c,high=c;
        const auto include=[&](Point p,double padding){
            low={std::min(low.x,p.x-padding),std::min(low.y,p.y-padding)};
            high={std::max(high.x,p.x+padding),std::max(high.y,p.y+padding)};
        };
        const double margin=std::abs(opacityOffset())+radius+view.dpi;
        if(axis.angular || axis.radial || axis.diamond){
            const double extent=axis.angular?arcRadius:axis.length;
            const auto h=view.toScreen(axis.center+Point{extent,0})-c;
            const auto v=view.toScreen(axis.center+Point{0,extent})-c;
            const Point half{std::hypot(h.x,v.x),std::hypot(h.y,v.y)};
            include(c-half,margin);include(c+half,margin);
        }
        include(from,margin);include(to,margin);
        if(click==fitLine){include(pressedScreen,margin);include(fitTail,margin);}
        if(axis.reflected)include(c-(to-c),margin);
        for(const auto& h:handles)include(h.p,h.radius+5*view.dpi);
        const RECT inkBounds{
            LONG(std::clamp(std::floor(low.x),double(clip.left),double(clip.right))),
            LONG(std::clamp(std::floor(low.y),double(clip.top),double(clip.bottom))),
            LONG(std::clamp(std::ceil(high.x),double(clip.left),double(clip.right))),
            LONG(std::clamp(std::ceil(high.y),double(clip.top),double(clip.bottom)))};
        if(IsRectEmpty(&inkBounds)){
            if(IsWindowVisible(visual))ShowWindow(visual,SW_HIDE);
            if(canvasPicker && allowPointer)return showPickerInput(editorRect,dockTimeline,dockPicker);
            suspendPointer();return true;
        }
        const int width=inkBounds.right-inkBounds.left,height=inkBounds.bottom-inkBounds.top;
        if(!prepareSurface(width,height)){hide();return false;}
        for(auto* rect:{&timeline,&picker})OffsetRect(rect,-inkBounds.left,-inkBounds.top);
        const auto screen=[&](Point p){return PointF(float(p.x-inkBounds.left),float(p.y-inkBounds.top));};
        HRGN region=canvasPicker?nullptr:CreateRectRgn(0,0,0,0);
        if(!canvasPicker && !region){hide();return false;}
        const auto stroke=[&](Graphics& g,Point a,Point b){
            Pen edge(ink(border),float(3*view.dpi)),line(ink(text),float(view.dpi));
            g.DrawLine(&edge,screen(a),screen(b));g.DrawLine(&line,screen(a),screen(b));
        };
        {
            Bitmap image(width,height,surfaceCapacity.cx*4,PixelFormat32bppPARGB,static_cast<BYTE*>(surfaceBits));
            Graphics g(&image);g.Clear(Color(0,0,0,0));g.SetSmoothingMode(SmoothingModeAntiAlias);
            for(const auto& p:floatingPanels){
                const auto& r=p.bounds;
                g.ExcludeClip(Rect(r.left-inkBounds.left,r.top-inkBounds.top,r.right-r.left,r.bottom-r.top));
            }
            if(click==fitLine)stroke(g,pressedScreen,fitTail);
            for(const auto& rect:{timeline,picker})
                if(!IsRectEmpty(&rect))g.ExcludeClip(Rect(rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top));
            if(axis.reflected)stroke(g,c-(to-c),c);
            if(axis.angular)stroke(g,c,end);
            if(axis.radial || axis.diamond){
                Point last;
                const int count=axis.diamond?4:64;
                for(int i=0;i<=count;++i){
                    const Point next=view.toScreen(axis.arc(double(i)/count,axis.length));
                    if(i)stroke(g,last,next);last=next;
                }
            }
            // Use the same stops and opacity interpolation as the timeline.
            const auto stripPoint=[&](double t){
                return axis.angular?view.toScreen(axis.arc(t,arcRadius)):view.toScreen(axis.at(t));
            };
            const auto& colors=panel->track(1);
            const auto& opacity=panel->track(0);
            const bool rgb=colors.front().contains("rgb");
            const auto method=panel->paint().value("method",std::string("classic"));
            if(!axis.angular && rgb && (rampTracks.size()!=3 || rampTracks[0]!=colors || rampTracks[1]!=opacity || rampTracks[2]!=method)){
                rampTracks=Json::array({colors,opacity,method});
                if(!panel->refreshBar && panel->barStart==0 && panel->barSpan==GradientPanel::end){
                    if(panel->barReverse)std::reverse_copy(panel->barColors.begin(),panel->barColors.end(),rampSamples.begin());
                    else rampSamples=panel->barColors;
                }else GradientPanel::sampleRamp(rampSamples,colors,opacity,method,0,GradientPanel::end,false);
            }
            Pen edge(ink(text),float(2*halfWidth+view.dpi));
            GraphicsPath outline;
            const int steps=axis.angular?128:1;
            for(int i=0;i<steps;++i){
                const double a=double(i)/steps,b=double(i+1)/steps;
                const auto from=screen(stripPoint(a)),to=screen(stripPoint(b));
                outline.AddLine(from,to);
            }
            Pen range(ink(text),float(view.dpi));
            g.DrawPath(axis.angular?&range:&edge,&outline);
            if(colors.size()<32 && region && outline.Widen(&edge)==Ok){
                Region strip(&outline);
                if(HRGN body=strip.GetHRGN(&g)){CombineRgn(region,region,body,RGN_OR);DeleteObject(body);}
            }
            GraphicsPath alphaRail;
            for(int i=0;i<steps;++i)
                alphaRail.AddLine(screen(railPoint(double(i)/steps,opacityOffset())),
                                  screen(railPoint(double(i+1)/steps,opacityOffset())));
            Pen alphaInk(ink(border),float(2*view.dpi));
            g.DrawPath(&alphaInk,&alphaRail);
            if(region){
                Pen hitWidth(ink(text),float(2*radius));
                if(alphaRail.Widen(&hitWidth)==Ok){
                    Region strip(&alphaRail);
                    if(HRGN body=strip.GetHRGN(&g)){CombineRgn(region,region,body,RGN_OR);DeleteObject(body);}
                }
            }
            const int tiles=axis.angular?0:rgb?16:1;
            Pen paper(ink(border),float(2*halfWidth));
            for(int i=0;i<tiles;++i){
                const double a=double(i)/tiles,b=double(i+1)/tiles;
                const auto from=screen(stripPoint(a)),to=screen(stripPoint(b));
                paper.SetColor(ink(rgb && i%2?surface:border));
                paper.SetStartCap(i?LineCapSquare:LineCapFlat);
                paper.SetEndCap(i+1<tiles?LineCapSquare:LineCapFlat);
                g.DrawLine(&paper,from,to);
            }
            if(!axis.angular && rgb){
                // One translucent stroke avoids seams where separately antialiased samples meet.
                std::array<Color,129> samples;
                std::array<REAL,129> positions;
                for(int i=0;i<=128;++i){
                    positions[i]=i/128.f;
                    samples[i]=ink(rampSamples[axis.reverse?128-i:i]);
                }
                const auto a=screen(stripPoint(0)),b=screen(stripPoint(1));
                LinearGradientBrush ramp(a,b,samples.front(),samples.back());
                ramp.SetInterpolationColors(samples.data(),positions.data(),int(samples.size()));
                Pen paint(&ramp,float(2*halfWidth));
                g.DrawLine(&paint,a,b);
            }
            HatchBrush checker(HatchStyleSmallCheckerBoard,Color(128,128,128),Color(204,204,204));
            for(const auto& h:handles){
                const auto p=screen(h.p);
                const float r=float(h.radius);
                const bool warning=deleteWarning && selectedStop(h);
                auto colorInk=ink(h.fill);
                SolidBrush fill(warning?Color(110,colorInk.GetR(),colorInk.GetG(),colorInk.GetB()):colorInk);
                const bool selected=h.kind==color && (panel->selected(h.lane,h.index) || (h.lane==1 && h.index==colorTarget));
                Pen outline(ink(selected?accent:text),float(view.dpi));
                if(h.kind==color && h.lane==0 && (h.fill & IM_COL32_A_MASK)!=IM_COL32_A_MASK)
                    g.FillEllipse(&checker,p.X-r,p.Y-r,r*2,r*2);
                g.FillEllipse(&fill,p.X-r,p.Y-r,r*2,r*2);
                g.DrawEllipse(&outline,p.X-r,p.Y-r,r*2,r*2);
                if(selected || int(&h-handles.data())==hoveredHandle){
                    const float ring=r+float(view.dpi);
                    Pen light(Color::White,float(view.dpi));g.DrawEllipse(&light,p.X-ring,p.Y-ring,ring*2,ring*2);
                }
                if(warning){
                    const float e=float(2.2*view.dpi);
                    g.DrawLine(&outline,p.X-e,p.Y-e,p.X+e,p.Y+e);g.DrawLine(&outline,p.X-e,p.Y+e,p.X+e,p.Y-e);
                }
                if(h.kind==direction){
                    const float inner=r*.51f,diagonal=inner*.707107f;
                    const PointF tip(p.X+diagonal,p.Y-diagonal);
                    const Color glyph(255,255,255,255);
                    Pen arrow(glyph,float(1.4*view.dpi));
                    arrow.SetStartCap(LineCapRound);
                    g.DrawArc(&arrow,p.X-inner,p.Y-inner,2*inner,2*inner,20.f,295.f);
                    const PointF head[]={tip,{tip.X-inner*.86f,tip.Y-inner*.11f},
                        {tip.X-inner*.11f,tip.Y-inner*.86f}};
                    SolidBrush arrowhead(glyph);
                    g.FillPolygon(&arrowhead,head,3);
                }
                if(region){
                    const float touch=float(touchRadius(h));
                    HRGN dot=CreateEllipticRgn(int(std::ceil(p.X-touch)),int(std::ceil(p.Y-touch)),int(std::floor(p.X+touch))+1,int(std::floor(p.Y+touch))+1);
                    if(dot){CombineRgn(region,region,dot,RGN_OR);DeleteObject(dot);}
                }
            }
        }
        POINT destination={inkBounds.left,inkBounds.top},source={0,0};SIZE size={width,height};
        BLENDFUNCTION blend={AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        const bool shown=UpdateLayeredWindow(visual,nullptr,&destination,&size,surfaceDC,&source,0,&blend,ULW_ALPHA)!=0;
        if(!shown){if(region)DeleteObject(region);hide();return false;}
        if(region){
            if(!excludeDock(region,inkBounds,dockTimeline,dockPicker)){DeleteObject(region);hide();return false;}
            if(HRGN viewportRegion=CreateRectRgn(0,0,width,height)){
                CombineRgn(region,region,viewportRegion,RGN_AND);DeleteObject(viewportRegion);
            }
            if(!SetWindowRgn(hit,region,FALSE)){DeleteObject(region);hide();return false;}
            pickerInput=false;
        }
        if(!IsWindowVisible(visual))ShowWindow(visual,SW_SHOWNOACTIVATE);
        if(allowPointer){
            if(canvasPicker)return showPickerInput(editorRect,dockTimeline,dockPicker);
            SetWindowPos(hit,visual,destination.x,destination.y,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        }
        return true;
    }
};
