#pragma once

// A pin is local to an adjacent layer pair and one closed subpath. Ticks
// refer to the original curves, never to zoom, sample indices or client pixels.
struct ContourPins {
    static constexpr int turn=1000000;
    struct P {
        double x=0,y=0;
        P operator+(P v)const{return {x+v.x,y+v.y};}
        P operator-(P v)const{return {x-v.x,y-v.y};}
        P operator*(double t)const{return {x*t,y*t};}
        double length()const{return std::hypot(x,y);}
    };
    struct Node {int tick;P a,f,b;};
    using Side=std::vector<Node>;
    using Guide=std::array<Side,2>;
    using Pin=std::array<int,4>;
    using List=std::vector<Pin>;
    struct Cubic {
        P a,b,c,d;
        P at(double t,double step=0)const{
            const double s=1-t;
            const P point=a*(s*s*s)+b*(3*s*s*t)+c*(3*s*t*t)+d*(t*t*t);
            return point+((b-a)*(s*s)+(c-b)*(2*s*t)+(d-c)*(t*t))*step;
        }
    };
    std::vector<std::vector<Guide>> guides;
    List links,prior;
    std::vector<List> undo;
    bool editing=false,rotate=true;
    int segment=0,ring=0,selected=-1,drag=-1,waiting=-1,first=0;
    float scrub=.5f;
    std::string warning;
    bool incomplete()const{return waiting>=0 || drag>=0;}
    void release(){drag=waiting=selected=-1;warning.clear();}
    void read(const Json& data){
        for(const auto& group:data){
            auto& loops=guides.emplace_back();
            for(const auto& pair:group){
                auto& g=loops.emplace_back();
                if(pair.is_null())continue;
                for(int s=0;s<2;++s)for(const auto& r:pair.at(s)){
                    g[s].push_back({r.at(0).get<int>(),{r.at(1),r.at(2)},{r.at(3),r.at(4)},{r.at(5),r.at(6)}});
                }
            }
        }
    }
    static int dist(int a,int b){return (b-a+turn)%turn;}
    static int separation(int a,int b){return std::min(dist(a,b),dist(b,a));}
    static List local(const List& list,int i,int j){
        List part;
        for(auto pin:list)if(pin[0]==i && pin[1]==j)part.push_back(pin);
        std::sort(part.begin(),part.end());
        return part;
    }
    static bool ordered(const List& part){
        if(part.size()<2)return true;
        int wraps=0;
        for(size_t i=0;i<part.size();++i){
            const auto& a=part[i];const auto& b=part[(i+1)%part.size()];
            if(dist(a[2],b[2])<50 || dist(a[3],b[3])<50)return false;
            wraps+=b[3]<a[3];
        }
        return wraps==1;
    }
    bool update(List next){
        if(next.size()>32){warning="整批最多 32 对锚点";return false;}
        if(!ordered(local(next,segment,ring))){warning="配对重合或顺序交叉，请换一个位置";return false;}
        warning.clear();
        if(links==next)return false;
        if(drag<0)remember(links);
        links=std::move(next);return true;
    }
    void remember(const List& old){
        if(undo.size()>=48)undo.erase(undo.begin());
        undo.push_back(old);
    }
    void finish(){
        if(drag>=0 && prior!=links)remember(prior);
        drag=-1;
    }
    static Cubic edge(const Side& side,size_t k){
        const auto& a=side[k];const auto& b=side[(k+1)%side.size()];
        if(a.a.x==a.f.x && a.a.y==a.f.y && b.a.x==b.b.x && b.a.y==b.b.y)
            return {a.a,a.a+(b.a-a.a)*(1./3),b.a+(a.a-b.a)*(1./3),b.a};
        return {a.a,a.f,b.b,b.a};
    }
    static Cubic cut(const Side& side,double start,double end){
        const double mid=(start+end)*.5;
        const auto it=std::upper_bound(side.begin(),side.end(),std::fmod(mid,double(turn)),
            [](double v,const Node& n){return v<n.tick;});
        const size_t k=it==side.begin()?side.size()-1:size_t(it-side.begin()-1);
        const double key=side[k].tick,base=key+turn*std::floor((mid-key)/turn);
        const double span=dist(side[k].tick,side[(k+1)%side.size()].tick);
        const double a=(start-base)/span,b=(end-base)/span;
        const auto c=edge(side,k);
        return {c.at(a),c.at(a,b-a),c.at(b,a-b),c.at(b)};
    }
    static P point(const Side& side,int tick){return cut(side,tick,tick).a;}
    static P mix(P a,P b,double t){return a+(b-a)*t;}
    P tangent(P a,P b,double t)const{
        const double l=a.length(),r=b.length();
        if(!rotate || l<1e-12 || r<1e-12)return mix(a,b,t);
        const double angle=std::atan2(a.y,a.x)+t*std::atan2(a.x*b.y-a.y*b.x,a.x*b.x+a.y*b.y);
        return P{std::cos(angle),std::sin(angle)}*(l+(r-l)*t);
    }
    // Split at every original anchor of either side and at each correspondence.
    // Mirrors bindPins in UXP, including the seam and reverse winding.
    std::vector<ImVec2> shape(int i,int j,double t)const{
        std::vector<ImVec2> out;
        const auto pins=local(links,i,j);
        if(pins.empty())return out;
        const auto& g=guides.at(i).at(j);
        const int samples=std::clamp(144/int(g[0].size()+g[1].size()+pins.size()),2,24);
        for(size_t k=0;k<pins.size();++k){
            const auto& a=pins[k];const auto& b=pins[(k+1)%pins.size()];
            std::vector<double> keys{0,1};
            int gap[2];
            for(int s=0;s<2;++s){
                gap[s]=pins.size()==1?turn:dist(a[2+s],b[2+s]);
                for(const auto& n:g[s]){
                    const int d=dist(a[2+s],n.tick);
                    if(d && d<gap[s])keys.push_back(double(d)/gap[s]);
                }
            }
            std::sort(keys.begin(),keys.end());
            for(size_t h=1;h<keys.size();++h){
                if(keys[h]-keys[h-1]<1e-12)continue;
                auto piece=[&](int s){return cut(g[s],a[2+s]+keys[h-1]*gap[s],a[2+s]+keys[h]*gap[s]);};
                const auto l=piece(0),r=piece(1);
                const P x=mix(l.a,r.a,t),y=mix(l.d,r.d,t);
                const Cubic curve{x,x+tangent(l.b-l.a,r.b-r.a,t),y+tangent(l.c-l.d,r.c-r.d,t),y};
                for(int n=0;n<samples;++n){
                    const P v=curve.at(double(n)/samples);out.push_back({float(v.x),float(v.y)});
                }
            }
        }
        return out;
    }
    // Score local turns on each side of an anchor. Add compatible matches
    // without replacing any user constraints or crossing the cyclic order.
    bool suggest(){
        const auto& g=guides[segment][ring];
        struct Feature{int tick;double turn;};
        std::array<std::vector<Feature>,2> features;
        for(int s=0;s<2;++s){
            const auto& side=g[s];
            for(size_t k=0;k<side.size();++k){
                auto prev=edge(side,(k+side.size()-1)%side.size()),next=edge(side,k);
                const auto a=prev.d-prev.at(.75),b=next.at(.25)-next.a;
                const auto angle=std::atan2(a.x*b.y-a.y*b.x,a.x*b.x+a.y*b.y);
                features[s].push_back({side[k].tick,angle});
            }
        }
        struct Candidate{double cost;int x,y;};
        std::vector<Candidate> choices;
        for(auto a:features[0])for(auto b:features[1]){
            const double shift=double(separation(a.tick,b.tick))/turn;
            if(shift>.17 || a.turn*b.turn<-.04)continue;
            choices.push_back({shift*10+std::abs(a.turn-b.turn)*.32-.12*std::abs(a.turn+b.turn),a.tick,b.tick});
        }
        std::sort(choices.begin(),choices.end(),[](auto a,auto b){return a.cost<b.cost;});
        List next=links;
        for(auto c:choices){
            if(next.size()>=32 || next.size()>=links.size()+12)break;
            const auto matched=local(next,segment,ring);
            if(std::any_of(matched.begin(),matched.end(),[&](auto p){
                return separation(p[2],c.x)<8000 || separation(p[3],c.y)<8000;}))continue;
            next.push_back({segment,ring,c.x,c.y});
            if(!ordered(local(next,segment,ring)))next.pop_back();
        }
        if(links==next){warning="没有可补充的匹配，请在轮廓上手动配对";return false;}
        release();
        return update(std::move(next));
    }
    // Drawing and picking use the same sampling. Snap to existing anchors
    // first, then project on the closest segment, including the closing edge.
    struct Plot {
        struct Sample{P p;double tick;};
        std::vector<Sample> samples;
        ImVec2 center{};
        P origin{};
        double zoom=1;
        void add(const Side& side){
            for(size_t i=0;i<side.size();++i){
                const auto c=edge(side,i);
                const int count=std::clamp(512/int(side.size()),10,56);
                const int gap=dist(side[i].tick,side[(i+1)%side.size()].tick);
                for(int k=0;k<count;++k){
                    const double t=double(k)/count;
                    samples.push_back({c.at(t),side[i].tick+t*gap});
                }
            }
        }
        ImVec2 screen(P p)const{
            return {center.x+float((p.x-origin.x)*zoom),center.y+float((p.y-origin.y)*zoom)};
        }
        void fit(ImVec2 at,float width,float height){
            P lo{1e30,1e30},hi{-1e30,-1e30};
            for(auto v:samples){
                lo.x=std::min(lo.x,v.p.x);lo.y=std::min(lo.y,v.p.y);
                hi.x=std::max(hi.x,v.p.x);hi.y=std::max(hi.y,v.p.y);
            }
            center=at;origin=(lo+hi)*.5;
            zoom=std::min(width/std::max(1e-12,hi.x-lo.x),height/std::max(1e-12,hi.y-lo.y));
        }
        int pick(const Side& side,ImVec2 mouse,float scale,bool free,bool dragging)const{
            const P m=origin+P{mouse.x-center.x,mouse.y-center.y}*(1/zoom);
            int tick=-1;
            double best=11*scale/zoom;
            if(!free)for(const auto& n:side){
                const auto d=(n.a-m).length();
                if(d<best){tick=n.tick;best=d;}
            }
            if(tick>=0)return tick;
            best=dragging?1e30:14*scale/zoom;
            for(size_t i=0;i<samples.size();++i){
                const auto a=samples[i],b=samples[(i+1)%samples.size()];
                const auto v=b.p-a.p,u=m-a.p;
                const double t=std::clamp((v.x*u.x+v.y*u.y)/std::max(1e-30,v.x*v.x+v.y*v.y),0.,1.);
                const double d=(u-v*t).length();
                if(d<best){
                    best=d;tick=int(std::round(a.tick+t*(b.tick-a.tick+(i+1==samples.size()?turn:0))))%turn;
                }
            }
            return tick;
        }
    };
    bool draw(const Json& preview,float scale,bool available);
};

