#pragma once

// Array duplicate & blend state, geometry, canvas interaction, and inspector.
struct ArrangementPanel {
    Json source,items,sent,accepted,increment;
    std::string revision;
    std::array<float,3> documentSize{0.f,0.f,72.f};
    int editGroupId=0;
    bool dirty=false,perceptual=true,useSpine=false,morph=false,vectorSources=false;
    bool gapMode=true,orient=false,focusRequested=false;
    int kind=0,count=4,columns=3,gridRows=2,seed=1;
    float step[2]={60,60},center[2]={},heightScale=100,stagger=0.f;
    bool independentHeight=false;
    std::vector<ImVec2> bends;
    int currentBend=0;
    float scaleBy=100,opacity=0,rotation=0,hue=0,scatter=0,sweep=360,spacing=0;
    double nextPlan=0;
    // Canvas handle dragging: 0=none, 1=linear/repeat step, 2=grid col step, 3=grid row step,
    // 4=radial center, 5=path endpoint, 100+i=bend[i]
    int dragHandle=0;

    // Only numeric deltas survive closing the panel. Never remember layer
    // IDs, revisions, selected documents or an earlier write authorization.
    static Json& lastStep(){static Json value;return value;}
    bool pathMode()const{return kind==3 || (kind==4 && source.size()==2 && useSpine);}
    bool byCount()const{return (kind!=3 && kind!=4) || spacing==0;}
    float sourceW()const{return source.empty()?60.f:source.front().at("width").get<float>();}
    float sourceH()const{return source.empty()?60.f:source.front().at("height").get<float>();}
    float sourceX()const{return source.empty()?0.f:source.front().at("x").get<float>();}
    float sourceY()const{return source.empty()?0.f:source.front().at("y").get<float>();}
    bool addCopy(){
        if(!byCount() || count>=128 || (kind==4 && (count+1)*(source.size()-1)>128))return false;
        ++count;
        if(kind==1)gridRows=std::max(1,(count+columns)/columns);
        return true;
    }
    void remember(){
        lastStep()={{"step",{step[0],step[1]}},{"scale",scaleBy},{"scale_y",independentHeight?heightScale:scaleBy},
                    {"rotate",rotation},{"opacity",opacity},{"hue",hue}};
    }
    void useStep(const Json& value){
        kind=source.size()==2?5:0;
        spacing=0;count=1;scatter=0;gapMode=false;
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
        const auto start=index?bends[index-1]:ImVec2{sourceX(),sourceY()};
        const auto end=index<int(bends.size())?bends[index]:endPoint();
        bends.insert(bends.begin()+index,ImVec2{(start.x+end.x)*.5f,(start.y+end.y)*.5f});
        currentBend=index;
    }
    Json params(bool replaceGroup=false) const {
        static constexpr const char* names[]={"line","grid","radial","path","blend","repeat"};
        Json p={{"mode",names[kind]},{"count",count},{"step",{step[0],step[1]}},{"columns",columns},
                {"center",{center[0],center[1]}},{"sweep",sweep},{"scale",scaleBy},{"opacity",opacity},
                {"rotate",rotation},{"hue",hue},{"jitter",scatter},{"seed",seed},{"perceptual",perceptual},
                {"spacing",kind==3 || kind==4?spacing:0.f}};
        if(kind==1){
            p["rows"]=gridRows;
            if(std::abs(stagger)>1e-4f)p["stagger"]=stagger;
        }
        if((kind==2 || pathMode()) && orient)p["orient"]=true;
        if((kind<=1 || kind==5) && gapMode)p["gap_mode"]=true;
        if(independentHeight)p["scale_y"]=heightScale;
        if(kind==4 && morph)p["morph"]=true;
        if(replaceGroup && editGroupId>0)p["replace_group"]=true;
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
        editGroupId=result.value("edit_group_id",0);
        if(result.contains("document") && result.at("document").is_array() && result.at("document").size()==3){
            for(int i=0;i<3;++i)documentSize[i]=result.at("document").at(i).get<float>();
        }
        if(result.contains("increment"))increment=result.at("increment");
        kind=source.size()>1?4:0;
        vectorSources=kind==4 && result.value("vector_sources",false);
        const auto& a=source.front();
        const float x=a.at("x"),y=a.at("y");
        step[0]=a.at("width").get<float>()+16.f;
        step[1]=a.at("height").get<float>()+16.f;
        center[0]=x+step[0]*2;center[1]=y;
        bends.push_back({(x+(kind==4?source.back().at("x").get<float>():center[0]))*.5f,y-step[1]});
        if(result.contains("saved") && result.at("saved").is_object()){
            const auto& p=result.at("saved");
            const std::string type=p.at("mode");
            kind=type=="line"?0:type=="grid"?1:type=="radial"?2:type=="path"?3:type=="repeat"?5:4;
            count=p.at("count");columns=p.at("columns");seed=p.at("seed");
            gridRows=p.value("rows",std::max(1,(count+std::max(1,columns))/std::max(1,columns)));
            stagger=p.value("stagger",0.f);
            orient=p.value("orient",false);
            gapMode=p.value("gap_mode",false);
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
        focusRequested=true;
        dirty=true;
    }
    void contentBounds(float& x0,float& y0,float& x1,float& y1)const{
        x0=FLT_MAX;y0=FLT_MAX;x1=-FLT_MAX;y1=-FLT_MAX;
        for(const auto* group:{&source,&items})if(group->is_array())for(const auto& item:*group){
            const float x=item.at("x"),y=item.at("y");
            const float r=.5f*std::hypot(item.at("width").get<float>(),item.at("height").get<float>());
            x0=std::min(x0,x-r);x1=std::max(x1,x+r);y0=std::min(y0,y-r);y1=std::max(y1,y+r);
        }
        if(kind==2){
            const float r=std::hypot(sourceX()-center[0],sourceY()-center[1]);
            x0=std::min(x0,center[0]-r);x1=std::max(x1,center[0]+r);
            y0=std::min(y0,center[1]-r);y1=std::max(y1,center[1]+r);
        }
        if(pathMode()){
            const auto inc=[&](ImVec2 v){x0=std::min(x0,v.x);y0=std::min(y0,v.y);x1=std::max(x1,v.x);y1=std::max(y1,v.y);};
            for(auto v:bends)inc(v);
            inc(endPoint());
        }
        if(x0>x1){x0=0;y0=0;x1=std::max(100.f,documentSize[0]);y1=std::max(100.f,documentSize[1]);}
    }
    bool drawInspector(float scale,bool pending,bool foreground,std::string& error){
        bool changed=false;
        const float w=std::max(1.f,ImGui::GetContentRegionAvail().x);
        if(source.size()==2){
            if(kind==5 && MenuControls::button("切回混合",scale)){
                kind=4;scaleBy=heightScale=100;independentHeight=false;opacity=rotation=hue=scatter=0;changed=true;
            }
            if(kind==5)ImGui::SameLine();
            ImGui::BeginDisabled(!increment.is_object());
            if(MenuControls::button("提取两层增量",scale)){useStep(increment);changed=true;}
            ImGui::EndDisabled();
            if(kind==5){
                char line[128];
                std::snprintf(line,sizeof(line),"续排 · (%.0f, %.0f) → (%.0f, %.0f)",
                    source[0].at("x").get<double>(),source[0].at("y").get<double>(),
                    source[1].at("x").get<double>(),source[1].at("y").get<double>());
                MenuControls::detailLine(line,scale);
            }
        }
        if(kind==4){
            char heading[64];
            std::snprintf(heading,sizeof(heading),"混合 · %d 个源图层",int(source.size()));
            MenuControls::sectionHeading(heading,scale,false);
            changed|=MenuControls::check("感知色插值",perceptual);
            if(source.size()==2)changed|=MenuControls::check("路径脊线",useSpine);
            if(vectorSources)changed|=MenuControls::check("变形矢量路径",morph);
        }else if(kind!=5){
            MenuControls::sectionHeading("阵列模式",scale,false);
            const char* titles[]={"线性","网格","环形","沿路径"};
            if(MenuControls::segments("##arrangement-mode",titles,kind,scale)){
                if(kind==1){
                    columns=std::max(2,columns);
                    gridRows=std::max(2,gridRows);
                    count=std::clamp(columns*gridRows-1,1,128);
                }else if(kind==2){
                    if(std::hypot(center[0]-sourceX(),center[1]-sourceY())<1.f){
                        center[0]=sourceX()+std::max(80.f,sourceW()*2.f);
                        center[1]=sourceY();
                    }
                    orient=true;
                }
                focusRequested=true;
                changed=true;
            }
            // Quick 1-click presets for common designer layouts
            MenuControls::sectionHeading("快捷预设",scale);
            const auto quickGrid=[&](const char* label,int c,int r){
                if(MenuControls::button(label,scale)){
                    kind=1;columns=c;gridRows=r;count=std::clamp(c*r-1,1,128);
                    stagger=0.f;rotation=0.f;scaleBy=heightScale=100.f;independentHeight=false;
                    focusRequested=true;changed=true;
                }
            };
            const auto quickRadial=[&](const char* label,int total){
                if(MenuControls::button(label,scale)){
                    kind=2;count=std::clamp(total-1,1,128);sweep=360.f;orient=true;rotation=0.f;
                    if(std::hypot(center[0]-sourceX(),center[1]-sourceY())<1.f){
                        center[0]=sourceX()+std::max(80.f,sourceW()*2.f);center[1]=sourceY();
                    }
                    focusRequested=true;changed=true;
                }
            };
            quickGrid("2×2",2,2);ImGui::SameLine();quickGrid("3×3",3,3);ImGui::SameLine();quickGrid("4×2",4,2);
            quickRadial("环6",6);ImGui::SameLine();quickRadial("环8",8);ImGui::SameLine();quickRadial("环12",12);
        }

        const auto& io=ImGui::GetIO();
        if(byCount() && foreground && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
           !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
           io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper && ImGui::IsKeyPressed(ImGuiKey_D,false) && count<128){
            changed|=addCopy();
        }

        MenuControls::sectionHeading("排布参数",scale);
        if(kind==3 || kind==4){
            double sp=spacing;
            MenuControls::fieldLabel("间距",ImGui::CalcTextSize("间距").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-spacing",sp,std::max(1.f,ImGui::GetContentRegionAvail().x),1,0,300000,"%.1f px")){
                spacing=float(sp);changed=true;
            }
        }
        if(kind==1){
            MenuControls::propertyPair("##arr-grid-rc",scale,true,[&]{
                double c=columns;
                MenuControls::fieldLabel("列",ImGui::CalcTextSize("列").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-cols",c,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,128,"%.0f")){
                    columns=int(std::lround(c));
                    count=std::clamp(columns*gridRows-1,1,128);
                    changed=true;
                }
            },[&]{
                double r=gridRows;
                MenuControls::fieldLabel("行",ImGui::CalcTextSize("行").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-rows",r,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,128,"%.0f")){
                    gridRows=int(std::lround(r));
                    count=std::clamp(columns*gridRows-1,1,128);
                    changed=true;
                }
            });
            double cnt=count;
            MenuControls::fieldLabel("副本总数",ImGui::CalcTextSize("副本总数").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-grid-count",cnt,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,128,"%.0f")){
                count=int(std::lround(cnt));
                gridRows=std::max(1,(count+columns)/columns);
                changed=true;
            }
            double stag=stagger*100.0;
            MenuControls::fieldLabel("奇数行错位",ImGui::CalcTextSize("奇数行错位").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-stagger",stag,std::max(1.f,ImGui::GetContentRegionAvail().x),5,-200,200,"%.0f%%")){
                stagger=float(stag/100.0);changed=true;
            }
        }else{
            ImGui::BeginDisabled(!byCount());
            double cnt=count;
            const char* label=kind==4?"过渡层数":"副本数量";
            MenuControls::fieldLabel(label,ImGui::CalcTextSize(label).x+menuControlPadding*scale);
            if(MenuControls::number("##arr-count",cnt,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,128,"%.0f")){
                count=int(std::lround(cnt));changed=true;
            }
            ImGui::EndDisabled();
        }

        if(kind<=1 || kind==5){
            const char* stepModes[]={"边缘间距","中心步长"};
            int sm=gapMode?0:1;
            if(MenuControls::segments("##arr-gap-mode",stepModes,sm,scale)){
                gapMode=(sm==0);
                if(gapMode && kind==0 && std::abs(step[1])<1e-3f){
                    // Keep horizontal linear array horizontal when toggling gap mode
                }
                changed=true;
            }
            const float sw=sourceW(),sh=sourceH();
            MenuControls::propertyPair("##arr-step-xy",scale,true,[&]{
                double vx=gapMode?(step[0]>=0?step[0]-sw:step[0]+sw):step[0];
                MenuControls::fieldLabel("X",ImGui::CalcTextSize("X").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-step-x",vx,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                    step[0]=gapMode?float(vx>=0?vx+sw:vx-sw):float(vx);changed=true;
                }
            },[&]{
                double vy=gapMode?(kind==0 && std::abs(step[1])<1e-3f?0.0:(step[1]>=0?step[1]-sh:step[1]+sh)):step[1];
                MenuControls::fieldLabel("Y",ImGui::CalcTextSize("Y").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-step-y",vy,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                    if(gapMode && kind==0 && std::abs(vy)<1e-3)step[1]=0.f;
                    else step[1]=gapMode?float(vy>=0?vy+sh:vy-sh):float(vy);
                    changed=true;
                }
            });
        }

        if(kind==2 || kind==3){
            MenuControls::sectionHeading(kind==2?"旋转圆心与角度":"路径终点",scale);
            MenuControls::propertyPair("##arr-center-xy",scale,true,[&]{
                double cx=center[0];
                MenuControls::fieldLabel("X",ImGui::CalcTextSize("X").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-cx",cx,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                    center[0]=float(cx);changed=true;
                }
            },[&]{
                double cy=center[1];
                MenuControls::fieldLabel("Y",ImGui::CalcTextSize("Y").x+menuCompactGap*scale);
                if(MenuControls::number("##arr-cy",cy,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                    center[1]=float(cy);changed=true;
                }
            });
            if(kind==2){
                if(documentSize[0]>0 && documentSize[1]>0){
                    if(MenuControls::button("圆心置于画布中央",scale)){
                        center[0]=documentSize[0]*.5f;center[1]=documentSize[1]*.5f;
                        focusRequested=true;changed=true;
                    }
                }
                double swp=sweep;
                MenuControls::fieldLabel("分布角度",ImGui::CalcTextSize("分布角度").x+menuControlPadding*scale);
                if(MenuControls::number("##arr-sweep",swp,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-360,360,"%.1f°")){
                    sweep=float(swp);changed=true;
                }
                changed|=MenuControls::check("沿圆周自动旋转",orient);
            }
        }

        if(pathMode()){
            MenuControls::sectionHeading("路径转折点",scale);
            changed|=MenuControls::check("沿路径方向旋转",orient);
            MenuControls::propertyPair("##arr-bend-ops",scale,true,[&]{
                ImGui::BeginDisabled(bends.size()>=62);
                if(MenuControls::button("增加转折点",scale)){insertPoint();changed=true;}
                ImGui::EndDisabled();
            },[&]{
                ImGui::BeginDisabled(bends.empty());
                if(MenuControls::button("移除当前点",scale)){
                    bends.erase(bends.begin()+currentBend);
                    currentBend=std::max(0,std::min(currentBend,int(bends.size())-1));changed=true;
                }
                ImGui::EndDisabled();
            });
            if(!bends.empty()){
                double num=currentBend+1;
                MenuControls::fieldLabel("当前点",ImGui::CalcTextSize("当前点").x+menuControlPadding*scale);
                if(MenuControls::number("##arr-bend-idx",num,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,double(bends.size()),"%.0f"))
                    currentBend=int(std::lround(num))-1;
                auto& pt=bends[currentBend];
                MenuControls::propertyPair("##arr-bend-xy",scale,true,[&]{
                    double bx=pt.x;
                    MenuControls::fieldLabel("X",ImGui::CalcTextSize("X").x+menuCompactGap*scale);
                    if(MenuControls::number("##arr-bx",bx,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                        pt.x=float(bx);changed=true;
                    }
                },[&]{
                    double by=pt.y;
                    MenuControls::fieldLabel("Y",ImGui::CalcTextSize("Y").x+menuCompactGap*scale);
                    if(MenuControls::number("##arr-by",by,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-300000,300000,"%.1f px")){
                        pt.y=float(by);changed=true;
                    }
                });
            }
        }

        MenuControls::sectionHeading("递增变换",scale);
        if(MenuControls::check("宽高分别缩放",independentHeight)){heightScale=scaleBy;changed=true;}
        {
            double s=scaleBy;
            const char* lbl=independentHeight?"宽度缩放":"等比缩放";
            MenuControls::fieldLabel(lbl,ImGui::CalcTextSize(lbl).x+menuControlPadding*scale);
            if(MenuControls::number("##arr-scale-x",s,std::max(1.f,ImGui::GetContentRegionAvail().x),.5,1,1000,"%.1f%%")){
                scaleBy=float(s);changed=true;
            }
        }
        if(independentHeight){
            double sy=heightScale;
            MenuControls::fieldLabel("高度缩放",ImGui::CalcTextSize("高度缩放").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-scale-y",sy,std::max(1.f,ImGui::GetContentRegionAvail().x),.5,1,1000,"%.1f%%")){
                heightScale=float(sy);changed=true;
            }
        }
        MenuControls::propertyPair("##arr-rot-op",scale,true,[&]{
            double rot=rotation;
            MenuControls::fieldLabel("旋转",ImGui::CalcTextSize("旋转").x+menuCompactGap*scale);
            if(MenuControls::number("##arr-rot",rot,std::max(1.f,ImGui::GetContentRegionAvail().x),.5,-360,360,"%.1f°")){
                rotation=float(rot);changed=true;
            }
        },[&]{
            double op=opacity;
            MenuControls::fieldLabel("透明",ImGui::CalcTextSize("透明").x+menuCompactGap*scale);
            if(MenuControls::number("##arr-op",op,std::max(1.f,ImGui::GetContentRegionAvail().x),.5,-100,100,"%.1f%%")){
                opacity=float(op);changed=true;
            }
        });
        if(!source.empty() && (kind==5?source.back():source.front()).at("rgb").is_array()){
            double h=hue;
            MenuControls::fieldLabel("色相偏移",ImGui::CalcTextSize("色相偏移").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-hue",h,std::max(1.f,ImGui::GetContentRegionAvail().x),1,-360,360,"%.1f°")){
                hue=float(h);changed=true;
            }
        }
        {
            double sc=scatter;
            MenuControls::fieldLabel("位置扰动",ImGui::CalcTextSize("位置扰动").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-jitter",sc,std::max(1.f,ImGui::GetContentRegionAvail().x),1,0,10000,"%.1f px")){
                scatter=float(sc);changed=true;
            }
        }
        if(scatter>0.f){
            double sd=seed;
            MenuControls::fieldLabel("随机种子",ImGui::CalcTextSize("随机种子").x+menuControlPadding*scale);
            if(MenuControls::number("##arr-seed",sd,std::max(1.f,ImGui::GetContentRegionAvail().x),1,0,1000000,"%.0f")){
                seed=int(std::lround(sd));changed=true;
            }
        }
        if(kind==0 || kind==5){
            MenuControls::propertyPair("##arr-remember",scale,true,[&]{
                if(MenuControls::button("记住增量",scale))remember();
            },[&]{
                ImGui::BeginDisabled(!lastStep().is_object());
                if(MenuControls::button("套用增量",scale)){useStep(lastStep());changed=true;}
                ImGui::EndDisabled();
            });
        }
        (void)w;(void)pending;(void)error;
        return changed;
    }
};
