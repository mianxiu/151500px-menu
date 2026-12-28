#pragma once

struct ArrangementPanel {
    Json source,items,sent,accepted,increment;
    std::string revision;
    bool dirty=false,perceptual=true,useSpine=false,morph=false,vectorSources=false;
    int kind=0,count=4,columns=3,seed=1;
    float step[2]={60,0},center[2]={},heightScale=100;
    bool independentHeight=false;
    std::vector<ImVec2> bends;
    int currentBend=0;
    float scaleBy=100,opacity=0,rotation=0,hue=0,scatter=0,sweep=360,spacing=0;
    double nextPlan=0;

    // Only numeric deltas survive closing the panel. Never remember layer
    // IDs, revisions, selected documents or an earlier write authorization.
    static Json& lastStep(){static Json value;return value;}
    bool pathMode()const{return kind==3 || (kind==4 && source.size()==2 && useSpine);}
    bool byCount()const{return (kind!=3 && kind!=4) || spacing==0;}
    bool addCopy(){
        if(!byCount() || count>=128 || (kind==4 && (count+1)*(source.size()-1)>128))return false;
        ++count;
        return true;
    }
    void remember(){
        lastStep()={{"step",{step[0],step[1]}},{"scale",scaleBy},{"scale_y",independentHeight?heightScale:scaleBy},
                    {"rotate",rotation},{"opacity",opacity},{"hue",hue}};
    }
    void useStep(const Json& value){
        kind=source.size()==2?5:0;
        spacing=0;count=1;scatter=0;
        for(int i=0;i<2;++i)step[i]=value.at("step").at(i);
        scaleBy=value.at("scale");heightScale=value.at("scale_y");independentHeight=heightScale!=scaleBy;
        opacity=value.at("opacity");rotation=value.value("rotate",0.f);
        hue=source.back().at("rgb").is_array()?value.at("hue").get<float>():0;
    }
    ImVec2 endPoint() const {
        if(kind==3)return {center[0],center[1]};
        return {source.back().at("x").get<float>(),source.back().at("y").get<float>()};
    }
    void insertPoint(){
        if(bends.size()>=62)return;
        const int index=bends.empty()?0:currentBend+1;
        const auto start=index?bends[index-1]:ImVec2{source[0].at("x").get<float>(),source[0].at("y").get<float>()};
        const auto end=index<int(bends.size())?bends[index]:endPoint();
        bends.insert(bends.begin()+index,ImVec2{(start.x+end.x)*.5f,(start.y+end.y)*.5f});
        currentBend=index;
    }
    Json params() const {
        static constexpr const char* names[]={"line","grid","radial","path","blend","repeat"};
        Json p={{"mode",names[kind]},{"count",count},{"step",{step[0],step[1]}},{"columns",columns},
                {"center",{center[0],center[1]}},{"sweep",sweep},{"scale",scaleBy},{"opacity",opacity},
                {"rotate",rotation},{"hue",hue},{"jitter",scatter},{"seed",seed},{"perceptual",perceptual},
                {"spacing",kind==3 || kind==4?spacing:0.f}};
        if(independentHeight)p["scale_y"]=heightScale;
        if(kind==4 && morph)p["morph"]=true;
        if(pathMode()){
            const auto& a=source.front();const auto& b=source.back();
            const auto end=kind==3?Json::array({center[0],center[1]}):Json::array({b.at("x"),b.at("y")});
            p["path"]=Json::array({Json::array({a.at("x"),a.at("y")})});
            for(const auto& bend:bends)p["path"].push_back({bend.x,bend.y});
            p["path"].push_back(end);
        }
        return p;
    }
    void receive(const std::string& action,const Json& result){
        if(action=="arrange.plan"){
            if(revision==result.value("revision","")){
                items=result.at("items");
                if(!dirty && sent==params())accepted=sent;
            }
            return;
        }
        if(action!="arrange.read")return;
        *this=ArrangementPanel{};
        source=result.at("layers");revision=result.at("revision").get<std::string>();
        if(result.contains("increment"))increment=result.at("increment");
        kind=source.size()>1?4:0;
        vectorSources=kind==4 && result.value("vector_sources",false);
        const auto& a=source.front();
        const float x=a.at("x"),y=a.at("y");
        step[0]=a.at("width").get<float>()+12;
        step[1]=a.at("height").get<float>()+12;
        center[0]=x+step[0]*2;center[1]=y;
        bends.push_back({(x+(kind==4?source.back().at("x").get<float>():center[0]))*.5f,y-step[1]});
        if(result.contains("saved") && result.at("saved").is_object()){
            const auto& p=result.at("saved");
            const std::string type=p.at("mode");
            kind=type=="line"?0:type=="grid"?1:type=="radial"?2:type=="path"?3:type=="repeat"?5:4;
            count=p.at("count");columns=p.at("columns");seed=p.at("seed");
            morph=p.value("morph",false);
            for(int d=0;d<2;d++){
                step[d]=p.at("step").at(d);center[d]=p.at("center").at(d);
            }
            if(p.contains("path")){
                useSpine=true;bends.clear();
                const auto& path=p.at("path");
                for(size_t i=1;i+1<path.size();++i)bends.push_back({path[i][0].get<float>(),path[i][1].get<float>()});
            }
            sweep=p.at("sweep");scaleBy=p.at("scale");rotation=p.at("rotate");opacity=p.at("opacity");
            independentHeight=p.contains("scale_y");heightScale=p.value("scale_y",scaleBy);
            hue=p.at("hue");scatter=p.at("jitter");spacing=p.at("spacing");perceptual=p.at("perceptual");
        }
        dirty=true;
    }
    void preview(float scale)const{
        const auto pos=ImGui::GetCursorScreenPos();
        ImVec2 size{std::max(1.f,ImGui::GetContentRegionAvail().x),175*scale};
        auto* draw=ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos,{pos.x+size.x,pos.y+size.y},ImGui::GetColorU32(ImGuiCol_FrameBg),4*scale);
        float x0=FLT_MAX,x1=-FLT_MAX,y0=FLT_MAX,y1=-FLT_MAX;
        for(const auto* group:{&source,&items})for(const auto& item:*group){
            const float x=item.at("x"),y=item.at("y");
            const float r=.5f*std::hypot(item.at("width").get<float>(),item.at("height").get<float>());
            x0=std::min(x0,x-r);x1=std::max(x1,x+r);y0=std::min(y0,y-r);y1=std::max(y1,y+r);
        }
        if(pathMode()){
            const auto include=[&](ImVec2 v){x0=std::min(x0,v.x);y0=std::min(y0,v.y);x1=std::max(x1,v.x);y1=std::max(y1,v.y);};
            for(auto v:bends)include(v);
            include(endPoint());
        }
        const float fit=.9f*std::min(size.x/std::max(.01f,x1-x0),size.y/std::max(.01f,y1-y0));
        if(pathMode()){
            const auto place=[&](ImVec2 v){return ImVec2{pos.x+size.x*.5f+(v.x-(x0+x1)*.5f)*fit,
                                                          pos.y+size.y*.5f+(v.y-(y0+y1)*.5f)*fit};};
            auto last=place({source[0].at("x").get<float>(),source[0].at("y").get<float>()});
            const auto color=ImGui::GetColorU32(ImGuiCol_Text,.7f);
            for(int i=0;i<int(bends.size());++i){
                const auto at=place(bends[i]);
                draw->AddLine(last,at,color,scale);
                draw->AddCircleFilled(at,(currentBend==i?4:2)*scale,color);
                last=at;
            }
            draw->AddLine(last,place(endPoint()),color,scale);
        }
        for(const auto* group:{&items,&source})for(const auto& item:*group){
            const auto& rgb=item.at("rgb");
            const float x=pos.x+size.x*.5f+(item.at("x").get<float>()-(x0+x1)*.5f)*fit;
            const float y=pos.y+size.y*.5f+(item.at("y").get<float>()-(y0+y1)*.5f)*fit;
            const float theta=item.value("angle",0.f)*.01745329252f,cs=std::cos(theta),sn=std::sin(theta);
            const auto corner=[&](float sx,float sy){
                float dx=sx*item.at("width").get<float>()*.5f*fit,dy=sy*item.at("height").get<float>()*.5f*fit;
                return ImVec2{x+cs*dx-sn*dy,y+sn*dx+cs*dy};
            };
            const auto a=corner(-1,-1),b=corner(1,-1),c=corner(1,1),d=corner(-1,1);
            const float alpha=item.at("opacity").get<float>()*.01f;
            auto color=rgb.is_array()?MenuControls::previewRGB(rgb[0],rgb[1],rgb[2],alpha):
                ImGui::GetColorU32(ImGuiCol_ButtonHovered,alpha);
            draw->AddQuadFilled(a,b,c,d,color);
            draw->AddQuad(a,b,c,d,ImGui::GetColorU32(ImGuiCol_Text,group==&source?.95f:.38f),group==&source?2*scale:scale);
        }
        ImGui::Dummy(size);
    }
    template<class Submit>
    void draw(float scale,bool pending,bool foreground,std::string& error,Submit submit){
        ImGui::TextUnformatted("混合与阵列");
        ImGui::SameLine();
        if(!pending && MenuControls::button("重读选层",scale)){revision.clear();dirty=false;submit("arrange.read",Json::object());}
        if(revision.empty()){
            ImGui::TextWrapped("%s",error.empty()?"正在读取选层…":error.c_str());return;
        }
        bool changed=false;
        if(source.size()==2){
            if(kind==5 && MenuControls::button("切回混合",scale)){
                kind=4;scaleBy=heightScale=100;independentHeight=false;opacity=rotation=hue=scatter=0;changed=true;
            }
            if(kind==5)ImGui::SameLine();
            ImGui::BeginDisabled(!increment.is_object());
            if(MenuControls::button("提取两层增量",scale)){useStep(increment);changed=true;}
            ImGui::EndDisabled();
            if(kind==5)ImGui::Text("续排  ·  (%.1f, %.1f) → (%.1f, %.1f)",source[0].at("x").get<double>(),
                source[0].at("y").get<double>(),source[1].at("x").get<double>(),source[1].at("y").get<double>());
        }
        if(kind==4){
            ImGui::Text("混合  ·  %d 个源图层",int(source.size()));
            ImGui::SameLine();changed|=MenuControls::check("感知色插值",perceptual);
            if(source.size()==2){ImGui::SameLine();changed|=MenuControls::check("路径脊线",useSpine);}
            if(vectorSources)changed|=MenuControls::check("变形矢量路径（节点数和顺序需对应）",morph);
        }else if(kind!=5){
            const char* titles[]={"线性","网格","环形","沿路径"};
            changed|=MenuControls::segments("##arrangement-mode",titles,kind,scale);
        }
        ImGui::PushItemWidth(-138*scale);
        const auto flags=ImGuiSliderFlags_AlwaysClamp;
        if(kind==3 || kind==4)changed|=ImGui::DragFloat("间距 · 0 按步数",&spacing,1,0,300000,"%.2f px",flags);
        ImGui::BeginDisabled(!byCount());
        changed|=ImGui::DragInt(kind==4?"每段过渡层":"副本数量",&count,.1f,1,128,"%d",flags);
        const auto& io=ImGui::GetIO();
        if(byCount() && foreground && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
           !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
           io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper && ImGui::IsKeyPressed(ImGuiKey_D,false) && count<128){
            changed|=addCopy();
        }
        ImGui::EndDisabled();
        if(kind==1)changed|=ImGui::DragInt("每行（含原图）",&columns,.1f,1,128,"%d",flags);
        if(kind<=1 || kind==5)changed|=ImGui::DragFloat2("水平 / 垂直步长",step,1,-300000,300000,"%.1f px",flags);
        if(kind==2 || kind==3)changed|=ImGui::DragFloat2(kind==2?"中心坐标":"终点坐标",center,1,-300000,300000,"%.1f px",flags);
        if(pathMode()){
            ImGui::BeginDisabled(bends.size()>=62);
            if(MenuControls::button("增加转折点",scale)){insertPoint();changed=true;}
            ImGui::EndDisabled();
            if(!bends.empty()){
                ImGui::SameLine();
                if(MenuControls::button("移除当前点",scale)){
                    bends.erase(bends.begin()+currentBend);
                    currentBend=std::max(0,std::min(currentBend,int(bends.size())-1));changed=true;
                }
            }
            if(!bends.empty()){
                int number=currentBend+1;
                if(ImGui::DragInt("当前转折点",&number,.1f,1,int(bends.size()),"%d",flags))currentBend=number-1;
                auto& point=bends[currentBend];
                float xy[]={point.x,point.y};
                if(ImGui::DragFloat2("转折点坐标",xy,1,-300000,300000,"%.1f px",flags)){
                    point={xy[0],xy[1]};changed=true;
                }
            }
        }
        if(kind==2)changed|=ImGui::DragFloat("分布角度",&sweep,.5f,-360,360,"%.1f°",flags);
        if(MenuControls::check("宽高分别缩放",independentHeight)){heightScale=scaleBy;changed=true;}
        changed|=ImGui::DragFloat(independentHeight?"宽度缩放":"缩放",&scaleBy,.2f,1,1000,"%.2f%%",flags);
        if(independentHeight)changed|=ImGui::DragFloat("高度缩放",&heightScale,.2f,1,1000,"%.2f%%",flags);
        changed|=ImGui::DragFloat("旋转",&rotation,.25f,-360,360,"%.2f°",flags);
        changed|=ImGui::DragFloat("不透明度增量",&opacity,.2f,-100,100,"%.1f%%",flags);
        if((kind==5?source.back():source.front()).at("rgb").is_array())changed|=ImGui::DragFloat("色相偏移",&hue,.5f,-360,360,"%.1f°",flags);
        changed|=ImGui::DragFloat("位置扰动",&scatter,.5f,0,10000,"%.1f px",flags);
        if(scatter)changed|=ImGui::DragInt("随机种子",&seed,1,0,1000000,"%d",flags);
        ImGui::PopItemWidth();
        if(kind==0 || kind==5){
            if(MenuControls::button("记住增量",scale))remember();
            ImGui::SameLine();ImGui::BeginDisabled(!lastStep().is_object());
            if(MenuControls::button("套用上次增量",scale)){useStep(lastStep());changed=true;}
            ImGui::EndDisabled();
        }
        if(changed){dirty=true;error.clear();accepted=Json();}
        if(dirty && !pending && ImGui::GetTime()>=nextPlan){
            sent=params();dirty=false;nextPlan=ImGui::GetTime()+.04;
            submit("arrange.plan",Json{{"revision",revision},{"params",sent}});
        }
        preview(scale);
        if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
        else if(dirty || pending)ImGui::TextUnformatted("正在更新预览…");
        else ImGui::Text("位置与尺寸示意  ·  %d 个副本%s",int(items.size()),byCount()?"  ·  Ctrl+D 增加一步":"");
        ImGui::BeginDisabled(pending || dirty || items.empty() || !error.empty() || accepted!=params());
        if(MenuControls::button("生成新组",scale))submit("arrange.apply",Json{{"revision",revision},{"params",accepted}});
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
};