inline bool ContourPins::draw(const Json& preview,float scale,bool available){
    bool changed=false;
    const auto& io=ImGui::GetIO();
    if(drag>=0 && (!available || !ImGui::IsMouseDown(0)))finish();
    ImGui::BeginDisabled(!available);
    auto selector=[&](const char* id,int& value,int count,bool layer){
        ImGui::PushID(id);
        ImGui::BeginDisabled(value==0);
        if(ImGui::ArrowButton("##prev",ImGuiDir_Left)){--value;release();if(layer)ring=0;}
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(layer)ImGui::Text("图层 %d → %d",value+1,value+2);
        else ImGui::Text("轮廓 %d / %d",value+1,count);
        ImGui::SameLine();ImGui::BeginDisabled(value+1>=count);
        if(ImGui::ArrowButton("##next",ImGuiDir_Right)){++value;release();if(layer)ring=0;}
        ImGui::EndDisabled();ImGui::PopID();
    };
    if(guides.size()>1)selector("##segment",segment,int(guides.size()),true);
    if(guides[segment].size()>1){
        if(guides.size()>1 && ImGui::GetContentRegionAvail().x>400*scale)ImGui::SameLine();
        selector("##ring",ring,int(guides[segment].size()),false);
    }
    const auto& g=guides[segment][ring];
    if(g[0].empty()){
        ImGui::TextWrapped("此轮廓的锚点过密，仍可使用自动拟合。");
        ImGui::EndDisabled();return false;
    }
    if(MenuControls::button("智能补点",scale))changed=suggest();
    ImGui::SameLine();ImGui::BeginDisabled(undo.empty() && waiting<0);
    if(MenuControls::button(waiting>=0?"取消选点":"撤销配对",scale)){
        if(waiting<0){links=undo.back();undo.pop_back();changed=true;}
        release();
    }
    ImGui::EndDisabled();
    auto isLocal=[&](const Pin& pin){return pin[0]==segment && pin[1]==ring;};
    ImGui::SameLine();ImGui::BeginDisabled(!std::any_of(links.begin(),links.end(),isLocal));
    if(MenuControls::button("清空本轮廓",scale)){
        auto list=links;
        list.erase(std::remove_if(list.begin(),list.end(),isLocal),list.end());
        release();changed=update(std::move(list));
    }
    ImGui::EndDisabled();
    const float line=ImGui::GetTextLineHeightWithSpacing();
    const auto pos=ImGui::GetCursorScreenPos(),space=ImGui::GetContentRegionAvail();
    const float col=space.x/3.f,h=space.y-3*line-2*ImGui::GetFrameHeightWithSpacing();
    if(col<60*scale || h<74*scale){
        ImGui::TextWrapped("请放大窗口以配对锚点");ImGui::EndDisabled();return false;
    }
    ImGui::InvisibleButton("##pair-canvas",{space.x,h+line});
    auto& pen=*ImGui::GetWindowDrawList();
    const auto ink=ImGui::GetColorU32(ImGuiCol_Text),accent=ImGui::GetColorU32(ImGuiCol_NavCursor);
    const auto muted=ImGui::GetColorU32(ImGuiCol_Text,.58f),bg=ImGui::GetColorU32(ImGuiCol_WindowBg);
    const auto mouse=io.MousePos;
    auto label=[&](ImVec2 point,const char* text,ImU32 color){
        const auto sz=ImGui::CalcTextSize(text);
        pen.AddText({point.x-sz.x*.5f,point.y-sz.y*.5f},color,text);
    };
    auto center=[&](int n){return ImVec2{pos.x+col*(n+.5f),pos.y+h*.5f};};
    const float w=std::max(10.f,col-44*scale),height=h-42*scale;
    auto render=[&](const Plot& plot,bool mid){
        std::vector<ImVec2> pts;
        for(auto v:plot.samples)pts.push_back(plot.screen(v.p));
        if(pts.size()<3)return;
        if(pts.size()<=160){
            float area=0;
            for(size_t i=0,k=pts.size()-1;i<pts.size();k=i++)area+=pts[k].x*pts[i].y-pts[i].x*pts[k].y;
            if(area<0)std::reverse(pts.begin(),pts.end());
            pen.AddConcavePolyFilled(pts.data(),int(pts.size()),ImGui::GetColorU32(ImGuiCol_NavCursor,.16f));
        }
        pen.AddPolyline(pts.data(),int(pts.size()),mid?accent:ink,ImDrawFlags_Closed,1.8f*scale);
    };
    Plot sides[2];
    const bool hover=available && ImGui::IsItemHovered();
    const bool click=hover && ImGui::IsMouseClicked(0),right=hover && ImGui::IsMouseClicked(1);
    const int hoveredSide=mouse.x<pos.x+col?0:mouse.x>pos.x+2*col?1:-1;
    int over=-1,key=-1;
    for(int s=0;s<2;++s){
        auto& plot=sides[s];plot.add(g[s]);plot.fit(center(s*2),w,height);render(plot,false);
        label({plot.center.x,pos.y+h+line*.45f},s?"目标轮廓":"起始轮廓",waiting==1-s?accent:ink);
        for(const auto& n:g[s]){
            const auto p=plot.screen(n.a);
            pen.AddCircleFilled(p,3.6f*scale,bg);
            pen.AddCircle(p,3.6f*scale,muted,12,1.4f*scale);
        }
        if(s==drag || (hover && s==hoveredSide && drag<0)){
            key=plot.pick(g[s],mouse,scale,io.KeyShift,s==drag);
            float nearest=12*scale;
            for(int k=0;k<int(links.size());++k)if(isLocal(links[k])){
                auto p=plot.screen(point(g[s],links[k][2+s]));
                const float d=std::hypot(mouse.x-p.x,mouse.y-p.y);
                if(d<nearest){nearest=d;over=k;}
            }
        }
    }
    if(over>=0 || key>=0 || drag>=0)ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if(right){
        if(waiting>=0)release();
        else if(over>=0 && drag<0){
            auto list=links;list.erase(list.begin()+over);release();
            changed=update(std::move(list));over=-1;
        }
    }else if(drag>=0){
        if(key>=0 && ImGui::IsMouseDragging(0,2*scale)){
            auto next=links;next[selected][2+drag]=key;
            changed=update(std::move(next));
        }
    }else if(click && over>=0){
        release();selected=over;drag=hoveredSide;prior=links;
    }else if(click && key>=0 && hoveredSide>=0){
        if(waiting<0 || waiting==hoveredSide){
            release();waiting=hoveredSide;first=key;
        }else{
            auto next=links;
            next.push_back({segment,ring,waiting==0?first:key,waiting==0?key:first});
            if(update(std::move(next))){changed=true;waiting=-1;selected=int(links.size())-1;}
        }
    }
    auto at=[&](int s,int tick){return sides[s].screen(point(g[s],tick));};
    if(waiting>=0){
        const auto p=at(waiting,first);
        if(hover)pen.AddLine(p,mouse,ImGui::GetColorU32(ImGuiCol_NavCursor,.6f),1.5f*scale);
        pen.AddCircleFilled(p,6.f*scale,accent);
    }
    if(hover && drag<0 && over<0 && hoveredSide>=0 && key>=0)
        pen.AddCircleFilled(at(hoveredSide,key),5.f*scale,accent);
    const int focus=drag>=0?selected:over>=0?over:selected;
    Plot mid;
    const auto outline=shape(segment,ring,scrub);
    for(auto p:outline)mid.samples.push_back({{p.x,p.y},0});
    if(mid.samples.empty())for(const auto& r:preview.at(segment).at(ring)){
        mid.samples.push_back({mix({r[0],r[1]},{r[2],r[3]},scrub),0});
    }
    mid.fit(center(1),w,height);render(mid,true);
    char title[64];std::snprintf(title,sizeof(title),"过渡 %.0f%%",scrub*100.f);
    label({mid.center.x,pos.y+h+line*.45f},title,ink);
    int rank=0;
    for(int k=0;k<int(links.size());++k)if(isLocal(links[k])){
        const auto& l=links[k];
        char id[12];std::snprintf(id,sizeof(id),"%d",++rank);
        const auto a=at(0,l[2]),b=at(1,l[3]);
        const auto m=mid.screen(mix(point(g[0],l[2]),point(g[1],l[3]),scrub));
        if(k==focus){
            const auto wire=ImGui::GetColorU32(ImGuiCol_NavCursor,.55f);
            pen.AddLine(a,m,wire,1.3f*scale);pen.AddLine(m,b,wire,1.3f*scale);
            pen.AddCircleFilled(m,5.f*scale,accent);
        }
        for(auto p:{a,b}){
            const float radius=(k==focus?11.f:9.5f)*scale;
            pen.AddCircleFilled(p,radius,bg);
            pen.AddCircle(p,radius,accent,24,(k==focus?3.f:1.5f)*scale);
            label(p,id,ink);
        }
    }
    ImGui::SetNextItemWidth(-1);
    float percent=scrub*100;
    if(ImGui::SliderFloat("##pin-scrub",&percent,0,100,"预览 %.0f%%",ImGuiSliderFlags_AlwaysClamp))scrub=percent*.01f;
    if(!warning.empty())ImGui::TextWrapped("%s",warning.c_str());
    else if(waiting>=0)ImGui::TextWrapped("在%s轮廓上点击对应位置，右键取消",waiting?"起始":"目标");
    else ImGui::TextWrapped("在两侧轮廓各点一下配对 · 拖动编号调整 · 右键删除 · 按住 Shift 取消吸附");
    ImGui::EndDisabled();
    return changed;
}
