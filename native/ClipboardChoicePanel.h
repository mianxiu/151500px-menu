// Uses the Caps ring and the shared icon-and-text controls.
struct ClipboardChoicePanel {
    bool waiting=false,active=false,copying=false;
    POINT openedAt{};
    int initialOption=-1;
    bool locatedOrigin=false;
    struct Option { const char* suffix; const char* label; int icon; };
    static constexpr Option options[]={
        {"Fill","填充",11},{"Style","图层样式",40},{"Stroke","描边",12},
        {"StrokeColor","描边颜色",34},{"Paint","填充与描边",37},{"FillStyle","填充和样式",40}
    };
    std::vector<int> choices;
    std::vector<std::string> commands;

    void open(const Json& event) {
        const auto offered=event.value("commands",std::vector<std::string>{});
        if(offered.size()<2 || offered.size()>std::size(options))return;
        const bool copy=event.value("copying",false);
        std::vector<int> matched;
        std::vector<std::string> names;
        for(int i=0;i<int(std::size(options));++i){
            const std::string prefix=i==1?(copy?"copy":"paste"):(copy?"shape.copy":"shape.paste");
            const auto command=prefix+options[i].suffix;
            if(std::find(offered.begin(),offered.end(),command)!=offered.end()){
                matched.push_back(i);names.push_back(command);
            }
        }
        if(names.size()!=offered.size())return;
        choices=std::move(matched);commands=std::move(names);copying=copy;
        locatedOrigin=false;initialOption=-1;
        GetCursorPos(&openedAt);
        waiting=false;
        active=true;
    }

    enum Group { West,East,North,South,GroupCount };
    struct Layout {
        std::array<RECT,6> items{};
        std::array<RECT,GroupCount> panels{};
        std::array<Group,6> group{};
        int count=0;
        ImVec2 center{};
        float radius=0;
        int hit(POINT cursor,float scale) const {
            const int divider=std::max(1,int(std::ceil(scale)));
            for(int i=0;i<count;++i){
                const RECT& r=items[i];
                if(!PtInRect(&r,cursor))continue;
                const RECT& panel=panels[group[i]];
                if((r.left!=panel.left && cursor.x-r.left<divider) ||
                   (r.right!=panel.right && r.right-cursor.x<=divider))return -1;
                return i;
            }
            return -1;
        }
    };

    Layout layout(ImVec2 center,float scale,ImVec2 origin,ImVec2 size,ImFont* font,float height) const {
        Layout out;
        out.count=int(choices.size());
        std::array<int,GroupCount> counts{},widths{},offsets{};
        const bool legacyPair=choices.size()==2 && choices[0]==1 && choices[1]==4;
        for(int i=0;i<out.count;++i){
            const int id=choices[i];
            const Group group=id==0 || (legacyPair && id==4)?West:id==1?East:id<=3?North:South;
            out.group[i]=group;++counts[group];
            const float text=font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,options[id].label).x;
            const int width=int(std::ceil(text+(figmaBasicLeftPadding+figmaBasicIconSize+figmaBasicIconGap+figmaBasicRightPadding)*scale));
            widths[group]=std::max(widths[group],width);
        }
        const float inset=figmaPadding*scale;
        const float horizontal=(size.x-2*inset-(widths[West]+widths[East])*.5f)*.5f;
        const float vertical=(size.y-2*inset-height)*.5f;
        float radius=std::min({menuRadialRadius*scale,horizontal,vertical});
        radius=std::max(radius,24*scale+std::max(widths[West],widths[East])*.5f);
        for(int g:{North,South}){
            const float offset=(counts[g]-1)*widths[g]*.5f;
            if(counts[g])radius=std::max(radius,std::hypot(offset,50*scale+height*.5f));
        }
        out.radius=radius;
        std::array<ImVec2,GroupCount> positions{};
        float left=-19*scale,right=19*scale,top=-42*scale,bottom=19*scale;
        for(int g=0;g<GroupCount;++g){
            if(!counts[g])continue;
            const float width=float(counts[g]*widths[g]);
            const float segmentOffset=(counts[g]-1)*widths[g]*.5f;
            const float vertical=std::sqrt(std::max(0.f,radius*radius-segmentOffset*segmentOffset));
            const float x=(g==West?-radius:g==East?radius:0.f)-width*.5f;
            const float y=(g==North?-vertical:g==South?vertical:0.f)-height*.5f;
            positions[g]={x,y};
            left=std::min(left,x);right=std::max(right,x+width);
            top=std::min(top,y);bottom=std::max(bottom,y+height);
        }
        // Shift the entire ring together at a window edge, preserving its angles.
        const auto fit=[](float value,float lo,float hi){return hi>=lo?std::clamp(value,lo,hi):(lo+hi)*.5f;};
        out.center={fit(center.x,origin.x+inset-left,origin.x+size.x-inset-right),
                    fit(center.y,origin.y+inset-top,origin.y+size.y-inset-bottom)};
        for(int g=0;g<GroupCount;++g){
            if(!counts[g])continue;
            const LONG x=LONG(std::lround(out.center.x+positions[g].x)),y=LONG(std::lround(out.center.y+positions[g].y));
            out.panels[g]={x,y,x+counts[g]*widths[g],y+LONG(std::lround(height))};
        }
        for(int i=0;i<out.count;++i){
            const Group g=out.group[i];const RECT& panel=out.panels[g];
            const LONG x=panel.left+offsets[g]++*widths[g];
            out.items[i]={x,panel.top,x+widths[g],panel.bottom};
        }
        return out;
    }

    void draw(ImVec2 center,float scale,bool enabled) {
        MenuControls::PanelStyle style(scale);
        auto* draw=ImGui::GetWindowDrawList();
        auto* font=ImGui::GetFont();
        const auto ring=layout(center,scale,ImGui::GetWindowPos(),ImGui::GetWindowSize(),font,ImGui::GetFrameHeight());
        center=ring.center;
        POINT cursor{};
        const bool canHover=enabled && GetCursorPos(&cursor) && GetForegroundWindow()==window &&
            !PointerSeam::transient(cursor);
        if(!locatedOrigin){initialOption=ring.hit(openedAt,scale);locatedOrigin=true;}
        const int under=canHover?ring.hit(cursor,scale):-1;
        if(canHover && initialOption>=0 && !PtInRect(&ring.items[initialOption],cursor))initialOption=-1;
        const bool moved=canHover && (cursor.x!=openedAt.x || cursor.y!=openedAt.y);
        const int hovered=moved && under>=0 && under!=initialOption && WindowFromPoint(cursor)==window?under:-1;
        const float dx=cursor.x-center.x,dy=cursor.y-center.y,distance=std::hypot(dx,dy);
        int direction=-1;
        if(moved && distance>=12*scale){
            float best=.7071f;
            for(int i=0;i<ring.count;++i){
                const RECT& r=ring.items[i];
                const float x=(r.left+r.right)*.5f-center.x,y=(r.top+r.bottom)*.5f-center.y;
                const float length=std::hypot(x,y);
                if(length<=0)continue;
                const float score=(dx*x+dy*y)/(distance*length);
                if(score>best){best=score;direction=i;}
            }
        }
        for(const auto& panel:ring.panels){
            if(!IsRectEmpty(&panel))MenuControls::surface(draw,{float(panel.left),float(panel.top)},{float(panel.right),float(panel.bottom)},scale);
        }
        for(int i=0;i<ring.count;++i){
            const auto& option=options[choices[i]];
            const RECT& r=ring.items[i];const RECT& panel=ring.panels[ring.group[i]];
            const ImVec2 a={float(r.left),float(r.top)},b={float(r.right),float(r.bottom)};
            const bool hot=hovered==i || (hovered<0 && direction==i && !PtInRect(&panel,cursor));
            MenuControls::segment(draw,a,b,r.left==panel.left,r.right==panel.right,hot,scale);
            MenuControls::iconText(draw,a,b.y-a.y,option.icon,option.label,font,scale,
                tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled),tint(hot?ImGuiCol_ButtonHovered:ImGuiCol_Button));
        }
        for(const auto& panel:ring.panels){
            if(!IsRectEmpty(&panel))MenuControls::outline(draw,{float(panel.left),float(panel.top)},{float(panel.right),float(panel.bottom)},scale);
        }
        const char* caption=copying?"复制":"粘贴";
        auto* body=menuFont(MenuTextRole::Body);
        const float width=body->CalcTextSizeA(body->LegacySize,FLT_MAX,0,caption).x;
        draw->AddText(body,body->LegacySize,{std::round(center.x-width*.5f),std::round(center.y-42*scale)},
            tint(ImGuiCol_Text),caption);
        drawMenuRingBackground(draw,center,scale);
        if(canHover)drawMenuRingDirection(draw,center,scale,cursor,direction>=0 || hovered>=0);
        drawMenuRingOutline(draw,center,scale);
        if(hovered>=0){
            active=false;
            holdFinished=true;
            send("clipboard.choice",{{"command",commands[hovered]}});
        }
    }
};
