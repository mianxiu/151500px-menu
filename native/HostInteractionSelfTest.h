#pragma once

// Run the full native interaction fixture after the frame-driven smoke checks.
static void runHostInteractionSelfTest(ImGuiIO& io,HostFontAtlas& fontAtlas) {
    if (testedActions.size()!=labelTestActionCount+1 || testedActions.back()!="label.red")
        throw std::runtime_error("ImGui swatch click did not dispatch immediately");
    {
        const RECT left{-3840,0,0,2160},middle{0,0,3840,2160},right{3840,-16,7680,2144};
        POINT edge{},inside{};
        using Warp=PointerSeam::MenuWarp;
        if(!Warp::route(middle,right,{3972,608},edge,inside) || !Warp::same(inside,{3842,608}) ||
           !Warp::route(middle,left,{-81,608},edge,inside) || !Warp::same(inside,{-3,608}) ||
           !Warp::route(middle,{0,2160,3840,4320},{80,2200},edge,inside) || !Warp::same(inside,{80,2162}) ||
           Warp::route(middle,right,{3841,608},edge,inside) || Warp::route(middle,right,{3972,-5},edge,inside) ||
           Warp::route(left,right,{3972,608},edge,inside) || Warp::route(middle,middle,{800,608},edge,inside))
            throw std::runtime_error("Pinned menu warp outside a shared edge");
        const auto neighbor=[&](POINT p){return PtInRect(&middle,p)!=FALSE;};
        if(!PointerSeam::atJoin({-1,642},left,neighbor) ||
           !PointerSeam::atJoin({3840,664},right,neighbor) ||
           !PointerSeam::atJoin({30,0},middle,[](POINT p){return p.y==-1;}) ||
           !PointerSeam::atJoin({30,2159},middle,[](POINT p){return p.y==2160;}) ||
           PointerSeam::atJoin({3841,664},right,neighbor) ||
           PointerSeam::atJoin({3840,-8},right,neighbor) ||
           PointerSeam::atJoin({-1,642},{-3840,-16,7680,2160},neighbor) ||
           PointerSeam::atJoin({-3840,642},left,neighbor))
            throw std::runtime_error("Clipped monitor join mistaken for a stable pointer");
    }
    auto r=labelRows[1];finishHold({(r.left+r.right)/2,(r.top+r.bottom)/2});
    if (testedActions.size()!=labelTestActionCount+1) throw std::runtime_error("Swatch click repeated on CapsLock release");
    auto composed=GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP;
    procedure(window,WM_SHOWWINDOW,FALSE,0);
    if (!composed || !(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP) || !holdMode || pieReady)
        throw std::runtime_error("Hiding a pie must keep transparency and cancel hit testing");
    setHoldMode(false);
    if (!(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP) || hostSurface.opacity!=1.f)
        throw std::runtime_error("Regular menu must retain compositor and restore opacity");
    ShowWindow(window,SW_HIDE);
    finishPlatformFrame();
    for (int iteration=0;iteration<100;++iteration) {
        ImGui::NewFrame();drawMenu();ImGui::Render();finishPlatformFrame();
        if (ImGui::GetCurrentContext()->FrameCountPlatformEnded!=ImGui::GetFrameCount())
            throw std::runtime_error("Hidden frame skipped platform lifecycle");
    }
    setHoldMode(true);panelKind=2;allowed=true;
    auto numberFrame=[&](ImGuiKey key,bool down) {
        // Synthetic input frames need a fixed cadence, not the last
        // platform delta (which can include atlas rebuilds).
        io.DeltaTime=1.f/60.f;
        io.AddKeyEvent(key,down);
        ImGui::NewFrame();drawMenu();ImGui::Render();finishPlatformFrame();
    };
    {
        for(const auto& example:{std::pair{RECT{0,0,1920,1040},96u},std::pair{RECT{-1920,0,0,1040},192u}}){
            const auto work=example.first,fit=gradientWindowBounds(work,example.second);
            const auto minimum=gradientMinimum(example.second);
            if(fit.left<=work.left || fit.top<=work.top || fit.right>=work.right || fit.bottom>=work.bottom ||
               fit.right-fit.left<minimum.cx || fit.bottom-fit.top!=minimum.cy)
                throw std::runtime_error("The gradient window did not fit inside the monitor work area");
        }
        const auto minimum=gradientMinimum(192);
        const auto compactWork=gradientWindowBounds({-1000,0,0,minimum.cy-1},192);
        if(compactWork.left!=-1000 || compactWork.top!=0 || compactWork.right-compactWork.left!=minimum.cx ||
           compactWork.bottom-compactWork.top!=minimum.cy)
            throw std::runtime_error("A small work area squeezed the gradient below its usable minimum");
        GradientPanel panel;
        panel.open(Json::parse(R"({"phase":"editing","draft":{"fill":{"kind":"gradient","stops":[{"location":0,"rgb":[0,0,0]},{"location":4096,"rgb":[200,100,50]}],"opacity_stops":[{"location":0,"opacity":100},{"location":4096,"opacity":50}]}}})"));
        const auto& colors=panel.track(1);const auto& opacity=panel.track(0);
        for(int p=0;p<=GradientPanel::end;++p){
            const auto expected=GradientPanel::swatch(GradientPanel::sample(colors,1,p),0,
                std::lround(GradientPanel::sample(opacity,0,p).at("opacity").get<float>()*2.55f));
            if(GradientPanel::rampColor(colors,opacity,p)!=expected)
                throw std::runtime_error("Allocation-free gradient preview changed the sampled colors");
        }
        {
            auto ramp=colors,alpha=opacity;
            ramp[0]["location"]=128;ramp[1]["location"]=4000;
            ramp[1]["midpoint"]=82;alpha[1]["midpoint"]=23;
            auto hard=ramp[0];hard["location"]=2048;
            ramp.insert(ramp.begin()+1,hard);hard["rgb"]={192,10,200};
            ramp.insert(ramp.begin()+2,hard);
            std::array<ImU32,129> samples{};
            for(const std::string method:{"classic","perceptual","linear"})for(bool reverse:{false,true}){
                for(float span:{4096.f,897.5f}){
                    const float start=span==4096.f?0:1743.25f;
                    GradientPanel::sampleRamp(samples,ramp,alpha,method,start,span,reverse);
                    if(span==4096.f){
                        std::array<ImU32,129> offered{};
                        GradientPanel::offerRamp(offered,Json{{"stops",ramp},{"opacity_stops",alpha},
                            {"method",method},{"options",{{"reverse",reverse}}}});
                        if(offered!=samples)throw std::runtime_error("Gradient offer reversed differently from the editor");
                    }
                    for(int i=0;i<=128;++i){
                        const float pos=start+i*span/128;
                        if(samples[i]!=GradientPanel::rampColor(ramp,alpha,reverse?4096-pos:pos,method))
                            throw std::runtime_error("Gradient sweep changed an interpolated color or hard stop");
                    }
                }
            }
            LARGE_INTEGER frequency,begin,middle,finish;
            QueryPerformanceFrequency(&frequency);
            uint64_t referenceSum=0,sweptSum=0;
            QueryPerformanceCounter(&begin);
            for(int trial=0;trial<256;++trial)for(int i=0;i<=128;++i)
                referenceSum+=GradientPanel::rampColor(ramp,alpha,trial+i*28.f);
            QueryPerformanceCounter(&middle);
            for(int trial=0;trial<256;++trial){
                GradientPanel::sampleRamp(samples,ramp,alpha,"classic",float(trial),3584,false);
                for(auto color:samples)sweptSum+=color;
            }
            QueryPerformanceCounter(&finish);
            if(referenceSum!=sweptSum)throw std::runtime_error("Gradient sweep checksum mismatch");
            std::cout<<"Gradient ramp 256x129 reference/sweep us: "
                <<(middle.QuadPart-begin.QuadPart)*1000000/frequency.QuadPart<<"/"
                <<(finish.QuadPart-middle.QuadPart)*1000000/frequency.QuadPart<<"\n";
        }
        if(GradientPanel::rulerStep(4096,560,48)!=10 || GradientPanel::rulerStep(4096,220,48)!=25 ||
           GradientPanel::rulerStep(1024,560,48)!=5 || GradientPanel::angleAt({0,0},{5,-3},true)!=30 ||
           GradientPanel::angleAt({0,0},{5,-3},false)!=30.96 ||
           GradientPanel::editedAngle(-.011)!=-.01 || GradientPanel::editedAngle(15.0099945)!=15.01 ||
           std::signbit(GradientPanel::editedAngle(-.001)))
            throw std::runtime_error("Gradient ruler spacing or direction snapping was invalid");
        {
            GradientPanel sample;
            Json paint={{"kind","gradient"},{"options",{{"angle",73.82}}}};
            sample.draft={{"fill",paint},{"stroke",paint}};
            sample.paintChanged();
            if(sample.draft["fill"]!=paint)throw std::runtime_error("Changed precise fill angle");
            sample.wholeFillAngle=true;
            sample.paintChanged();
            if(sample.draft["fill"]["options"]["angle"]!=74 || sample.draft["stroke"]!=paint)
                throw std::runtime_error("PS 2022 whole fill angle or stroke preservation failed");
            sample.draft["fill"]["options"]["angle"]=-42.5;
            sample.paintChanged();
            if(sample.draft["fill"]["options"]["angle"]!=-43)throw std::runtime_error("Negative fill angle rounding failed");
        }
        enum {tracks,picker,opacityPicker,angle,viewport,type} part=tracks;
        ImVec2 from{},to{},opacityAt{};float radialX=0;
        std::vector<ImDrawVert> overviewVertices;
        auto frame=[&](bool focus=false){
            ImGui::NewFrame();const auto origin=ImGui::GetMainViewport()->Pos;
            ImGui::SetNextWindowPos(origin);ImGui::SetNextWindowSize({340*scale,220*scale});
            if(focus)ImGui::SetNextWindowFocus();
            ImGui::Begin("##test-gradient",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
            {
                MenuControls::PanelStyle style(scale);
                switch(part){
                    case tracks:panel.timeline(scale);break;
                    case picker:panel.colorPicker(menuPanelWidth*scale);break;
                    case opacityPicker:opacityAt=ImGui::GetCursorScreenPos();panel.opacityPicker(menuPanelWidth*scale);break;
                    case angle:panel.direction();break;
                    case viewport:{
                        const auto& vertices=ImGui::GetWindowDrawList()->VtxBuffer;
                        const int first=vertices.Size;
                        panel.overview();
                        overviewVertices.assign(vertices.begin()+first,vertices.end());
                        break;
                    }
                    case type:panel.types();radialX=1.5f*22.f*scale;break;
                }
                from=ImGui::GetItemRectMin();to=ImGui::GetItemRectMax();
            }
            ImGui::End();ImGui::Render();finishPlatformFrame();
        };
        frame(true);frame();
        const ImVec2 middle={(from.x+to.x)*.5f,from.y+(to.y-from.y)*.875f};
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        for(int lane:{0,1}){
            const auto original=panel.draft;
            const float y=from.y+(to.y-from.y)*(lane?.875f:.375f);
            const float width=to.x-from.x-2*menuGradientHandleSize*scale;
            panel.select(lane,0,false,false);
            io.AddMousePosEvent(middle.x,y);frame();
            io.AddMouseButtonEvent(0,true);frame();
            if(panel.gesture!=GradientPanel::dragMidpoint)throw std::runtime_error("Gradient midpoint hit missed");
            io.AddMousePosEvent(middle.x+width*.2f,y);frame();
            io.AddMouseButtonEvent(0,false);frame();
            if(std::abs(panel.track(lane)[1].value("midpoint",50)-70)>1 || panel.gesture!=GradientPanel::none)
                throw std::runtime_error("Gradient midpoint drag failed");
            panel.track(lane)[1].erase("midpoint");
            if(panel.draft!=original)throw std::runtime_error("Gradient midpoint changed adjacent stops");
            panel.selection={};panel.refreshBar=true;
        }
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(middle.x,middle.y);frame();
        io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
        const auto& inserted=panel.track(1).at(1);
        if(panel.track(1).size()!=3 || std::abs(inserted.at("location").get<int>()-2048)>1 || inserted.at("rgb")!=Json({100,50,25}))
            throw std::runtime_error("A single native timeline click did not insert the sampled color stop");
        const int insertedPosition=inserted.at("location");
        {
            const auto saved=panel.draft;
            const auto selection=panel.selection;
            for(const int lane:{0,1}){
                const float y=from.y+(to.y-from.y)*(lane?.875f:.375f);
                const float right=to.x-menuGradientHandleSize*scale;
                // No held frame between the press and release. A box over the
                // last stop must not create a stop at its starting point.
                panel.selection={};
                io.AddMousePosEvent(right-40*scale,y);frame();
                io.AddMouseButtonEvent(0,true);frame();
                if(panel.gesture!=GradientPanel::box)throw std::runtime_error("Gradient box start missed");
                io.AddMousePosEvent(right+2*scale,y);io.AddMouseButtonEvent(0,false);frame();
                if(panel.gesture!=GradientPanel::none || panel.draft!=saved ||
                   panel.selection[lane]!=GradientPanel::bit(int(panel.track(lane).size())-1) || panel.selection[1-lane])
                    throw std::runtime_error("Fast gradient box did not use release position");
            }
            panel.selection=selection;
        }
        panel.select(0,0,true,false);const auto prior=panel.paint();const int shift=panel.shift(prior,512);panel.moveBy(prior,shift);
        if(shift!=512 || panel.track(0).at(0).at("location")!=512 || panel.track(1).at(1).at("location")!=insertedPosition+512)
            throw std::runtime_error("Grouped gradient movement lost relative spacing");
        const auto moved=panel.draft;panel.zoom(2,.25f);
        if(panel.start!=512 || panel.span!=2048 || moved!=panel.draft)
            throw std::runtime_error("Timeline zoom changed Photoshop draft values");
        part=picker;panel.select(1,2,true,false);frame(true);frame();
        if(panel.picker.last!=PerceptualPickerState::color(panel.track(1).at(2).at("rgb")) || panel.draft!=moved)
            throw std::runtime_error("The shared gradient picker did not follow the clicked color stop");
        const RECT square=panel.picker.squareBounds;
        io.AddMousePosEvent(square.left+(square.right-square.left)*.75f,square.top+(square.bottom-square.top)*.25f);frame();
        io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
        if(panel.track(1)[1]["rgb"]==moved["fill"]["stops"][1]["rgb"] || panel.track(1)[1]["rgb"]!=panel.track(1)[2]["rgb"] ||
           panel.track(1)[0]!=moved["fill"]["stops"][0] || panel.track(0)!=moved["fill"]["opacity_stops"])
            throw std::runtime_error("The shared picker did not edit only selected gradient colors");
        const auto recolored=panel.draft;panel.selection[1]=0;frame();
        io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
        if(panel.draft!=recolored)throw std::runtime_error("Unselected gradient colors were editable");
        auto pressAt=[&](float x,float y){
            io.AddMousePosEvent(x,y);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
        };
        panel.paint()["options"]={{"style","linear"},{"angle",0}};part=type;frame(true);frame();
        // No move or hover frame between a warp and a complete click.
        POINT jump{LONG(from.x+radialX),LONG((from.y+to.y)*.5f)};
        if((io.ConfigFlags&ImGuiConfigFlags_ViewportsEnable) && !ScreenToClient(window,&jump))
            throw std::runtime_error("Gradient jump target unavailable");
        io.AddMousePosEvent(-1000,-1000);frame();
        const auto at=MAKELPARAM(jump.x,jump.y);
        procedure(window,WM_LBUTTONDOWN,MK_LBUTTON,at);
        procedure(window,WM_LBUTTONUP,0,at);
        frame();frame();
        if(panel.paint()["options"]["style"]!="radial" || io.MouseDown[0])
            throw std::runtime_error("First gradient click after cursor jump was lost");
        queueButtonPosition(window,WM_LBUTTONUP,MAKELPARAM(-5,-11));frame();
        POINT outside{-5,-11};
        if(io.ConfigFlags&ImGuiConfigFlags_ViewportsEnable)ClientToScreen(window,&outside);
        if(io.MousePos.x!=outside.x || io.MousePos.y!=outside.y)
            throw std::runtime_error("Captured pointer release lost signed coordinates");
        for(int i=0;i<5;++i){
            const char* styles[]={"linear","radial","angle","reflected","diamond"};
            const auto before=panel.paint();panel.dirty=false;
            pressAt(from.x+radialX*(i+.5f)/1.5f,(from.y+to.y)*.5f);
            auto expected=before;expected["options"]["style"]=styles[i];
            if(panel.paint()!=expected || (i>0 && !panel.dirty))
                throw std::runtime_error("Gradient type segment changed the wrong draft values");
        }
        for(auto& stop:panel.track(0))stop["midpoint"]=50;
        panel.select(0,0,false,false);
        if(!panel.editingOpacity() || panel.canSampleColor())throw std::runtime_error("Opacity selection did not switch the side panel");
        const auto beforeOpacity=panel.track(1),alphaBefore=panel.track(0);
        part=opacityPicker;frame();panel.dirty=false;
        for(int opacity:{0,25,100}){
            const auto color=GradientPanel::opacitySwatch(Json{{"opacity",opacity}});
            if((color & ~IM_COL32_A_MASK)!=IM_COL32(255,255,255,0) ||
               (color>>IM_COL32_A_SHIFT)!=(opacity*255+50)/100)
                throw std::runtime_error("Gradient opacity swatch did not preserve alpha");
        }
        // ImGui floors mouse events to screen pixels. At 350%, the
        // quarter of this 714 px picker lies between two pixels.
        const float opacityWidth=menuPanelWidth*scale;
        const ImVec2 quarter{opacityAt.x+opacityWidth*.25f,opacityAt.y+menuControlHeight*scale};
        const ImVec2 click{std::round(quarter.x),std::round(quarter.y)};
        const double expectedOpacity=100.*(click.x-opacityAt.x)/opacityWidth;
        pressAt(click.x,click.y);
        const auto delivered=io.MousePos;
        const double actualOpacity=panel.track(0)[0]["opacity"].get<double>();
        const bool clickMatched=delivered.x==click.x && delivered.y==click.y && std::abs(delivered.x-quarter.x)<=.5f;
        const bool untouched=panel.track(0)[1]==alphaBefore[1] && panel.track(1)==beforeOpacity;
        if(!clickMatched || !(std::abs(actualOpacity-expectedOpacity)<=.01) || !untouched || !panel.dirty)
            throw std::runtime_error("Opacity picker changed the wrong stops "+Json{{"scale",scale},
                {"quarter",quarter.x},{"sent",{click.x,click.y}},{"delivered",{delivered.x,delivered.y}},
                {"expected",expectedOpacity},{"actual",actualOpacity},{"untouched",untouched},{"dirty",panel.dirty}}.dump());
        panel.select(1,0,true,false);
        if(panel.editingOpacity() || !panel.canSampleColor() || panel.track(1)!=beforeOpacity)
            throw std::runtime_error("Color selection did not restore the RGB picker");
        part=angle;frame();
        pressAt((from.x+to.x)*.5f,from.y+(to.y-from.y)*.25f);
        if(panel.paint()["options"]["angle"]!=90)throw std::runtime_error("Gradient direction click failed to write the angle");
        panel.track(1)[0]["rgb"]={19,123,57};
        panel.track(1)[1]["rgb"]={216,31,92};
        panel.track(1)[2]["rgb"]={73,114,224};
        part=viewport;panel.start=0;panel.span=2048;const auto beforePan=panel.draft;frame();
        auto checkOverview=[&]{
            const float inset=menuGradientHandleSize*scale,width=to.x-from.x-2*inset;
            for(const auto& stop:panel.track(1)){
                const auto color=GradientPanel::swatch(stop,0);
                float left=FLT_MAX,right=-FLT_MAX;
                for(const auto& vertex:overviewVertices)if(vertex.col==color){
                    left=std::min(left,vertex.pos.x);right=std::max(right,vertex.pos.x);
                }
                const float expected=from.x+inset+stop.at("location").get<int>()*width/GradientPanel::end;
                if(left>right || std::abs((left+right)*.5f-expected)>.5f*scale)
                    throw std::runtime_error("Gradient overview markers did not show the full-range color stop positions");
            }
        };
        checkOverview();
        const ImVec2 overviewMin=from,overviewMax=to;
        panel.start=0;panel.span=GradientPanel::end;frame();checkOverview();
        pressAt((from.x+to.x)*.5f,(from.y+to.y)*.5f);
        if(from.x!=overviewMin.x || from.y!=overviewMin.y || to.x!=overviewMax.x || to.y!=overviewMax.y ||
           panel.start!=0 || panel.draft!=beforePan)
            throw std::runtime_error("The gradient overview changed layout or panned at 100%");
        const float trackLeft=from.x+menuGradientHandleSize*scale;
        const float trackWidth=to.x-from.x-2*menuGradientHandleSize*scale;
        const float trackY=(from.y+to.y)*.5f;
        io.AddMousePosEvent(trackLeft+.25f*trackWidth,trackY);frame();
        io.AddMouseWheelEvent(0,1);frame();
        if(std::abs(panel.span-GradientPanel::end/1.2f)>1 || std::abs(panel.start+panel.span*.25f-1024)>8 ||
           panel.draft!=beforePan)throw std::runtime_error("Overview wheel lost its cursor anchor");
        io.AddMouseWheelEvent(0,-1);frame();
        if(panel.start>.01f || std::abs(panel.span-GradientPanel::end)>.01f || panel.draft!=beforePan)
            throw std::runtime_error("Overview zoom out did not restore the full ramp");
        panel.start=0;panel.span=GradientPanel::end;
        auto dragGrip=[&](float initial,float final){
            io.AddMousePosEvent(trackLeft+initial*trackWidth,trackY);frame();
            io.AddMouseButtonEvent(0,true);frame();
            io.AddMousePosEvent(trackLeft+final*trackWidth,trackY);frame();
            io.AddMouseButtonEvent(0,false);frame();
        };
        dragGrip(0,.25f);dragGrip(1,.75f);
        if(std::abs(panel.start-1024)>8 || std::abs(panel.start+panel.span-3072)>8 || panel.draft!=beforePan)
            throw std::runtime_error("Both gradient overview grips must resize the visible range without editing the draft");
        panel.start=0;
        panel.span=2048;frame();
        pressAt(from.x+(to.x-from.x)*.8f,(from.y+to.y)*.5f);
        if(panel.start!=2048 || panel.draft!=beforePan)throw std::runtime_error("Timeline overview did not pan independently of the gradient");
        panel.zoom(2,.5f);frame();checkOverview();
        // A magnified overlay must stay in a gap, including after the next timeline frame.
        panel.overlay=true;
        panel.track(1).erase(panel.track(1).begin()+1);
        for(int lane:{0,1}){
            auto& nodes=panel.track(lane);
            nodes.front()["location"]=0;nodes.back()["location"]=GradientPanel::end;
            nodes.back()["midpoint"]=lane?25:65;
        }
        for(bool reverse:{false,true}){
            panel.paint()["options"]["reverse"]=reverse;
            const auto unchanged=panel.draft;
            panel.start=1024;panel.span=1024;frame();
            const float inset=(menuGradientHandleSize+menuPanelGap*2)*scale;
            const float left=from.x+inset,width=to.x-from.x-2*inset;
            for(float fraction:{.25f,.65f}){
                const float x=left+(reverse?1-fraction:fraction)*width;
                const bool found=std::any_of(overviewVertices.begin(),overviewVertices.end(),[&](const auto& v){
                    return std::abs(v.pos.x-x)<scale && (fraction<.5f?v.pos.y>trackY:v.pos.y<trackY);
                });
                if(!found)throw std::runtime_error("Gradient overview missing full-range midpoint");
            }
            io.AddMousePosEvent(left+width*.375f,trackY);frame();
            io.AddMouseButtonEvent(0,true);frame();
            io.AddMousePosEvent(left+width*.625f,trackY);frame();
            io.AddMouseButtonEvent(0,false);frame();
            part=tracks;frame();part=viewport;frame();
            if(std::abs(panel.start-2048)>24 || panel.span!=1024 || panel.draft!=unchanged)
                throw std::runtime_error("Gradient overview snapped after panning into an empty interval");
            const float anchor=panel.start+panel.span*.5f;
            io.AddMouseWheelEvent(0,1);frame();part=tracks;frame();part=viewport;frame();
            if(std::abs(panel.start+panel.span*.5f-anchor)>8 || std::abs(panel.span-1024/1.2f)>1 || panel.draft!=unchanged)
                throw std::runtime_error("Overview wheel snapped to a stop in an empty interval");
        }
        panel.overlay=false;panel.draft=beforePan;
        std::cout<<"Gradient overview color stops passed before and after pan and zoom\n";
        std::cout<<"Gradient type, direction and adaptive timeline passed\n";
        const auto oldSerial=gradientViewSerial;
        const auto oldRefresh=gradientRefreshAt;
        const bool oldWaiting=gradientPanel.viewWaiting,oldPassive=gradientPassiveView;
        gradientPanel.viewWaiting=false;
        startGradientTracking();
        if(!gradientPanel.viewWaiting || gradientViewSerial!=oldSerial+1 || !gradientRefreshAt || gradientPassiveView)
            throw std::runtime_error("Gradient navigation waited for the owner tick or lost the follow-up view");
        startGradientTracking();
        if(gradientViewSerial!=oldSerial+1)throw std::runtime_error("Duplicate gradient navigation dispatch");
        gradientViewSerial=oldSerial;gradientRefreshAt=oldRefresh;
        gradientPanel.viewWaiting=oldWaiting;gradientPassiveView=oldPassive;
        std::cout<<"Gradient immediate navigation and single in-flight view passed\n";
        std::cout<<"Native gradient shared color picker passed\n";
        std::cout<<"Native gradient click, group movement and zoom passed\n";
        io.AddMousePosEvent(-1000,-1000);
    }
    {
        RECT before{};GetWindowRect(window,&before);
        const auto minimum=gradientMinimum(UINT(std::lround(scale*96)));
        SetWindowPos(window,nullptr,0,0,minimum.cx,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        const auto previousFont=uiFontSize;
        gradientWindow=true;
        for(int cycle=0;cycle<3;++cycle){
            ShowWindow(window,SW_HIDE);
            if(hostSurface.opacity!=0.f)throw std::runtime_error("Hidden gradient retained opacity");
            SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
            if(hostSurface.opacity!=0.f)throw std::runtime_error("Gradient opened before presenting a verified frame");
        }
        gradientWindow=false;
        const auto gradient=Json::parse(R"({"kind":"gradient","method":"perceptual","stops":[{"location":0,"midpoint":30,"rgb":[24,60,92]},{"location":4096,"midpoint":50,"rgb":[255,255,255]}],"opacity_stops":[{"location":0,"midpoint":40,"opacity":90},{"location":4096,"midpoint":50,"opacity":100}],"options":{"style":"linear","angle":90,"scale":100,"smoothness":4096,"reverse":false,"dither":true,"align":true}})");
        {
            using Canvas=GradientCanvasPanel;
            for(const char* style:{"linear","radial","diamond","reflected","angle"})for(int channel:{0,1}){
                GradientPanel reset;
                reset.phase="preview";reset.pending=true;reset.channel=channel;
                reset.draft=Json{{"fill",gradient},{"stroke",gradient}};
                auto& opts=reset.paint()["options"];
                opts["style"]=style;opts["angle"]=127.5;opts["offset_x"]=13.2;opts["offset_y"]=-7;
                opts["scale"]=249.75;
                const Json original=reset.draft;
                reset.history={original};
                Canvas::RangeClick first{{100,200},100,1,channel,reset.overlayIndex,reset.paintRevision};
                if(first.matches(first.point,110,1,reset))throw std::runtime_error("Unreleased range click");
                first.released=true;
                if(!first.matches(first.point,110,1,reset) || first.matches(first.point,110,0,reset) ||
                   first.matches(first.point,101+GetDoubleClickTime(),1,reset) ||
                   first.matches({100.+GetSystemMetrics(SM_CXDOUBLECLK),200},110,1,reset))
                    throw std::runtime_error("Forwarded gradient double-click mismatch");
                reset.resetScale();
                if(std::strcmp(style,"angle")==0){
                    if(reset.dirty || reset.draft!=original)throw std::runtime_error("Changed angular scale");
                    continue;
                }
                Json expected=original;expected[channel?"stroke":"fill"]["options"]["scale"]=100;
                if(first.matches(first.point,115,1,reset) || reset.draft!=expected ||
                   !reset.released || reset.history.size()!=2 || reset.canResetScale())
                    throw std::runtime_error("Gradient scale reset changed other fields or lost pending update");
                reset.resetScale();
                reset.undoDraft(-1);
                if(reset.draft!=original || reset.history.size()!=2)throw std::runtime_error("Gradient scale undo failed");
                reset.terminal=true;reset.resetScale();
                if(reset.draft!=original)throw std::runtime_error("Reset a closed gradient");
            }
            GradientPanel slots;
            slots.phase="preview";slots.multiEdit=true;
            slots.overlays=slots.overlayDrafts=Json::array({gradient,nullptr,gradient});
            slots.overlayOrder={0,1,2};
            slots.baseDraft=slots.draft=Json{{"fill",gradient}};
            slots.draft["fill"]["options"]["angle"]=37.5;
            slots.pending=true;
            if(slots.selectNextOverlay())throw std::runtime_error("Unacknowledged overlay switched");
            slots.pending=false;
            if(!slots.selectNextOverlay() || slots.overlayIndex!=2 || slots.draft!=slots.baseDraft)
                throw std::runtime_error("Could not skip a disabled overlay");
            slots.draft["fill"]["options"]["angle"]=84;
            if(!slots.selectNextOverlay() || slots.overlayIndex!=0 || slots.draft["fill"]["options"]["angle"]!=37.5 ||
               slots.overlayDrafts[2]["options"]["angle"]!=84 || slots.baseDraft["fill"]!=gradient)
                throw std::runtime_error("Overlay draft lost across switches");
            if(slots.moveOverlay(1))throw std::runtime_error("Reordered an unsupported stack");
            slots.overlays[1]=slots.overlayDrafts[1]=gradient;
            slots.canReorder=true;
            if(slots.moveOverlay(-1) || !slots.moveOverlay(1) || slots.overlayPosition()!=1 ||
               slots.overlayIndex!=0 || !slots.dirty || !slots.released || slots.selectNextOverlay())
                throw std::runtime_error("Overlay move changed identity or lost pending update");
            slots.dirty=slots.released=false;
            if(!slots.selectNextOverlay() || slots.overlayIndex!=2 || slots.draft["fill"]["options"]["angle"]!=84 ||
               slots.moveOverlay(1) || !slots.selectNextOverlay() || slots.overlayIndex!=1)
                throw std::runtime_error("Overlay selection ignored display order");
            GradientPanel stack;
            stack.phase="editing";stack.multiEdit=stack.canReorder=true;
            stack.overlays=stack.overlayDrafts=Json::array({gradient});
            stack.overlayOrder={0};stack.baseDraft=stack.draft=Json{{"fill",gradient}};
            stack.overlayStack=Json::array({Json{{"source",0},{"enabled",true},{"opacity",84},{"mode","normal"}}});
            if(stack.canClearOverlays())throw std::runtime_error("Legacy overlay clear enabled");
            stack.allowClear=true;
            if(!stack.canClearOverlays())throw std::runtime_error("Missing overlay clear");
            stack.creatingOverlay=true;
            if(stack.canClearOverlays())throw std::runtime_error("Cannot clear new draft");
            stack.creatingOverlay=false;
            stack.draft["fill"]["options"]["angle"]=17;
            if(stack.resizeOverlay(false) || !stack.resizeOverlay(true) || stack.overlayPosition()!=1 ||
               stack.orderedStack()[1]["gradient"]["options"]["angle"]!=17 || stack.resizeOverlay(false))
                throw std::runtime_error("Gradient duplicate or pending guard failed");
            stack.dirty=stack.released=false;
            stack.draft["fill"]["options"]["angle"]=58;
            stack.overlayStack[1]["enabled"]=false;
            if(!stack.moveOverlay(-1) || stack.orderedStack()[0]["enabled"]!=false ||
               stack.orderedStack()[1]["gradient"]["options"]["angle"]!=17)
                throw std::runtime_error("Duplicated overlay shared edits with its source");
            stack.dirty=stack.released=false;
            if(!stack.resizeOverlay(false) || stack.orderedStack().size()!=1 ||
               stack.draft["fill"]["options"]["angle"]!=17 || stack.overlayIndex!=0)
                throw std::runtime_error("Removing an overlay lost its neighbour");
            stack.dirty=stack.released=false;
            stack.overlayNames=Json::array({"Original"});
            if(!stack.setOverlayName(0,"  Light  ") || stack.overlayName(0)!="Light")
                throw std::runtime_error("Overlay name was not applied");
            stack.dirty=stack.released=false;
            if(!stack.resizeOverlay(true))throw std::runtime_error("Named overlay copy failed");
            stack.dirty=stack.released=false;
            if(!stack.setOverlayName(1,"Shade") || stack.overlayName(0)!="Light")
                throw std::runtime_error("Overlay names not independent");
            stack.dirty=stack.released=false;
            if(!stack.dropOverlay(1,0) || stack.orderedStack()[0]["name"]!="Shade" || stack.overlayPosition()!=0)
                throw std::runtime_error("Overlay drag lost selection or name");
            stack.pending=true;stack.phase="preview";
            stack.draft["fill"]["options"]["angle"]=37;
            const int firstStyle=stack.overlayIndex,secondStyle=stack.overlayOrder[1];
            if(!stack.selectStyle(secondStyle) || !stack.dirty || !stack.released || !stack.pending ||
               stack.orderedStack()[0]["gradient"]["options"]["angle"]!=37 || stack.moveOverlay(-1))
                throw std::runtime_error("Switch during preview lost the previous drag or enabled reordering");
            stack.dirty=stack.released=false;
            if(!stack.selectStyle(firstStyle) || stack.dirty || !stack.pending || stack.draft["fill"]["options"]["angle"]!=37)
                throw std::runtime_error("Rapid return lost the selected gradient");
            stack.comparing=true;
            if(stack.selectStyle(secondStyle))throw std::runtime_error("Switched overlays during comparison");
            Canvas::View orientation;
            orientation.m={.5,0,0,.5,-30,19};
            if(orientation.rotated())throw std::runtime_error("Zoom or pan treated as rotation");
            orientation.m={0,-1,1,0,0,0};
            if(!orientation.rotated())throw std::runtime_error("Quarter turn lost in gradient view");
            orientation.m={-1,0,0,-1,0,0};
            if(!orientation.rotated())throw std::runtime_error("Half turn lost in gradient view");
            Canvas::View geometryView;
            geometryView.document={320,160};
            auto geometryPaint=gradient;
            geometryPaint["options"].update(Json{{"offset_x",7},{"offset_y",-9}});
            Canvas::Axis initialAxis;
            if(!initialAxis.read(geometryView,geometryPaint,false,0))
                throw std::runtime_error("Linear gradient geometry was unavailable");
            for(bool movingEnd:{false,true}){
                const auto fixed=initialAxis.at(movingEnd?0.:1.);
                const auto moving=initialAxis.at(movingEnd?1.:0.)+Canvas::Point{37,-15};
                Canvas::Axis::LinearPlacement geometry;
                if(initialAxis.pinOppositeEndpoint(fixed,movingEnd,geometry) ||
                   !initialAxis.pinOppositeEndpoint(moving,movingEnd,geometry))
                    throw std::runtime_error("Linear gradient accepted a collapsed axis");
                geometryPaint["options"].update(Json{{"offset_x",geometry.offset.x},{"offset_y",geometry.offset.y},
                    {"angle",geometry.angle},{"scale",geometry.scale}});
                Canvas::Axis updatedAxis;
                if(!updatedAxis.read(geometryView,geometryPaint,false,0) ||
                   (updatedAxis.at(movingEnd?0.:1.)-fixed).length()>1e-8 ||
                   (updatedAxis.at(movingEnd?1.:0.)-moving).length()>1e-8)
                    throw std::runtime_error("Dragging a gradient endpoint moved the opposite endpoint");
            }
            const std::vector<perceptual::Color> tones{{.5,.06,45},{.55,.08,55}};
            for(int axis=0;axis<3;++axis){
                const double request=axis==2?30.:.02;
                if(std::abs(perceptual::sharedToneShift(tones,axis,request)-request)>1e-6)
                    throw std::runtime_error("In-gamut batch tone did not retain a shared shift");
            }
            const double limited=perceptual::sharedToneShift(tones,0,1.);
            if(limited<=0 || limited>=.45)
                throw std::runtime_error("Batch tone shared lightness was not constrained by all stops");
            const auto fitted=perceptual::fitRamp({{0,0,0},{64,64,64},{192,192,192},{64,64,64},{0,0,0}},"classic");
            if(fitted.size()<3 || fitted.size()>8 || fitted.front()!=0 || fitted.back()!=4 ||
               std::find(fitted.begin(),fitted.end(),2)==fitted.end() ||
               perceptual::fitRamp({{0,0,0},{127.5,127.5,127.5},{255,255,255}},"classic")!=std::vector<size_t>{0,2})
                throw std::runtime_error("Canvas gradient fit missed a sampled turn or added redundant linear stops");
            GradientPanel range;
            range.resizeOverview(GradientPanel::viewportLeft,1024);
            range.resizeOverview(GradientPanel::viewportRight,3072);
            if(range.start!=1024 || range.span!=2048)
                throw std::runtime_error("Gradient overview grips moved the opposite edge");
            for(float point:{100.f,1024.f,2000.f,3072.f,3800.f}){
                range.beginOverview(point,point==1024?GradientPanel::viewportLeft:GradientPanel::viewportRight,ImGuiMouseButton_Right);
                range.dragOverview(point);
                if(range.start!=1024)throw std::runtime_error("Right click jumped to the pointer");
                range.dragOverview(point+150.5f);
                if(range.start!=1174.5f || range.span!=2048)throw std::runtime_error("Right drag resized the overview");
                range.dragOverview(point-5000);
                if(range.start!=0)throw std::runtime_error("Overview panned past the left boundary");
                range.dragOverview(point+5000);
                if(range.start!=2048)throw std::runtime_error("Overview panned past the right boundary");
                range.dragOverview(point);
            }
            range.beginOverview(1024,GradientPanel::viewportLeft,ImGuiMouseButton_Left);
            range.dragOverview(1100);
            if(range.start!=1100 || range.span!=1972)throw std::runtime_error("Left grip lost resize after right drag");
            range.resizeOverview(GradientPanel::viewportLeft,4000);
            if(range.start+range.span!=3072 || range.span!=GradientPanel::minSpan)
                throw std::runtime_error("Gradient overview allowed its grips to cross");
            constexpr uint32_t gray=0x8a8a8a,blue=0x8aa3c1;
            std::array<uint32_t,30> bands{};
            std::fill_n(bands.begin()+3,9,gray);
            auto band=GradientLayerTint::selected(bands.data(),10,3,5,gray,blue);
            if(band.top!=1 || band.bottom!=4 || band.color!=gray)
                throw std::runtime_error("Native layer selection band did not match");
            std::fill_n(bands.begin()+15,9,blue);
            if(GradientLayerTint::selected(bands.data(),10,3,5,gray,blue).bottom)
                throw std::runtime_error("Ambiguous native layer selection bands were accepted");
            std::vector<GradientLayerTint::Band> sources;
            const auto span=GradientLayerTint::selected(bands.data(),10,3,5,gray,blue,2,&sources);
            if(sources.size()!=2 || sources.front().bottom!=4 || sources.back().top!=5)
                throw std::runtime_error("Cut markers must exclude gaps between selected layers");
            if(span.top!=1 || span.bottom!=8 || GradientLayerTint::selected(bands.data(),10,3,5,gray,blue,3).bottom)
                throw std::runtime_error("Move buttons require both outer edges of the complete selection");
            GradientLayerTint tint;
            tint.paintedAt=1000;tint.paintedPanel={50,60,250,500};
            if(!tint.retainsRow(tint.paintedPanel,1160) || tint.retainsRow(tint.paintedPanel,1240) ||
               tint.retainsRow(RECT{50,61,250,501},1080))
                throw std::runtime_error("Gradient row did not distinguish repaint, panel movement, and timeout");
            const RECT clip{780,190,2692,2030};
            const RECT work{0,0,3840,2160};
            const auto frame=GradientPanel::dockBounds(clip,192,work);
            const auto timeline=GradientPanel::dockTimeline(frame,192),picker=GradientPanel::dockPicker(frame,192);
            if(frame.top<clip.top || timeline.right-timeline.left!=MulDiv(GradientPanel::maxWidth,192,96) ||
               clip.bottom-timeline.bottom!=MulDiv(int(menuPanelGap),192,96) ||
               picker.left<=timeline.right || picker.bottom!=timeline.bottom ||
               timeline.right-timeline.left>MulDiv(GradientPanel::maxWidth,192,96))
                throw std::runtime_error("Gradient dock did not align to the bottom and right of the viewport");
            for(UINT dpi:{96u,144u,192u})for(LONG width:{500L,1000L,4000L}){
                const auto fit=GradientPanel::dockBounds({-600,0,width-600,1200},dpi,work);
                const auto track=GradientPanel::dockTimeline(fit,dpi),side=GradientPanel::dockPicker(fit,dpi);
                if(track.right-track.left<MulDiv(GradientPanel::minWidth,dpi,96) ||
                   track.right-track.left>MulDiv(GradientPanel::maxWidth,dpi,96) ||
                   side.left-track.right!=MulDiv(int(menuPanelGap),dpi,96) || side.bottom!=track.bottom)
                    throw std::runtime_error("Gradient dock lost its width limits or bottom alignment");
            }
            for(LONG bottom:{120L,2350L}){
                const auto dock=GradientPanel::dockBounds({3100,bottom-900,4050,bottom},192,work);
                if(dock.right>work.right || dock.top<work.top || dock.bottom>work.bottom)
                    throw std::runtime_error("Gradient dock escaped the visible work area");
            }
            if(!GradientNavigation::editorClass(L"PhotoshopMenuImGui") ||
               !GradientNavigation::editorClass(L"PhotoshopGradientImGui") ||
               !GradientNavigation::editorClass(L"PhotoshopGradientHandles") || GradientNavigation::editorClass(L"OtherApp"))
                throw std::runtime_error("IME handoff missed an owned gradient editor class");
            {
                GradientNavigation::FocusRecovery recovery;
                recovery.observe(reinterpret_cast<HWND>(1),reinterpret_cast<HWND>(2));
                if(!recovery.due(1000) || recovery.due(1119) || !recovery.due(1120) ||
                   !recovery.request(1120) || recovery.request(1359) || !recovery.request(1360) ||
                   !recovery.request(1600) || recovery.request(2000))
                    throw std::runtime_error("Gradient focus recovery was not rate limited or retried");
                recovery.observe(reinterpret_cast<HWND>(1),reinterpret_cast<HWND>(3));
                if(!recovery.request(2000))throw std::runtime_error("Gradient focus drift did not start a fresh handoff");
            }
            {
                HWND dock=CreateWindowExW(gradientExStyle,L"STATIC",L"",gradientStyle,
                    0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                if(!dock || !(GetWindowLongPtrW(dock,GWL_EXSTYLE)&WS_EX_NOACTIVATE))
                    throw std::runtime_error("Gradient dock can take shortcut focus on click");
                ShowWindow(dock,SW_SHOWNOACTIVATE);
                if(GetForegroundWindow()==dock)throw std::runtime_error("Gradient dock took focus on open");
                {
                    using namespace GradientNavigation;
                    int previous=0,target=0;
                    for(int angle=-180;angle<=180;++angle){
                        const auto from=angle==0?1:0;
                        if(!anglePair(angles(from,angle),previous,target) || previous!=from || target!=angle ||
                           angles(angle,angle) || angles(181,angle) || angles(angle,-181))
                            throw std::runtime_error("Invalid live rotation field range");
                    }
                    if(anglePair(0,previous,target) || anglePair(angles(0,45)|(1u<<20),previous,target) ||
                       rotationLabel(L"Angle:") || !rotationLabel(L"Rotation Angle:") || !rotationLabel(L"旋转角度："))
                        throw std::runtime_error("Ambiguous live rotation field accepted");
                    POINT point{};
                    bool end=false;
                    PostMessageW(dock,rotationMove,7,MAKELPARAM(3,4));
                    PostMessageW(dock,rotationMove,7,MAKELPARAM(-8,9));
                    GradientRotationField::latestPoint(dock,7,point,end);
                    if(end || point.x!=-8 || point.y!=9)
                        throw std::runtime_error("Rotation kept an intermediate point");
                    PostMessageW(dock,rotationMove,7,MAKELPARAM(12,14));
                    PostMessageW(dock,rotationEnd,7,MAKELPARAM(15,-17));
                    PostMessageW(dock,rotationMove,8,MAKELPARAM(22,24));
                    GradientRotationField::latestPoint(dock,7,point,end);
                    if(!end || point.x!=15 || point.y!=-17)
                        throw std::runtime_error("Rotation lost its release point");
                    end=false;
                    GradientRotationField::latestPoint(dock,7,point,end);
                    if(end || point.x!=15 || point.y!=-17)
                        throw std::runtime_error("Rotation crossed gesture identity");
                    PostMessageW(dock,rotationStart,8,MAKELPARAM(25,26));
                    PostMessageW(dock,rotationEnd,8,MAKELPARAM(30,31));
                    GradientRotationField::latestPoint(dock,8,point,end);
                    MSG next{};
                    if(end || point.x!=22 || point.y!=24 ||
                       !PeekMessageW(&next,dock,rotationStart,rotationEnd,PM_REMOVE) || next.message!=rotationStart ||
                       !PeekMessageW(&next,dock,rotationStart,rotationEnd,PM_REMOVE) || next.message!=rotationEnd)
                        throw std::runtime_error("Rotation merged separate clicks while R was held");
                }
                DestroyWindow(dock);
            }
            {
                WNDCLASSW canvasClass{};canvasClass.lpfnWndProc=DefWindowProcW;
                canvasClass.hInstance=GetModuleHandleW(nullptr);canvasClass.lpszClassName=L"PSViewC";
                RegisterClassW(&canvasClass);
                HWND workspace=CreateWindowW(L"STATIC",L"Gradient modal repaint test",WS_POPUP|WS_VISIBLE,
                    -3000,-3000,220,180,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                HWND canvas=CreateWindowW(L"PSViewC",L"",WS_CHILD|WS_VISIBLE,0,0,200,160,workspace,nullptr,GetModuleHandleW(nullptr),nullptr);
                HWND image=CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,0,0,200,160,canvas,nullptr,GetModuleHandleW(nullptr),nullptr);
                Canvas::View stable;
                RECT reported{};GetWindowRect(canvas,&reported);
                OffsetRect(&reported,2,-2);
                const Json reportedView={{"matrix",{1,0,0,1,0,0}},{"document",{200,160}},{"layer",nullptr},
                    {"viewport",{reported.left,reported.top,reported.right,reported.bottom}}};
                if(!workspace || !canvas || !image || !stable.bind(reportedView,workspace) || !stable.current())
                    throw std::runtime_error("Modal repaint fixture or mixed-DPI tolerance unavailable");
                EnableWindow(canvas,FALSE);EnableWindow(workspace,FALSE);
                GradientOwner owner;owner.hwnd=workspace;
                owner.pid=GetCurrentProcessId();
                if(owner.returningToWorkspace(workspace))throw std::runtime_error("Initial view blocked first drag");
                owner.hidden=true;
                if(!owner.returningToWorkspace(workspace))throw std::runtime_error("Hidden view lost focus refresh");
                owner.hidden=false;
                owner.previousForeground=workspace;
                if(owner.returningToWorkspace(image))throw std::runtime_error("Child window counted as focus return");
                if(!stable.current() || !owner.usable())throw std::runtime_error("Modal repaint invalidated unchanged gradient geometry");
                SetWindowPos(image,nullptr,1,0,200,160,SWP_NOZORDER|SWP_NOACTIVATE);
                if(stable.current())throw std::runtime_error("Moved canvas image retained a stale gradient projection");
                DestroyWindow(workspace);
            }
            Canvas::View view;
            view.dpi=2;view.surface={4620,174,6564,2046};view.document={600,400};
            view.m={2,0,0,2,-675,-739};
            if((view.toScreen({0,0})-Canvas::Point{5295,913}).length()>.001 ||
                (view.toScreen({600,400})-Canvas::Point{5895,1313}).length()>.001)
                throw std::runtime_error("Gradient canvas did not match calibrated Photoshop pixels");
            view.m={.77884615384615,0,0,.77884615384615,-32.5769230769231,-64.9615384615385};
            const auto beforeScroll=view.toScreen({283.5,283.5});
            view.m[5]=146.884615384615;
            const auto afterScroll=view.toScreen({283.5,283.5});
            if(std::abs(afterScroll.x-beforeScroll.x)>.001 || std::abs(afterScroll.y-beforeScroll.y+544)>.001)
                throw std::runtime_error("Gradient canvas did not follow the reported Photoshop scroll");
            Canvas reprojection;reprojection.updateView(view);
            reprojection.lastPaintRevision=1;
            view.m[0]*=.5;view.m[3]*=.5;
            reprojection.updateView(view);
            if(reprojection.lastPaintRevision!=0 ||
                std::abs((view.toScreen({100,0})-view.toScreen({0,0})).length()-400/.77884615384615)>.001)
                throw std::runtime_error("Gradient strip length stayed in screen pixels after zoom");
            view.m={0,1,-1,0,185,240};view.surface={-1920,-100,0,1000};view.dpi=1.5;
            const Canvas::Point original{78,249};
            if((view.fromScreen(view.toScreen(original))-original).length()>.001)
                throw std::runtime_error("Gradient canvas affine round trip lost rotation, DPI or screen origin");
            Canvas::Axis axis;auto paint=gradient;
            paint["options"].update(Json{{"angle",45},{"offset_x",25},{"offset_y",-25}});
            if(!axis.read(view,paint,false,0) || (axis.center-Canvas::Point{450,100}).length()>.001 ||
                std::abs(axis.length-500/std::sqrt(2.))>.001)
                throw std::runtime_error("Gradient center or linear axis differs from Photoshop calibration");
            paint["options"]["style"]="radial";
            if(!axis.read(view,paint,false,0) || axis.length!=300)
                throw std::runtime_error("Gradient radius does not follow the longest side");
            {
                const auto previous=PaintHistory::path;
                const auto file=std::filesystem::temp_directory_path()/
                    (L"151500px-paint-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".json");
                PaintHistory::path=file;
                auto solid=Json{{"kind","solid"},{"enabled",true},{"rgb",Json::array({12,34,56})}};
                if(!PaintHistory::save(solid,false) || !PaintHistory::save(solid,false) || !PaintHistory::save(solid,true))
                    throw std::runtime_error("Solid paint history could not persist");
                // A reader may overlap a user's next preset save.
                HANDLE reader=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                    nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(reader==INVALID_HANDLE_VALUE)throw std::runtime_error("Could not open preset for reading");
                std::thread closeReader([reader]{Sleep(12);CloseHandle(reader);});
                bool savedWhileReading=PaintHistory::save(paint,true);
                closeReader.join();
                if(!savedWhileReading)throw std::runtime_error("Could not save after preset reader closed");
                for(const char* style:{"linear","radial","angle","reflected","diamond"}){
                    auto stored=paint;stored["options"]["style"]=style;
                    if(!PaintHistory::save(stored,true))throw std::runtime_error("Gradient history could not persist");
                }
                Json loaded;
                if(!PaintHistory::load(loaded) || loaded["solid-recent"].size()!=1 || loaded["gradient-saved"].size()!=5 ||
                   !PaintHistory::compatible(loaded["gradient-saved"][0],paint) || !PaintHistory::save(solid,true,true) ||
                   !PaintHistory::load(loaded) || !loaded["solid-saved"].empty())
                    throw std::runtime_error("Paint history reopen, deduplication or removal failed");
                Json compact=PaintHistory::portable(paint);compact.erase("options");compact.erase("opacity_stops");
                for(auto& stop:compact["stops"])stop.erase("midpoint");
                const auto full=PaintHistory::adapt(compact,paint),reduced=PaintHistory::adapt(paint,compact);
                {
                    auto a=paint,b=paint;
                    a["options"]={{"style","radial"},{"angle",15},{"scale",100},{"smoothness",2048}};
                    b["options"]={{"style","linear"},{"angle",98},{"scale",72},{"smoothness",4096}};
                    const auto adapted=PaintHistory::adapt(PaintHistory::transition(a),b);
                    if(adapted.contains("preset") || adapted.at("options")!=Json{{"style","radial"},{"angle",98},{"scale",72},{"smoothness",2048}})
                        throw std::runtime_error("Gradient transition overwrote the target geometry");
                }
                if(!PaintHistory::compatible(compact,paint) || !PaintHistory::compatible(paint,compact) ||
                    full.at("stops")[0].at("midpoint")!=50 || full.at("opacity_stops").size()!=2 ||
                    full.at("opacity_stops")[0].at("opacity")!=100 || reduced.contains("options") ||
                    reduced.contains("opacity_stops") || reduced.at("stops")!=paint.at("stops"))
                    throw std::runtime_error("Compact and overlay paint histories did not round-trip");
                for(int idx=0;idx<22;++idx){
                    auto s=Json{{"kind","solid"},{"enabled",true},{"rgb",Json::array({idx*10,idx*5,255-idx*10})}};
                    if(!PaintHistory::save(s,false))throw std::runtime_error("Could not persist 20-item recent history");
                }
                if(!PaintHistory::load(loaded) || loaded["solid-recent"].size()!=20 ||
                   loaded["solid-recent"][0].at("rgb")!=Json::array({210,105,45}) ||
                   loaded["solid-recent"][19].at("rgb")!=Json::array({20,10,235}))
                    throw std::runtime_error("Recent paint history did not retain the newest 20 items");
                {
                    static int samples=0;
                    samples=0;
                    auto countRamp=[](const Json& c,const Json& a,float at,const std::string& method){
                        ++samples;return GradientPanel::rampColor(c,a,at,method);
                    };
                    if(!PaintHistory::stripEntries(Json{{"kind","pattern"}},countRamp).empty() ||
                       !PaintHistory::stripEntries(Json{{"kind","gradient"}},countRamp).empty())
                        throw std::runtime_error("Unexpected presets for unsupported paint");
                    const auto& tiles=PaintHistory::stripEntries(paint,countRamp);
                    if(tiles.size()!=5 || samples!=105)throw std::runtime_error("Gradient presets not sampled once");
                    for(int i=0;i<100;++i)PaintHistory::stripEntries(paint,countRamp);
                    if(samples!=105)throw std::runtime_error("Unchanged gradient presets were resampled");
                    const auto saved=tiles.front().row;
                    if(!PaintHistory::save(saved,true,true) || PaintHistory::stripEntries(paint,countRamp).size()!=4 ||
                       !PaintHistory::save(saved,true) || PaintHistory::stripEntries(paint,countRamp).size()!=5)
                        throw std::runtime_error("Gradient preset cache did not follow pin changes");
                    auto testPaint=paint;
                    GradientPanel testPanel;testPanel.embeddedPaint=&testPaint;
                    ImVec2 item{};
                    const auto drawPopupTest=[&](bool timeline){
                        ImGui::NewFrame();
                        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
                        ImGui::SetNextWindowSize({480*scale,220*scale});
                        ImGui::Begin("##gradient-history-popup-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
                        {
                            MenuControls::PanelStyle style(scale,true);
                            item=ImGui::GetCursorScreenPos();
                            if(timeline)testPanel.timeline(scale);
                            else PaintHistory::drawInlineStrip(testPaint,scale,countRamp,10,2,16.f,nullptr,true);
                        }
                        ImGui::End();ImGui::Render();finishPlatformFrame();
                    };
                    for(bool timeline:{false,true}){
                        drawPopupTest(timeline);
                        for(int attempt=0;attempt<3;++attempt){
                            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
                            if(timeline){
                                io.AddMousePosEvent(item.x+20*scale,item.y+8*scale);drawPopupTest(true);
                                io.AddMouseButtonEvent(1,true);drawPopupTest(true);
                                io.AddMouseButtonEvent(1,false);drawPopupTest(true);
                                if(!GImGui->OpenPopupStack.empty())throw std::runtime_error("Ruler opened the marker menu");
                                testPanel.span=2048;testPanel.start=1024;
                                io.AddMousePosEvent(item.x+180*scale,item.y+(8+attempt*22)*scale);drawPopupTest(true);
                                io.AddMouseButtonEvent(1,true);drawPopupTest(true);
                                io.AddMousePosEvent(item.x+220*scale,item.y+(8+attempt*22)*scale);drawPopupTest(true);
                                io.AddMouseButtonEvent(1,false);drawPopupTest(true);
                                if(!GImGui->OpenPopupStack.empty() || testPanel.start>=1024 || testPaint!=paint)
                                    throw std::runtime_error("Timeline right drag changed paint or failed to pan");
                                testPanel.span=4096;testPanel.start=0;
                                io.AddMousePosEvent(item.x+menuGradientHandleSize*scale,item.y+(attempt%2?63:27)*scale);
                            }else io.AddMousePosEvent(item.x+20*scale,item.y+8*scale);
                            drawPopupTest(timeline);
                            io.AddMouseButtonEvent(1,true);drawPopupTest(timeline);
                            io.AddMouseButtonEvent(1,false);drawPopupTest(timeline);
                            if(GImGui->OpenPopupStack.empty() || testPaint!=paint)
                                throw std::runtime_error(timeline?"Marker popup failed or changed the draft":"Preset popup failed or changed the draft");
                            ImGui::ClosePopupToLevel(0,true);
                        }
                    }
                    io.AddMousePosEvent(-1000,-1000);
                    std::cout<<"Gradient right-click menus passed: six opens, 100 cached passes, 105 samples\n";
                }
                {
                    GradientPanel midTest;
                    for(int i:{0,1,4,5,6,50,94,95,96,99,100})
                        if(GradientPanel::editMidpoint(i)!=std::clamp(i,5,95))
                            throw std::runtime_error("Gradient midpoint exceeds Photoshop range");
                    if(GradientPanel::editMidpoint(24.5)!=25 || GradientPanel::end!=4096)
                        throw std::runtime_error("Gradient midpoint rounding changed stop extent");
                    auto midPaint=paint;
                    midPaint["stops"][1]["midpoint"]=28;
                    midPaint["opacity_stops"][1]["midpoint"]=74;
                    midTest.embeddedPaint=&midPaint;
                    if(!midTest.hasCustomMidpoint())throw std::runtime_error("hasCustomMidpoint did not detect custom midpoints");
                    midTest.select(1,1,false,false);
                    midTest.resetMidpoints();
                    if(midPaint["stops"][1]["midpoint"]!=50 || midPaint["opacity_stops"][1]["midpoint"]!=74)
                        throw std::runtime_error("Scoped resetMidpoints did not reset selected midpoint first");
                    midTest.resetMidpoints();
                    if(midTest.hasCustomMidpoint() || midPaint["opacity_stops"][1]["midpoint"]!=50)
                        throw std::runtime_error("resetMidpoints did not reset remaining midpoints to 50");
                    midTest.add(1,1000);
                    midTest.selection={};
                    midTest.distributeStops();
                    if(midPaint["stops"].size()!=3 || midPaint["stops"][1]["location"]!=2048)
                        throw std::runtime_error("distributeStops did not evenly space 3 stops");
                    midPaint["stops"][1]["midpoint"]=30;
                    midPaint["stops"][0]["midpoint"]=10;
                    const auto initial=midPaint;
                    if(std::abs(GradientPanel::mixAmount(midPaint["stops"][0],midPaint["stops"][1],2048*.3f)-.5f)>.001f)
                        throw std::runtime_error("Gradient midpoint must use the right stop");
                    midTest.reverseStops();
                    if(midPaint["stops"][2]["midpoint"]!=70 || midPaint["stops"][0]["location"]!=0)
                        throw std::runtime_error("reverseStops did not invert stop locations and midpoints");
                    midTest.reverseStops();
                    if(midPaint!=initial)throw std::runtime_error("Double reversal changed a midpoint");
                    midTest.fadeOpacity();
                    if(midPaint["opacity_stops"].size()!=2 || midPaint["opacity_stops"][1]["opacity"]!=0)
                        throw std::runtime_error("fadeOpacity did not apply transparent fade-out");
                    midTest.fadeOpacity();
                    if(midPaint["opacity_stops"][1]["opacity"]!=100)
                        throw std::runtime_error("fadeOpacity did not toggle back to 100% opaque");
                    midTest.embeddedPaint=nullptr;
                }
                PaintHistory::path=previous;PaintHistory::replaceItems(nullptr);PaintHistory::loadedOnce=false;
                std::filesystem::remove(file);std::filesystem::remove(file.wstring()+L".lock");
            }
            Canvas overlay;overlay.handles={{{30,30},Canvas::center,0,0,6},{{90,30},Canvas::color,1,0,5}};
            if(overlay.at({30,30})!=0 || overlay.at({90,30})!=1 || overlay.at({60,30})!=-1 || overlay.at({35,35})!=-1)
                throw std::runtime_error("Gradient overlay intercepted an empty canvas point");
            overlay.view=view;overlay.axis=axis;
            const auto quarter=view.toScreen(axis.at(.25));
            if(overlay.stripLocation(quarter)!=1024 || overlay.stripLocation(quarter+Canvas::Point{1000,1000})!=-1)
                throw std::runtime_error("Gradient strip stop projection did not honor the canvas transform");
            overlay.axis.reverse=true;
            if(overlay.stripLocation(quarter)!=3072 || !overlay.prepareSurface(97,209))
                throw std::runtime_error("Gradient reverse strip hit or surface allocation failed");
            const auto reusable=overlay.surfaceBitmap;
            if(!overlay.prepareSurface(81,188) || overlay.surfaceBitmap!=reusable)
                throw std::runtime_error("Gradient drawing did not reuse its bitmap");
            for(const char* kind:{"linear","radial","angle","reflected","diamond"}){
                paint["options"]["style"]=kind;
                for(double angle:{0.,37.,90.,143.,-65.})for(bool reverse:{false,true}){
                    paint["options"]["angle"]=angle;paint["options"]["reverse"]=reverse;
                    overlay.axis.read(view,paint,false,angle);
                    for(double location:{0.,1024.,2048.,4096.}){
                        const auto color=overlay.stopPoint(location,1),alpha=overlay.stopPoint(location,0);
                        const auto base=overlay.railPoint(reverse?1-location/4096:location/4096);
                        const auto tangent=overlay.railPoint(1)-overlay.railPoint(0);
                        const double error=overlay.axis.angular?
                            std::abs((color.x-base.x)*(alpha.y-base.y)-(color.y-base.y)*(alpha.x-base.x)):
                            std::abs((color-alpha).dot(tangent));
                        if(error>.0001)throw std::runtime_error("Rotated gradient color and opacity stops lost their shared position");
                        for(int lane:{0,1}){
                            overlay.startAxis=overlay.axis;overlay.startPaint=paint;
                            overlay.startPaint[lane?"stops":"opacity_stops"][0]["location"]=int(location);
                            overlay.pressedHandle={lane?color:alpha,Canvas::color,0,0,5,lane};
                            overlay.pressedScreen=overlay.pressedHandle.p;
                            const auto origin=view.toScreen(overlay.axis.center);
                            const auto normal=overlay.axis.angular?overlay.pressedScreen-origin:Canvas::Point{-tangent.y,tangent.x};
                            const auto outward=normal*(menuGradientHandleSize*view.dpi/std::max(.001,normal.length()));
                            if(overlay.beyondStopRail(overlay.pressedScreen+outward*.5) ||
                               !overlay.beyondStopRail(overlay.pressedScreen+outward*3.5))
                                throw std::runtime_error("Gradient lane drag/delete threshold disagrees with handle geometry");
                        }
                    }
                }
            }
            overlay.axis=axis;overlay.axis.reverse=true;
            GradientPanel model;
            model.open({{"phase","editing"},{"draft",{{"fill",gradient},{"stroke",gradient}}}});
            overlay.panel=&model;overlay.channel=0;
            overlay.handles={};
            const Canvas::Point away=quarter+Canvas::Point{85,95};
            overlay.view.clip={LONG(quarter.x)-2,LONG(quarter.y)-2,LONG(away.x)+2,LONG(away.y)+2};
            if(overlay.clickAt(quarter)!=Canvas::addStop || overlay.clickAt(away)!=Canvas::sampleColor)
                throw std::runtime_error("Canvas eyedropper must leave the gradient strip available for adding stops");
            const auto opacityQuarter=overlay.railPoint(.25,overlay.opacityOffset());
            auto& testClip=overlay.view.clip;
            testClip.left=std::min(testClip.left,LONG(std::floor(opacityQuarter.x))-2);
            testClip.top=std::min(testClip.top,LONG(std::floor(opacityQuarter.y))-2);
            testClip.right=std::max(testClip.right,LONG(std::ceil(opacityQuarter.x))+2);
            testClip.bottom=std::max(testClip.bottom,LONG(std::ceil(opacityQuarter.y))+2);
            if(overlay.clickAt(opacityQuarter)!=Canvas::addOpacity || overlay.stripLocation(opacityQuarter,0)!=3072)
                throw std::runtime_error("Opacity rail did not independently identify the reverse position");
            overlay.handles.push_back({quarter,Canvas::color,0,0,8});
            if(overlay.clickAt(quarter)!=Canvas::noClick)
                throw std::runtime_error("Canvas eyedropper took input from a gradient handle");
            overlay.editor=window;
            if(!SetPropW(window,GradientNavigation::sampleProperty,window) ||
               overlay.clickAt(quarter)!=Canvas::sampleColor ||
               overlay.clickAt(away+Canvas::Point{25,25})!=Canvas::noClick)
                throw std::runtime_error("Explicit eyedropper did not use the canvas hit area");
            for(auto& stop:model.track(1))stop.erase("rgb");
            if(overlay.clickAt(away)!=Canvas::noClick)
                throw std::runtime_error("Canvas RGB eyedropper was offered for native color channels");
            RemovePropW(window,GradientNavigation::sampleProperty);
            std::cout<<"Gradient canvas calibration, rotation, DPI and hit geometry passed\n";
        }
        for(const char* font:{"small","medium","large"}){
            uiFontSize=font;
            for(const char* model:{"rgb","cmyk","lab","gray"}){
                GradientPanel layout;auto paint=gradient;
                paint["options"]["offset_x"]=25.5;paint["options"]["offset_y"]=-37.25;
                if(std::string(model)!="rgb")for(auto& stop:paint["stops"]){
                    stop.erase("rgb");
                    stop["native"]={{"model",model},{"values",std::string(model)=="cmyk"?Json({1,2,3,4}):std::string(model)=="lab"?Json({50,0,0}):Json({40})}};
                }
                layout.open({{"phase","editing"},{"title",std::string(350,'W')},{"message",std::string(550,'W')+"\n完整错误"},
                    {"vector",true},{"draft",{{"fill",paint},{"stroke",paint}}}});
                layout.span=512;layout.start=768;
                for(const bool selected:{false,true}){
                    layout.selection={selected?3u:0u,selected?3u:0u};
                    for(const char* type:{"linear","radial","angle","reflected","diamond"}){
                        layout.overlay=true;layout.paint()["options"]["style"]=type;
                        for(int n=0;n<4;++n){
                            layout.showParameters=n>=2;
                            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layout.draw(true);ImGui::Render();finishPlatformFrame();
                        }
                    }
                }
            }
        }
        const auto compact=gradientMinimum(UINT(std::lround(scale*96)));
        SetWindowPos(window,nullptr,0,0,compact.cx,compact.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        GradientPanel overlay;
        overlay.open({{"phase","editing"},{"vector",true},{"draft",{{"fill",gradient},{"stroke",gradient}}}});
        overlay.overlay=true;
        {
            ImGuiContext probe(nullptr);
            probe.ActiveId=probe.TempInputId=123;
            ImGuiInputEvent event;event.Type=ImGuiInputEventType_Key;
            if(overlay.queuedNumericInput(probe))throw std::runtime_error("Deferred an empty numeric queue");
            probe.InputEventsQueue.push_back(event);
            if(!overlay.queuedNumericInput(probe))throw std::runtime_error("Sent a partially typed angle");
            probe.InputEventsQueue.front().Type=ImGuiInputEventType_Text;
            if(!overlay.queuedNumericInput(probe))throw std::runtime_error("Dropped queued angle input");
            probe.InputEventsQueue.front().Type=ImGuiInputEventType_MouseButton;
            if(overlay.queuedNumericInput(probe))throw std::runtime_error("Deferred a pointer release");
            probe.InputEventsQueue.front().Type=ImGuiInputEventType_Key;
            probe.ActiveId=0;
            if(overlay.queuedNumericInput(probe))throw std::runtime_error("Stale numeric input blocked an update");
        }
        overlay.cursor=GradientPanel::end;overlay.select(0,1,false,false);
        const Json alphaBefore=overlay.track(0),first=overlay.track(1).front(),sample=Json::array({12,34,56});
        if(overlay.colorTarget()!=1)throw std::runtime_error("Opacity-only selection disabled the docked color target");
        overlay.applyRgb(sample);
        if(overlay.track(1).back()["rgb"]!=sample || overlay.track(1).front()!=first || overlay.track(0)!=alphaBefore)
            throw std::runtime_error("Docked sampling changed the wrong stop or opacity");
        overlay.dirty=false;
        for(const char* font:{"small","medium","large"}){
            uiFontSize=font;
            for(int n=0;n<3;++n){
                overlay.channel=n==2?1:0;
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw(n>0,[]{});ImGui::Render();finishPlatformFrame();
            }
        }
        SetWindowPos(window,nullptr,0,0,minimum.cx,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw();ImGui::Render();finishPlatformFrame();
        if(const char* output=std::getenv("MENU_GRADIENT_TEST_IMAGE")){
            overlay.paint()["options"]["offset_x"]=0;overlay.paint()["options"]["offset_y"]=0;
            uiTheme="light-gray";theme();
            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw(true);ImGui::Render();finishPlatformFrame();
            screenshot(std::filesystem::path(output).wstring());
            overlay.select(1,0,false,false);
            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw(true);ImGui::Render();finishPlatformFrame();
            screenshot(std::filesystem::path(std::string(output)+".rgb.png").wstring());
            uiTheme="dark-gray";theme();
            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw(true);ImGui::Render();finishPlatformFrame();
            screenshot(std::filesystem::path(std::string(output)+".dark.png").wstring());
            overlay.showParameters=true;
            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();overlay.draw(true);ImGui::Render();finishPlatformFrame();
            screenshot(std::filesystem::path(std::string(output)+".params.png").wstring());
            overlay.showParameters=false;
        }
        {
            // Verify Layer Style multi-overlay layout at both narrow (compact list) and wide (left styles drawer) widths.
            auto g1=gradient,g2=gradient,g3=gradient;
            g1["stops"]=Json::array({{{"location",0},{"midpoint",50},{"rgb",{30,90,220}}},{{"location",2048},{"midpoint",50},{"rgb",{90,210,255}}},{{"location",4096},{"midpoint",50},{"rgb",{255,255,255}}}});
            g2["stops"]=Json::array({{{"location",0},{"midpoint",50},{"rgb",{240,80,140}}},{{"location",4096},{"midpoint",50},{"rgb",{255,205,70}}}});
            g2["options"]["style"]="radial";g2["options"]["scale"]=135;
            g3["stops"]=Json::array({{{"location",0},{"midpoint",50},{"rgb",{25,25,30}}},{{"location",4096},{"midpoint",50},{"rgb",{25,25,30}}}});
            g3["opacity_stops"]=Json::array({{{"location",0},{"midpoint",50},{"opacity",85}},{{"location",4096},{"midpoint",50},{"opacity",0}}});
            GradientPanel layered;
            layered.open({
                {"phase","editing"},{"live",true},{"multi_edit",true},{"can_reorder",true},{"overlay_clear",true},
                {"overlay_index",0},{"overlay_names",Json::array({"主光渐变","高光晕染","暗角压暗"})},
                {"overlays",Json::array({g1,g2,g3})},
                {"overlay_stack",Json::array({
                    {{"source",0},{"enabled",true},{"mode","normal"},{"opacity",100}},
                    {{"source",1},{"enabled",true},{"mode","screen"},{"opacity",65}},
                    {{"source",2},{"enabled",false},{"mode","multiply"},{"opacity",45}}
                })},
                {"draft",{{"fill",g1},{"stroke",{{"kind","none"}}}}}
            });
            layered.overlay=true;layered.select(1,0,false,false);
            const UINT curDpi=UINT(std::lround(scale*96));
            const int narrowW=minimum.cx;
            const int wideW=minimum.cx+MulDiv(GradientPanel::stylesWidth+int(menuPanelGap)+120,curDpi,96);
            for(int testW:{narrowW,wideW}){
                SetWindowPos(window,nullptr,0,0,testW,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(false);ImGui::Render();finishPlatformFrame();
                for(const char* font:{"small","medium","large"}){
                    uiFontSize=font;
                    for(const char* style:{"linear","radial","angle","reflected","diamond"}){
                        layered.paint()["options"]["style"]=style;
                        for(bool params:{false,true}){
                            layered.showParameters=params;
                            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(true);ImGui::Render();finishPlatformFrame();
                        }
                    }
                }
            }
            uiFontSize="medium";layered.paint()["options"]["style"]="linear";layered.showParameters=false;
            if(const char* output=std::getenv("MENU_GRADIENT_TEST_IMAGE")){
                uiTheme="dark-gray";theme();
                SetWindowPos(window,nullptr,0,0,wideW,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(false);ImGui::Render();finishPlatformFrame();
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(true);ImGui::Render();finishPlatformFrame();
                screenshot(std::filesystem::path(std::string(output)+".layerstyle-wide.png").wstring());
                SetWindowPos(window,nullptr,0,0,narrowW,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(false);ImGui::Render();finishPlatformFrame();
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(true);ImGui::Render();finishPlatformFrame();
                screenshot(std::filesystem::path(std::string(output)+".layerstyle-narrow.png").wstring());
                uiTheme="light-gray";theme();
                SetWindowPos(window,nullptr,0,0,wideW,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(false);ImGui::Render();finishPlatformFrame();
                ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(true);ImGui::Render();finishPlatformFrame();
                screenshot(std::filesystem::path(std::string(output)+".layerstyle-light.png").wstring());
            }
            SetWindowPos(window,nullptr,0,0,minimum.cx,minimum.cy,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            ImGui_ImplWin32_NewFrame();ImGui::NewFrame();layered.draw(false);ImGui::Render();finishPlatformFrame();
            std::cout<<"Gradient layer-style overlay layout passed: wide/narrow, all fonts and styles\n";
        }
        GradientPanel closable;
        closable.open({{"phase","editing"},{"title","渐变关闭测试"},{"draft",{{"fill",gradient},{"stroke",gradient}}}});
        closable.overlay=true;
        GradientPanel historyModel=closable;
        const auto startDraft=historyModel.draft;
        historyModel.select(1,0,false,false);historyModel.applyRgb(Json::array({40,80,160}));historyModel.checkpoint();
        historyModel.applyRgb(Json::array({20,60,140}));historyModel.applyRgb(Json::array({20,60,130}));historyModel.checkpoint();
        if(historyModel.history.size()!=3)throw std::runtime_error("Gradient drag history did not coalesce");
        historyModel.undoDraft(-1);
        if(historyModel.track(1)[0]["rgb"]!=Json::array({40,80,160}))throw std::runtime_error("Gradient local undo lost the previous color");
        historyModel.undoDraft(1);historyModel.resetDraft();
        if(historyModel.draft!=startDraft || historyModel.history.size()!=4)throw std::runtime_error("Gradient reset was not reversible");
        historyModel.select(1,0,false,false);historyModel.beginStopDrag(1,0,true);historyModel.dragStops(3072,false);
        if(historyModel.track(1).size()!=gradient.at("stops").size()+1 || historyModel.track(1).front()!=gradient.at("stops").front())
            throw std::runtime_error("Alt drag did not preserve source stop");
        historyModel.beginStopDrag(1,historyModel.primaryColor,false);historyModel.dragStops(-4096,false);
        if(historyModel.primaryColor!=1 || historyModel.track(1)[1].at("location")!=0 ||
           historyModel.snapStop(historyModel.paint(),1,1040)!=1024)
            throw std::runtime_error("Gradient stop crossing or quarter snapping lost the selected stop");
        const auto& colors=historyModel.track(1);
        const int sampleAt=2048;
        for(const char* method:{"classic","linear","perceptual"}){
            const auto color=GradientPanel::sample(colors,1,sampleAt,method).at("rgb");
            const auto stripe=GradientPanel::rampColor(colors,Json::array(),sampleAt,method);
            if((stripe&0xffffff)!=((color[0].get<int>())|(color[1].get<int>()<<8)|(color[2].get<int>()<<16)))
                throw std::runtime_error("Gradient new stop and displayed strip colors differ");
        }
        GradientPanel dragRelease=closable;
        dragRelease.pending=dragRelease.dirty=true;
        dragRelease.flush(true);
        if(!dragRelease.released || !dragRelease.dirty)throw std::runtime_error("Gradient release was lost before ACK");
        dragRelease.receive({{"phase","preview"},{"ack",true}});
        dragRelease.lastSent=GetTickCount64();
        dragRelease.flush();
        if(!dragRelease.pending || dragRelease.dirty || dragRelease.released)
            throw std::runtime_error("Gradient release waited for the drag timer after ACK");
        {
            GradientPanel recovered=closable;
            recovered.live=recovered.terminal=recovered.pending=true;
            recovered.receive({{"phase","editing"},{"live",true}});
            if(recovered.editable())throw std::runtime_error("Late state reopened a pending Apply");
            recovered.receive({{"phase","editing"},{"live",false},{"retry_apply",true},{"message","Restored"}});
            if(!recovered.editable() || recovered.pending || recovered.live || recovered.noticeText!="Restored")
                throw std::runtime_error("Verified rollback left Apply or draft controls disabled");
        }
        {
            GradientPanel viewport=closable;
            viewport.span=256;viewport.start=1700;
            viewport.select(1,0,false,false);viewport.remove();
            viewport.select(1,0,false,false);viewport.remove();
            if(viewport.track(1).size()!=1 || viewport.start!=1700)
                throw std::runtime_error("Deletion must preserve the last color stop without moving the viewport");
        }
        const auto original=closable.draft;
        auto closeFrame=[&]{
            ImGui::NewFrame();ImGui::SetNextWindowFocus();closable.draw(true,true);ImGui::Render();finishPlatformFrame();
        };
        closeFrame();
        const auto origin=ImGui::GetMainViewport()->Pos;
        const auto dock=GradientPanel::dockTimeline({0,0,minimum.cx,minimum.cy},UINT(std::lround(scale*96)));
        const POINT click={dock.right-LONG((menuDenseGap+menuShortcutHeight*.5f)*scale),dock.top+LONG((menuDenseGap+menuShortcutHeight*.5f)*scale)};
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        io.AddMousePosEvent(origin.x+click.x,origin.y+click.y);
        closeFrame();
        for(int n=0;n<2;++n){
            io.AddMouseButtonEvent(0,true);closeFrame();
            io.AddMouseButtonEvent(0,false);closeFrame();
        }
        if(!closable.terminal || !closable.dismissRequested || !closable.pending || closable.draft!=original)
            throw std::runtime_error("Gradient close icon did not preserve the draft and request cancellation");
        io.AddMousePosEvent(-1000,-1000);
        std::cout<<"Gradient overlay close icon passed\n";
        uiFontSize=previousFont;
        SetWindowPos(window,nullptr,0,0,before.right-before.left,before.bottom-before.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();
        std::cout<<"Gradient minimum layout passed: all font roles and color modes, both tracks, zoomed, no scroll\n";
        {
            GradientPanel model;
            GradientCanvasPanel overlay;
            overlay.floatingPanels.push_back({window,{105,208,115,219}});
            HRGN input=CreateRectRgn(0,0,30,30);
            if(!input || !overlay.excludeDock(input,{100,200,130,230},{100,200,103,203},{120,220,127,228}) ||
                PtInRegion(input,5,8) || PtInRegion(input,1,1) || PtInRegion(input,22,22) || !PtInRegion(input,15,18))
                throw std::runtime_error("Gradient input did not respect the floating palette and editor");
            DeleteObject(input);
            overlay.pickerInput=true;
            if(!overlay.updateFloatingPanels(nullptr,nullptr,0) || overlay.pickerInput || !overlay.floatingPanels.empty())
                throw std::runtime_error("Gradient picker kept a stale palette exclusion");
            HWND host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Gradient editor stack test",
                WS_POPUP|WS_VISIBLE,100,100,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!host || !overlay.create(host,model) || GetWindow(overlay.visual,GW_OWNER)!=host ||
                GetWindow(overlay.hit,GW_OWNER)!=host ||
                !(GetWindowLongPtrW(overlay.hit,GWL_EXSTYLE)&WS_EX_NOACTIVATE))
                throw std::runtime_error("Gradient overlay windows are not owned by the editor");
            HWND workspace=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Gradient workspace test",
                WS_POPUP,100,100,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            HWND cover=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Gradient covering window test",
                WS_POPUP,100,100,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!workspace || !cover)throw std::runtime_error("Gradient stack fixture unavailable");
            constexpr UINT placement=SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW;
            SetWindowPos(cover,HWND_TOP,100,100,0,0,placement);
            SetWindowPos(workspace,HWND_TOP,100,100,0,0,placement);
            if(!EditorWorkspace::coveredByWorkspace(cover,workspace) ||
               EditorWorkspace::coveredByWorkspace(workspace,cover))
                throw std::runtime_error("Detached dimension editor: invalid workspace stacking");
            SetWindowPos(cover,HWND_TOP,100,100,0,0,placement);
            if(EditorWorkspace::coveredByWorkspace(cover,workspace))
                throw std::runtime_error("Detached dimension editor: repeated raise");
            SetWindowPos(workspace,HWND_TOP,140,100,0,0,placement);
            if(EditorWorkspace::coveredByWorkspace(cover,workspace))
                throw std::runtime_error("Detached dimension editor: unrelated area");
            std::vector<RECT> workAreas;
            EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR id,HDC,LPRECT,LPARAM data)->BOOL{
                MONITORINFO monitor{sizeof(monitor)};
                if(GetMonitorInfoW(id,&monitor))reinterpret_cast<std::vector<RECT>*>(data)->push_back(monitor.rcWork);
                return TRUE;
            },reinterpret_cast<LPARAM>(&workAreas));
            if(workAreas.empty())throw std::runtime_error("Gradient stack fixture has no monitor");
            POINT fixtureAt{};
            bool clear=false;
            // Find a real uncovered patch even with floating panels near the
            // usual corner and centre positions. Never move other windows.
            for(const auto& work:workAreas)
            for(LONG y=work.top+20;!clear && y+10<work.bottom;y+=std::max<LONG>(30,(work.bottom-work.top)/8)){
                for(LONG x=work.left+20;x+50<work.right;x+=std::max<LONG>(60,(work.right-work.left)/10)){
                    SetWindowPos(workspace,HWND_TOP,x,y,0,0,placement);
                    const RECT footprint{x,y,x+10,y+10};
                    clear=true;
                    for(HWND above=GetWindow(workspace,GW_HWNDPREV);above;above=GetWindow(above,GW_HWNDPREV)){
                        RECT area{},overlap{};DWORD cloaked=0;
                        if(above==host || !IsWindowVisible(above) || IsIconic(above) ||
                           !GetWindowRect(above,&area) || !IntersectRect(&overlap,&area,&footprint))continue;
                        DwmGetWindowAttribute(above,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
                        // A click-through cursor overlay can span every monitor. Require
                        // the real hit to reach our fixture before ignoring its bounds.
                        constexpr LONG_PTR passive=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE;
                        if((GetWindowLongPtrW(above,GWL_EXSTYLE)&passive)==passive &&
                           WindowFromPoint({x+5,y+5})==workspace)continue;
                        if(!cloaked){clear=false;break;}
                    }
                    if(clear){fixtureAt={x,y};break;}
                }
                if(clear)break;
            }
            if(!clear)throw std::runtime_error("Another window covers the gradient stack fixture");
            SetWindowPos(host,nullptr,fixtureAt.x,fixtureAt.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            ShowWindow(overlay.visual,SW_SHOWNOACTIVATE);ShowWindow(overlay.hit,SW_SHOWNOACTIVATE);
            for(bool covered:{false,true}){
                SetWindowPos(workspace,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
                SetWindowPos(cover,HWND_TOP,fixtureAt.x+(covered?0:40),fixtureAt.y,0,0,placement);
                if(covered){
                    SetWindowPos(host,HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
                    SetWindowPos(host,workspace,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
                    if(!gradientBehindWorkspace(host,workspace))
                        throw std::runtime_error("Missed gradient editor behind the workspace");
                }
                std::vector<HWND> order;
                const auto rank=[&](HWND at){return std::find(order.begin(),order.end(),at)-order.begin();};
                const auto inScope=[&](HWND member){return rank(member)<rank(workspace) && (!covered || rank(member)>rank(cover));};
                // The real owner timer reconciles Z order again when another window moves.
                for(int attempt=0;attempt<4;++attempt){
                    stackGradientWindows(host,workspace,overlay.visual,overlay.hit,true);
                    order.clear();
                    for(HWND at=GetTopWindow(nullptr);at;at=GetWindow(at,GW_HWNDNEXT))order.push_back(at);
                    if(inScope(host) && inScope(overlay.visual) && inScope(overlay.hit))break;
                    Sleep(20);
                }
                if(gradientBehindWorkspace(host,workspace))
                    throw std::runtime_error("Gradient editor stayed behind the workspace");
                for(HWND member:{host,overlay.visual,overlay.hit})
                    if(!inScope(member) || bool(GetWindowLongPtrW(member,GWL_EXSTYLE)&WS_EX_TOPMOST)==covered){
                        std::cerr<<"Stack failure: member="<<member<<" rank="<<rank(member)<<" workspace="<<rank(workspace)
                            <<" cover="<<rank(cover)<<" covered="<<covered<<" visible="<<IsWindowVisible(member)
                            <<" topmost="<<bool(GetWindowLongPtrW(member,GWL_EXSTYLE)&WS_EX_TOPMOST)<<" owner="<<GetAncestor(member,GA_ROOTOWNER)<<" editor="<<host<<'\n';
                        throw std::runtime_error("Gradient group escaped its workspace stacking order");
                    }
            }
            DestroyWindow(cover);DestroyWindow(workspace);DestroyWindow(host);
        }
    }
    {
        {
            char value[4096]="Long editable paragraph with words and 中文内容, automatic visual wrapping keeps original text intact. Long editable paragraph with words and 中文内容, automatic visual wrapping keeps original text intact.";
            const std::string original=value;bool focus=true;ImGuiID editorId=0;
            auto wrapFrame=[&](float width){
                ImGui::NewFrame();const auto origin=ImGui::GetMainViewport()->Pos;
                ImGui::SetNextWindowPos({origin.x+16*scale,origin.y+16*scale});ImGui::SetNextWindowSize({width*scale,220*scale});
                ImGui::Begin("##wrap-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
                {MenuControls::PanelStyle panel(scale);if(focus){ImGui::SetKeyboardFocusHere();focus=false;}
                 editorId=ImGui::GetID("##wrap");MenuControls::multiline("##wrap",value,sizeof(value),150*scale);}
                ImGui::End();ImGui::Render();finishPlatformFrame();
            };
            auto key=[&](ImGuiKey code){io.AddKeyEvent(code,true);wrapFrame(220);io.AddKeyEvent(code,false);wrapFrame(220);};
            auto chord=[&](ImGuiKey code){io.AddKeyEvent(ImGuiMod_Ctrl,true);key(code);io.AddKeyEvent(ImGuiMod_Ctrl,false);wrapFrame(220);};
            wrapFrame(500);wrapFrame(500);wrapFrame(220);wrapFrame(220);
            auto* edit=ImGui::GetInputTextState(editorId);
            if(!edit || edit->WrapWidth<=0 || edit->LineCount<2 || edit->Scroll.x!=0 || std::string(value)!=original)
                throw std::runtime_error("Soft wrapping failed or changed underlying text");
            chord(ImGuiKey_Home);key(ImGuiKey_DownArrow);edit=ImGui::GetInputTextState(editorId);
            if(edit->GetCursorPos()<=0 || edit->GetCursorPos()>=edit->TextLen || (static_cast<unsigned char>(value[edit->GetCursorPos()])&0xC0)==0x80)
                throw std::runtime_error("Wrapped cursor navigation lost UTF-8 boundary");
            auto& platform=ImGui::GetPlatformIO();const auto oldGet=platform.Platform_GetClipboardTextFn;const auto oldSet=platform.Platform_SetClipboardTextFn;const auto oldData=platform.Platform_ClipboardUserData;
            std::string clipboard;platform.Platform_ClipboardUserData=&clipboard;
            platform.Platform_GetClipboardTextFn=[](ImGuiContext* ctx){return static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)->c_str();};
            platform.Platform_SetClipboardTextFn=[](ImGuiContext* ctx,const char* text){*static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)=text;};
            chord(ImGuiKey_A);chord(ImGuiKey_C);
            if(clipboard!=original)throw std::runtime_error("Wrapped copy inserted display line breaks");
            const int selected=ImGui::GetInputTextState(editorId)->GetSelectionEnd();wrapFrame(400);wrapFrame(220);
            if(ImGui::GetInputTextState(editorId)->GetSelectionEnd()!=selected || std::string(value)!=original)
                throw std::runtime_error("Resizing wrapped editor changed selection or text");
            io.AddInputCharactersUTF8("修改中文");wrapFrame(220);
            if(std::string(value)!="修改中文")throw std::runtime_error("Wrapped UTF-8 replacement failed");
            // Selection deletion and four typed code points have separate undo entries.
            for(int i=0;i<5;++i)chord(ImGuiKey_Z);
            if(std::string(value)!=original)throw std::runtime_error("Wrapped edit undo failed");
            for(int i=0;i<5;++i)chord(ImGuiKey_Y);
            if(std::string(value)!="修改中文")throw std::runtime_error("Wrapped edit redo failed");
            chord(ImGuiKey_Z);
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiMod_Shift,true);
            key(ImGuiKey_Z);
            io.AddKeyEvent(ImGuiMod_Shift,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);wrapFrame(220);
            if(std::string(value)!="修改中文")throw std::runtime_error("Wrapped edit Shift+Ctrl+Z redo failed");
            clipboard="第一段 Chinese and English words that wrap naturally across the editor width.\n第二段 keeps one real newline.";
            chord(ImGuiKey_A);chord(ImGuiKey_V);
            if(std::string(value)!=clipboard || std::count(clipboard.begin(),clipboard.end(),'\n')!=1)
                throw std::runtime_error("Wrapped paste changed real line breaks");
            platform.Platform_GetClipboardTextFn=oldGet;platform.Platform_SetClipboardTextFn=oldSet;platform.Platform_ClipboardUserData=oldData;
            std::cout<<"Soft-wrap editor passed: resize, UTF-8 cursor, exact copy/paste, Chinese edit, undo, no synthetic newlines or horizontal scroll\n";
        }
        {
            ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({220*scale,180*scale});
            ImGui::Begin("##match-test",nullptr,ImGuiWindowFlags_NoSavedSettings);
            {MenuControls::PanelStyle controls(scale);MenuControls::textPreview("##match-colors","前猫 alpha beta gamma\n猫后",100*scale,{{3,6},{24,27}});}
            int accented=0;const auto color=ImGui::GetColorU32(ImGuiCol_CheckMark);
            for(auto* child:ImGui::GetCurrentWindow()->DC.ChildWindows)for(const auto& vertex:child->DrawList->VtxBuffer)if(vertex.col==color)++accented;
            if(accented<8)throw std::runtime_error("Matched text did not render accent glyphs");
            {
                MenuToolsPanel editor;editor.mode="typeset";editor.scopedStyles=true;
                std::strcpy(editor.draft,"猫😀猫猫");std::strcpy(editor.find,"猫");
                editor.findDraft=editor.draftGeneration;
                editor.localFind();editor.jumpFind(1);editor.jumpFind(1);
                if(editor.findCount!=3 || editor.findIndex!=1 || editor.selectionStart!=7 || editor.selectionEnd!=10)
                    throw std::runtime_error("Canvas find did not use UTF-8 match boundaries");
                if(!editor.layoutLocalDraft(128*scale,70*scale,16*scale))throw std::runtime_error("Canvas find layout unavailable");
                auto* draw=ImGui::GetWindowDrawList();const auto at=draw->GetClipRectMin();
                editor.drawFindHighlights(*draw,CanvasViewTransform({},0),{at.x+8,at.y+8},{1,1},70*scale);
                int normal=0,current=0;
                for(const auto& vertex:draw->VtxBuffer){
                    normal+=vertex.col==ImGui::GetColorU32(ImGuiCol_CheckMark,.26f);
                    current+=vertex.col==ImGui::GetColorU32(ImGuiCol_CheckMark,.58f);
                }
                if(normal<8 || current<4)throw std::runtime_error("Canvas find did not draw all matches and the active match");
                editor.styleDraft.edits["size"]={{7,10,12},{10,13,20}};
                editor.applyFindReplacement(Json{{"count",1},{"value","猫😀猫"},{"source_origins",{0,1,2,4,5}},
                    {"draft_origins",{0,1,2,4,5}},{"resume_byte",7}});
                const auto& retained=editor.styleDraft.edits.at("size");
                if(editor.undoDrafts.size()!=1 || retained.size()!=1 || retained[0].first!=7 || retained[0].value!=20 ||
                   editor.textParams().at("source_origins")!=Json({0,1,2,4,5}))
                    throw std::runtime_error("Single replacement did not preserve mixed style origins and one undo point");
                editor.restoreDraft(false);
                if(std::string(editor.draft)!="猫😀猫猫" || editor.selectionStart!=7 || editor.selectionEnd!=10 ||
                   editor.styleDraft.edits.at("size").size()!=2)
                    throw std::runtime_error("Canvas replacement undo lost text, mixed styles or selection");
                // Case-insensitive local literal find runs synchronously without IPC.
                std::strcpy(editor.draft,"Alpha beta ALPHA");std::strcpy(editor.find,"alpha");
                editor.caseMode=1;editor.findDraft=editor.draftGeneration;editor.localFind();
                if(editor.findCount!=2 || editor.findRanges[0]!=std::pair<int,int>{0,5} ||
                   editor.findRanges[1]!=std::pair<int,int>{11,16})
                    throw std::runtime_error("Case-insensitive localFind missed matches");
                // Style run insertion at byte 0 and at run boundary keeps runs gapless.
                std::strcpy(editor.draft,"HelloWorld");editor.styleAnchor="HelloWorld";
                editor.styleDraft={};
                editor.styleDraft.source["size"]={{0,5,"18"},{5,11,"24"}};
                std::strcpy(editor.draft,"AHelloWorld");editor.remapStyleRange();
                if(editor.styleDraft.current("size",{0,1},MenuToolsPanel::displayStyle)!="18")
                    throw std::runtime_error("Insertion at byte 0 lost leading style run");
                std::strcpy(editor.draft,"AHelloXWorld");editor.remapStyleRange();
                if(editor.styleDraft.current("size",{6,7},MenuToolsPanel::displayStyle)!="18" ||
                   editor.styleDraft.current("size",{7,8},MenuToolsPanel::displayStyle)!="24")
                    throw std::runtime_error("Insertion at style run boundary created a style hole");
            }
            {
                MenuTextStyle text(MenuTextRole::Body);
                const std::string list="• "+std::string(80,'x')+"\n    1.1. "+std::string(80,'y');
                const auto rows=MenuControls::previewLines(list.c_str(),180*scale,true);
                const float rootIndent=ImGui::CalcTextSize("• ").x,childIndent=ImGui::CalcTextSize("    1.1. ").x;
                bool child=false,sawRootWrap=false,sawChildWrap=false;std::string rebuilt;
                for(const auto& row:rows){
                    if(row.begin>list.c_str() && row.begin[-1]=='\n')child=true;
                    if(row.x>0){if(std::abs(row.x-(child?childIndent:rootIndent))>.01f)throw std::runtime_error("List continuation lost its body indent");(child?sawChildWrap:sawRootWrap)=true;}
                    else if(row.begin!=list.c_str() && row.begin[-1]!='\n')throw std::runtime_error("Wrapped list unexpectedly returned to the left edge");
                    rebuilt.append(row.begin,row.end);if(*row.end=='\n')rebuilt+='\n';
                }
                if(!sawRootWrap || !sawChildWrap || rebuilt!=list)throw std::runtime_error("List wrapping changed text or omitted a level");
                MenuControls::textPreview("##list-wrap",list.c_str(),100*scale,{},true);
            }
            ImGui::End();ImGui::Render();finishPlatformFrame();
        }
        {
            MenuToolsPanel editor;std::strcpy(editor.draft,"Draft Font sample suffix");
            editor.selectionStart=6;editor.selectionEnd=17;editor.scopeSupported=true;
            if(editor.chosenFontSample()!=L"Font sample")throw std::runtime_error("Font menu preview did not use the selected draft text");
            {
                FontSampleRaster raster;
                std::vector<unsigned char> bold,regular,psBold,psRegular;
                auto render=[&](const wchar_t* id,std::vector<unsigned char>& pixels){
                    return raster.render(id,L"Hello 123",280,84,48,pixels)==FontSampleRaster::Result::pixels;
                };
                if(render(L"Noto-Sans-SC-Bold",bold) && render(L"Noto-Sans-SC",regular) &&
                   (!render(L"NotoSansSC-Bold",psBold) || !render(L"NotoSansSC-Regular",psRegular) ||
                    bold!=psBold || regular!=psRegular || psBold==psRegular))
                    throw std::runtime_error("Photoshop variable face name lost its preview weight");
            }
            const std::vector<std::pair<std::string,std::string>> faces={{"Regular","ArialMT"},{"Bold","Arial-BoldMT"}};
            std::array<ImVec2,2> centers{};bool first=true;int hovered=-1,picked=-1;
            float sampleWindowWidth=280*scale;
            auto faceFrame=[&](){
                io.DeltaTime=1.f/60.f;ImGui::NewFrame();ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
                ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);ImGui::SetNextWindowSize({sampleWindowWidth,150*scale});
                ImGui::Begin("##font-sample-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
                {MenuControls::PanelStyle controls(scale);
                if(first){ImGui::OpenPopupEx(ImHashStr("##ComboPopup",0,ImGui::GetID("##font-choices")));first=false;}
                hovered=-1;
                picked=MenuControls::listChoice("##font-choices","Regular",faces,nullptr,nullptr,&hovered,
                    [&](int row,ImVec2 at,ImVec2 end){centers[row]={(at.x+end.x)*.5f,(at.y+end.y)*.5f};editor.drawFontSample(faces[row].second,editor.chosenFontSample(),at,end);});}
                ImGui::End();ImGui::Render();finishPlatformFrame();
            };
            faceFrame();
            for(int frame=0;frame<100 && editor.fontSamples.size()<2;++frame){Sleep(10);faceFrame();}
            if(editor.fontSamples.size()!=2)throw std::runtime_error("The font menu skipped visible samples");
            if(editor.fontSamples.at("ArialMT").image && !editor.fontSamples.at("Arial-BoldMT").image)
                throw std::runtime_error("An installed font weight failed to preview");
            const auto regularUsed=editor.fontSamples.at("ArialMT").lastUse;
            const auto scope=editor.fontSampleScope;
            const auto regularTexture=editor.fontSamples.at("ArialMT").image.Get();
            sampleWindowWidth-=ImGui::GetStyle().ScrollbarSize;
            faceFrame();
            sampleWindowWidth=280*scale;
            faceFrame();
            const auto& cached=editor.fontSamples.at("ArialMT");
            if(!regularUsed || cached.lastUse<=regularUsed || cached.lastDrawFrame!=editor.fontSampleFrame ||
               cached.image.Get()!=regularTexture || editor.fontSampleScope!=scope || editor.fontSampleDrawn!=0)
                throw std::runtime_error("A hot font sample did not reuse its texture and update its recency");
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(centers[1].x,centers[1].y);faceFrame();
            if(hovered!=1)throw std::runtime_error("Font sample row lost its hover hit");
            io.AddMouseButtonEvent(0,true);faceFrame();io.AddMouseButtonEvent(0,false);faceFrame();
            if(picked!=1)throw std::runtime_error("Clicking a font sample selected the wrong face");
            editor.setFont(faces[picked].second);
            if(editor.styleChanges().at("fontPostScriptName")!="Arial-BoldMT" || editor.styleChanges().at("range")!=Json({6,17}))
                throw std::runtime_error("Selecting a font sample lost the chosen face or text range");
            editor.closeFontSamples();
            ImGui::ClearActiveID();std::cout<<"Font menu passed: background raster, visible row cache, hover hit, face and weight selection\n";
        }
        {
            MenuToolsPanel editor;
            const int frame=ImGui::GetFrameCount();
            const size_t limit=editor.fontSampleLimit;
            for(size_t i=0;i<limit;++i){
                auto& entry=editor.fontSamples[std::to_string(i)];
                entry.lastDrawFrame=i==0?frame:frame-1;
                entry.lastUse=++editor.fontSampleUseSerial;
            }
            editor.fontSamples.at("1").lastUse=++editor.fontSampleUseSerial;
            for(size_t i=2;i<limit;++i){
                auto oldest=editor.leastRecentlyUsedFontSample(frame);
                if(oldest==editor.fontSamples.end() || oldest->first!=std::to_string(i))
                    throw std::runtime_error("Font sample LRU evicted an active or recently used row");
                editor.fontSamples.erase(oldest);
                auto& added=editor.fontSamples[std::to_string(limit+i)];
                added.lastDrawFrame=frame;added.lastUse=++editor.fontSampleUseSerial;
            }
            if(editor.fontSamples.size()!=limit || !editor.fontSamples.count("0") || !editor.fontSamples.count("1"))
                throw std::runtime_error("Font samples exceeded capacity or lost a retained row");
            editor.fontSamples.at("1").lastDrawFrame=frame;
            if(editor.leastRecentlyUsedFontSample(frame)!=editor.fontSamples.end())
                throw std::runtime_error("Font sample LRU exposed a texture already queued for drawing");
            auto oldest=editor.leastRecentlyUsedFontSample(frame+1);
            if(oldest==editor.fontSamples.end() || oldest->first!="0")
                throw std::runtime_error("Font sample LRU retained a row after its draw frame completed");
            std::cout<<"Font sample LRU passed: hot cache hits, fixed capacity, and current-frame texture retention\n";
        }
        {
            MenuToolsPanel editor;editor.mode="typeset";
            editor.cells={{"Header","Name"},{"Two\nlines","Value"}};
            editor.tableCell=1;editor.tablePlaced=true;
            editor.loadTableStyle({{"border_style","three-line"},{"weights",{3,5}},{"alignments",{"left","right"}}});
            editor.captureTable();
            editor.selectedTablePreset="Current";
            editor.tablePresetLibrary={{"Wrapped",{{"style",{{"wrap",true},{"header",true}}}}},
                {"Plain",{{"style",{{"border_style","outer"}}}}}};
            const auto library=editor.tablePresetLibrary;
            const auto current=editor.tableStyle();
            const auto snapshot=editor.tableSnapshot;
            applyTablePreset(editor,"Wrapped",false);
            if(editor.tableStyle()!=current || editor.tableSnapshot!=snapshot || editor.tableCell!=1 ||
               !editor.tablePlaced || editor.selectedTablePreset!="Current" || !editor.undoDrafts.empty() ||
               editor.tablePresetError.find("自动换行")==std::string::npos ||
               editor.tablePresetError.find("automatic wrapping")==std::string::npos)
                throw std::runtime_error("Unsupported table preset changed the active draft or selection");
            applyTablePreset(editor,"Plain",false);
            if(editor.tableWrap || editor.selectedTablePreset!="Plain" || !editor.tablePresetError.empty() ||
               editor.tableStyle().value("border_style",std::string())!="outer" || editor.undoDrafts.size()!=1)
                throw std::runtime_error("A plain table preset was unavailable after a rejected wrapped preset");
            applyTablePreset(editor,"Wrapped",true);
            if(!editor.tableWrap || !editor.tableHeader || editor.selectedTablePreset!="Wrapped" ||
               editor.tablePresetLibrary!=library || editor.cells!=snapshot->grid || editor.tableCell!=1 ||
               editor.tableStyle().at("weights")!=current.at("weights") ||
               editor.tableStyle().at("alignments")!=current.at("alignments") || editor.undoDrafts.size()!=2)
                throw std::runtime_error("A supported wrapped preset lost the table contents or layout");
        }
        {
            MenuToolsPanel editor;editor.mode="typeset";editor.tablePlaced=true;
            editor.cells={{"Before","Two"},{"Three","Four"}};
            editor.loadTableStyle({{"wrap",true},{"row_weights",{3,5}},{"weights",{1,3}}});
            editor.captureTable();editor.selectTableCell(0,false);
            TableGrid::Grid grid(TableGrid::maxRows,std::vector<std::string>(TableGrid::maxColumns));
            for(int row=0;row<TableGrid::maxRows;++row)for(int col=0;col<TableGrid::maxColumns;++col)
                grid[row][col]=std::to_string(row)+","+std::to_string(col);
            grid.back().back()="Last\nCell";
            if(!editor.pasteTableBlock(TableClipboard::encode(grid)) || editor.cells!=grid ||
               editor.tableRowWeights.size()!=grid.size() || editor.tableRowWeights.back()!=4 ||
               editor.tableWeights.back()!=2 || std::abs(editor.tableEdges(480).back()-480.f)>.01f)
                throw std::runtime_error("Large table paste lost a cell or layout weight");
            const int last=TableGrid::index(TableGrid::maxRows-1,TableGrid::maxColumns-1);
            editor.selectTableCell(last,true);
            editor.cells.back().back()="Edited";
            editor.tableCellChanged(TableGrid::maxRows-1,TableGrid::maxColumns-1);
            editor.cancelTableCellEdit();
            if(editor.cells!=grid || editor.tableCell!=last || editor.tableEditing)
                throw std::runtime_error("Cancel did not restore the last cell of the expanded table");
            editor.changeTableStructure(false,TableGrid::maxRows-1,TableGrid::maxColumns-1,1,true);
            editor.changeTableStructure(true,TableGrid::maxRows-1,TableGrid::maxColumns-1,1,true);
            if(editor.cells!=grid)throw std::runtime_error("Expanded grid permitted growth beyond its limits");
            editor.restoreDraft(false);
            if(editor.cells!=TableGrid::Grid{{"Before","Two"},{"Three","Four"}} || editor.tableRowWeights!=std::vector<int>{3,5})
                throw std::runtime_error("A single table draft undo did not restore the old grid");
            editor.restoreDraft(true);
            if(editor.cells!=grid)throw std::runtime_error("Redo lost the expanded grid");
        }
        {
            MenuToolsPanel editor;editor.mode="typeset";editor.tablePlaced=true;
            TableGrid::Grid grid(TableGrid::maxRows,std::vector<std::string>(TableGrid::maxColumns));
            std::vector<int> rows(grid.size()),weights(grid.front().size());
            for(size_t r=0;r<grid.size();++r){
                rows[r]=int(r)+2;
                for(size_t c=0;c<grid[r].size();++c)grid[r][c]=std::to_string(r)+"\n"+std::to_string(c);
            }
            for(size_t c=0;c<weights.size();++c)weights[c]=int(c)+3;
            auto alignments=std::vector<std::string>(weights.size(),"inherit");
            alignments.front()="left";alignments.back()="right";
            editor.cells=grid;
            editor.loadTableStyle({{"wrap",true},{"header",true},{"header_bold",true},{"row_weights",rows},
                                   {"weights",weights},{"alignments",alignments}});
            editor.captureTable();
            const auto style=editor.tableStyle();
            const int source=TableGrid::index(1,0),endRow=TableGrid::maxRows-1,endColumn=TableGrid::maxColumns-1;
            editor.selectTableCell(source,false);
            if(editor.reorderTable(true,0,endRow) || editor.reorderTable(true,1,0) ||
               editor.reorderTable(false,0,TableGrid::maxColumns) || !editor.undoDrafts.empty() || editor.cells!=grid)
                throw std::runtime_error("Table reorder accepted a pinned header or outside index");
            if(!editor.reorderTable(true,1,endRow) || editor.undoDrafts.size()!=1 || editor.cells.front()!=grid.front() ||
               editor.cells[1]!=grid[2] || editor.cells.back()!=grid[1] || editor.tableRowWeights.back()!=rows[1] ||
               editor.tableRowWeights[1]!=rows[2] || editor.tableCell!=TableGrid::index(endRow,0))
                throw std::runtime_error("Table row reorder lost text, row heights, or selected cell");
            editor.restoreDraft(false);
            if(editor.cells!=grid || editor.tableStyle()!=style || editor.tableCell!=source)
                throw std::runtime_error("One row reorder undo did not restore the complete grid and selection");
            editor.restoreDraft(true);
            if(editor.cells.back()!=grid[1] || editor.tableCell!=TableGrid::index(endRow,0))
                throw std::runtime_error("Row reorder redo did not restore the moved selection");
            editor.restoreDraft(false);
            if(!editor.reorderTable(false,0,endColumn) || editor.undoDrafts.size()!=1 ||
               editor.cells.front().back()!=grid.front()[0] || editor.cells.back().front()!=grid.back()[1] ||
               editor.tableWeights[endColumn]!=weights[0] || editor.tableWeights[endColumn-1]!=weights.back() ||
               editor.tableColumnAlign[endColumn]!=1 || editor.tableColumnAlign[endColumn-1]!=3 ||
               editor.tableCell!=TableGrid::index(1,endColumn))
                throw std::runtime_error("Table column reorder lost text, column widths, alignment, or selection");
            editor.restoreDraft(false);
            if(editor.cells!=grid || editor.tableStyle()!=style || editor.tableCell!=source)
                throw std::runtime_error("One column reorder undo did not restore the complete grid and selection");
        }
        {
            MenuToolsPanel editor;editor.mode="typeset";editor.tablePlaced=true;
            editor.cells={{"a","b","c"},{"d","e","f"},{"g","h","i"}};
            editor.captureTable();
            const auto before=editor.cells;
            const ImRect bounds({100,100},{340,280});
            const float rowEdges[]={0,60,120,180},columnEdges[]={0,80,160,240};
            const auto frame=[&](ImVec2 at,int button=-1,bool available=true,bool divider=false,bool cell=false){
                io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(at.x,at.y);
                if(button>=0)io.AddMouseButtonEvent(ImGuiMouseButton_Left,button!=0);
                io.DeltaTime=1.f/60.f;ImGui::NewFrame();
                ImGui::Begin("##table-header-reorder-test",nullptr,ImGuiWindowFlags_NoSavedSettings);
                const bool moved=cell?editor.trackTableCellDrag(bounds,1.f,rowEdges,columnEdges,at,available && !divider,true,false):
                    editor.trackTableHeaderDrag(bounds,1.f,1.f,rowEdges,columnEdges,available,true,divider);
                ImGui::End();ImGui::Render();finishPlatformFrame();
                return moved;
            };
            const ImVec2 row1={90,130},row3={90,264},column1={140,90},column3={320,90};
            frame(row1);frame(row1,1);
            if(frame({90,132}) || frame({90,132},0) || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("A row header click created a reorder checkpoint");
            if(editor.tableSelectionTsv()!="a\tb\tc")
                throw std::runtime_error("A row header click did not select the entire row");
            frame(column1);frame(column1,1);frame(column1,0);
            if(editor.tableSelectionTsv()!="a\r\nd\r\ng" || !editor.undoDrafts.empty())
                throw std::runtime_error("A column click did not select the entire column without a draft change");
            frame(row1);frame(row1,1);frame(row3);
            if(editor.cells!=before || !editor.tableHeaderDrag.guide || *editor.tableHeaderDrag.guide!=180.f)
                throw std::runtime_error("A held row drag moved content early or lost its insertion guide");
            if(!frame(row3,0) || editor.cells.back()!=before.front() || editor.undoDrafts.size()!=1)
                throw std::runtime_error("Releasing the last row rail did not reorder exactly once");
            editor.restoreDraft(false);
            frame(column1);frame(column1,1);frame(column3);
            if(!frame(column3,0) || editor.cells.front()!=std::vector<std::string>{"b","c","a"} || editor.undoDrafts.size()!=1)
                throw std::runtime_error("Releasing the last column rail did not reorder exactly once");
            editor.restoreDraft(false);
            frame(row1);frame(row1,1);frame(column3);
            if(editor.tableHeaderDrag.guide || frame(column3,0) || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("The row header drag crossed into the other axis");
            frame(column1);frame(column1,1,true,true);frame(column3);
            if(frame(column3,0) || editor.tableHeaderDrag.snapshot || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("A resize-priority press also armed a reorder");
            frame(row1);frame(row1,1);frame(row3);frame(row3,-1,false);
            if(frame(row3,0) || editor.tableHeaderDrag.snapshot || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("A header drop survived focus or availability loss");
            const ImVec2 corner={310,245},opposite={215,130};
            frame(corner,-1,true,false,true);frame(corner,1,true,false,true);
            frame(opposite,-1,true,false,true);
            if(!editor.visibleTableRange().multiple() || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("Held rectangle was not visible or mutated the draft");
            frame(opposite,0,true,false,true);
            if(editor.tableSelectionTsv()!="b\tc\r\ne\tf\r\nh\ti" || !editor.clearTableSelection() ||
               editor.clearTableSelection() || editor.undoDrafts.size()!=1 ||
               editor.cells!=TableGrid::Grid{{"a","",""},{"d","",""},{"g","",""}})
                throw std::runtime_error("The rectangle copied incorrectly or did not clear in one draft change");
            editor.restoreDraft(false);
            if(editor.cells!=before || editor.tableSelectionTsv()!="b\tc\r\ne\tf\r\nh\ti")
                throw std::runtime_error("One table range Undo did not restore the cells and range");
            editor.restoreDraft(true);
            if(editor.cells!=TableGrid::Grid{{"a","",""},{"d","",""},{"g","",""}} ||
               !editor.selectedTableRange().multiple())
                throw std::runtime_error("Table range redo did not restore the cleared cells and selection");
            editor.restoreDraft(false);
            frame(corner,-1,true,false,true);frame(corner,1,true,false,true);
            frame(opposite,-1,true,false,true);frame(opposite,-1,false,false,true);
            frame(opposite,0,true,false,true);
            if(editor.tableCellDrag.snapshot || editor.tableRange.multiple() || editor.cells!=before || !editor.undoDrafts.empty())
                throw std::runtime_error("The rectangle survived focus loss or changed the draft");
            editor.selectTableCell(TableGrid::index(0,1),false);
            if(editor.tableRangeLabel()!="B1")throw std::runtime_error("Single cell range label mismatch");
            editor.tableRange={0,0,3,3};
            if(editor.tableRangeLabel()!="A1:C3")throw std::runtime_error("Multi-cell range label mismatch");
            editor.standaloneTable=true;editor.tableNativeColor=true;
            if(!editor.tableNativeTrial())throw std::runtime_error("Native table wrap must be enabled by default on sRGB standalone tables");
            {
                const std::string key="0123456789abcdef0123456789abcdef";
                HANDLE mapping=CreateFileMappingA(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,16,("Local\\151500px-menu-canvas-"+key).c_str());
                if(!mapping)throw std::runtime_error("Failed to create BGRA reference canvas test mapping");
                if(void* view=MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,16)){
                    const unsigned char bgra[16]={10,20,30,255,40,50,60,255,70,80,90,255,100,110,120,255};
                    std::memcpy(view,bgra,16);UnmapViewOfFile(view);
                }
                const bool accepted=editor.loadCanvas({{"mapping",key},{"width",2},{"height",2},{"reference",true},{"pixel_format","bgra"}});
                const bool rejectedPng=editor.loadCanvas({{"mapping",key},{"width",2},{"height",2},{"reference",true},{"encoding","png"},{"bytes",16},{"pixel_format","bgra"}});
                CloseHandle(mapping);
                if(!accepted || rejectedPng)throw std::runtime_error("loadCanvas BGRA reference handling failed");
                editor.clearPreview();
            }
            {
                // Single-layer mixed-color individual editing + reset
                MenuToolsPanel mixed;mixed.active=mixed.ready=true;mixed.mode="typeset";mixed.revision="mix:1";
                mixed.scopedStyles=mixed.advancedTypography=mixed.textRgb=true;
                mixed.setDraft("RedBlueRed");
                mixed.styleDraft={};
                mixed.styleDraft.source["color"]={{0,3,"#FF0000"},{3,7,"#0055FF"},{7,11,"#FF0000"}};
                const auto groups=mixed.collectMixedColorGroups();
                if(groups.size()!=2 || groups[0].hex!="#FF0000" || groups[0].spanCount!=2 || groups[1].hex!="#0055FF")
                    throw std::runtime_error("Mixed color groups collection mismatch");
                mixed.applyMixedColorToSpans(groups[0].spans,EditorColorPicker::RGB{16,180,96},true);
                if(mixed.styleDraft.current("color",{0,3},MenuToolsPanel::displayStyle)!="#10B460" ||
                   mixed.styleDraft.current("color",{7,10},MenuToolsPanel::displayStyle)!="#10B460" ||
                   mixed.styleDraft.current("color",{3,7},MenuToolsPanel::displayStyle)!="#0055FF")
                    throw std::runtime_error("Mixed color edit leaked into unrelated spans");
                mixed.applyMixedColorToSpans(groups[0].spans,std::nullopt,true);
                if(mixed.styleDraft.current("color",{0,3},MenuToolsPanel::displayStyle)!="#FF0000")
                    throw std::runtime_error("Mixed color reset did not restore source color");
                // Multi-selected text layers: cross-layer mixed color edit + undo
                MenuToolsPanel multi;multi.active=multi.ready=true;multi.mode="typeset";multi.revision="multi:1";
                multi.multiText=multi.scopedStyles=multi.advancedTypography=multi.textRgb=true;
                MenuToolsPanel::MultiTextLayer l0,l1;
                l0.layerId=10;l0.name="Title";l0.source=l0.sourceDisplay=l0.draftText=l0.styleAnchor="AB";
                l0.styles.source["color"]={{0,1,"#FF0000"},{1,3,"#0055FF"}};
                l1.layerId=11;l1.name="Sub";l1.source=l1.sourceDisplay=l1.draftText=l1.styleAnchor="CD";
                l1.styles.source["color"]={{0,3,"#FF0000"}};
                multi.multiLayers={l0,l1};multi.multiLayerFocus=-1;multi.refreshMultiAggregatedStyles();
                const auto mg=multi.collectMixedColorGroups();
                if(mg.size()!=2 || mg[0].hex!="#FF0000" || mg[0].layerCount!=2 || mg[0].spanCount!=2 || mg[1].layerCount!=1)
                    throw std::runtime_error("Multi-layer mixed color aggregation mismatch");
                multi.applyMixedColorToSpans(mg[0].spans,EditorColorPicker::RGB{20,160,80},true);
                if(multi.multiModifiedCount()!=2 ||
                   multi.multiLayers[0].styles.current("color",{0,1},MenuToolsPanel::displayStyle)!="#14A050" ||
                   multi.multiLayers[0].styles.current("color",{1,2},MenuToolsPanel::displayStyle)!="#0055FF" ||
                   multi.multiLayers[1].styles.current("color",{0,2},MenuToolsPanel::displayStyle)!="#14A050")
                    throw std::runtime_error("Multi-layer mixed color apply failed");
                multi.restoreDraft(false);
                if(multi.multiModifiedCount()!=0)
                    throw std::runtime_error("Multi-layer undo did not restore clean state");
            }
            ImGui::ClearActiveID();
            std::cout<<"Table headers, cell ranges, BGRA reference canvas, native wrap default, mixed colors, and multi-text passed\n";
        }
        for(bool navigationOnly:{true,false}){
            MenuToolsPanel editor;editor.active=editor.ready=true;editor.mode="typeset";editor.revision="box";
            editor.canvasTextFrame=editor.canvasWrap=true;
            editor.boxShiftSupported=true;
            editor.sourceStyles=Json{{"size","12"}};editor.extendedTypography=true;
            editor.advancedTypography=editor.paragraphIndentsSupported=editor.paragraphAlignmentSupported=true;
            editor.kerningSupported=editor.openTypeSupported=true;
            editor.textBox={.25f,.25f,.70f,.65f};editor.sourceBoxSize=editor.draftBoxSize={144,128};
            editor.setDraft("Text frame contents");editor.textDirty=false;
            const std::array<unsigned char,16> tex={255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255};
            if(!editor.loadPixels(2,2,tex.data()))throw std::runtime_error("Text frame fixture texture failed");
            io.DeltaTime=1.f/60.f;ImGui::NewFrame();
            ImGui::Begin("##cell-clip-test",nullptr,ImGuiWindowFlags_NoSavedSettings);
            char sample[24]="cell";
            MenuControls::gridCellInput("##cell",sample,sizeof(sample),{113,31},5,13,ImGui::GetColorU32(ImGuiCol_Text),
                /*allowNewline=*/false,/*multipleLines=*/false);
            const auto inputBounds=ImGui::GetItemRectSize();
            ImGui::End();ImGui::Render();finishPlatformFrame();
            if(inputBounds.x!=113 || inputBounds.y>31.01f)
                throw std::runtime_error("Inline table editor exceeds its own cell");
            float windowWidth=780,windowHeight=420;
            bool tableDragFixture=false;
            auto boxFrame=[&](){
                io.DeltaTime=1.f/60.f;ImGui::NewFrame();ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
                ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);ImGui::SetNextWindowSize({windowWidth*scale,windowHeight*scale});
                ImGui::Begin("##resize-text-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
                if(tableDragFixture && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern|ImGuiDragDropFlags_SourceNoPreviewTooltip)){
                    ImGui::SetDragDropPayload("TYPESET_TABLE",nullptr,0);ImGui::EndDragDropSource();
                }
                editor.draw(scale,{0,0},true,true,photoshopPasteboardColor());ImGui::End();ImGui::Render();finishPlatformFrame();
            };
            boxFrame();boxFrame();ImGuiWindow* frame=nullptr;ImGuiWindow* body=nullptr;
            ImGuiWindow* properties=nullptr;ImGuiWindow* options=nullptr;ImGuiWindow* canvas=nullptr;ImGuiWindow* toolbar=nullptr;
            ImGuiWindow* characterBar=nullptr;
            for(auto* child:GImGui->Windows)if(strstr(child->Name,"##resize-text-test/")){
                if(strstr(child->Name,"##draft"))frame=child;
                const auto* name=strrchr(child->Name,'/');
                if(name && strncmp(name,"/##caps-tools_",14)==0)toolbar=child;
                if(strstr(child->Name,"##text-body") && !strstr(child->Name,"##text-options"))body=child;
                if(strstr(child->Name,"##layout-typography"))properties=child;
                if(strstr(child->Name,"##layout-character-bar"))characterBar=child;
                if(strstr(child->Name,"##text-options"))options=child;
                if(strstr(child->Name,"##layout-canvas") && !strstr(child->Name,"##draft"))canvas=child;
            }
            editor.textRgb=true;
            for(const auto size:{ImVec2{1920,1080},ImVec2{780,420}}){
                windowWidth=size.x;windowHeight=size.y;
                boxFrame();boxFrame();
                ImGuiWindow* dock=nullptr;
                for(auto* child:GImGui->Windows)if(child->Active && strstr(child->Name,"##resize-text-test/") &&
                   strstr(child->Name,"##layout-ink"))dock=child;
                if(!dock || !properties || !body || !canvas || dock->Pos.y<properties->Rect().Max.y ||
                   dock->Rect().Max.x>=canvas->Pos.x || std::abs(dock->Rect().Max.y-body->Rect().Max.y)>2*scale ||
                   dock->ScrollMax.y>1 || dock->ScrollMax.x>1 || editorColors.dockWheel.squareBounds.bottom<=editorColors.dockWheel.squareBounds.top)
                {
                    std::cerr<<"picker viewport "<<windowWidth<<"x"<<windowHeight<<" scale "<<scale<<" square "<<editorColors.dockWheel.squareBounds.bottom<<"\n";
                    for(auto* w:{properties,dock,body,canvas})if(w)
                        std::cerr<<w->Name<<" pos "<<w->Pos.x<<","<<w->Pos.y<<" end "<<w->Rect().Max.x<<","<<w->Rect().Max.y<<" scroll "<<w->ScrollMax.x<<","<<w->ScrollMax.y<<"\n";
                    throw std::runtime_error("Text picker must fit under scrolling paragraph controls at bottom left");
                }
            }
            editor.textRgb=false;boxFrame();boxFrame();
            // The compact list controls may fit without a scrollbar. Exercise
            // actual overflow in a shorter viewport, then restore the fixture.
            const auto scrollableProperties=[&](){
                const float originalHeight=windowHeight;
                const int tool=editor.directTextTool;
                editor.directTextTool=4;
                windowHeight=270;boxFrame();boxFrame();
                const bool scrolled=properties->ScrollMax.y>0 && options->ScrollMax.y>0 &&
                    options->Rect().Max.y<body->Rect().Max.y && body->ScrollMax.y<=1;
                if(!scrolled)std::cerr<<"short viewport: properties="<<properties->ScrollMax.y<<" options="<<options->ScrollMax.y<<" body="<<body->ScrollMax.y<<"\n";
                editor.directTextTool=tool;
                windowHeight=originalHeight;boxFrame();boxFrame();
                return scrolled;
            };
            if(!frame||!body||!properties||!options||!canvas||!toolbar || !scrollableProperties() || options->Pos.y+options->Size.y>=body->Pos.y+body->Size.y){
                for(auto* w:GImGui->Windows)if(w->Active && strstr(w->Name,"##resize-text-test/"))
                    std::cerr<<w->Name<<" y="<<w->Pos.y<<" h="<<w->Size.y<<" scroll="<<w->ScrollMax.y<<"\n";
                throw std::runtime_error("Typeset did not leave separate space for the scrollable properties and pinned action");
            }
            if(!characterBar || characterBar->Rect().Max.y>canvas->Pos.y || std::abs(characterBar->Pos.x-canvas->Pos.x)>1)
                throw std::runtime_error("Character fields must stay above the canvas");
            ImGuiWindow* findBar=nullptr;
            for(auto* w:GImGui->Windows)if(w->Active && strstr(w->Name,"##resize-text-test/") && strstr(w->Name,"##canvas-find-bar"))findBar=w;
            if(!findBar || findBar->Pos.y<canvas->Rect().Max.y || findBar->Rect().Max.y>body->Rect().Max.y+1 ||
               std::abs(findBar->Pos.x-canvas->Pos.x)>1)throw std::runtime_error("Find and replace must sit below the canvas");
            canvas->Scroll={150*scale,60*scale};
            ImGui::SetScrollX(canvas,150*scale);
            ImGui::SetScrollY(canvas,60*scale);
            boxFrame();
            if(canvas->Scroll.x!=0 || canvas->Scroll.y!=0 ||
               std::abs(body->Pos.x-canvas->Rect().Max.x)>menuControlPadding*scale+2)
                throw std::runtime_error("Typeset canvas viewport shifted away from the options");
            if(navigationOnly){
                const auto movePointer=[&](ImVec2 point){io.AddMousePosEvent(point.x,point.y);boxFrame();};
                const auto leftButton=[&](bool down){io.AddMouseButtonEvent(0,down);boxFrame();};
                const ImVec2 inside=frame->Rect().GetCenter(),outside={canvas->InnerClipRect.Min.x+2*scale,inside.y};
                io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);movePointer(inside);
                if(editor.canvasTextActive || editor.canvasCursor!=ImGuiMouseCursor_TextInput || GImGui->PlatformImeData.WantTextInput)
                    throw std::runtime_error("Hovering the body must show only an I-beam");
                io.AddKeyEvent(ImGuiKey_Space,true);boxFrame();
                if(editor.navigationPointer!=CanvasPointer::hand)throw std::runtime_error("Space did not show the open hand");
                leftButton(true);
                if(editor.navigationPointer!=CanvasPointer::grabbing)throw std::runtime_error("Dragging did not close the hand");
                movePointer({inside.x+16*scale,inside.y+4*scale});leftButton(false);
                io.AddKeyEvent(ImGuiKey_Space,false);boxFrame();
                if(editor.canvasPan.x<15*scale || editor.canvasTextActive)
                    throw std::runtime_error("Space-drag over text did not pan in browse mode");
                editor.canvasPan={};boxFrame();movePointer(inside);leftButton(true);leftButton(false);
                if(!editor.canvasTextActive || !GImGui->PlatformImeData.WantTextInput)
                    throw std::runtime_error("Clicking the body did not start text input");
                io.AddKeyEvent(ImGuiKey_Z,true);io.AddInputCharactersUTF8("z中");boxFrame();
                io.AddKeyEvent(ImGuiKey_Z,false);boxFrame();
                if(std::string(editor.draft).find("z中")==std::string::npos || editor.canvasZoom!=1)
                    throw std::runtime_error("Editing consumed the canvas shortcut or dropped text");
                movePointer(outside);leftButton(true);leftButton(false);boxFrame();
                if(editor.canvasTextActive || GImGui->PlatformImeData.WantTextInput)
                    throw std::runtime_error("Clicking canvas space kept the body in text entry");
                const std::string savedDraft=editor.draft;
                io.AddKeyEvent(ImGuiKey_F,true);boxFrame();
                if(editor.navigationPointer!=CanvasPointer::focus)throw std::runtime_error("F did not show the focus cursor");
                io.AddKeyEvent(ImGuiKey_F,false);boxFrame();
                if(editor.canvasZoom<=1 || editor.canvasTextActive)
                    throw std::runtime_error("F did not frame the text from browse mode");
                const float focusedZoom=editor.canvasZoom;
                io.AddKeyEvent(ImGuiKey_Z,true);boxFrame();
                if(editor.navigationPointer!=CanvasPointer::zoom)throw std::runtime_error("Z did not show the magnifier");
                leftButton(true);leftButton(false);
                io.AddKeyEvent(ImGuiKey_Z,false);boxFrame();
                if(editor.canvasZoom<=focusedZoom || editor.canvasTextActive || editor.draft!=savedDraft)
                    throw std::runtime_error("Z-click did not zoom independently of the body");
                editor.scopedStyles=true;
                const auto beforePan=editor.canvasPan;
                const float beforeZoom=editor.canvasZoom;
                io.AddKeyEvent(ImGuiKey_R,true);boxFrame();
                if(editor.navigationPointer!=CanvasPointer::rotate)throw std::runtime_error("R did not show its own cursor");
                leftButton(true);movePointer({outside.x+24*scale,outside.y+18*scale});
                io.AddKeyEvent(ImGuiMod_Shift,true);boxFrame();
                if(std::abs(std::remainder(editor.canvasAngle,15.f))>.001f)throw std::runtime_error("Shift rotation did not snap");
                io.AddKeyEvent(ImGuiMod_Shift,false);boxFrame();
                leftButton(false);io.AddKeyEvent(ImGuiKey_R,false);boxFrame();
                if(editor.canvasAngle==0 || editor.canvasTextActive || editor.draft!=savedDraft)
                    throw std::runtime_error("R-drag did not rotate independently of the body");
                const auto anchor=CanvasViewTransform({},-editor.canvasAngle).apply(editor.canvasPan);
                if(editor.canvasZoom!=beforeZoom || std::hypot(anchor.x-beforePan.x,anchor.y-beforePan.y)>.01f ||
                    CanvasViewTransform::turn({30,0},{-30,0},5)!=0 ||
                    std::abs(CanvasViewTransform::turn({70,0},{0,70},5)-90)>.001f)
                    throw std::runtime_error("Rotation moved the viewport pivot, changed scale or flipped across the center");
                for(UINT dpi:{96u,192u}){
                    std::set<HCURSOR> cursors;
                    for(const auto tool:{CanvasPointer::focus,CanvasPointer::zoom,CanvasPointer::rotate,CanvasPointer::hand,CanvasPointer::grabbing}){
                        const auto handle=canvasNavigationCursor(tool,dpi);
                        if(!handle || !cursors.insert(handle).second || canvasNavigationCursor(tool,dpi)!=handle)
                            throw std::runtime_error("Navigation cursor is missing, shared or uncached");
                    }
                }
                ImGui::ClearActiveID();
                std::cerr<<"Typeset browse, text input, F/Z/R and Space-drag passed\n";
                continue;
            }
            const auto activateIcon=[&](ImGuiWindow* child,const char* group,int index,const char* label){
                const ImGuiID groupID=child==toolbar?ImHashStr(group,0,toolbar->GetID("##canvas-toolbar")):
                    child==characterBar?ImHashStr(group,0,characterBar->GetID("##character-fields")):child->GetID(group);
                ImGui::ActivateItemByID(ImHashStr(label,0,ImHashData(&index,sizeof(index),groupID)));boxFrame();
            };
            activateIcon(toolbar,"##canvas-zoom",1,"放大");
            if(editor.canvasZoom<=1)throw std::runtime_error("Typeset zoom icon did not activate");
            editor.canvasPan={10,20};activateIcon(toolbar,"##canvas-zoom",2,"适合窗口");
            if(editor.canvasZoom!=1 || editor.canvasPan.x || editor.canvasPan.y)
                throw std::runtime_error("Fit icon did not reset the canvas view");
            activateIcon(toolbar,"##canvas-region-zoom",0,"框选放大");
            if(!editor.canvasZoomMode)throw std::runtime_error("Canvas region zoom did not activate");
            const ImVec2 zoomStart={frame->Pos.x+frame->Size.x-4*scale,frame->Pos.y+frame->Size.y-4*scale};
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(zoomStart.x,zoomStart.y);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();
            if(!editor.canvasZoomDragging || editor.resizeHandle || editor.canvasPanning)
                throw std::runtime_error("Region zoom did not own the canvas drag");
            io.AddMousePosEvent(zoomStart.x-32*scale,zoomStart.y-24*scale);boxFrame();
            io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.canvasZoomMode || editor.canvasZoomDragging || editor.canvasZoom<=1 ||
               editor.draftBoxSize!=editor.sourceBoxSize || std::string(editor.draft)!="Text frame contents")
                throw std::runtime_error("Region zoom did not preserve the draft on reverse drag");
            activateIcon(toolbar,"##canvas-zoom",2,"适合窗口");
            editor.tableCanvas={480,320,72};editor.cells={{"first","second"},{"third","fourth"}};
            {
                auto wrapped=std::make_unique<MenuToolsPanel>();
                auto& t=*wrapped;
                t.mode="typeset";t.scopedStyles=true;t.canvasWrap=true;t.textTab=3;
                t.sourceDisplay="\nAlpha Alpha\n";
                std::snprintf(t.draft,sizeof(t.draft),"%s",t.sourceDisplay.c_str());
                t.styleDraft.set("size",{1,6},14);t.styleDraft.set("size",{7,12},16);
                if(!t.layoutLocalDraft(60,300,14,false,IM_COL32_WHITE))
                    throw std::runtime_error("Missing wrapped split test layout");
                ++t.draftGeneration;
                if(t.breakWrappedLinesForSplit())throw std::runtime_error("Split used stale draft metrics");
                --t.draftGeneration;
                if(!t.breakWrappedLinesForSplit() || std::string(t.draft)!="\nAlpha\nAlpha\n" ||
                   t.findSourceOrigins!=std::vector<int>({0,1,2,3,4,5,6,7,8,9,10,11,12,13}))
                    throw std::runtime_error("Wrapped split lost mixed styles or surrounding blank lines");
                t.changedText();
                std::snprintf(t.grouping,sizeof(t.grouping),"1，2，3，4");
                if(t.computeLocalSplitRanges()!=std::vector<std::array<int,2>>{{1,6},{7,12}})
                    throw std::runtime_error("Split preview disagreed with trailing blank line groups");
                t.grouping[0]=0;
                t.sourceDisplay="\xEF\xBB\xBF\nAlpha Alpha\n\xE3\x80\x80\xC2\xA0";
                std::snprintf(t.draft,sizeof(t.draft),"%s",t.sourceDisplay.c_str());
                t.findSourceOrigins.clear();t.findOriginAnchor.clear();
                t.draftBoxSize={60,300};t.boxFontPixels=14;t.docPxPerPt=1;
                t.styleDraft={};t.styleDraft.set("size",{4,9},14);t.styleDraft.set("size",{10,15},16);
                if(!t.computeLocalSplitRanges().empty() || !t.breakWrappedLinesForSplit() ||
                   t.computeLocalSplitRanges()!=std::vector<std::array<int,2>>{{4,9},{10,15}} ||
                   t.findSourceOrigins.size()!=17 || t.findSourceOrigins[8]!=8)
                    throw std::runtime_error("Split should rebuild current wrapped rows and skip Unicode blank paragraphs");
            }
            // The split inputs must use the same shaped glyphs for paint, caret and edits.
            const auto priorGroupStyles=editor.styleDraft;
            const bool priorScopedStyles=editor.scopedStyles;
            editor.scopedStyles=true;editor.styleDraft.set("size",{5,10},8);
            editor.styleDraft.set("size",{10,19},4);
            editor.styleDraft.set("color",{5,10},Json::array({220,30,20}));
            editor.styleDraft.set("color",{10,19},Json::array({15,55,210}));
            editor.textTab=3;editor.groupFields={{0,4},{5,19}};editor.groupDraft=editor.draft;editor.groupRule=editor.splitRule();
            // Paragraph groups keep source metrics when the viewport is zoomed.
            const float originalZoom=editor.canvasZoom;
            editor.boxFontPixels=24;editor.docPxPerPt=2;
            boxFrame();boxFrame();
            auto& paragraphGroup=editor.groupLayouts.at(1);
            if(!paragraphGroup.ready || paragraphGroup.width!=288 || paragraphGroup.em!=24 ||
               paragraphGroup.pxPerPt!=2 || paragraphGroup.rows.empty())
                throw std::runtime_error("Split padding changed the source paragraph width");
            const auto shaped=paragraphGroup.rows.front().text;
            editor.canvasZoom=originalZoom*.75f;boxFrame();
            if(paragraphGroup.rows.empty() || paragraphGroup.rows.front().text.Get()!=shaped.Get())
                throw std::runtime_error("Viewport zoom needlessly reflowed a split paragraph");
            editor.canvasZoom=originalZoom;editor.boxFontPixels=editor.docPxPerPt=0;
            boxFrame();boxFrame();std::vector<ImGuiWindow*> groups;
            for(auto* w:GImGui->Windows)if(w->Active && strstr(w->Name,"##resize-text-test/") && strstr(w->Name,"##group-text")){
                if(!strstr(w->Name,"##layout-canvas"))throw std::runtime_error("Split input escaped the canvas");
                groups.push_back(w);
            }
            std::sort(groups.begin(),groups.end(),[](auto* a,auto* b){return a->Pos.y<b->Pos.y;});
            if(groups.size()!=2 || groups[0]->Rect().Max.y>groups[1]->Pos.y)throw std::runtime_error("Split canvas needs two independent nonoverlapping inputs");
            const auto& split=editor.groupLayouts.at(1);
            if(!split.ready || split.rows.empty())throw std::runtime_error("Missing styled split layout");
            auto& run=*split.rows.front().text.Get();
            float large=0,small=0;
            Microsoft::WRL::ComPtr<IUnknown> largeInk,smallInk;
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> red,blue;
            if(FAILED(run.GetFontSize(1,&large)) || FAILED(run.GetFontSize(6,&small)) ||
               std::abs(large-2*small)>.01f || FAILED(run.GetDrawingEffect(1,largeInk.GetAddressOf())) ||
               FAILED(run.GetDrawingEffect(6,smallInk.GetAddressOf())) || !largeInk || !smallInk ||
               FAILED(largeInk.As(&red)) || FAILED(smallInk.As(&blue)) ||
               red->GetColor().r<.8f || blue->GetColor().b<.8f)
                throw std::runtime_error("Split layout lost scoped sizes or colors");
            MenuToolsPanel::GroupLayout narrow,wide;
            if(!editor.shapeGroup(narrow,{5,19},large*1.25f,split.em) ||
               !editor.shapeGroup(wide,{5,19},large*20.f,split.em) ||
               narrow.rows.front().bottom<=wide.rows.front().bottom)
                throw std::runtime_error("A narrow split group did not wrap at its own width: "+
                    std::to_string(large)+"/"+std::to_string(narrow.rows.front().bottom)+"/"+std::to_string(wide.rows.front().bottom));
            const auto splitPointAt=[&](int index){
                float x=0,y=0;DWRITE_HIT_TEST_METRICS hit{};
                if(FAILED(run.HitTestTextPosition(index,FALSE,&x,&y,&hit)))throw std::runtime_error("Split caret position unavailable");
                const float hitY=groups[1]->Pos.y+split.rows.front().y+y+hit.height*.5f;
                if(hitY<groups[1]->InnerClipRect.Min.y || hitY>=groups[1]->InnerClipRect.Max.y)
                    throw std::runtime_error("Split test glyph center is outside its visible input");
                // ImGui floors mouse coordinates. Keep the chosen pixel on
                // this caret even with 4 px text and fractional glyph widths.
                return ImVec2{std::round(groups[1]->Pos.x+split.rows.front().x+x),std::round(hitY)};
            };
            const auto dragStart=splitPointAt(1),dragEnd=splitPointAt(3),splitPoint=splitPointAt(2);
            io.MouseClickedTime[0]=-DBL_MAX;
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
            io.AddMousePosEvent(dragStart.x,dragStart.y);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();io.AddMousePosEvent(dragEnd.x,dragEnd.y);boxFrame();
            io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.selectionStart!=6 || editor.selectionEnd!=8)throw std::runtime_error("Split selection missed the shaped range "+Json{
                {"start",editor.selectionStart},{"end",editor.selectionEnd},{"picked",editor.pickingGroup},{"anchor",editor.groupAnchor},
                {"large",large},{"width",split.width},{"left",groups[1]->Pos.x},{"top",groups[1]->Pos.y},
                {"fromX",dragStart.x},{"fromY",dragStart.y},{"toX",dragEnd.x},{"toY",dragEnd.y},
                {"active",editor.groupFieldActive}}.dump());
            io.MouseClickedTime[0]=-DBL_MAX;
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(splitPoint.x,splitPoint.y);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();io.AddMouseButtonEvent(0,false);boxFrame();
            const auto undoBeforeGroupTyping=editor.undoDrafts.size();
            io.AddInputCharactersUTF8("X");boxFrame();boxFrame();
            io.AddInputCharactersUTF8("Y");boxFrame();boxFrame();
            if(editor.undoDrafts.size()!=undoBeforeGroupTyping+1)throw std::runtime_error("Continuous split typing undo mismatch: "+Json{
                {"before",undoBeforeGroupTyping},{"after",editor.undoDrafts.size()},{"caret",editor.cursorPos},
                {"typingCaret",editor.typingCaret},{"typingWidget",editor.typingWidget},{"active",ImGui::GetActiveID()},
                {"first",editor.selectionStart},{"last",editor.selectionEnd},{"draft",editor.draft}}.dump());
            if(!editor.groupFieldActive || std::string(editor.draft).rfind("Text ",0)!=0 || std::string(editor.draft)!="Text frXYame contents")
                throw std::runtime_error("Typing in the second canvas group changed the wrong range");
            const auto groupedText=std::string(editor.draft);
            io.AddKeyEvent(ImGuiKey_Enter,true);boxFrame();
            io.AddKeyEvent(ImGuiKey_Enter,false);boxFrame();
            if(editor.undoDrafts.size()!=undoBeforeGroupTyping+2 || std::string(editor.draft)!="Text frXY\name contents")
                throw std::runtime_error("A group line break must start a separate undo step");
            if(!editor.hasSplitFields() || editor.groupFields.size()!=2 || editor.groupFields[0]!=std::array<int,2>{0,9} ||
               editor.groupFields[1]!=std::array<int,2>{10,22} || !editor.groupFieldActive || editor.cursorPos!=10)
                throw std::runtime_error("Pressing Enter in a split group must split live and move focus to the new box "+
                    Json{{"groups",editor.groupFields},{"focus",editor.groupFieldActive},{"cursor",editor.cursorPos}}.dump());
            editor.restoreDraft(false);ImGui::ClearActiveID();editor.focusGroupAfterPaste=1;boxFrame();boxFrame();
            if(editor.draft!=groupedText || !editor.groupFieldActive)
                throw std::runtime_error("Undoing a structural edit must retain the preceding typed cluster and range");
            const int secondEnd=editor.groupFields[1][1];
            editor.replaceSplitFields({{0,4},{5,6},{6,secondEnd}});
            boxFrame();boxFrame();
            if(!editor.hasSplitFields() || editor.groupFields.size()!=3 || editor.draft!=groupedText || !editor.groupFieldActive)
                throw std::runtime_error("Live regrouping did not split cleanly while keeping active focus");
            editor.selectionStart=6;editor.selectionEnd=8;
            editor.replaceSplitFields({{0,4},{5,secondEnd}});
            editor.applyPendingSplitFields();
            if(editor.pendingGroupGeneration!=editor.draftGeneration)throw std::runtime_error("Selected range lost the pending split");
            if(!editor.hasSplitFields() || editor.groupFields.size()!=3 || editor.draft!=groupedText || !editor.groupFieldActive)
                throw std::runtime_error("Regrouping with an active text selection must defer until selection ends");
            ImGui::ClearActiveID();boxFrame();boxFrame();
            if(editor.groupFields.size()!=2 || editor.draft!=groupedText)
                throw std::runtime_error("The deferred split did not apply cleanly after leaving the input");
            editor.restoreDraft(false);ImGui::ClearActiveID();
            if(!editor.hasSplitFields() || editor.groupFields[1][1]!=19)throw std::runtime_error("Undo lost the split canvas");
            editor.styleDraft=priorGroupStyles;editor.scopedStyles=priorScopedStyles;
            editor.textTab=0;editor.restoreDraftFocus=false;editor.groupFields.clear();
            if(std::string(editor.draft)!="Text frame contents")throw std::runtime_error("Undo did not restore grouped text");
            editor.pending=false;editor.textDirty=false;boxFrame();
            editor.captureTable();boxFrame();boxFrame();
            if(!scrollableProperties() || editor.textTab!=0)
                throw std::runtime_error("The permanent inspector groups must scroll independently of the canvas");
            if(editor.tablePlaced || editor.canWriteTable(true))
                throw std::runtime_error("Unplaced table was eligible for writing");
            const auto drop=MenuToolsPanel::tableDropPosition({390,173},{50,45},{260,256},.5f);
            if(drop.x!=1 || drop.y!=1)throw std::runtime_error("Table drop escaped the document");
            activateIcon(toolbar,"##table-inspector",0,"表格");boxFrame();
            ImGuiWindow* tableProperties=nullptr;ImGuiWindow* tableOptions=nullptr;
            for(auto* w:GImGui->Windows)if(w->Active && strstr(w->Name,"##resize-text-test/") && strstr(w->Name,"##table-properties")){
                if(strstr(w->Name,"##table-options"))tableOptions=w;
                else tableProperties=w;
            }
            if(!tableOptions || !tableProperties || !editor.tableInspector || editor.tablePlaced)throw std::runtime_error("Opening table properties must preserve the canvas");
            ImGui::ActivateItemByID(tableProperties->GetID("新建表格"));boxFrame();boxFrame();
            if(!editor.tablePlaced || editor.tableCell!=0 || (editor.tableSize().x!=220 || editor.tableSize().y!=64))
                throw std::runtime_error("Table placement did not expose the first cell");
            ImGui::ClearActiveID();editor.selectTableCell(0,false);
            if(editor.pending && editor.pendingAction!="text.preview")
                throw std::runtime_error("Unexpected request before combined preview fixture: "+editor.pendingAction);
            editor.pending=false;editor.textDirty=false;boxFrame();
            // Inserting the native control must keep the original input alive on its canvas.
            editor.tablePosition={1,1};editor.captureTable();
            editor.selectTableCell(0,true);boxFrame();boxFrame();
            frame=nullptr;
            for(auto* w:GImGui->Windows)if(w->Active && strstr(w->Name,"##resize-text-test/") && strstr(w->Name,"##layout-canvas") && strstr(w->Name,"##draft"))frame=w;
            if(!frame)throw std::runtime_error("Placed table hid the current text input");
            // At high DPI the table header and the paragraph resize handles can cover
            // different parts of this small fixture. Click exposed text as a user would.
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
            bool foundText=false;
            for(float y:{.85f,.12f,.28f,.72f,.91f}){
                for(float x:{.12f,.85f,.5f,.05f,.95f}){
                    io.AddMousePosEvent(frame->Pos.x+frame->Size.x*x,frame->Pos.y+frame->Size.y*y);boxFrame();
                    if(editor.canvasCursor==ImGuiMouseCursor_TextInput){foundText=true;break;}
                }
                if(foundText)break;
            }
            if(!foundText)throw std::runtime_error("Placed table covered the entire editable text frame");
            io.AddMouseButtonEvent(0,true);boxFrame();io.AddMouseButtonEvent(0,false);boxFrame();
            io.AddInputCharactersUTF8("X");boxFrame();boxFrame();
            if(!editor.tablePlaced || std::string(editor.draft).find('X')==std::string::npos || editor.cells[0][0]!="first")
                throw std::runtime_error("Click from a table cell to the text frame: "+Json{{"draft",editor.draft},{"cells",editor.cells},{"cell",editor.tableCell},{"textActive",editor.canvasTextActive},{"cursor",editor.canvasCursor},{"framePos",{frame->Pos.x,frame->Pos.y}},{"frameSize",{frame->Size.x,frame->Size.y}},{"hover",GImGui->HoveredWindow?GImGui->HoveredWindow->Name:""}}.dump());
            editor.restoreDraft(false);ImGui::ClearActiveID();
            if(!editor.tablePlaced || std::string(editor.draft)!="Text frame contents")
                throw std::runtime_error("Undoing frame input: "+Json{{"placed",editor.tablePlaced},{"draft",editor.draft}}.dump());
            editor.pending=false;editor.textDirty=false;
            editor.setDraft("Text frame contents");editor.textDirty=false;ImGui::ClearActiveID();boxFrame();
            activateIcon(options,"##tidy-case",0,"全文大写");
            if(!editor.pending || testedMenuToolRequest.at("args").at("operation")!="upper")
                throw std::runtime_error("Uppercase did not apply in one click: "+testedMenuToolRequest.dump());
            const auto tidyRequest=editor.request;
            const Json tidyReply={{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",tidyRequest},{"action","text.preview"},{"ok",true},
                {"result",{{"plan_id","inline-tidy"},{"preview","TEXT FRAME CONTENTS"},{"value","TEXT FRAME CONTENTS"},{"kind","replace"},{"count",1}}}};
            editor.receive(tidyReply);
            if(editor.textTab!=0 || editor.directTextTool!=-1 || std::string(editor.draft)!="TEXT FRAME CONTENTS" ||
                !editor.tablePlaced || editor.cells[0][0]!="first")
                throw std::runtime_error("Inline text operation: "+Json{{"draft",editor.draft},{"pending",editor.pending},{"tool",editor.directTextTool},{"error",editor.error}}.dump());
            editor.restoreDraft(false);
            editor.applyToTextFrame(2);auto staleReply=tidyReply;staleReply["request"]=editor.request;
            editor.changedText();editor.receive(staleReply);
            if(editor.directTextTool!=-1 || std::string(editor.draft)!="Text frame contents" || !editor.tablePlaced)
                throw std::runtime_error("A stale text result changed the draft");
            editor.pending=false;editor.textDirty=false;editor.restoreDraftFocus=false;ImGui::ClearActiveID();boxFrame();
            auto textPlan=editor.planId,textKind=editor.resultKind,textResult=editor.resultValue;
            editor.planId="text-and-table";editor.resultKind="replace";editor.resultValue="Edited contents";
            ImGui::ActivateItemByID(body->GetID("应用文字和表格"));boxFrame();
            if(!editor.pending || editor.pendingAction!="text.table" ||
               testedMenuToolRequest.at("args").at("plan_id")!="text-and-table" ||
               testedMenuToolRequest.at("args").at("cells")!=Json(editor.cells) ||
               !testedMenuToolRequest.at("args").contains("position"))
                throw std::runtime_error("Combined submit failed: "+Json{{"pending",editor.pending},{"action",editor.pendingAction},{"plan",editor.planId},{"table",editor.canWriteTable(true)},{"tab",editor.textTab},{"request",testedMenuToolRequest}}.dump());
            editor.pending=false;editor.planId=textPlan;editor.resultKind=textKind;editor.resultValue=textResult;
            editor.restoreDraft(false);
            if(editor.tablePlaced || std::string(editor.draft)!="Text frame contents")throw std::runtime_error("Undo placement lost the text draft");
            editor.restoreDraft(true);
            if(!editor.tablePlaced || editor.cells[1][0]!="third")throw std::runtime_error("Redo placement lost table contents");
            ImGui::ClearActiveID();editor.selectTableCell(0,false);boxFrame();
            ImGui::ActivateItemByID(tableOptions->GetID("在下方添加行"));boxFrame();
            if(editor.cells.size()!=3 || !editor.cells[1][0].empty() || editor.cells[2][0]!="third")
                throw std::runtime_error("Insert row did not preserve neighboring cells: "+Json(editor.cells).dump());
            ImGui::ActivateItemByID(tableOptions->GetID("删除行"));boxFrame();
            if(editor.cells.size()!=2 || editor.cells[1][0]!="third")
                throw std::runtime_error("Delete row removed the wrong cells");
            editor.selectTableCell(0,false);
            ImGui::ActivateItemByID(tableOptions->GetID("在右侧添加列"));boxFrame();
            if(editor.cells[0]!=std::vector<std::string>{"first","","second"})
                throw std::runtime_error("Insert column did not preserve neighboring cells");
            ImGui::ActivateItemByID(tableOptions->GetID("删除列"));boxFrame();
            if(editor.cells[0]!=std::vector<std::string>{"first","second"})
                throw std::runtime_error("Delete column removed the wrong cells");
            const auto priorTable=editor.cells;editor.selectTableCell(TableGrid::index(1,1),false);
            const size_t undoBeforePaste=editor.undoDrafts.size();
            const char* spreadsheet="中文\t2\t3\t4\t5\r\n6\t7\t8\t9\t10\r\n11\t12\t13\t14\t15\r\n16\t17\t18\t19\t20\r\n";
            if(!editor.pasteTableBlock(spreadsheet) || editor.cells.size()!=5 || editor.cells.front().size()!=6 ||
               editor.cells[1][1]!="中文" || editor.cells[4][5]!="20" || editor.undoDrafts.size()!=undoBeforePaste+1)
                throw std::runtime_error("TSV paste did not extend from the selected cell in one checkpoint");
            const auto serialized=TableClipboard::encode(editor.cells),encodedQuote=TableClipboard::encode({{"a\"b","c"}});
            const auto limited=TableClipboard::parse("a\tb\tc\nd\te\tf",1,2);
            const auto proseComma=TableClipboard::parse("Hello, world\nLine two",4,4);
            const auto trueCsv=TableClipboard::parse("a,b\nc,d",4,4);
            if(TableClipboard::parse(serialized,TableGrid::maxRows,TableGrid::maxColumns).rows!=editor.cells ||
               TableClipboard::parse(encodedQuote,TableGrid::maxRows,TableGrid::maxColumns).rows!=TableClipboard::Grid{{"a\"b","c"}} ||
               !limited.clipped || limited.rows!=TableClipboard::Grid{{"a","b"}} ||
               proseComma.columns!=1 || proseComma.rows!=TableClipboard::Grid{{"Hello, world"},{"Line two"}} ||
               trueCsv.columns!=2 || trueCsv.rows!=TableClipboard::Grid{{"a","b"},{"c","d"}})
                throw std::runtime_error("TSV roundtrip, CSV heuristic or bounded paste failed");
            if(auto* painter=canvasGlyphTarget.prepare(device);!painter || !TableNativeDrawing::clippingSelfTest(*painter))
                throw std::runtime_error("Native table geometry lost its clip or glyph hole");
            editor.restoreDraft(false);
            if(editor.cells!=priorTable)throw std::runtime_error("Bulk paste did not undo in one step");
            editor.changeTableStructure(true,0,0,1,false);editor.changeTableStructure(false,0,0,1,false);
            if(editor.cells[1][1]!=priorTable[0][0] || editor.tableColumnAlign[0]!=0)
                throw std::runtime_error("Insert above or left changed existing contents");
            editor.restoreDraft(false);editor.restoreDraft(false);
            editor.selectTableCell(0,true);
            const auto original=editor.cells[0][0];const auto undoBeforeTyping=editor.undoDrafts.size();
            for(int i=0;i<32;++i){editor.cells[0][0]+="x";editor.tableCellChanged(0,0);}
            if(editor.undoDrafts.size()!=undoBeforeTyping+1)throw std::runtime_error("Cell typing flooded undo history");
            editor.cancelTableCellEdit();
            if(editor.cells[0][0]!=original || editor.undoDrafts.size()!=undoBeforeTyping)
                throw std::runtime_error("Cancel cell edit failed to restore the session");
            const ImRect initial({15,20},{115,70});
            const auto resized=MenuToolsPanel::resizedTable(initial,5,{-10,-20},{480,320},true);
            if(resized.Max.x!=115 || resized.Max.y!=70 || std::abs(resized.GetWidth()/resized.GetHeight()-2.f)>.04f)
                throw std::runtime_error("Corner resizing lost its fixed edge or aspect ratio");
            const auto unbounded=MenuToolsPanel::resizedTable(ImRect({0,0},{100,50}),1,{-40,0},{30000,30000},false,false);
            if(unbounded.GetWidth()!=140.f)
                throw std::runtime_error("Existing table object could not expand via left resize handle");
            editor.fitTableContent();
            if(editor.tableSize().x<1 || editor.tableSize().y<1 || !editor.tableWidth[0] || !editor.tableHeight[0])
                throw std::runtime_error("Measured table dimensions are unavailable");
            editor.restoreDraft(false);
            std::strcpy(editor.tableWidth,"300");std::strcpy(editor.tableHeight,"90");
            activateIcon(properties,"##table-align",2,"右对齐");boxFrame();
            if(editor.tableSize().x!=300 || editor.tableSize().y!=90 || editor.tableAlign!=2 || editor.tableGlyphs.empty())
                throw std::runtime_error("Table canvas did not render the new size and alignment");
            editor.tablePlaced=false;
            const auto target=canvas->InnerRect.GetCenter();
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(target.x,target.y);boxFrame();
            io.AddMouseButtonEvent(0,true);tableDragFixture=true;boxFrame();boxFrame();
            if(editor.tablePlaced)throw std::runtime_error("Table drag committed before mouse release");
            io.AddMouseButtonEvent(0,false);tableDragFixture=false;boxFrame();boxFrame();
            if(!editor.tablePlaced || editor.tableCell!=0 || editor.tablePosition.x<=.5f)
                throw std::runtime_error("Table drag did not place at the canvas drop position: "+Json{{"placed",editor.tablePlaced},{"cell",editor.tableCell},{"position",editor.tablePosition.x},{"pending",editor.pendingAction}}.dump());
            boxFrame();
            io.AddInputCharactersUTF8("Tag");boxFrame();
            if(editor.cells[0][0].find("Tag")==std::string::npos || editor.cells[0][1]!="second")
                throw std::runtime_error("Canvas cell typing escaped its target");
            io.AddKeyEvent(ImGuiKey_Tab,true);boxFrame();
            io.AddKeyEvent(ImGuiKey_Tab,false);boxFrame();boxFrame();
            if(editor.tableCell!=1)
                throw std::runtime_error("Tab did not advance to the next cell");
            ImGui::ClearActiveID();editor.selectTableCell(1,false);
            editor.tableObject=true;editor.textTab=6;
            editor.tableFrame={.25f,.125f,.75f,.625f};
            const auto projectedPage=editor.tableBackgroundBounds({100,80},{340,240},.5f);
            if(projectedPage.Min.x!=-20 || projectedPage.Min.y!=40 || projectedPage.Max.x!=460 || projectedPage.Max.y!=360)
                throw std::runtime_error("Reopened table did not align the document behind its saved origin");
            editor.tableFrame={};
            const auto localPage=editor.tableBackgroundBounds({100,80},{340,240},.5f);
            if(localPage.Min.x!=100 || localPage.Max.y!=240)
                throw std::runtime_error("Table with unknown placement projected an unverified background");
            editor.tableFrame={.25f,.125f,.75f,.625f};
            std::strcpy(editor.tableWidth,"120");std::strcpy(editor.tableHeight,"400");
            boxFrame();
            const auto canvasStart=canvas->DC.CursorStartPos,canvasEnd=canvas->WorkRect.Max;
            const float header=menuControlHeight*scale;
            const ImVec2 divider={(canvasStart.x+header+canvasEnd.x)*.5f,canvasStart.y+header*.5f};
            io.AddMousePosEvent(divider.x,divider.y);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();
            if(editor.tableColumnDrag!=1 || editor.tableCell!=0)
                throw std::runtime_error("A fitted tall table cropped its column resize handle: "+Json{
                    {"start",{canvasStart.x,canvasStart.y}},{"end",{canvasEnd.x,canvasEnd.y}},
                    {"pointer",{io.MousePos.x,io.MousePos.y}},{"cell",editor.tableCell}}.dump());
            io.AddMousePosEvent(divider.x+12*scale,divider.y);boxFrame();
            const auto resizedWeights=editor.tableWeights;
            editor.finishTableColumnDrag();
            io.AddMousePosEvent(divider.x+120*scale,divider.y+12*scale);boxFrame();
            if(editor.tableWeights!=resizedWeights)
                throw std::runtime_error("A released table divider followed the pointer into another control");
            io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.tableColumnDrag!=-1 || editor.tableWeights[0]<=1024 ||
               editor.tableWeights[0]+editor.tableWeights[1]!=2048)
                throw std::runtime_error("Column dragging failed to resize two adjacent columns");
            std::strcpy(editor.tableWidth,"600");std::strcpy(editor.tableHeight,"40");
            boxFrame();
            const float rowHeaderX=canvasStart.x+header*.5f;
            const float bodyCenterY=(canvasStart.y+header+canvasEnd.y)*.5f;
            io.AddMousePosEvent(rowHeaderX,bodyCenterY+2*scale);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();
            io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.tableCell!=TableGrid::index(1,0) || editor.tableEditing)
                throw std::runtime_error("A fitted wide table cropped its second row header");
            const auto tableCells=editor.cells;
            io.AddInputCharactersUTF8("中");boxFrame();boxFrame();
            if(!editor.tableEditing || editor.cells[1][0]!="中")throw std::runtime_error("Typing into selected cell lost its first character");
            io.AddKeyEvent(ImGuiKey_Escape,true);boxFrame();io.AddKeyEvent(ImGuiKey_Escape,false);boxFrame();
            if(editor.tableEditing || editor.cells!=tableCells)throw std::runtime_error("Esc did not cancel the inline editing session");
            io.AddKeyEvent(ImGuiKey_Delete,true);boxFrame();io.AddKeyEvent(ImGuiKey_Delete,false);boxFrame();
            if(!editor.cells[1][0].empty())throw std::runtime_error("Delete did not clear selected cell");
            editor.restoreDraft(false);editor.selectTableCell(TableGrid::index(1,0),false);
            auto& clipboard=ImGui::GetPlatformIO();
            const auto savedGet=clipboard.Platform_GetClipboardTextFn;
            const auto savedSet=clipboard.Platform_SetClipboardTextFn;
            auto* savedData=clipboard.Platform_ClipboardUserData;
            std::string transfer="甲\t乙\r\n三\t四";
            clipboard.Platform_ClipboardUserData=&transfer;
            clipboard.Platform_GetClipboardTextFn=[](ImGuiContext* ctx){return static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)->c_str();};
            clipboard.Platform_SetClipboardTextFn=[](ImGuiContext* ctx,const char* text){*static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)=text;};
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_V,true);boxFrame();
            io.AddKeyEvent(ImGuiKey_V,false);boxFrame();
            io.AddKeyEvent(ImGuiKey_C,true);boxFrame();io.AddKeyEvent(ImGuiKey_C,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);boxFrame();
            if(editor.cells.size()!=3 || editor.cells[1][1]!="乙" || editor.cells[2][0]!="三" || transfer!="甲")
                throw std::runtime_error("Canvas keyboard TSV paste/copy missed the selected cell");
            editor.restoreDraft(false);editor.selectTableCell(TableGrid::index(1,0),true);boxFrame();boxFrame();
            transfer="A\tB\r\nC\tD";
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_V,true);boxFrame();
            io.AddKeyEvent(ImGuiKey_V,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);boxFrame();
            clipboard.Platform_GetClipboardTextFn=savedGet;clipboard.Platform_SetClipboardTextFn=savedSet;
            clipboard.Platform_ClipboardUserData=savedData;
            if(editor.cells.size()!=3 || editor.cells[1][1]!="B" || editor.cells[2][0]!="C" || editor.tableEditing)
                throw std::runtime_error("Inline TSV paste was flattened into one cell");
            editor.restoreDraft(false);editor.selectTableCell(TableGrid::index(1,0),false);
            activateIcon(toolbar,"##canvas-background",2,"纯色背景");
            if(editor.backgroundMode!=2 || editor.cells!=tableCells || editor.tableCell!=TableGrid::index(1,0))
                throw std::runtime_error("Table background choice moved or changed the draft");
            activateIcon(toolbar,"##canvas-background",0,"文档背景");
            ImGui::ClearActiveID();
            editor.tableObject=false;editor.textTab=0;
            editor.tableFrame={};
            std::strcpy(editor.tableWidth,"300");std::strcpy(editor.tableHeight,"90");
            editor.tableWeights[1]=1024;
            editor.tableWeights[0]=2048;editor.tableRadius=18;editor.tableMode=1;
            editor.tableFillEnabled=true;editor.tableColumnAlign[1]=3;editor.changedText();boxFrame();
            const auto style=editor.tableStyle();
            if(editor.tableEdges(300)[1]!=200 || style.at("weights")!=Json({2048,1024}) ||
               style.at("alignments")!=Json({"inherit","right"}) || style.at("mode")!="tags" || style.at("radius")!=18)
                throw std::runtime_error("Table columns or tag appearance did not round-trip");
            ImGui::ClearActiveID();editor.selectTableCell(0,false);boxFrame();
            editor.localListRange={0,1};
            activateIcon(options,"##split-mode",0,"按行分组");
            if(editor.textTab!=3 || editor.localListRange[0]>=0 || !editor.tablePlaced)throw std::runtime_error("Starting split lost the table or retained a list preview");
            activateIcon(options,"##split-mode",0,"按行分组");
            if(editor.textTab!=0)throw std::runtime_error("Ending split did not return to the text frame");
            if(!editor.tablePlaced || editor.cells[0][1]!="second")throw std::runtime_error("Changing text tools discarded the table");
            editor.tablePlaced=false;boxFrame();boxFrame();
            editor.textDirty=false;boxFrame();
            const ImVec2 corner={frame->Pos.x+frame->Size.x,frame->Pos.y+frame->Size.y};
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(corner.x,corner.y);boxFrame();
            io.AddMouseButtonEvent(0,true);boxFrame();
            if(editor.resizeHandle!=3)throw std::runtime_error("The text box resize handle did not capture the drag");
            io.AddMousePosEvent(corner.x+18*scale,corner.y+13*scale);boxFrame();
            io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.resizeHandle || editor.draftBoxSize[0]<=144 || editor.draftBoxSize[1]<=128 ||
               editor.textParams().at("box_size")!=Json(editor.draftBoxSize) || std::string(editor.draft)!="Text frame contents")
                throw std::runtime_error("Text box drag lost dimensions or edited the contents");
            // This fixture supplies the text preview normally returned by the backend.
            if(editor.pending && editor.pendingAction!="text.preview")
                throw std::runtime_error("Unexpected request before text commit fixture: "+editor.pendingAction);
            editor.saveViewSettings();editor.pending=false;editor.textDirty=false;editor.planId="box-plan";editor.resultKind="replace";
            const auto count=testedActions.size();
            ImGui::ActivateItemByID(body->GetID("写回原文字层"));boxFrame();
            if(!editor.pending || editor.pendingAction!="text.apply" || testedActions.size()!=count+1)
                throw std::runtime_error("Typeset original text write did not apply the verified plan");
            editor.pending=false;ImGui::ClearActiveID();boxFrame();
            ImGui::ActivateItemByID(body->GetID("生成矢量智能对象"));boxFrame();
            if(!editor.pending || editor.pendingAction!="text.vector" || testedActions.size()!=count+2)
                throw std::runtime_error("Typeset vector creation action failed");
            editor.pending=false;editor.vectorObject=true;boxFrame();
            ImGui::ActivateItemByID(body->GetID("更新矢量智能对象"));boxFrame();
            if(!editor.pending || editor.pendingAction!="text.vector" || testedActions.size()!=count+3)
                throw std::runtime_error("Typeset vector update action failed: pending="+std::to_string(editor.pending)+
                    " action="+editor.pendingAction+" records="+std::to_string(testedActions.size()-count)+" plan="+editor.planId);
            editor.pending=false;
            editor.proofAvailable=true;editor.showCanvasSource=false;
            for(int tab:{1,2,4}){
                editor.textTab=tab;editor.textDirty=false;editor.planId="current-result";editor.resultKind="replace";
                editor.resultValue=editor.resultPreview="Processed result";boxFrame();boxFrame();
                bool shown=false,duplicated=false;
                for(auto* child:GImGui->Windows)if(child->Active && strstr(child->Name,"##resize-text-test/")){
                    if(strstr(child->Name,"##canvas-processed-text"))shown=true;
                    if(strstr(child->Name,"##text-result"))duplicated=true;
                }
                if(!shown || duplicated || std::string(editor.draft)!="Text frame contents")
                    throw std::runtime_error("Processed canvas did not show the result independently of the draft");
                activateIcon(toolbar,"##canvas-text-content",1,"原草稿");
                if(editor.showsCanvasResult() || editor.planId!="current-result")
                    throw std::runtime_error("Showing the source invalidated the current result");
                boxFrame();boxFrame();
                if(editor.canvasTextActive)throw std::runtime_error("Showing the source started text input");
                ImGui::ClearActiveID();
                activateIcon(toolbar,"##canvas-text-content",0,"处理结果");
                if(!editor.showsCanvasResult())throw std::runtime_error("Processed canvas did not restore: source="+
                    std::to_string(editor.showCanvasSource)+" plan="+editor.planId+" kind="+editor.resultKind);
                const auto request=editor.request;
                ImGui::ActivateItemByID(body->GetID("更新矢量智能对象"));boxFrame();
                if(!editor.pending || editor.pendingAction!="text.vector" || editor.request!=request+1 ||
                   testedMenuToolRequest.at("args").at("plan_id")!="current-result")
                    throw std::runtime_error("Right-hand result could not be confirmed directly: tab="+std::to_string(tab)+
                        " request="+std::to_string(editor.request)+" action="+editor.pendingAction);
                editor.pending=false;
            }
            editor.textTab=3;editor.resultKind="split";editor.resultPreview="1:\nFirst\n\n2:\nSecond";boxFrame();
            if(!editor.showsCanvasResult())throw std::runtime_error("Split result did not move to the canvas");
            editor.textTab=4;
            editor.scopedStyles=true;
            editor.styleAnchor=editor.draft;
            editor.styleDraft.set("size",{5,10},22);
            editor.resultValue="• Text frame contents";
            editor.resultDraftOrigins={0,0};
            for(int i=0;i<=int(std::strlen(editor.draft));++i)editor.resultDraftOrigins.push_back(i);
            editor.continueTextResult();
            if(!editor.draftListChanged || editor.textTab!=0 || editor.styleDraft.overrideFor("size",{9,14})!=22)
                throw std::runtime_error("Continue editing did not carry the list options and scoped styles");
            editor.restoreDraft(false);
            if(editor.draftListChanged || std::string(editor.draft)!="Text frame contents" || editor.styleDraft.overrideFor("size",{5,10})!=22)
                throw std::runtime_error("Undo did not restore the text and list options together");
            editor.restoreDraft(true);
            if(!editor.draftListChanged || std::string(editor.draft)!="• Text frame contents")
                throw std::runtime_error("Redo did not restore the list together with its text");
            editor.restoreDraft(false);
            editor.scopedStyles=false;editor.textDirty=false;boxFrame();boxFrame();
            frame=nullptr;
            for(auto* child:GImGui->Windows)
                if(child->Active && strstr(child->Name,"##resize-text-test/") && strstr(child->Name,"##draft"))frame=child;
            if(!frame)throw std::runtime_error("Source canvas did not restore its current input frame");
            const auto right=frame->Pos.x+frame->Size.x;
            const auto left=frame->Pos.x;
            const float y=frame->Pos.y+frame->Size.y*.5f;
            const auto oldBox=editor.draftBoxSize;
            const float firstLine=frame->Pos.y+8*scale;
            io.AddMousePosEvent(left+3*scale,firstLine);boxFrame();io.AddMouseButtonEvent(0,true);boxFrame();
            if(editor.resizeHandle)throw std::runtime_error("The frame stole a text selection near the first character");
            io.AddMousePosEvent(left+32*scale,firstLine);boxFrame();io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.draftBoxSize!=oldBox || editor.draftBoxOffset!=0)
                throw std::runtime_error("Selecting text changed the paragraph frame");
            io.AddMousePosEvent(left,y);boxFrame();io.AddMouseButtonEvent(0,true);boxFrame();
            if(editor.resizeHandle!=4 || editor.draftBoxSize!=oldBox)throw std::runtime_error("Text box left border changed on click");
            io.AddMousePosEvent(left+12*scale,y);boxFrame();io.AddMouseButtonEvent(0,false);boxFrame();
            if(editor.draftBoxSize[0]>=oldBox[0] || editor.draftBoxSize[1]!=oldBox[1] || editor.draftBoxOffset<=0 ||
               std::abs(right-frame->Pos.x-frame->Size.x)>2 || editor.textParams().at("box_shift_x")!=editor.draftBoxOffset)
                throw std::runtime_error("A left edge drag must keep the right edge fixed");
            editor.textDirty=false;
            editor.sourceStyles["fractions"]="开启";
            editor.sourceStyles["ordinals"]="混合";
            ImGui::SetScrollY(characterBar,characterBar->ScrollMax.y);
            boxFrame();boxFrame();
            const auto beforeOpenType=editor.styleChanges();
            activateIcon(characterBar,"##opentype-switches",5,"分数");
            activateIcon(characterBar,"##opentype-switches",6,"序数");
            const auto enabled=editor.styleChanges();
            if(enabled.value("fractions",true) || !enabled.value("ordinals",false))
                throw std::runtime_error("OpenType icons lost the source or mixed state when toggled");
            activateIcon(characterBar,"##opentype-switches",6,"序数");
            if(editor.styleChanges().value("ordinals",true))
                throw std::runtime_error("OpenType icon did not switch off the current draft value");
            ImGui::SetScrollY(characterBar,characterBar->ScrollMax.y);boxFrame();
            activateIcon(characterBar,"##opentype-switches",7,"恢复本组原值");
            if(editor.styleChanges()!=beforeOpenType || editor.styleChanges().contains("ordinals") ||
               editor.styleChanges().contains("fractions"))throw std::runtime_error("OpenType reset mismatch "+
                   beforeOpenType.dump()+" -> "+editor.styleChanges().dump());
            ImGui::SetScrollY(characterBar,0);
            editor.scopeSupported=true;windowWidth=520;
            boxFrame();boxFrame();
            if(properties->ScrollMax.x>1 || !scrollableProperties() ||
               properties->Pos.x+properties->Size.x>=canvas->Pos.x ||
               canvas->Pos.x+canvas->Size.x>=options->Pos.x)
                throw std::runtime_error("Narrow typeset window clipped properties or overlapped columns");
            editor.setDraft("AB\nCD");
            editor.loadStyleRanges(Json{{"textStyle",Json::array({Json{{"from",0},{"to",6},
                {"values",Json{{"fontPostScriptName","Original"},{"size","12"}}}}})},
                {"paragraphStyle",Json::array({Json{{"from",0},{"to",6},{"values",Json{{"spaceAfter","0"}}}}})}});
            // Character boundaries must survive both UTF-8 clipboard offsets and Photoshop UTF-16 ranges.
            {
                MenuToolsPanel sample;sample.mode="typeset";sample.textRgb=true;sample.setDraft("甲😀乙Z");
                sample.loadStyleRanges(Json{{"textStyle",Json::array({
                    Json{{"from",0},{"to",1},{"values",Json{{"size","12"},{"color","#112233"}}}},
                    Json{{"from",1},{"to",4},{"values",Json{{"size","48"},{"color","#dd2200"}}}}
                })}});
                sample.styleDraft.set("syntheticBold",{3,7},true);
                auto copied=sample.clipboardStyles(0,7);
                sample.applyClipboardStyles(copied,0,7,false);
                const auto size=sample.styleDraft.overrideFor("size",{3,7});
                if(size!=48 || sample.styleDraft.overrideFor("size",{0,3})!=12 ||
                   sample.styleDraft.overrideFor("syntheticBold",{3,7})!=true ||
                   sample.styleDraft.overrideFor("color",{3,7})!=Json::array({221,34,0}) ||
                   sample.draftUnits(7)!=3)
                    throw std::runtime_error("Mixed clipboard boundaries: "+sample.styleDraft.serialize(11,[&](int at){return sample.draftUnits(at);}).dump()+" units="+std::to_string(sample.draftUnits(7)));
            }
            {
                MenuToolsPanel sample;sample.mode="typeset";sample.textRgb=true;sample.scopedStyles=true;
                sample.extendedTypography=true;sample.paragraphAlignmentSupported=true;
                sample.setDraft("Ab\nCD");sample.styleDraft.set("align",{0,3},"right");
                sample.styleDraft.set("align",{3,6},"center");
                const auto paragraphs=sample.clipboardStyles(0,5,true);
                if(sample.clipboardStyles(1,4,true).count("align") || sample.clipboardStyles(0,5).count("align"))
                    throw std::runtime_error("Partial or plain copies picked up paragraph formatting");
                sample.setDraft("XAb\nCD");sample.styleDraft={};
                sample.applyClipboardStyles(paragraphs,1,5,false);
                if(!sample.styleDraft.overrideFor("align",{0,4}).is_null() ||
                   sample.styleDraft.overrideFor("align",{4,7})!="center")
                    throw std::runtime_error("Paste changed a neighboring paragraph or lost the final paragraph style");
                sample.setDraft("Ab\nCDx");sample.styleDraft={};
                sample.applyClipboardStyles(paragraphs,0,5,false);
                if(sample.styleDraft.overrideFor("align",{0,3})!="right" ||
                   !sample.styleDraft.overrideFor("align",{3,6}).is_null())
                    throw std::runtime_error("Paste lost paragraph alignment or changed unselected trailing text");
                sample.managedList=true;sample.styleDraft={};sample.applyClipboardStyles(paragraphs,0,5,false);
                if(sample.styleDraft.edits.count("align"))throw std::runtime_error("Paste overrode managed list alignment");
            }
            {
                MenuToolsPanel sample;sample.mode="typeset";sample.textRgb=true;sample.scopedStyles=true;
                sample.setDraft("甲😀\nAB\nZ");sample.textTab=3;
                sample.replaceSplitFields({{0,7},{8,10},{11,12}});
                sample.styleDraft.set("size",{0,3},12);
                sample.styleDraft.set("size",{3,7},48);
                if(sample.clipboardSelection(8,8,9)!=std::array<int,2>{9,9} ||
                   sample.clipboardSelection(10,8,8)!=std::array<int,2>{8,10})
                    throw std::runtime_error("Paste destination does not follow the insertion caret or reversed selection");
                if(!sample.splitDraftBlockReason())throw std::runtime_error("Older host enabled unverified style split");
                sample.splitTypographySupported=true;
                if(sample.splitDraftBlockReason() || sample.textParams().at("typography_runs").size()!=2)
                    throw std::runtime_error("Mixed draft split must submit both style ranges");
                sample.draftListChanged=true;
                if(!sample.splitDraftBlockReason())throw std::runtime_error("Unapplied list edits enabled split");
                sample.draftListChanged=false;
                const auto mixed=sample.clipboardStyles(0,7);
                sample.checkpointDraft();
                sample.replaceGroupText(1,"A甲😀B");sample.changedText();
                sample.applyClipboardStyles(mixed,9,7,false);
                if(sample.groupDraft!="甲😀\nA甲😀B\nZ" || sample.groupFields[2]!=std::array<int,2>{18,19} ||
                   sample.styleDraft.overrideFor("size",{9,12})!=12 || sample.styleDraft.overrideFor("size",{12,16})!=48)
                    throw std::runtime_error("Mixed split group paste changed the following group or lost style boundaries");
                sample.restoreDraft(false);
                if(sample.groupDraft!="甲😀\nAB\nZ" || sample.groupFields[1]!=std::array<int,2>{8,10} ||
                   sample.groupFields[2]!=std::array<int,2>{11,12} || !sample.styleDraft.overrideFor("size",{9,10}).is_null())
                    throw std::runtime_error("Undo did not restore split group text, ranges and character styles");
            }
            editor.selectionStart=0;editor.selectionEnd=1;
            {
                MenuToolsPanel sample;
                const auto lineWidth=[](const char* source,int start,int end,bool faux){
                    MenuToolsPanel t;
                    t.mode="typeset";t.scopedStyles=true;t.setDraft(source);
                    const int length=int(std::strlen(source));
                    t.styleDraft.set("fontPostScriptName",{0,length},"SegoeScript");
                    t.styleDraft.set("syntheticBold",{0,length},faux);
                    if(end>start)t.styleDraft.set("fontCaps",{start,end},"allCaps");
                    const auto generation=t.draftGeneration;
                    DWRITE_TEXT_METRICS metrics{};
                    if(!t.layoutLocalDraft(1800,200,48) || t.localLayout.empty() ||
                       FAILED(t.localLayout.front().text->GetMetrics(&metrics)) ||
                       t.draftGeneration!=generation || std::string(t.draft)!=source ||
                       t.localLayout.front().length!=MenuToolsPanel::wideText(source).size())
                        throw std::runtime_error("All Caps damaged the source or UTF-16 positions");
                    return metrics.widthIncludingTrailingWhitespace;
                };
                for(bool faux:{false,true}){
                    const auto styled=lineWidth("Lorem ipsum",0,11,faux);
                    if(std::abs(styled-lineWidth("LOREM IPSUM",0,0,faux))>.01f ||
                       std::abs(styled-lineWidth("Lorem ipsum",0,0,faux))<.01f ||
                       std::abs(lineWidth("x😀abc甲y",5,8,faux)-lineWidth("x😀ABC甲y",0,0,faux))>.01f)
                        throw std::runtime_error("All Caps did not shape the selected run");
                }
                std::cout<<"All Caps full and mixed ranges, faux bold and UTF-16 positions passed\n";
            }
            {
                MenuToolsPanel sample;
                sample.mode="typeset";sample.scopedStyles=true;sample.setDraft("A甲B");
                sample.cursorPos=1;
                const Json rgb=Json::array({36,148,209});
                sample.stageStyle("color",rgb);
                const auto runs=sample.textParams().at("typography_runs");
                const auto colourAt=[&](UINT32 i){
                    Microsoft::WRL::ComPtr<IUnknown> fx;
                    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
                    if(!sample.layoutLocalDraft(300,100,18) || sample.localLayout.empty() ||
                       FAILED(sample.localLayout.front().text->GetDrawingEffect(i,fx.GetAddressOf())) || !fx || FAILED(fx.As(&brush)))
                        throw std::runtime_error("Missing text colour preview brush");
                    return brush->GetColor();
                };
                const auto history=sample.undoDrafts.size();
                sample.setInkPreview(EditorColorPicker::RGB{255,0,0},{1,4});
                if(colourAt(0).r>.2f || colourAt(1).r<.99f || colourAt(2).r>.2f)
                    throw std::runtime_error("Colour preview escaped UTF-8 selection");
                const int serial=sample.localLayoutSerial;
                sample.setInkPreview(EditorColorPicker::RGB{0,255,0},{1,4});
                if(colourAt(1).g<.99f || sample.localLayoutSerial!=serial || sample.textParams().at("typography_runs")!=runs)
                    throw std::runtime_error("Dragging colour reflowed or committed text");
                sample.setInkPreview(std::nullopt,{});
                if(colourAt(1).r>.2f || sample.undoDrafts.size()!=history)
                    throw std::runtime_error("Cancelling colour did not restore previous draft");
                if(runs.size()!=1 || runs[0].at("range")!=Json::array({0,4}) || runs[0].at("color")!=rgb)
                    throw std::runtime_error("Automatic text colour did not reach the complete layer");
                sample.selectionStart=1;sample.selectionEnd=4;
                sample.stageStyle("color",Json::array({50,60,70}));
                if(sample.styleDraft.overrideFor("color",{0,1})!=rgb || sample.styleDraft.overrideFor("color",{4,6})!=rgb ||
                   sample.currentStyleOverride("color")!=Json::array({50,60,70}))
                    throw std::runtime_error("Selected colour changed adjacent characters");
                sample.restoreDraft(false);
                if(sample.currentStyleOverride("color")!=rgb)throw std::runtime_error("Colour undo lost initial range");
            }
            editor.setFont("FirstFont");
            editor.selectionStart=3;editor.selectionEnd=4;
            editor.stageStyle("spaceAfter",8);
            if(editor.currentStyle("fontPostScriptName")!="Original" || editor.activeStyleRange(true)!=std::array<int,2>{3,6})
                throw std::runtime_error("Paragraph selection inherited an unrelated character edit");
            editor.selectionStart=0;editor.selectionEnd=1;
            if(editor.currentStyle("fontPostScriptName")!="FirstFont" || editor.textParams().at("typography_runs").size()!=2)
                throw std::runtime_error("Returning to a text range lost its staged font");
            editor.restoreDraft(false);
            if(editor.textParams().at("typography_runs").size()!=1)throw std::runtime_error("Draft undo lost its range boundary");
            editor.restoreDraft(true);
            if(editor.textParams().at("typography_runs").size()!=2)throw std::runtime_error("Draft redo lost a paragraph edit");
            windowWidth=780;boxFrame();boxFrame();
            const auto styled=editor.localLayout.empty()?nullptr:editor.localLayout.front().text.Get();
            const auto dimensions=editor.draftBoxSize;
            ImGuiWindow* input=nullptr;
            for(auto* child:GImGui->Windows)if(child->Active && strstr(child->Name,"##resize-text-test/") && strstr(child->Name,"##draft"))input=child;
            if(!input)throw std::runtime_error("The current canvas draft input is missing");
            const ImVec2 inner={input->Pos.x+input->Size.x*.5f,input->Pos.y+input->Size.y*.25f};
            io.AddMousePosEvent(inner.x,inner.y);boxFrame();io.AddMouseButtonEvent(0,true);boxFrame();
            io.AddMouseButtonEvent(0,false);boxFrame();
            const auto reused=!editor.localLayout.empty() && editor.localLayout.front().text.Get()==styled;
            if(!styled || !reused || editor.draftBoxSize!=dimensions || !editor.canvasTextActive)
                throw std::runtime_error("Text layout or width changed when placing the caret: shaped="+std::to_string(styled!=nullptr)+
                    " reused="+std::to_string(reused)+" focus="+std::to_string(editor.canvasTextActive));
            ImGui::ClearActiveID();boxFrame();
            activateIcon(toolbar,"##canvas-orientation",3,"聚焦文字");boxFrame();
            if(editor.canvasTextActive || editor.canvasZoom<=1 ||
               (editor.canvasPan.x==0 && editor.canvasPan.y==0))
                throw std::runtime_error("Framing the text must leave the caret inactive");
            activateIcon(toolbar,"##canvas-orientation",2,"右转");
            if(editor.canvasAngle!=90.f || editor.localLayout.front().text.Get()!=styled ||
               editor.draftBoxSize!=dimensions)
                throw std::runtime_error("Rotating the view changed the draft layout or the text box: "+Json{
                    {"angle",editor.canvasAngle},{"reused",editor.localLayout.front().text.Get()==styled},
                    {"size",editor.draftBoxSize}}.dump());
            const CanvasViewTransform turn({110,87},editor.canvasAngle);
            const auto point=turn.unapply(turn.apply({123,211}));
            if(std::abs(point.x-123.f)>.01f || std::abs(point.y-211.f)>.01f)
                throw std::runtime_error("Rotated canvas pointer did not map back to document coordinates");
            activateIcon(toolbar,"##canvas-orientation",3,"聚焦文字");
            activateIcon(toolbar,"##canvas-orientation",1,"回正");
            if(editor.canvasAngle!=0 || editor.localLayout.front().text.Get()!=styled)
                throw std::runtime_error("Focus zoom or rotation reset reshaped the draft");
            const CanvasViewTransform upright({},0);
            if(upright.resizeCursor(1)!=ImGuiMouseCursor_ResizeEW || upright.resizeCursor(2)!=ImGuiMouseCursor_ResizeNS ||
               upright.resizeCursor(3)!=ImGuiMouseCursor_ResizeNWSE || upright.resizeCursor(6)!=ImGuiMouseCursor_ResizeNESW ||
               turn.resizeCursor(1)!=ImGuiMouseCursor_ResizeNS || turn.resizeCursor(2)!=ImGuiMouseCursor_ResizeEW ||
               turn.resizeCursor(3)!=ImGuiMouseCursor_ResizeNESW || turn.resizeCursor(6)!=ImGuiMouseCursor_ResizeNWSE)
                throw std::runtime_error("Text box pointer cursor lost the handle direction");
            const auto hoverCorner=ImVec2{input->Pos.x+input->Size.x,input->Pos.y+input->Size.y};
            io.AddMousePosEvent(hoverCorner.x,hoverCorner.y);boxFrame();
            if(ImGui::GetMouseCursor()!=ImGuiMouseCursor_ResizeNWSE)
                throw std::runtime_error("Text input replaced the corner resize cursor");
            if(MenuToolsPanel::canvasCursorHandle(editor.canvasCursor)!=LoadCursorW(nullptr,IDC_SIZENWSE) ||
               MenuToolsPanel::canvasCursorHandle(ImGuiMouseCursor_ResizeEW)!=LoadCursorW(nullptr,IDC_SIZEWE) ||
               MenuToolsPanel::canvasCursorHandle(ImGuiMouseCursor_ResizeNS)!=LoadCursorW(nullptr,IDC_SIZENS) ||
               MenuToolsPanel::canvasCursorHandle(ImGuiMouseCursor_ResizeNESW)!=LoadCursorW(nullptr,IDC_SIZENESW))
                throw std::runtime_error("Text box cursor did not resolve to its Windows cursor");
            if(std::abs(menuIconStroke(1.f,2.f)-1.5f)>.001f ||
               menuIconStroke(1.f,1.f)!=1.f || menuIconStroke(.5f,1.f)!=.5f)
                throw std::runtime_error("Typeset icon strokes lost their panel weight or minimum width");
            editor.managedList=true;
            editor.setDraft("9.\tAlpha beta gamma delta epsilon zeta eta theta\n10.\tSecond item");
            editor.styleDraft={};editor.sourceStyles=Json{{"size","12"}};
            editor.sourceBoxSize=editor.draftBoxSize={92,200};editor.boxFontPixels=12;
            UINT32 referenceLines=0;
            for(float viewportWidth:{70.f,270.f}){
                ImGui::NewFrame();
                ImGui::SetNextWindowSize({viewportWidth,140});
                ImGui::Begin("##body-width-test",nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDecoration);
                editor.drawDraft(110,1.f);
                ImGui::End();ImGui::Render();finishPlatformFrame();
                DWRITE_TEXT_METRICS metrics{};
                if(!editor.localDraftReady || editor.localDraftWidth!=92 || editor.localDraftEm!=12 ||
                   FAILED(editor.localLayout[0].text->GetMetrics(&metrics)) || metrics.lineCount<2 ||
                   (referenceLines && referenceLines!=metrics.lineCount))
                    throw std::runtime_error("Body input wrapped at viewport width instead of the Photoshop paragraph width");
                referenceLines=metrics.lineCount;
            }
            editor.boxFontPixels=0;
            if(!editor.layoutLocalDraft(92,200,12) || editor.localLayout.size()!=2)
                throw std::runtime_error("List draft did not shape");
            const auto& firstList=editor.localLayout[0];
            const auto& secondList=editor.localLayout[1];
            DWRITE_TEXT_METRICS listMetrics{};
            if(!firstList.marker.text || !secondList.marker.text || firstList.start!=3 ||
               firstList.x!=secondList.x || firstList.x<=firstList.marker.x || firstList.x>=32 ||
               FAILED(firstList.text->GetMetrics(&listMetrics)) || listMetrics.lineCount!=referenceLines ||
               editor.canvasByteAt({firstList.marker.x,firstList.marker.y+3})!=0 ||
               editor.canvasByteAt({firstList.x+.1f,firstList.y+3})!=3)
                throw std::runtime_error("List marker, hanging column or selection hit geometry is invalid");
            editor.setDraft("Alpha beta\nSecond");editor.styleDraft={};
            editor.styleDraft.set("size",{6,10},22);
            editor.textTab=4;editor.planId="canvas-list";editor.resultKind="replace";
            editor.resultValue="•\tAlpha beta\n•\tSecond";
            editor.resultDraftOrigins={0,0,0,1,2,3,4,5,6,7,8,9,10,11,11,11,12,13,14,15,16,17};
            editor.canvasTextActive=editor.imeComposing=true;
            if(editor.showsCanvasResult() || editor.planId!="canvas-list")
                throw std::runtime_error("A processed result interrupted IME composition in the draft");
            editor.canvasTextActive=editor.imeComposing=false;
            if(!editor.showsCanvasResult() || !editor.layoutLocalDraft(150,200,12,true) || editor.localLayout.size()!=2)
                throw std::runtime_error("The current list result was not shaped on the canvas");
            float processedSize=0;
            const auto& processed=editor.localLayout[0];
            if(!processed.marker.text || processed.start!=2 || FAILED(processed.text->GetFontSize(6,&processedSize)) ||
               std::abs(processedSize-22.f)>.01f || editor.styleDraft.overrideFor("size",{6,10})!=22 ||
               std::string(editor.draft)!="Alpha beta\nSecond")
                throw std::runtime_error("Processed list changed the draft or lost the scoped type style");
            const auto processedBody=editor.canvasByteAt({processed.x+.1f,processed.y+3},editor.resultValue);
            if(processedBody!=4)throw std::runtime_error("List preview could not locate the editable first character");
            editor.continueTextResult(true);
            if(editor.textTab!=4 || !editor.editingCanvasResult || !editor.restoreDraftFocus ||
               std::string(editor.draft)!="•\tAlpha beta\n•\tSecond" ||
               editor.textParams().at("operation")!="list")
                throw std::runtime_error("Editing the list result lost the list tool or draft");
            editor.restoreDraft(false);
            editor.changedText();
            if(editor.showsCanvasResult() || !editor.layoutLocalDraft(150,200,12) || editor.localLayout[0].marker.text)
                throw std::runtime_error("An expired processed list remained visible");
            for(int tool:{1,2}){
                editor.setDraft("Alpha");editor.textTab=tool;editor.planId="canvas-edit-result";
                editor.resultKind="replace";editor.resultValue="Alpha Alpha";
                editor.resultDraftOrigins.clear();
                editor.continueTextResult(true);
                if(editor.textTab!=tool || editor.showsCanvasResult() ||
                   std::string(editor.draft)!="Alpha Alpha" || editor.textParams().at("operation")!="edit")
                    throw std::runtime_error("Editing a result reapplied the processing tool");
            }
            const RECT viewport={100,100,1800,1200},placed={150,150,1150,800};
            const int edge=MenuToolsPanel::windowEdges(placed,{1149,799},5);
            const auto bigger=MenuToolsPanel::resizedWindow(placed,viewport,{200,140},edge,{520,360});
            const auto smaller=MenuToolsPanel::resizedWindow(placed,viewport,{-1200,-1200},edge,{520,360});
            if(bigger.right!=1350 || bigger.bottom!=940 || smaller.right!=670 || smaller.bottom!=510 ||
               MenuToolsPanel::windowEdges(placed,{400,450},5))throw std::runtime_error("Typeset window edge resizing lost its anchor or size limits");
            editor.reset();ImGui::ClearActiveID();
            std::cout<<"Text canvas passed: stable focus, left and corner drags, window edge resizing, vector action and narrow layout\n";
        }
        {
            MenuToolsPanel editor;editor.active=editor.ready=true;editor.mode="split";editor.revision="r";
            editor.pending=true;editor.pendingAction="text.preview";std::snprintf(editor.draft,sizeof(editor.draft),"original");
            auto editorFrame=[&](){
                io.DeltaTime=1.f/60.f;ImGui::NewFrame();ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);const auto origin=ImGui::GetMainViewport()->Pos;
                ImGui::SetNextWindowPos(origin);ImGui::SetNextWindowSize({700*scale,850*scale});
                ImGui::Begin("##text-pending-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
                editor.draw(scale,{0,0},true,true,photoshopPasteboardColor());ImGui::End();ImGui::Render();finishPlatformFrame();
            };
            editorFrame();editorFrame();ImGuiWindow* draftWindow=nullptr;
            for(auto* child:GImGui->Windows)if(strstr(child->Name,"##text-pending-test/") && strstr(child->Name,"##draft"))draftWindow=child;
            if(!draftWindow)throw std::runtime_error("Pending text editor has no input window");
            io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(draftWindow->Pos.x+12*scale,draftWindow->Pos.y+12*scale);
            editorFrame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);editorFrame();io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);editorFrame();
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_A,true);editorFrame();
            io.AddKeyEvent(ImGuiKey_A,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            io.AddInputCharactersUTF8("继续中文编辑");editorFrame();
            if(std::string(editor.draft)!="继续中文编辑" || !editor.pending || !editor.textDirty || !editor.planId.empty())
                throw std::runtime_error("Pending preview blocked editable text or retained an applicable plan: "+Json{{"draft",editor.draft},{"pending",editor.pending},{"dirty",editor.textDirty},{"active",ImGui::GetActiveID()},{"child",draftWindow->Name},{"hover",GImGui->HoveredWindow?GImGui->HoveredWindow->Name:"none"},{"mouse",{io.MousePos.x,io.MousePos.y}},{"pos",{draftWindow->Pos.x,draftWindow->Pos.y}},{"plan",editor.planId}}.dump());
            ImGui::ClearActiveID();std::cout<<"Text panel remains clickable/editable during a pending preview; stale plan cleared\n";
            editor.pending=false;editor.textDirty=false;editor.textTab=3;editor.error="invalid grouping";
            std::snprintf(editor.grouping,sizeof(editor.grouping),"1");editorFrame();
            auto* body=draftWindow->ParentWindow;const auto actionCount=testedActions.size();
            ImGui::ActivateItemByID(body->GetID("拆成多个图层"));editorFrame();
            if(editor.pending || testedActions.size()!=actionCount)throw std::runtime_error("Invalid split action was enabled");
            ImGui::ActivateItemByID(body->GetID("写回当前文字"));editorFrame();
            if(!editor.pending || editor.pendingAction!="text.write" || testedActions.size()!=actionCount+1 || editor.textStatus()!="正在写回文字…")
                throw std::runtime_error("Invalid grouping blocked the actual write button or mislabeled its phase");
            std::cout<<"Independent text actions passed: invalid split disabled, draft write button activates once\n";
            editor.pending=false;editor.textTab=4;editor.error.clear();editor.textDirty=false;ImGui::ClearActiveID();
            std::string largeList;
            for(int i=0;i<40;++i){if(i)largeList+='\n';largeList+=std::string(150,'x')+" 中文😀";}
            editor.setDraft(largeList);
            editor.selectionStart=0;editor.selectionEnd=editor.cursorPos=int(largeList.size());editor.restoreDraftFocus=true;editorFrame();editorFrame();editorFrame();
            int increase=1;const auto indentId=ImHashStr("增加缩进",0,ImHashData(&increase,sizeof(increase),body->GetID("##list-indent")));
            ImGui::ActivateItemByID(indentId);editorFrame();editorFrame();editorFrame();
            std::string indented="\t"+largeList;
            for(size_t at=0;(at=indented.find('\n',at))!=std::string::npos;at+=2)indented.insert(at+1,"\t");
            if(std::string(editor.draft)!=indented)throw std::runtime_error("List indent toolbar did not preserve selected text: "+Json{{"size",strlen(editor.draft)},{"expected",indented.size()},{"tabs",std::count(editor.draft,editor.draft+strlen(editor.draft),'\t')},{"selection",{editor.selectionStart,editor.selectionEnd}},{"cursor",editor.cursorPos},{"command",editor.indentCommand},{"focus",editor.restoreDraftFocus},{"pending",editor.pending},{"active",ImGui::GetActiveID()},{"toolbar",indentId},{"prefix",std::string(editor.draft).substr(0,40)}}.dump());
            editorFrame();editorFrame();
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_Z,true);editorFrame();
            io.AddKeyEvent(ImGuiKey_Z,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            if(std::string(editor.draft)!=largeList)throw std::runtime_error("Whole-list indentation was not one undo: "+Json{{"size",strlen(editor.draft)},{"tabs",std::count(editor.draft,editor.draft+strlen(editor.draft),'\t')},{"active",ImGui::GetActiveID()},{"input",GImGui->InputTextState.ID},{"text_len",GImGui->InputTextState.TextLen},{"focus",editor.restoreDraftFocus},{"selection",{editor.selectionStart,editor.selectionEnd}}}.dump());
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_A,true);editorFrame();
            io.AddKeyEvent(ImGuiKey_A,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            io.AddKeyEvent(ImGuiKey_Tab,true);editorFrame();io.AddKeyEvent(ImGuiKey_Tab,false);editorFrame();
            if(std::string(editor.draft)!=indented)throw std::runtime_error("List Tab replaced the selected text instead of indenting it");
            io.AddKeyEvent(ImGuiMod_Shift,true);io.AddKeyEvent(ImGuiKey_Tab,true);editorFrame();
            io.AddKeyEvent(ImGuiKey_Tab,false);io.AddKeyEvent(ImGuiMod_Shift,false);editorFrame();
            if(std::string(editor.draft)!=largeList)throw std::runtime_error("List Shift+Tab did not outdent selected text");
            auto& platform=ImGui::GetPlatformIO();const auto oldGet=platform.Platform_GetClipboardTextFn;const auto oldData=platform.Platform_ClipboardUserData;
            std::string clipboard="\t第一项\n\t\t子项";platform.Platform_ClipboardUserData=&clipboard;
            platform.Platform_GetClipboardTextFn=[](ImGuiContext* ctx){return static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)->c_str();};
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_A,true);editorFrame();io.AddKeyEvent(ImGuiKey_A,false);editorFrame();
            io.AddKeyEvent(ImGuiKey_V,true);editorFrame();io.AddKeyEvent(ImGuiKey_V,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            platform.Platform_GetClipboardTextFn=oldGet;platform.Platform_ClipboardUserData=oldData;
            if(std::string(editor.draft)!=clipboard)throw std::runtime_error("Pasted list tabs were mistaken for indentation shortcuts: "+Json{{"draft",std::string(editor.draft).substr(0,60)},{"size",strlen(editor.draft)},{"expected",clipboard},{"active",ImGui::GetActiveID()},{"input",GImGui->InputTextState.ID},{"tab_down",ImGui::IsKeyDown(ImGuiKey_Tab)},{"shift",io.KeyShift}}.dump());
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_Z,true);editorFrame();io.AddKeyEvent(ImGuiKey_Z,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            // Upstream paste records selection deletion and insertion separately.
            if(std::string(editor.draft)!="")throw std::runtime_error("List paste insertion undo failed");
            io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_Z,true);editorFrame();io.AddKeyEvent(ImGuiKey_Z,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);editorFrame();
            if(std::string(editor.draft)!=largeList)throw std::runtime_error("List paste selection undo failed");
            ImGui::ClearActiveID();std::cout<<"List editor passed: toolbar, multi-line Tab/Shift+Tab, exact indented paste, UTF-8 selection and large single undo\n";
        }
        int choice=0,iconChoice=0,rowClicks=0,previewClicks=0;char query[16]{};POINT second{},seam{},iconSecond{},iconSeam{},rowMain{},rowPreview{};bool focusQuery=false,rowPreviewHovered=false,showRowPreview=true;
        auto controlsFrame=[&](bool disabled){
            const auto padding=ImGui::GetStyle().FramePadding;
            const auto border=ImGui::GetStyle().FrameBorderSize;
            ImGui::NewFrame();ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
            const auto oldFont=ImGui::GetFont();
            const auto origin=ImGui::GetMainViewport()->Pos;
            ImGui::SetNextWindowPos({origin.x+16*scale,origin.y+16*scale});ImGui::SetNextWindowSize({360*scale,240*scale});
            ImGui::Begin("##shared-controls-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
            {
                MenuControls::PanelStyle controls(scale);
                if(focusQuery){ImGui::SetKeyboardFocusHere();focusQuery=false;}
                MenuControls::input("##query","搜索图层…",query,sizeof(query),MenuControls::Emphasis::Neutral);
                const float input=ImGui::GetItemRectSize().y;
                MenuControls::button("定位",scale);
                if(std::abs(input-menuControlHeight*scale)>.1f || std::abs(ImGui::GetItemRectSize().y-input)>.1f ||
                   ImGui::GetStyle().FrameBorderSize!=menuControlBorder*scale || ImGui::GetFont()!=menuFont(MenuTextRole::Control))
                    throw std::runtime_error("Shared Caps/tool input and button metrics drifted");
                const char* names[]={"全部","像素","文字","组","形状","智能对象","调整","填充","其他"};const auto at=ImGui::GetCursorScreenPos();
                const auto first=ImGui::CalcTextSize(names[0]).x+2*menuControlTextInset*scale;
                const auto next=ImGui::CalcTextSize(names[1]).x+2*menuControlTextInset*scale;
                second={LONG(at.x+first+next*.5f),LONG(at.y+input*.5f)};
                seam={LONG(at.x+first+next),second.y};
                const auto expectedHeight=MenuControls::segmentsHeight(names,ImGui::GetContentRegionAvail().x,scale);
                ImGui::BeginDisabled(disabled);MenuControls::segments("##types",names,choice,scale);ImGui::EndDisabled();
                if(std::abs(ImGui::GetItemRectSize().y-expectedHeight)>.1f)throw std::runtime_error("Wrapped text filters lost measured height");
                const char* iconNames[]={"全部","文字","智能对象"};const int iconIds[]={7,36,38};const auto bar=ImGui::GetCursorScreenPos();
                iconSecond={LONG(bar.x+figmaDisplayIconWidth*scale*1.5f),LONG(bar.y+figmaDisplayWidgetHeight*scale*.5f)};
                iconSeam={LONG(bar.x+figmaDisplayIconWidth*scale*2),iconSecond.y};
                ImGui::BeginDisabled(disabled);MenuControls::iconSegments("##kind-icons",iconNames,iconIds,iconChoice,scale);
                const auto row=ImGui::GetCursorScreenPos();const float rowWidth=ImGui::GetContentRegionAvail().x;ImVec2 anchor{};
                rowMain={LONG(row.x+12*scale),LONG(row.y+menuSearchRowHeight*scale*.5f)};
                rowPreview={LONG(row.x+rowWidth-menuSearchRowHeight*scale*.5f),rowMain.y};
                bool previewClick=false;
                if(MenuControls::resultRow("##compact-result",36,"文字图层长名称","示例.psd",scale,rowPreviewHovered,anchor,&previewClick,showRowPreview))rowClicks++;
                if(previewClick)previewClicks++;
                if(std::abs(ImGui::GetItemRectSize().y-menuSearchRowHeight*scale)>.1f)throw std::runtime_error("Compact result height drifted");
                ImGui::EndDisabled();
            }
            if(ImGui::GetStyle().FramePadding.x!=padding.x || ImGui::GetStyle().FramePadding.y!=padding.y ||
               ImGui::GetStyle().FrameBorderSize!=border || ImGui::GetFont()!=oldFont)
                throw std::runtime_error("Shared panel style leaked into Caps");
            ImGui::End();ImGui::Render();finishPlatformFrame();
        };
        const auto previousTextSize=uiFontSize;
        float previousBody=0,previousControl=0,previousSecondary=0,previousShortcut=0,previousRuler=0;
        for(const char* size:{"small","medium","large"}) {
            uiFontSize=size;io.FontDefault=menuFont(MenuTextRole::Body);
            const auto body=menuFont(MenuTextRole::Body)->LegacySize,control=menuFont(MenuTextRole::Control)->LegacySize,secondary=menuFont(MenuTextRole::Secondary)->LegacySize;
            if(!(body>control && control>=secondary && body>previousBody && control>previousControl && secondary>previousSecondary))
                throw std::runtime_error("Semantic typography lost hierarchy / PS size scaling");
            const auto shortcut=menuFont(MenuTextRole::Shortcut)->LegacySize;
            const auto ruler=menuFont(MenuTextRole::Ruler)->LegacySize;
            if(!(ruler<shortcut && ruler>previousRuler))throw std::runtime_error("Ruler typography lost hierarchy");
            previousRuler=ruler;
            if(!(shortcut<secondary && shortcut>previousShortcut && shortcut<menuShortcutHeight*scale))
                throw std::runtime_error("Compact shortcut typography lost hierarchy / PS size scaling");
            // ImGui truncates atlas sizes to whole pixels.
            if(std::abs(control-body*figmaBasicTextScale)>1.f || basicLabelSize()!=control || control>=menuControlHeight*scale)
                throw std::runtime_error("Caps and panel control typography drifted / overflowed");
            controlsFrame(false);previousBody=body;previousControl=control;previousSecondary=secondary;previousShortcut=shortcut;
        }
        uiFontSize=previousTextSize;io.FontDefault=menuFont(MenuTextRole::Body);
        controlsFrame(false);io.AddMousePosEvent(float(second.x),float(second.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(choice!=1)throw std::runtime_error("Shared type segment click failed");
        io.AddMousePosEvent(float(seam.x),float(seam.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(choice!=1)throw std::runtime_error("Shared segment divider gained a hit");
        choice=0;io.AddMousePosEvent(float(second.x),float(second.y));controlsFrame(true);
        io.AddMouseButtonEvent(0,true);controlsFrame(true);io.AddMouseButtonEvent(0,false);controlsFrame(true);
        if(choice!=0)throw std::runtime_error("Disabled shared segment changed filter");
        focusQuery=true;controlsFrame(false);controlsFrame(false);
        procedure(window,WM_CHAR,0x9F97,0);controlsFrame(false);
        if(std::string(query)!="\xE9\xBE\x97" || !requiredGlyphs.GetBit(0x9F97) || !fontDirty)
            throw std::runtime_error("Chinese input did not reach shared input/font cache");
        ImGui_ImplDX11_InvalidateDeviceObjects();fontAtlas.load();
        if(!prepareRendererResources())throw std::runtime_error("Input glyph upload failed");
        controlsFrame(false);
        if(std::string(query)!="\xE9\xBE\x97" || !menuFont(MenuTextRole::Control)->GetFontBaked(menuFont(MenuTextRole::Control)->LegacySize)->IsGlyphLoaded(0x9F97))
            throw std::runtime_error("Chinese input was lost after font update");
        procedure(window,WM_CHAR,0xD840,0);procedure(window,WM_CHAR,0xDC00,0);controlsFrame(false);
        if(std::string(query)!="\xE9\xBE\x97\xF0\xA0\x80\x80" || !requiredGlyphs.GetBit(0x20000))
            throw std::runtime_error("Supplementary CJK input was truncated");
        auto* viewport=ImGui::GetMainViewport();auto himc=ImmGetContext(window);
        if(!ImGui::GetPlatformIO().Platform_SetImeDataFn)
            throw std::runtime_error("Windows IME handler missing");
        if(!himc){
            if(!selfTestAllowMissingIme)throw std::runtime_error("Windows IME context missing");
            std::cout<<"SKIP Windows IME caret position: no input context on this desktop\n";
        }else{
            COMPOSITIONFORM previous{},position{};const bool restore=ImmGetCompositionWindow(himc,&previous)!=0;
            ImGuiPlatformImeData ime;ime.WantVisible=true;ime.InputPos={viewport->Pos.x+37,viewport->Pos.y+59};ime.InputLineHeight=24*scale;
            ImGui::GetPlatformIO().Platform_SetImeDataFn(ImGui::GetCurrentContext(),viewport,&ime);
            const bool positioned=ImmGetCompositionWindow(himc,&position) && position.ptCurrentPos.x==37 && position.ptCurrentPos.y==59;
            if(restore)ImmSetCompositionWindow(himc,&previous);ImmReleaseContext(window,himc);
            if(!positioned)throw std::runtime_error("IME composition did not follow input caret");
            std::cout<<"Windows IME caret position passed\n";
        }
        io.AddMousePosEvent(float(iconSecond.x),float(iconSecond.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(iconChoice!=1)throw std::runtime_error("Layer type icon click failed");
        io.AddMousePosEvent(float(iconSeam.x),float(iconSeam.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(iconChoice!=1)throw std::runtime_error("Layer icon divider gained a hit");
        io.AddMousePosEvent(float(rowMain.x),float(rowMain.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(rowClicks!=1)throw std::runtime_error("Compact row did not locate exactly once");
        io.AddMousePosEvent(float(rowPreview.x),float(rowPreview.y));controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(rowClicks!=1 || !rowPreviewHovered || previewClicks!=1)throw std::runtime_error("Preview click did not stay separate from locate");
        controlsFrame(false);controlsFrame(false);
        if(previewClicks!=1)throw std::runtime_error("Preview hover repeated a click");
        io.AddMouseButtonEvent(0,true);controlsFrame(true);io.AddMouseButtonEvent(0,false);controlsFrame(true);
        if(previewClicks!=1)throw std::runtime_error("Disabled preview gained a click");
        showRowPreview=false;controlsFrame(false);controlsFrame(false);
        io.AddMouseButtonEvent(0,true);controlsFrame(false);io.AddMouseButtonEvent(0,false);controlsFrame(false);
        if(previewClicks!=1 || rowPreviewHovered || rowClicks!=2)throw std::runtime_error("Unavailable preview left a hidden hit or took row selection");
        io.AddMousePosEvent(-1000,-1000);ImGui::SetWindowFocus(nullptr);
        std::cout<<"Shared Caps/tools UI passed: input/button/font/border parity, style restoration, segment click, divider cancel and disabled protection\n";
        std::cout<<"Chinese input passed: own WM_CHAR to UTF-8 input, new glyph upload, preserved edit buffer\n";
    }
    for (auto entry:std::array<std::pair<ImGuiKey,const char*>,3>{{
        {ImGuiKey_4,"select"},{ImGuiKey_Keypad8,"moveToTop"},{ImGuiKey_2,"moveToBottom"}}}) {
        holdFinished=false;auto before=testedActions.size();
        numberFrame(entry.first,true);numberFrame(entry.first,false);
        finishHold({LONG(pieCenter.x),LONG(pieCenter.y)});
        if (testedActions.size()!=before+1 || testedActions.back()!=entry.second)
            throw std::runtime_error("Pie numeric accelerator must execute once");
    }
    auto before=testedActions.size();holdFinished=false;panelKind=1;
    numberFrame(ImGuiKey_8,true);numberFrame(ImGuiKey_8,false);
    panelKind=3;numberFrame(ImGuiKey_4,true);numberFrame(ImGuiKey_4,false);
    panelKind=2;allowed=false;numberFrame(ImGuiKey_2,true);numberFrame(ImGuiKey_2,false);
    if (testedActions.size()!=before)
        throw std::runtime_error("Pie accelerator bypassed panel/input/busy protection");
    allowed=true;panelKind=2;holdFinished=false;
    // All quick segments use the same frozen-highlight release
    // fencing as swatches, including veto by the latest cursor.
    const auto quickCount=testedActions.size();
    const bool oldAware=layerAware;const unsigned oldMask=layerMask;
    procedure(window,WM_APP+17,WPARAM(2|16|64|(15<<8)|(2<<12)|(1<<17))|(WPARAM(255)<<32),menuEpoch);
    if(quickMask!=255)throw std::runtime_error("64-bit quick capabilities lost in prepare");
    numberFrame(ImGuiKey_None,false);
    if(quickRows[0].left!=quickRows[3].left || quickRows[2].top!=quickRows[0].top ||
        quickRows[6].top!=quickRows[3].top || quickRows[2].bottom>=quickRows[3].top ||
        std::abs(quickRows[3].top-quickRows[2].bottom-quickGroupGap*scale)>scale ||
        quickRows[0].left<=pieCenter.x+19*scale ||
        holdActionAt({LONG(pieCenter.x-140*scale),LONG(pieCenter.y-42*scale)})!=-1)
        throw std::runtime_error("Quick groups must align right, remain separate and clear old left hits");
    if(holdActionAt({quickRows[0].left+LONG(figmaDisplayIconWidth*scale*.5f),(quickRows[0].bottom+quickRows[3].top)/2})!=-1)
        throw std::runtime_error("Gap between quick rows must cancel");
    if(quickRows[7].left!=quickRows[2].right || quickRows[7].right!=quickRows[6].right)
        throw std::runtime_error("Collapse needs the cell next to Group");
    for(int i:{1,2,4,5,7}) {
        POINT seam={quickRows[i].left,(quickRows[i].top+quickRows[i].bottom)/2};
        if(holdActionAt(seam)!=-1 || !tipGapAt(32+i,seam))
            throw std::runtime_error("Horizontal divider must retain tooltip but cancel gesture");
        const auto before=testedActions.size();
        const RECT dragWindow{-1000,100,-568,720},dragLimit{-1800,50,-100,1000};
        const auto dragInside=MenuToolsPanel::dragPosition(dragWindow,dragLimit,{10,20});
        const auto dragLow=MenuToolsPanel::dragPosition(dragWindow,dragLimit,{-5000,-5000});
        const auto dragHigh=MenuToolsPanel::dragPosition(dragWindow,dragLimit,{5000,5000});
        if(dragInside.x!=-990 || dragInside.y!=120 || dragLow.x!=-1800 || dragLow.y!=50 || dragHigh.x!=-532 || dragHigh.y!=380)
            throw std::runtime_error("Tool drag escaped Photoshop/work-area bounds");
        holdFinished=false;pieReady=true;renderedHit=32+i;
        finishHold(seam,true,&seam);
        if(testedActions.size()!=before+1 || testedActions.back()!="hide")
            throw std::runtime_error("Retained divider tooltip submitted a command");
        testedActions.pop_back();holdFinished=false;pieReady=true;
    }
    {const auto r=quickRows[6];const POINT shadow={r.right+LONG(4*scale),(r.top+r.bottom)/2};
        if(holdActionAt(shadow)!=-1)throw std::runtime_error("Menu shadow acquired an action hit");}
    // Canvas and Layers keep the confirmed near-centre column.
    panelKind=1;numberFrame(ImGuiKey_None,false);
    if(quickEnabled(7) || quickRows[7].right)throw std::runtime_error("Collapse exposed on canvas");
    if(std::abs(quickRows[0].top-holdRows[1].top)>scale)throw std::runtime_error("Canvas creation group must align with label colors");
    for(int i=0;i<7;++i) {
        auto tip=quickTipBounds(i);
        if(tip.z<=tip.x)throw std::runtime_error("Canvas icon tooltip missing");
        auto* tipFont=menuFont(MenuTextRole::Secondary);
        const float labelWidth=tipFont->CalcTextSizeA(tipFont->LegacySize,FLT_MAX,0,quickLabels[i]).x;
        if(std::abs(tip.z-tip.x-labelWidth-12*scale)>scale)
            throw std::runtime_error("Tooltip padding contains reserved sibling text width");

        if(tip.w>quickRows[0].top)throw std::runtime_error("Canvas tooltip must prefer above the icon group");
        for(auto r:quickRows)if(tipOverlaps(tip,r))throw std::runtime_error("Canvas tooltip covers an icon");
    }
    panelKind=2;numberFrame(ImGuiKey_None,false);
    if(std::abs(quickRows[0].top-holdRows[1].top)>scale)throw std::runtime_error("Layers creation group must align with label colors");
    for(int action:{0,2,3}) {
        const auto tip=actionTipBounds(action);
        if(tip.w>holdRows[action].top)throw std::runtime_error("Basic tooltip must prefer above its button");
        if(tip.z<=tip.x || holdActionAt({LONG((tip.x+tip.z)*.5f),LONG((tip.y+tip.w)*.5f)})!=-1)
            throw std::runtime_error("Basic action tooltip missing or has a gesture hit");
        for(auto r:quickRows)if(tipOverlaps(tip,r))throw std::runtime_error("Basic tooltip covers an icon");
        for(int j=0;j<4;++j)if(rowVisible(j) && tipOverlaps(tip,holdRows[j]))throw std::runtime_error("Basic tooltip covers an action");
    }
    for(int i=0;i<int(quickRows.size());++i) {
        const auto r=quickRows[i];POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
        holdFinished=false;pieReady=true;holdMoved=true;renderedHit=32+i;
        const auto tip=quickTipBounds(i);
        if(tip.w>quickRows[0].top)throw std::runtime_error("Layers tooltip must prefer above the icon group");
        for(const auto& button:quickRows)if(tip.x<button.right && tip.z>button.left && tip.y<button.bottom && tip.w>button.top)
            throw std::runtime_error("Quick tooltip overlaps either row");
        if(tip.z<=tip.x || tipOverlaps(tip,r) || tip.x<ImGui::GetMainViewport()->Pos.x || tip.z>ImGui::GetMainViewport()->Pos.x+ImGui::GetMainViewport()->Size.x ||
            holdActionAt({LONG((tip.x+tip.z)*.5f),LONG((tip.y+tip.w)*.5f)})!=-1)
            throw std::runtime_error("Quick tooltip overlaps icon, clips or commits a gesture");
        for(int action=0;action<4;++action)if(rowVisible(action)) {
            const auto card=holdRows[action];
            if(tip.x<card.right && tip.z>card.left && tip.y<card.bottom && tip.w>card.top)
                throw std::runtime_error("Quick tooltip overlaps a primary action");
        }
        if(holdActionAt(middle)!=32+i)throw std::runtime_error("Quick segment not reachable");
        const auto count=testedActions.size();finishHold(middle,true,&middle);finishHold(middle,true,&middle);
        if(testedActions.size()!=count+1 || testedActions.back()!=quickActions[i])throw std::runtime_error("Quick segment replay or wrong command");
        holdFinished=false;pieReady=true;renderedHit=32+i;
        POINT blank={LONG(pieCenter.x),LONG(pieCenter.y)};
        finishHold(middle,true,&blank);
        if(testedActions.back()!="hide")throw std::runtime_error("Quick segment stale hover committed");
        holdFinished=false;pieReady=true;quickMask=255 & ~(1u<<i);
        const auto disabled=testedActions.size();send(quickActions[i]);
        if(holdActionAt(middle)!=-1 || testedActions.size()!=disabled)throw std::runtime_error("Disabled quick segment executed");
        quickMask=255;
        pinned=true;holdFinished=false;
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(float(middle.x),float(middle.y));
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);
        if(testedActions.back()!=quickActions[i] || !holdFinished)throw std::runtime_error("Pinned quick click failed");
        pinned=false;
    }
    quickMask=127;inputFocused=true;holdFinished=false;numberFrame(ImGuiKey_None,false);
    if(quickEnabled(0))throw std::runtime_error("Quick action bypassed input protection");
    inputFocused=false;panelKind=1;shapeToolsReady=shapeStyleReady=true;
    const auto priorKind=layerKind,priorCount=layerCount;
    layerKind=6;layerCount=1;setHoldMode(true);numberFrame(ImGuiKey_None,false);holdMoved=true;
    const auto firstShape=shapeToolRows.front();
    if(std::abs(quickRows[0].top-firstShape.bottom-quickGroupGap*scale)>scale ||
       firstShape.left!=quickRows[0].left ||
       std::abs(shapeToolRows.back().right+menuShadow::extent*scale-pieCenter.x-canvasPieRightInset*scale)>scale)
        throw std::runtime_error("Canvas shapes lost their anchor or extended past the right inset");
    for(size_t i=0;i<shapeToolRows.size();++i){
        holdFinished=pinned=false;numberFrame(ImGuiKey_None,false);
        const auto r=shapeToolRows[i];const POINT pos={(r.left+r.right)/2,(r.top+r.bottom)/2};
        if(std::abs(r.right-r.left-figmaDisplayIconWidth*scale)>1 ||
           std::abs(r.bottom-r.top-figmaDisplayWidgetHeight*scale)>1 ||
           holdActionAt(pos)!=shapeToolFirst+int(i) || i>0 && holdActionAt({r.left,pos.y})!=-1 ||
           actionTipBounds(shapeToolFirst+int(i)).z<=0)
            throw std::runtime_error("A canvas shape tool or its divider has the wrong hit");
        const auto beforeShapes=testedActions.size();renderedHit=shapeToolFirst+int(i);
        finishHold(pos,true,&pos);finishHold(pos,true,&pos);
        if(testedActions.size()!=beforeShapes+1 || testedActions.back()!=shapeToolActions[i])
            throw std::runtime_error("A canvas shape gesture did not dispatch exactly once");
        holdFinished=false;pinned=true;numberFrame(ImGuiKey_None,false);
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(float(pos.x),float(pos.y));
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(testedActions.size()!=beforeShapes+2 || testedActions.back()!=shapeToolActions[i])
            throw std::runtime_error("A canvas shape icon did not dispatch exactly once");
    }
    shapeStyleReady=true;
    for(size_t i=0;i<shapeToolRows.size();++i){
        setHoldMode(true);numberFrame(ImGuiKey_None,false);
        const auto r=shapeToolRows[i];const POINT pos={(r.left+r.right)/2,(r.top+r.bottom)/2};
        const auto count=testedActions.size();
        if(canvasShape.active() || shapePanelVisible() || !canvasShape.begin(pos) || !pinned)
            throw std::runtime_error("Canvas tool options were not right-click only");
        const Json sample={{"fill",Json::array({107,72,84})},{"stroke",nullptr},{"width",3.5},{"dash","solid"}};
        Json event={{"tool",shapeToolActions[i]},{"style",sample},{"epoch",menuEpoch-1}};
        canvasShape.receive(event);
        if(canvasShape.loaded)throw std::runtime_error("Accepted stale canvas settings");
        busyFeedback=true;taskBusy=true;numberFrame(ImGuiKey_None,false);
        if(!IsRectEmpty(&canvasShape.bounds) || canvasShape.exitArmed || testedActions.size()!=count)
            throw std::runtime_error("Pending shape indicator took input");
        if(i==0){
            for(const float dpi:{1.f,1.5f,2.f,3.5f}){
                const ImVec2 origin{-1920,0},size{1920,1080};
                for(auto point:{ImVec2{-1920,0},ImVec2{-1,1079},ImVec2{-960,540}}){
                    const auto at=activity::compactCenter(point,origin,size,dpi);
                    const float margin=(menuCheckSize*.5f+menuDenseGap)*dpi;
                    if(at.x<origin.x+margin || at.x>origin.x+size.x-margin || at.y<margin || at.y>size.y-margin ||
                       std::abs(point.x-at.x)<margin || std::abs(point.y-at.y)<margin)
                        throw std::runtime_error("Pending shape indicator clipped or under pointer");
                }
            }
        }
        taskBusy=false;
        event["epoch"]=menuEpoch;canvasShape.receive(event);
        if(!canvasShape.loaded || canvasShape.payload()!=sample)throw std::runtime_error("Canvas settings did not follow Photoshop");
        finishHold(pos);numberFrame(ImGuiKey_None,false);
        if(busyFeedback || !PtInRect(&canvasShape.bounds,pos) || count!=testedActions.size() || !canvasShape.current())
            throw std::runtime_error("Canvas tool options lost their anchor or committed on key up");
        if(i==0){
            auto& paints=canvasShape.paints;
            const auto header=canvasShape.bounds;
            paints.mode(1);numberFrame(ImGuiKey_None,false);
            if(header.top!=canvasShape.bounds.top || header.left!=canvasShape.bounds.left)
                throw std::runtime_error("Canvas channel moved while switching to gradient");
            if(canvasShape.value(0).at("opacity_stops").size()!=2)throw std::runtime_error("Missing tool gradient");
            canvasShape.timelineBounds={10,40,570,92};
            const POINT timeline{110,65},paintButton{110,26};
            if(!canvasShape.gradient() || canvasShape.wantsEditor(timeline,false) ||
               canvasShape.wantsEditor(paintButton,false) || canvasShape.wantsEditor(timeline,true) ||
               !canvasShape.wantsEditor(timeline,false))
                throw std::runtime_error("Gradient dock must expand on the timeline, not its paint buttons");
            auto dock=canvasShape;
            dock.dock=CanvasShapePanel::Dock::offer;
            dock.exitArmed=true;
            const POINT canvas{dock.bounds.right+30,dock.bounds.top};
            const auto original=dock.payload();
            dock.leave(canvas,false,true);
            dock.leave(canvas,true,true,true);
            dock.leave(canvas,false,false,true);
            if(count!=testedActions.size() || !dock.current() || dock.payload()!=original)
                throw std::runtime_error("Gradient offer committed on movement or blocked press");
            dock.leave(canvas,false,true,true);
            dock.leave(canvas,false,true,true);
            if(count+1!=testedActions.size() || testedActions.back()!=shapeToolActions[i] || testedGradientOpen!=original)
                throw std::runtime_error("Gradient canvas press did not retain the original tool draft exactly once");
            testedActions.pop_back();holdFinished=false;
            paints.patterns=Json::array({"Leaves"});paints.mode(2);numberFrame(ImGuiKey_None,false);
            if(canvasShape.value(0).at("name")!="Leaves")throw std::runtime_error("Missing tool pattern");
            paints.mode(0);
            if(canvasShape.payload()!=sample)throw std::runtime_error("Tool lost its solid fill");
            paints.mode(1);
            if(canvasShape.payload()!=original)throw std::runtime_error("Tool lost its gradient on switching back");
            paints.mode(0);
        }
        const POINT out{canvasShape.bounds.right+2,canvasShape.bounds.top};
        const POINT inside{pos.x-LONG(12*scale),pos.y+LONG(6*scale)};
        auto sweep=canvasShape;
        sweep.exitArmed=false;sweep.hoverSince=0;
        sweep.observeCompact(pos,true,true,false,10);
        sweep.observeCompact(pos,false,true,false,500);
        sweep.observeCompact(inside,false,true,false,520);
        sweep.observeCompact(out,false,true,false,546);
        sweep.leave(out,false,true);
        sweep.observeCompact(out,false,true,false,1000);
        sweep.leave(out,false,true);
        if(sweep.exitArmed || !sweep.current() || testedActions.size()!=count)
            throw std::runtime_error("Fast pass closed unedited canvas options");
        auto settled=sweep;
        settled.observeCompact(inside,false,true,false,1100);
        settled.observeCompact(inside,false,true,false,1100+CanvasShapePanel::hoverCommitMs);
        if(!settled.exitArmed)throw std::runtime_error("Settled shape hover never armed exit");
        sweep.leave(out,false,true,true);sweep.leave(out,false,true,true);
        if(testedActions.size()!=count+1 || testedActions.back()!=shapeToolActions[i])
            throw std::runtime_error("First explicit canvas press did not bypass hover protection");
        testedActions.pop_back();holdFinished=false;
        canvasShape.observeCompact(pos,true,true,true,20);
        if(!canvasShape.exitArmed)throw std::runtime_error("Panel press delayed drawing");
        canvasShape.leave(out,true,true);
        canvasShape.leave(out,false,false);
        if(testedActions.size()!=count)throw std::runtime_error("Canvas style committed while dragging or unfocused");
        canvasShape.dash=1;canvasShape.enabled[1]=true;canvasShape.width=5;
        canvasShape.leave(out,false,true);canvasShape.leave(out,false,true);
        if(testedActions.size()!=count+1 || testedActions.back()!=shapeToolActions[i] ||
           testedGradientOpen.at("width")!=5 || testedGradientOpen.at("dash")!="dashed")
            throw std::runtime_error("Canvas tool options did not apply exactly once");
    }
    const bool oldEmptyReady=emptyCanvasReady,oldEmptySelection=emptyCanvasSelection;
    layerCount=layerKind=0;emptyCanvasSelection=true;emptyCanvasReady=false;
    setHoldMode(true);holdFinished=false;inputFocused=false;
    if(shapeToolsVisible())throw std::runtime_error("Empty selection requires a compatible plugin");
    emptyCanvasReady=true;numberFrame(ImGuiKey_None,false);
    if(!shapeToolsEnabled() || IsRectEmpty(&shapeToolRows.back()))
        throw std::runtime_error("No shape pen on a verified empty selection");
    emptyCanvasSelection=false;
    if(shapeToolsVisible())throw std::runtime_error("Unverified selection unlocked shape tools");
    emptyCanvasSelection=oldEmptySelection;emptyCanvasReady=oldEmptyReady;layerKind=6;layerCount=1;
    shapeStyleReady=false;setHoldMode(true);
    holdFinished=false;inputFocused=true;numberFrame(ImGuiKey_None,false);
    if(shapeToolsEnabled() || holdActionAt({firstShape.left+2,firstShape.top+2})!=-1)
        throw std::runtime_error("Canvas shape tools bypassed input protection");
    inputFocused=false;panelKind=2;numberFrame(ImGuiKey_None,false);
    if(shapeToolRows.front().right)throw std::runtime_error("Layer menu displayed the canvas shape row");
    std::cout<<"Canvas shape row passed: direct buttons, gesture, seam, tooltips and input protection\n";
    shapeToolsReady=false;layerKind=priorKind;layerCount=priorCount;
    inputFocused=false;panelKind=4;numberFrame(ImGuiKey_None,false);
    for(const auto& r:quickRows)if(r.right || r.bottom)throw std::runtime_error("Home retained quick segments");
    testedActions.resize(quickCount);quickMask=0;layerAware=oldAware;layerMask=oldMask;
    panelKind=2;holdFinished=false;numberFrame(ImGuiKey_None,false);
    accept({{"type","operation"},{"busy",true},{"action","color"}});
    setHoldMode(true);
    SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    numberFrame(ImGuiKey_4,true);numberFrame(ImGuiKey_4,false);
    if (!busyFeedback || pieReady || pendingHit!=-1 || renderedHit!=-1 || canExecute() ||
        pieFrameOpacity!=1.f || hostSurface.opacity!=0.f || !IsWindowVisible(window) || ImGui::GetDrawData()->TotalVtxCount<=0)
        throw std::runtime_error("Busy feedback did not render alone through production show path");
    for (const auto& r:holdRows) if (r.right || r.bottom)
        throw std::runtime_error("Busy feedback retained action hit regions");
    for (const auto& r:labelRows) if (r.right || r.bottom)
        throw std::runtime_error("Busy feedback retained label hit regions");
    accept({{"type","notice"},{"scope","operation"},{"ok",true},{"message","Completed"}});
    accept({{"type","operation"},{"busy",false}});
    numberFrame(ImGuiKey_2,true);numberFrame(ImGuiKey_2,false);
    if (!busyFeedback || canExecute() || testedActions.size()!=before)
        throw std::runtime_error("Completion expanded feedback or executed a hidden action");
    completionStarted=GetTickCount64()-500;
    if(SendMessageW(window,WM_APP+24,0,0)!=1)
        throw std::runtime_error("Confirmed completion did not become refresh-ready");
    const auto oldEpoch=menuEpoch;
    Json resume={{"epoch",oldEpoch},{"next_epoch",oldEpoch+1},{"resume",true},
        {"flags",uint64_t(64)|(uint64_t(15)<<8)|(uint64_t(2)<<12)|(uint64_t(1)<<17)|(uint64_t(127)<<32)},
        {"shape",{{"available",false}}}};
    auto applyResume=[&](const Json& value){const auto payload=value.dump();
        COPYDATASTRUCT packet{0x4d435458,DWORD(payload.size()+1),const_cast<char*>(payload.c_str())};
        return SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&packet));};
    auto staleResume=resume;staleResume["epoch"]=oldEpoch-1;
    if(applyResume(staleResume))
        throw std::runtime_error("Old completion epoch resumed the menu");
    taskBusy=true;
    if(applyResume(resume))throw std::runtime_error("Busy completion resumed actions");
    taskBusy=false;taskFailed=true;
    if(applyResume(resume))throw std::runtime_error("Failed completion resumed actions");
    taskFailed=false;taskRecovery="Result unknown";
    if(applyResume(resume))throw std::runtime_error("Unknown result resumed actions");
    taskRecovery.clear();inputFocused=true;
    if(applyResume(resume))throw std::runtime_error("Input protection allowed completion resume");
    inputFocused=false;
    if(applyResume(resume))throw std::runtime_error("Retired completion restore packet accepted");
    auto hoverReturn=resume;hoverReturn["resume"]=false;hoverReturn["hover_return"]=true;
    if(applyResume(hoverReturn))throw std::runtime_error("Unrequested hover return accepted");
    hoverReturnConfirmed=true;taskFailed=true;
    if(applyResume(hoverReturn))throw std::runtime_error("Failed hover return accepted");
    taskFailed=false;taskBusy=true;
    if(applyResume(hoverReturn))throw std::runtime_error("Busy hover return accepted");
    taskBusy=false;inputFocused=true;
    if(applyResume(hoverReturn))throw std::runtime_error("Input hover return accepted");
    inputFocused=false;panelKind=2;
    if(!applyResume(hoverReturn) || menuEpoch!=oldEpoch+1 || busyFeedback || !pinned || shapePanelOpen || hoverReturnConfirmed)
        throw std::runtime_error("Verified hover confirmation failed: "+Json{{"epoch",menuEpoch},{"expected",oldEpoch+1},
            {"busy",taskBusy},{"feedback",busyFeedback},{"ready",completionReady()},{"preview",maskPreviewStarted},
            {"pinned",pinned},{"panel",shapePanelOpen},{"confirmed",hoverReturnConfirmed}}.dump());
    numberFrame(ImGuiKey_None,false);
    if(!canExecute() || ImGui::GetDrawData()->TotalVtxCount<=0 || applyResume(hoverReturn))
        throw std::runtime_error("Hover return lost content or accepted duplicate epoch");
    std::cout<<"Hover return confirmed: fresh epoch and visible ordinary menu; unrequested/busy/failure/input/duplicate rejected\n";
    for(int panel:{1,2})for(const char* host:{"23.3.0","24.0.1","24.2.0","25.5.1"}) {
        procedure(window,WM_APP+26,2,0);
        ShowWindow(window,SW_HIDE);panelKind=panel;inputFocused=false;
        Json wakeSettings={{"enabled",true},{"shortcuts",Json::object()}};
        accept({{"type","status"},{"data",{{"photoshop",{{"connected",true},{"document","owned-test.psd"},
            {"photoshop_version",host},{"uxp_version","0.3.51"},{"uxp_ready",true},{"busy",true}}},{"settings",wakeSettings}}}});
        accept({{"type","operation"},{"busy",true},{"action","color"}});
        setHoldMode(true);
        SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
        numberFrame(ImGuiKey_None,false);
        if(!busyMenuWake || !busyFeedback || canExecute() || ImGui::GetDrawData()->TotalVtxCount<=0)
            throw std::runtime_error("Caps busy wake did not start with visible exclusive running content");
        accept({{"type","notice"},{"scope","operation"},{"ok",true},{"message","Completed"}});
        accept({{"type","operation"},{"busy",false}});completionStarted=GetTickCount64()-500;
        Json wake={{"epoch",menuEpoch},{"next_epoch",menuEpoch+1},{"busy_wake",true},
            {"flags",uint64_t(64)|(uint64_t(15)<<8)|(uint64_t(2)<<12)|(uint64_t(1)<<17)|(uint64_t(127)<<32)},
            {"shape",{{"available",false}}}};
        if(SendMessageW(window,WM_APP+28,0,0)!=1 || SendMessageW(window,WM_APP+24,0,0)!=1)
            throw std::runtime_error("Successful Caps busy menu never requested fresh wakeup");
        busyMenuWake=false;if(applyResume(wake))throw std::runtime_error("Unrequested busy wake accepted");busyMenuWake=true;
        taskBusy=true;if(applyResume(wake))throw std::runtime_error("Running busy wake accepted");taskBusy=false;
        taskFailed=true;if(applyResume(wake))throw std::runtime_error("Failed busy wake accepted");taskFailed=false;
        taskRecovery="unknown";if(applyResume(wake))throw std::runtime_error("Unknown busy wake accepted");taskRecovery.clear();
        inputFocused=true;if(applyResume(wake) || SendMessageW(window,WM_APP+24,0,0))throw std::runtime_error("Input busy wake accepted");inputFocused=false;
        maskPreviewStarted=true;if(applyResume(wake))throw std::runtime_error("Active preview busy wake accepted");maskPreviewStarted=false;
        auto stale=wake;stale["epoch"]=menuEpoch-1;if(applyResume(stale))throw std::runtime_error("Stale busy wake accepted");
        if(!applyResume(wake) || busyMenuWake || busyFeedback || !pinned || holdFinished)
            throw std::runtime_error("Verified busy wake failed");
        numberFrame(ImGuiKey_None,false);
        if(!IsWindowVisible(window) || !canExecute() || ImGui::GetDrawData()->TotalVtxCount<=0 || applyResume(wake) ||
            !quickEnabled(1) || pieFrameOpacity<=.05f || (SendMessageW(window,WM_APP+27,menuEpoch,0)&0xd800)!=(panel==2?0xd800:0x9800))
            throw std::runtime_error("Busy wake lost visible content or accepted duplicate");
        ShowWindow(window,SW_HIDE);if(applyResume(wake))throw std::runtime_error("Hidden busy menu reopened");
        setHoldMode(true);if(busyMenuWake)throw std::runtime_error("Idle reopen inherited busy wake intent");
        SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
    procedure(window,WM_APP+26,0,0);
    std::cout<<"Caps busy wake: 23.3/24.0/24.2/25.5 status contracts, fresh epoch + visible fixed ordinary content; failure/unknown/input/preview/stale/duplicate/hidden rejected\n";
    // All compact successes qualify, irrespective of layer/canvas/home scope or hold mode.
    for(int scope:{0,1,2,3,4})for(bool held:{false,true}){
        panelKind=scope;setHoldMode(held);holdFinished=false;
        accept({{"type","operation"},{"busy",true},{"action","color"}});
        accept({{"type","notice"},{"scope","operation"},{"ok",true},{"message","Completed"}});
        accept({{"type","operation"},{"busy",false}});
        if(SendMessageW(window,WM_APP+24,0,0))throw std::runtime_error("Success closed before feedback interval");
        completionStarted=GetTickCount64()-500;
        if(SendMessageW(window,WM_APP+24,0,0)!=1)throw std::runtime_error("Completed scope never became close-ready");
        taskBusy=true;if(completionReady())throw std::runtime_error("Running operation became close-ready");taskBusy=false;
        taskFailed=true;if(completionReady())throw std::runtime_error("Failure became close-ready");taskFailed=false;
        taskRecovery="unknown";if(completionReady())throw std::runtime_error("Unknown became close-ready");taskRecovery.clear();
    }
    ShowWindow(window,SW_HIDE);
    if(SendMessageW(window,WM_APP+24,0,0))throw std::runtime_error("Hidden feedback became close-ready");
    panelKind=2;setHoldMode(true);
    SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    numberFrame(ImGuiKey_None,false);
    if (busyFeedback || !canExecute() || !pieReady || SendMessageW(window,WM_APP+24,0,0))
        throw std::runtime_error("Explicit reopen inherited completed feedback");
    std::cout<<"Completion close readiness passed: all five scopes, held/pinned, 450ms delay, busy/failure/unknown/hidden guards, no restore packet, fresh reopen\n";
    const Json clipboardEvent={{"type","clipboard.chooser"},{"epoch",menuEpoch},{"copying",true},
        {"commands",{"shape.copyPaint","copyStyle"}}};
    taskRecovery="unknown";accept(clipboardEvent);
    if(clipboardChoice.active)throw std::runtime_error("Clipboard chooser overlaid an unknown Photoshop task");
    taskRecovery.clear();taskBusy=busyFeedback=taskHasResult=busyMenuWake=true;
    accept(clipboardEvent);numberFrame(ImGuiKey_None,false);
    if(!clipboardChoice.active || canExecute())
        throw std::runtime_error("Clipboard chooser was lost or became executable during a previous busy snapshot");
    updateBusy(false);numberFrame(ImGuiKey_None,false);
    if(!clipboardChoice.active || busyFeedback || busyMenuWake || !canExecute() || pieAnimating ||
        ImGui::GetDrawData()->TotalVtxCount<=0)throw std::runtime_error("Completed feedback covered the clipboard chooser");
    setHoldMode(true);
    {
        if(!LayerMovePanel::selfTestChoiceAnchor())throw std::runtime_error("Layer move choices displaced a pending click");
        ClipboardChoicePanel chooser;
        chooser.open(Json{{"copying",true},{"commands",{"shape.copyFill","copyStyle","shape.copyStroke",
            "shape.copyStrokeColor","shape.copyPaint","shape.copyFillStyle"}}});
        for(float dpi:{1.f,2.f}){
            const ImVec2 center{760,450};
            const auto ring=chooser.layout(center,dpi,{0,0},{1920,1040},menuFont(MenuTextRole::Control),24*dpi);
            if(ring.count!=6 || ring.items[0].right>=center.x || ring.items[1].left<=center.x ||
               ring.items[2].bottom>=center.y || ring.items[4].top<=center.y ||
               ring.hit({760,450},dpi)!=-1)throw std::runtime_error("Clipboard radial groups overlap the center");
            // High DPI labels can increase the radius beyond the default.
            if(ring.radius<menuRadialRadius*dpi)
                throw std::runtime_error("Clipboard ring shrank in an unconstrained work area");
            for(int i=0;i<ring.count;++i){
                const RECT r=ring.items[i];
                if(std::abs(std::hypot((r.left+r.right)*.5f-ring.center.x,
                    (r.top+r.bottom)*.5f-ring.center.y)-ring.radius)>1.f)
                    throw std::runtime_error("Clipboard segment centres have unequal radii");
                if(ring.hit({(r.left+r.right)/2,(r.top+r.bottom)/2},dpi)!=i)
                    throw std::runtime_error("Clipboard hover did not match the visible item");
                if((i==3 || i==5) && (r.left!=ring.items[i-1].right ||
                   ring.hit({r.left,(r.top+r.bottom)/2},dpi)!=-1))
                    throw std::runtime_error("Clipboard divider activated a command");
            }
        }
    }
    const auto shapeCount=testedActions.size();
    for(int r=0;r<=255;r+=51)for(int g=0;g<=255;g+=51)for(int b=0;b<=255;b+=51){
        perceptual::Color source={double(r),double(g),double(b)},back=perceptual::fromLab(perceptual::lab(source));
        for(int i=0;i<3;++i)if(std::abs(back[i]-source[i])>.01)throw std::runtime_error("Oklab sRGB roundtrip failed");
    }
    const auto perceptualMid=perceptual::mix({255,0,0},{0,0,255},.5,"perceptual");
    if(std::abs(perceptualMid[0]-140.36)>1 || std::abs(perceptualMid[1]-83.03)>1 || std::abs(perceptualMid[2]-162.31)>1)
        throw std::runtime_error("Oklab reference midpoint failed");
    for(int h=0;h<360;h+=10){const auto mapped=perceptual::fromLch(.7,.5,h),p=perceptual::lch(mapped);
        if(std::abs(p[0]-.7)>.0001 || std::abs(perceptual::hue(p[2]-h+180)-180)>.01)
            throw std::runtime_error("Perceptual gamut map changed hue or lightness");}
    {PerceptualPickerState standard;standard.cache();
        const ImU32 stops[]={IM_COL32(255,0,0,255),IM_COL32(255,255,0,255),IM_COL32(0,255,0,255),IM_COL32(0,255,255,255),IM_COL32(0,0,255,255),IM_COL32(255,0,255,255),IM_COL32(255,0,0,255)};
        static_assert(PerceptualPickerState::hueSegments%6==0);
        for(int i=0;i<7;++i)
            if(standard.mesh[i*PerceptualPickerState::hueSegments/6]!=stops[i])
                throw std::runtime_error("Standard HSV hue stops differ from RGB picker");
        for(double l:{.2,.5,.8})for(double c:{.02,.1,.25})for(int role=0;role<4;++role)for(int h=0;h<360;h+=30){
            standard.base={l,c,40};standard.dragHue(h,role);
            const double actual=PerceptualPickerState::stripHue(perceptual::wheelColor(standard.base,role),h);
            if(std::abs(perceptual::hue(actual-h+180)-180)>.25 || standard.base[0]!=l || standard.base[1]!=c)
                throw std::runtime_error("Standard hue drag changed L/C or marker alignment");
        }
    }
    PerceptualPickerState harmony;harmony.base={.65,.12,40};harmony.dragPoint(220,.6,3);
    if(std::abs(harmony.base[2]-40)>.001)throw std::runtime_error("Complementary handle did not rotate linked base");
    harmony.cache();auto builds=harmony.meshBuilds;harmony.base[2]=80;harmony.cache();
    if(harmony.meshBuilds!=builds)throw std::runtime_error("Hue drag rebuilt unchanged wheel mesh");
    for(const auto& rgb:std::vector<perceptual::Color>{{0,0,0},{255,255,255},{128,128,128},{1,1,1},{254,254,254},{255,0,0},{0,255,0},{0,0,255},{48,216,111}})
        for(float radius:{38.f,60.f,100.f})for(float uiScale:{1.f,2.f}){
            harmony.base=perceptual::lch(rgb);harmony.layout({300,300},radius*uiScale,uiScale);
            const auto layouts=harmony.layoutBuilds;harmony.layout({300,300},radius*uiScale,uiScale);
            if(harmony.layoutBuilds!=layouts)throw std::runtime_error("Idle wheel rebuilt its handle layout");
            for(int i=0;i<perceptual::wheelCount;++i){
                if(harmony.hit(harmony.points[i],uiScale)!=i)throw std::runtime_error("Simultaneous wheel handles overlap or cannot be selected: "+std::to_string(i));
                for(int j=0;j<i;++j)if(std::hypot(harmony.points[i].x-harmony.points[j].x,harmony.points[i].y-harmony.points[j].y)<(harmony.markerExtent(i)+harmony.markerExtent(j)+5.f)*uiScale)
                    throw std::runtime_error("Wheel handles lost visible separation");
            }
        }
    if(harmonyMarkerRoles[0]!=harmonyMarkerRoles[1] || harmonyMarkerRoles[1]!=harmonyMarkerRoles[2] ||
       harmonyMarkerRoles[0]==harmonyMarkerRoles[3])throw std::runtime_error("Harmony role shapes lost their semantic grouping");
    // Polygon corners extend beyond the old circular hit boundary.
    for(int i=0;i<perceptual::wheelCount;++i){
        const auto& g=PerceptualPickerState::geometry(i);const float u=PerceptualPickerState::markerRadius(i)/4.5f;
        for(int n=0;n<g.count;++n){
            ImVec2 vertex={100+(g.points[n].x-4.5f)*u,100+(g.points[n].y-4.5f)*u};
            if(!PerceptualPickerState::markerHit(i,{100,100},vertex,1))throw std::runtime_error("Visible marker vertex has no hit");
        }
        if(PerceptualPickerState::markerHit(i,{100,100},{100+PerceptualPickerState::markerExtent(i)+3.f,100},1))
            throw std::runtime_error("Marker hit extends beyond its visible padded bounds");
    }
    {const auto before=testedActions.size(),events=testedMaskEvents.size();
        procedure(window,WM_APP+26,1,0);send("label.red");commitShapeDraft();emitMaskPreview();
        if(testedActions.size()!=before || testedMaskEvents.size()!=events)throw std::runtime_error("Read-only menu inspection emitted an action");
        if(procedure(window,WM_APP+27,menuEpoch+1,0))throw std::runtime_error("Old menu inspection accepted a different epoch");
        procedure(window,WM_APP+26,0,0);}
    Json shapeFixture={{"available",true},{"live_preview",true},{"revision","test:1"},
        {"mask",{{"feather",0},{"density",100}}},
        {"fill",{{"kind","solid"},{"enabled",true},{"rgb",{12,34,56}}}},
        {"stroke",{{"kind","solid"},{"enabled",false},{"rgb",{0,0,0}},{"width",1}}},
        {"patterns",{"Test Pattern"}}};
    shapeEditor.prepare(shapeFixture);setHoldMode(true);shapePanelOpen=true;panelKind=2;layerAware=true;layerKind=6;layerCount=1;layerLocked=layerBackground=false;
    {ShapeColorEditor isolated;isolated.prepare(shapeFixture);isolated.mode(1);
        isolated.current()["method"]="classic";isolated.methodExplicit[0]=true;
        isolated.current()["stops"][0]["rgb"][0]=120;isolated.changed();
        if(isolated.current()["method"]!="classic")throw std::runtime_error("Explicit interpolation choice was overwritten by color edit");
        const auto gradient=isolated.current();
        isolated.mode(0);isolated.mode(1);
        if(isolated.current()!=gradient || !isolated.methodExplicit[0])throw std::runtime_error("Gradient round-trip changed interpolation");
        isolated.methodExplicit[0]=false;isolated.current()["stops"][0]["rgb"][0]=121;isolated.changed();
        if(isolated.current()["method"]!="perceptual")throw std::runtime_error("Default gradient edit did not use perceptual method");}
    SetWindowPos(window,nullptr,0,0,int(920*scale),int(menuShapeWindowHeight*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    ImGui_ImplWin32_NewFrame();
    const bool priorCaps=capsReady,priorSmart=individualSmartReady;
    const unsigned priorQuick=quickMask;capsReady=individualSmartReady=true;
    const auto rightDockLayout=2|16|64|(15<<8)|(6<<12)|(1<<17)|(127ull<<32)|((uint64_t(std::lround(200*scale))+1)<<40)|(1ull<<56);
    procedure(window,WM_APP+17,rightDockLayout,menuEpoch);io.AddMousePosEvent(-1000,-1000);numberFrame(ImGuiKey_None,false);
    const auto leftEdge=ImGui::GetMainViewport()->Pos.x;
    if(std::abs(pieCenter.x-leftEdge-200*scale)>1.f || holdRows[0].right>=pieCenter.x || holdRows[2].left<leftEdge ||
       std::abs((holdRows[2].left+capsRows[6].right)*.5f-pieCenter.x)>1.f || IsRectEmpty(&shapeEditor.maskBounds) ||
       shapeEditor.maskBounds.left<=quickRows[6].right || capsRows[10].right!=shapeEditor.maskBounds.right ||
       capsRows[10].top<shapeEditor.maskBounds.bottom || capsRows[10].right>leftEdge+ImGui::GetMainViewport()->Size.x ||
       quickRows[0].left<=holdRows[1].right)
        throw std::runtime_error("Left-edge Caps changed the original control layout");
    shapePanelOpen=true;numberFrame(ImGuiKey_None,false);
    if(shapeEditor.bounds.left<=shapeModeBounds.right || shapeEditor.bounds.top>shapeModeBounds.top+1 || shapeEditor.bounds.bottom<=shapeModeBounds.top)
        throw std::runtime_error("Left-dock Caps menu lost the right-hand editor or pointer anchor");
    {
        const auto& picker=perceptualPicker.wheelBounds;
        const auto& square=perceptualPicker.squareBounds;
        if(IsRectEmpty(&picker) || picker.right-picker.left<(menuPanelWidth-2*menuControlPadding)*scale-4 || std::abs((square.right-square.left)-(square.bottom-square.top))>1 ||
           std::abs((picker.left-shapeEditor.bounds.left)-(shapeEditor.bounds.right-picker.right))>2 ||
           shapeEditor.bounds.bottom>ImGui::GetMainViewport()->Pos.y+ImGui::GetMainViewport()->Size.y)
            throw std::runtime_error("Right-docked solid picker has asymmetric margins, distortion or overflow");
    }
    {
        const bool wasAuto=shapeAutoExpanded;
        const int savedAnchor=pieAnchorX;
        shapeAutoExpanded=true;
        for(bool right:{false,true}){
            shapePanelRight=right;
            pieAnchorX=right?int(std::lround(200*scale)):int(std::floor(io.DisplaySize.x-pieRightInset*scale));
            RECT channel{},paint{};
            for(int selection:{0,1,0}){
                shapeEditor.channel=selection;
                numberFrame(ImGuiKey_None,false);
                RECT overlap{},sort={holdRows[2].left,holdRows[2].top,capsRows[6].right,holdRows[2].bottom};
                InflateRect(&sort,LONG(std::floor(menuPanelGap*scale))-1,LONG(std::floor(menuPanelGap*scale))-1);
                const auto titleExtent=menuFont(MenuTextRole::Body)->CalcTextSizeA(menuFont(MenuTextRole::Body)->LegacySize,FLT_MAX,0,panelTitle());
                const RECT titleBox={LONG(std::floor(pieCenter.x-std::max(19*scale,titleExtent.x*.5f))),LONG(std::floor(pieCenter.y-40*scale)),
                    LONG(std::ceil(pieCenter.x+std::max(19*scale,titleExtent.x*.5f))),LONG(std::ceil(pieCenter.y+19*scale))};
                if(IsRectEmpty(&shapeEditor.channelBounds) || IsRectEmpty(&shapeEditor.bounds) ||
                   IntersectRect(&overlap,&sort,&shapeEditor.bounds) || IntersectRect(&overlap,&titleBox,&shapeEditor.bounds) ||
                   !IsRectEmpty(&dimensionToolRow) ||
                   (!IsRectEmpty(&channel) && (!EqualRect(&channel,&shapeEditor.channelBounds) ||
                    !IsRectEmpty(&paint) && paint.top!=shapeEditor.bounds.top)))
                    throw std::runtime_error("Paint channel moved, overlapped sort/title or exposed canvas dimensions");
                channel=shapeEditor.channelBounds;paint=shapeEditor.bounds;
            }
        }
        pieAnchorX=savedAnchor;
        shapeAutoExpanded=wasAuto;
    }
    const int rightAnchor=int(std::floor(ImGui::GetMainViewport()->Size.x-pieRightInset*scale));
    const auto rightEdgeLayout=(rightDockLayout&((1ull<<40)-1))|((uint64_t(rightAnchor)+1)<<40);
    procedure(window,WM_APP+17,rightEdgeLayout,menuEpoch);numberFrame(ImGuiKey_None,false);
    const auto rightEdge=leftEdge+ImGui::GetMainViewport()->Size.x;
    if(std::abs(quickRows[6].right+menuShadow::extent*scale-rightEdge)>2.f ||
       holdRows[0].left<=pieCenter.x || holdRows[0].right+menuShadow::extent*scale>rightEdge+1 ||
       holdRows[0].bottom>=quickRows[0].top || std::abs((holdRows[2].left+capsRows[6].right)*.5f-pieCenter.x)>1.f)
        throw std::runtime_error("Right-edge Caps clipped its controls or changed their layout");
    pieAnchorX=-1;shapePanelRight=false;capsReady=priorCaps;individualSmartReady=priorSmart;quickMask=priorQuick;
    numberFrame(ImGuiKey_None,false);holdMoved=true;
    // Exercise the real expander path before isolated control fixtures.
    shapePanelOpen=false;shapeHoverBounds={};io.AddMousePosEvent(-1000,-1000);numberFrame(ImGuiKey_None,false);
    const auto switchEvents=testedMaskEvents.size(),switchActions=testedActions.size();const auto switchDraft=shapeEditor.draft;
    auto pointer=[&](float x,float y){io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(x,y);numberFrame(ImGuiKey_None,false);};
    auto toggleEditor=[&]{const auto icon=shapeModeRows[std::max(0,shapeExpansion.entry)];
        pointer(pieCenter.x,pieCenter.y);
        pointer((icon.left+icon.right)*.5f,(icon.top+icon.bottom)*.5f);};
    if(shapeEditor.bounds.right || !shapeModeBounds.right || IsRectEmpty(&shapeEditor.maskBounds) ||
       shapeEditor.dirty || !holdRows[0].right || testedMaskEvents.size()!=switchEvents)
        throw std::runtime_error("New menu did not open the mask beside ordinary actions");
    const bool priorGradientClipboard=gradientClipboardAvailable;
    capsReady=individualSmartReady=gradientClipboardAvailable=true;numberFrame(ImGuiKey_None,false);
    const auto maskPanel=shapeEditor.maskBounds,smart=capsRows[10];
    const float maskRowHeight=shapeMaskControlHeight(menuFont(MenuTextRole::Control)->LegacySize);
    if(maskPanel.right-maskPanel.left<=shapeModeBounds.right-shapeModeBounds.left ||
       std::abs(maskPanel.bottom-maskPanel.top-2*maskRowHeight-3*menuCompactGap*scale)>1 ||
       IsRectEmpty(&gradientPasteBounds) ||
       maskPanel.top!=holdRows[1].top || std::abs(maskPanel.right-(holdRows[1].left-quickGroupGap*scale))>1 ||
       smart.top<maskPanel.bottom || smart.right!=maskPanel.right || (footerBounds.w>footerBounds.y && footerBounds.y<smart.bottom) ||
       holdActionAt({(maskPanel.left+maskPanel.right)/2,(maskPanel.top+maskPanel.bottom)/2})!=100 ||
       holdActionAt({(smart.left+smart.right)/2,(smart.top+smart.bottom)/2})!=50)
        throw std::runtime_error("Mask and Smart Object placement, footer, or hit regions overlap");
    const auto savedAnchor=pieAnchorX;
    const auto savedSide=shapePanelRight;
    for(bool paste:{false,true}){
        shapePanelRight=true;pieAnchorX=int(230*scale);gradientClipboardAvailable=paste;
        numberFrame(ImGuiKey_None,false);
        const auto m=shapeEditor.maskBounds,b=capsRows[10];
        if(!IsRectEmpty(&shapeEditor.bounds) || IsRectEmpty(&m) || IsRectEmpty(&b) ||
           m.left<pieCenter.x+(menuQuickGroupOffset+menuQuickGroupMaxCount*figmaDisplayIconWidth)*scale ||
           b.right!=m.right || b.top<m.bottom || (paste && (IsRectEmpty(&gradientPasteBounds) || gradientPasteBounds.bottom>m.top)) ||
           holdActionAt({(m.left+m.right)/2,(m.top+m.bottom)/2})!=100 ||
           holdActionAt({(b.left+b.right)/2,(b.top+b.bottom)/2})!=50)
            throw std::runtime_error("Closed picker left the mask group on the wrong side of the Layers menu");
    }
    shapePanelRight=savedSide;pieAnchorX=savedAnchor;numberFrame(ImGuiKey_None,false);
    const POINT retiredMaskButton={(shapeModeBounds.left+shapeModeBounds.right)/2,
        LONG(shapeModeBounds.top-(menuControlHeight*.5f+menuCompactGap)*scale)};
    pointer(retiredMaskButton.x,retiredMaskButton.y);
    if(shapeHoverEntry!=-1 || shapePanelOpen ||
       testedActions.size()!=switchActions || testedMaskEvents.size()!=switchEvents)
        throw std::runtime_error("Retired mask entry still reacts to pointer movement");
    capsReady=priorCaps;individualSmartReady=priorSmart;gradientClipboardAvailable=priorGradientClipboard;numberFrame(ImGuiKey_None,false);
    const auto ordinarySelection=holdRows[0];
    expandCurrentShapeFill();numberFrame(ImGuiKey_None,false);
    RECT panelOverlap{};
    if(!shapeAutoExpanded || shapeHoverMode!=0 || IsRectEmpty(&shapeEditor.bounds) || !IsRectEmpty(&shapeModeBounds) ||
       IsRectEmpty(&shapeEditor.channelBounds) || IsRectEmpty(&shapeEditor.strokeWidthBounds) ||
       IsRectEmpty(&shapeEditor.maskBounds) || IntersectRect(&panelOverlap,&shapeEditor.bounds,&shapeEditor.maskBounds) ||
       !IsRectEmpty(&dimensionToolRow) ||
       !EqualRect(&ordinarySelection,&holdRows[0]) || shapeEditor.draft!=switchDraft || testedMaskEvents.size()!=switchEvents)
        throw std::runtime_error("Default fill must show unified Figma paint panel beside ordinary actions with no edits");
    capsReady=individualSmartReady=true;
    const auto maskFont=uiFontSize;
    // Constrain the menu to a 1080p work area as well as its normal height.
    for(int height:{int(menuShapeWindowHeight*scale),std::min(1040,int(500*scale))}){
        SetWindowPos(window,nullptr,0,0,std::min(1920,int(920*scale)),height,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();
        for(const char* size:{"small","medium","large"})for(bool right:{false,true}){
            uiFontSize=size;
            pieAnchorX=right?int(std::lround(200*scale)):int(std::floor(io.DisplaySize.x-pieRightInset*scale));
            shapePanelRight=right;numberFrame(ImGuiKey_None,false);
            const auto paint=shapeEditor.bounds,mask=shapeEditor.maskBounds,button=capsRows[10];
            const auto rail=shapeEditor.kindBounds;
            const LONG nearEdge=right?rail.right:paint.right,farEdge=right?paint.left:rail.left;
            if(IsRectEmpty(&rail) || rail.left<ImGui::GetMainViewport()->Pos.x ||
               std::abs(farEdge-nearEdge-menuPanelGap*scale)>1 || rail.bottom>paint.bottom+1 ||
               rail.top<paint.top || !EqualRect(&shapeEditor.gradientKindBounds,&shapeTipRows[3]) ||
               !shapeMenuSurface.hit({(nearEdge+farEdge)/2,(rail.top+rail.bottom)/2}))
                throw std::runtime_error("Paint choices must stay beside the picker, inside the menu sampling guard");
            LONG nextTop=rail.top;
            for(int tip:{5,2,3,4}){
                const auto& part=shapeTipRows[tip];
                const POINT hit{(part.left+part.right)/2,(part.top+part.bottom)/2};
                if(std::abs(part.top-nextTop)>1 || part.left!=rail.left || std::abs(part.right-rail.right)>1 ||
                   part.bottom<=part.top || holdActionAt(hit)!=100 || !shapeMenuSurface.hit(hit) ||
                   IntersectRect(&panelOverlap,&part,&paint) || IntersectRect(&panelOverlap,&part,&mask))
                    throw std::runtime_error("Vertical paint choice drawn outside its hit area");
                for(const auto& quick:quickRows)if(IntersectRect(&panelOverlap,&part,&quick))
                    throw std::runtime_error("Paint choice overlaps a quick action");
                nextTop=part.bottom;
            }
            const auto titleExtent=menuFont(MenuTextRole::Body)->CalcTextSizeA(menuFont(MenuTextRole::Body)->LegacySize,FLT_MAX,0,panelTitle());
            const RECT titleBox={LONG(std::floor(pieCenter.x-std::max(19*scale,titleExtent.x*.5f))),LONG(std::floor(pieCenter.y-40*scale)),
                LONG(std::ceil(pieCenter.x+std::max(19*scale,titleExtent.x*.5f))),LONG(std::ceil(pieCenter.y+19*scale))};
            if(IsRectEmpty(&paint) || IsRectEmpty(&mask) || IsRectEmpty(&button) || !IsRectEmpty(&dimensionToolRow) ||
               mask.left!=paint.left || std::abs(mask.top-paint.bottom-quickGroupGap*scale)>1 ||
               button.right!=paint.right || button.top<mask.top || IntersectRect(&panelOverlap,&mask,&button) ||
               IntersectRect(&panelOverlap,&paint,&titleBox) ||
               std::max(mask.bottom,button.bottom)>ImGui::GetMainViewport()->Pos.y+ImGui::GetMainViewport()->Size.y ||
               holdActionAt({(mask.left+mask.right)/2,(mask.top+mask.bottom)/2})!=100 ||
               holdActionAt({(button.left+button.right)/2,(button.top+button.bottom)/2})!=50)
                throw std::runtime_error(std::string("Unexpected canvas dimensions or overlapping layer controls on ")+(right?"right":"left")+
                    " panel at "+size+" / "+std::to_string(height));
        }
    }
    {
        auto solid=shapeFixture;solid["vector"]=false;solid.erase("mask");
        shapeEditor.prepare(solid);expandCurrentShapeFill();
        for(const char* size:{"small","medium","large"})for(int anchor:{200,310,650}){
            uiFontSize=size;shapePanelRight=anchor==200;pieAnchorX=int(anchor*scale);
            numberFrame(ImGuiKey_None,false);
            const auto paint=shapeEditor.bounds,button=capsRows[10];
            const POINT hit={(button.left+button.right)/2,(button.top+button.bottom)/2};
            if(IsRectEmpty(&paint) || IsRectEmpty(&button) || IntersectRect(&panelOverlap,&paint,&button) ||
               IntersectRect(&panelOverlap,&holdRows[1],&button) || holdActionAt(hit)!=50 || !shapeMenuSurface.hit(hit) ||
               (anchor==650 && (button.left<paint.right+quickGroupGap*scale-1 || button.top!=holdRows[1].top)))
                throw std::runtime_error("Solid fill occluded the Smart Object action");
        }
        shapeEditor.prepare(shapeFixture);expandCurrentShapeFill();
    }
    uiFontSize=maskFont;
    SetWindowPos(window,nullptr,0,0,int(920*scale),int(menuShapeWindowHeight*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    ImGui_ImplWin32_NewFrame();
    pieAnchorX=-1;shapePanelRight=false;capsReady=priorCaps;individualSmartReady=priorSmart;
    shapePanelOpen=shapeAutoExpanded=false;shapeExpansion={};shapeHoverMode=-1;
    numberFrame(ImGuiKey_None,false);
    const auto other=shapeModeRows[2];
    const float otherX=(other.left+other.right)*.5f,otherY=(other.top+other.bottom)*.5f;
    pointer(otherX,otherY);
    if(!shapePanelOpen || shapeHoverMode!=0 || shapeExpansion.entry!=2 || shapeEditor.draft!=switchDraft)
        throw std::runtime_error("Hovering an inactive paint row did not open the current paint");
    pointer(otherX,other.top);
    io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    pointer(otherX,shapeModeRows[0].top+2*scale);pointer(otherX,otherY);
    if(!shapePanelOpen || shapeHoverMode!=0 || shapeEditor.draft!=switchDraft ||
       testedMaskEvents.size()!=switchEvents || testedActions.size()!=switchActions)
        throw std::runtime_error("Moving inside the paint group or clicking a divider switched or collapsed it");
    toggleEditor();pointer(-1000,-1000);
    if(shapePanelOpen)throw std::runtime_error("Returning to the original paint row did not collapse");
    std::cout<<"Paint group hover passed: inactive rows open the current paint; crossing rows and clicking a divider never switch it\n";
    const auto arrow=shapeModeRows[0];pointer((arrow.left+arrow.right)*.5f,(arrow.top+arrow.bottom)*.5f);
    const auto panel=shapeEditor.bounds;
    if(!shapePanelOpen || panel.right<=panel.left || holdRows[0].right || capsRows[0].right || quickRows[0].right)
        throw std::runtime_error("Expander failed to hide ordinary actions and show editor");
    for(int n=0;n<6;++n)numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen)throw std::runtime_error("Stationary pointer collapsed the expanded editor");
    if(std::abs(arrow.left-panel.right-menuPanelGap*scale)>1)throw std::runtime_error("Editor not anchored next to expander");
    const float cy=(arrow.top+arrow.bottom)*.5f;
    for(float x=(arrow.left+arrow.right)*.5f;x>panel.right-10*scale;x-=scale){pointer(x,cy);if(!shapePanelOpen)throw std::runtime_error("Moving from expander to panel collapsed editor");}
    // The entire red corridor keeps the editor open, but never confirms.
    for(float y=std::min(float(arrow.top),float(panel.top))+scale;y<float(panel.bottom)-scale;y+=3*scale){
        pointer((panel.right+arrow.left)*.5f,y);
        POINT p{LONG((panel.right+arrow.left)*.5f),LONG(y)};
        if(!shapePanelOpen || holdActionAt(p)!=-1 || shapeEditor.hit(p))throw std::runtime_error("Full-height editor corridor collapsed or gained commit hit");
    }
    pointer((panel.left+panel.right)*.5f,(panel.top+panel.bottom)*.5f);
    for(int n=0;n<20;++n)numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen || shapeEditor.draft!=switchDraft || testedMaskEvents.size()!=switchEvents)throw std::runtime_error("Panel dwell altered state");
    for(int mode:{1,2}){
        const auto entry=shapeModeRows[mode];
        pointer((entry.left+entry.right)*.5f,(entry.top+entry.bottom)*.5f);
        if(!shapePanelOpen || shapeHoverMode!=0 || shapeEditor.draft!=switchDraft ||
            testedMaskEvents.size()!=switchEvents || testedActions.size()!=switchActions)
            throw std::runtime_error("Hovering another paint type replaced the current editor");
    }
    io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    for(int frame=0;frame<8;++frame)numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen || shapeHoverMode!=2 || shapeEditor.draft!=switchDraft)
        throw std::runtime_error("Pattern click must show the chooser before changing the paint");
    {
        const std::string tile(patternThumbnails::side*patternThumbnails::side*6,'8');
        const Json result={{"type","pattern.thumbnails"},{"epoch",menuEpoch},{"request",patternThumbnails::request},
            {"tiles",{{"Grass",tile},{"Tree",tile},{"Bad","zz"}}}};
        Json stale=result;stale["epoch"]=menuEpoch-1;accept(stale);
        if(patternThumbnails::texture)throw std::runtime_error("Stale pattern preview accepted");
        accept(result);
        if(!patternThumbnails::texture || patternThumbnails::indices.size()!=2)
            throw std::runtime_error("Pattern preview atlas did not load the two valid thumbnails");
        patternThumbnails::clear();
    }
    {
        ShapeColorEditor editor;
        editor.draft=switchDraft;editor.original=switchDraft;editor.gradientEditor=true;editor.mode(1);
        auto& gradient=editor.gradients[0];
        gradient.select(1,0,false,false);gradient.select(1,1,true,false);
        const Json rgb=Json::array({18,42,90});editor.setRgb(rgb);
        for(const auto& stop:editor.current().at("stops"))
            if(stop.at("rgb")!=rgb)throw std::runtime_error("Simple gradient quick color missed a selected stop");
        gradient.embeddedPaint=&editor.current();
        gradient.refreshBar=false;
        using namespace simpleGradientPreview;
        if(!sample(gradient,320,48) || sample(gradient,320,48))
            throw std::runtime_error("Unchanged gradient preview rebuilt");
        const auto opaque=pixels;
        gradient.track(0)[0]["opacity"]=0;
        if(!sample(gradient,320,48) || pixels==opaque)
            throw std::runtime_error("Classic preview missed an opacity edit");
        const auto linear=pixels;
        gradient.paint()["options"]["style"]="radial";
        if(!sample(gradient,320,48) || pixels==linear || !sample(gradient,240,48))
            throw std::runtime_error("Classic preview missed a style or size change");
        simpleGradientPreview::release();
    }
    pointer(pieCenter.x,pieCenter.y);
    if(!shapePanelOpen || !shapeEditor.bounds.right || testedMaskEvents.size()!=switchEvents || testedActions.size()!=switchActions)
        throw std::runtime_error("Leaving editor implicitly collapsed or wrote preview");
    // A drag across the icon cannot defer a collapse until release.
    io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    pointer((arrow.left+arrow.right)*.5f,cy);io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen)throw std::runtime_error("Drag release over icon collapsed editor");
    toggleEditor();
    if(shapePanelOpen || shapeEditor.bounds.right || !EqualRect(&ordinarySelection,&holdRows[0]) ||
       !EqualRect(&arrow,&shapeModeRows[0]) || testedMaskEvents.size()!=switchEvents || testedActions.size()!=switchActions)
        throw std::runtime_error("Clean icon collapse did not restore ordinary menu without writes");
    for(int n=0;n<6;++n)numberFrame(ImGuiKey_None,false);
    if(shapePanelOpen)throw std::runtime_error("Collapsed icon immediately reopened on hover");
    // Left-edge positioning uses the same 230-unit anchor as desktop.pie_layout.
    pieAnchorX=LONG(230*scale);
    shapePanelRight=true;pointer(-1000,-1000);
    const auto edgeSelection=holdRows[0];const auto edgeEntry=shapeModeRows[0];
    pointer((edgeEntry.left+edgeEntry.right)*.5f,(edgeEntry.top+edgeEntry.bottom)*.5f);
    if(!shapePanelOpen || shapeEditor.bounds.left<shapeModeBounds.right ||
        shapeEditor.bounds.top>shapeModeBounds.top+1 || shapeEditor.bounds.bottom<=shapeModeBounds.top || !EqualRect(&edgeEntry,&shapeExpansion.bounds))
        throw std::runtime_error("Edge layout did not anchor to its actual entry: open="+std::to_string(shapePanelOpen)+" panel="+std::to_string(shapeEditor.bounds.left)+" center="+std::to_string(pieCenter.x)+" entry="+std::to_string(edgeEntry.left)+" expanded="+std::to_string(shapeExpansion.bounds.left)+" viewport right="+std::to_string(ImGui::GetMainViewport()->Pos.x+ImGui::GetMainViewport()->Size.x));
    pointer(-1000,-1000);
    pieAnchorX+=LONG(12*scale);numberFrame(ImGuiKey_None,false);
    const auto shifted=shapeModeRows[0];
    pointer((shifted.left+shifted.right)*.5f,(shifted.top+shifted.bottom)*.5f);
    if(!shapePanelOpen || !EqualRect(&shifted,&shapeExpansion.bounds))
        throw std::runtime_error("Layout shift counted as a pointer return");
    pieAnchorX-=LONG(12*scale);numberFrame(ImGuiKey_None,false);toggleEditor();
    if(shapePanelOpen || !EqualRect(&edgeSelection,&holdRows[0]))
        throw std::runtime_error("Fresh return did not restore the edge layout");
    pieAnchorX=-1;shapePanelRight=false;numberFrame(ImGuiKey_None,false);
    pointer(pieCenter.x,pieCenter.y);
    pointer((arrow.left+arrow.right)*.5f,cy);shapeEditor.current()["rgb"]={72,91,120};shapeEditor.changed();numberFrame(ImGuiKey_None,false);
    const auto ownedDraft=shapeEditor.draft;const auto ownedEvents=testedMaskEvents.size();
    toggleEditor();
    if(shapePanelOpen || shapeReturning || taskBusy || !maskPreviewStarted || shapeEditor.draft!=ownedDraft ||
       testedMaskEvents.size()!=ownedEvents || testedActions.size()!=switchActions)
        throw std::runtime_error("Returning to the original entry wrote or lost the active preview");
    toggleEditor();
    if(!shapePanelOpen || shapeEditor.draft!=ownedDraft || testedMaskEvents.size()!=ownedEvents)
        throw std::runtime_error("Reopening lost the existing draft or restarted its preview");
    procedure(window,WM_APP+22,0,0);procedure(window,WM_APP+22,0,0);
    if(!holdFinished || testedMaskEvents.size()!=ownedEvents+1 || testedMaskEvents.back()["action"]!="mask.preview.commit" ||
       testedMaskEvents.back()["params"]!=ownedDraft || testedActions.size()!=switchActions+1)
        throw std::runtime_error("Explicit confirmation did not commit the reopened draft once");
    taskBusy=busyFeedback=false;allowed=capable=true;shapeEditor.prepare(shapeFixture);setHoldMode(true);io.AddMousePosEvent(-1000,-1000);numberFrame(ImGuiKey_None,false);
    if(shapePanelOpen)throw std::runtime_error("New session inherited expanded editor");
    // Switching back to a shorter
    // fill panel must not move its header out from under the pointer.
    pointer((shapeModeRows[0].left+shapeModeRows[0].right)*.5f,(shapeModeRows[0].top+shapeModeRows[0].bottom)*.5f);
    const auto channelEvents=testedMaskEvents.size();
    auto hoverClick=[&](int tip){const auto rect=shapeTipRows[tip];
        pointer((rect.left+rect.right)*.5f,(rect.top+rect.bottom)*.5f);
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        for(int n=0;n<5;++n)numberFrame(ImGuiKey_None,false);
        if(!shapePanelOpen || shapeReturning)throw std::runtime_error("Fill/stroke switch collapsed hover editor: "+std::to_string(tip));};
    const auto stableTop=shapeEditor.bounds.top;
    for(int i=0;i<6;++i){hoverClick(1);hoverClick(0);}
    if(testedMaskEvents.size()!=channelEvents)throw std::runtime_error("Channel selection wrote or confirmed preview");
    for(int tip:{3,2,4,2,1,3,2,4,2,0}){
        hoverClick(tip);
        if(shapeEditor.bounds.top!=stableTop)throw std::runtime_error("Paint type moved editor header");
        for(size_t n=channelEvents;n<testedMaskEvents.size();++n)
            if(testedMaskEvents[n].value("action",std::string())!="mask.preview.update")throw std::runtime_error("Paint type switch implicitly confirmed preview");
    }
    pointer(pieCenter.x,pieCenter.y);
    if(!shapePanelOpen || shapeReturning)throw std::runtime_error("Paint switch hover exit implicitly confirmed");
    const auto paintSwitchEvents=testedMaskEvents.size();
    const auto paintSwitchDraft=shapeEditor.draft;const int paintSwitchMode=shapeHoverMode;
    toggleEditor();
    if(shapePanelOpen || shapeReturning || testedMaskEvents.size()!=paintSwitchEvents)
        throw std::runtime_error("Original entry changed or confirmed after switching paint types");
    toggleEditor();
    if(!shapePanelOpen || shapeHoverMode!=paintSwitchMode || shapeEditor.draft!=paintSwitchDraft ||
       testedMaskEvents.size()!=paintSwitchEvents)
        throw std::runtime_error("Original entry no longer resumed the selected paint editor");
    toggleEditor();
    finishHold({LONG(pieCenter.x),LONG(pieCenter.y)});
    if(!holdFinished || testedActions.back()!="hide" || testedMaskEvents.size()!=paintSwitchEvents)
        throw std::runtime_error("Releasing Caps at the neutral center did not cancel the hidden preview");
    taskBusy=busyFeedback=false;allowed=capable=true;shapeEditor.prepare(shapeFixture);setHoldMode(true);io.AddMousePosEvent(-1000,-1000);numberFrame(ImGuiKey_None,false);
    std::cout<<"Fill/stroke/type hover switching passed: 22 clicks, stable header, original entry collapses without a commit\n";
    // Releasing a color drag outside must not implicitly commit.
    pointer((shapeModeRows[0].left+shapeModeRows[0].right)*.5f,(shapeModeRows[0].top+shapeModeRows[0].bottom)*.5f);
    auto dragSquare=perceptualPicker.squareBounds;pointer((dragSquare.left+dragSquare.right)*.5f,(dragSquare.top+dragSquare.bottom)*.5f);
    io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    const auto origin=shapeExpansion.bounds;
    pointer((origin.left+origin.right)*.5f,(origin.top+origin.bottom)*.5f);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    for(int n=0;n<6;++n)numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen || shapeReturning)throw std::runtime_error("Released color drag implicitly closed picker");
    pointer(shapeEditor.bounds.left+10*scale,shapeEditor.bounds.top+10*scale);
    // Sample through the production native message path. No OS input is injected.
    const auto beforeSample=testedMaskEvents.size();const auto sampleOriginal=shapeEditor.original;
    SetCapture(window);SetPropW(window,screenSampleProperty,window);
    if(!screenSampleCaptured(window,window) || screenSampleCaptured(window,nullptr))throw std::runtime_error("Sampler capture/foreground gate failed");
    ReleaseCapture();
    if(screenSampleCaptured(window,window))throw std::runtime_error("Stale screen sample marker accepted without capture");
    RemovePropW(window,screenSampleProperty);SetCapture(window);
    if(screenSampleCaptured(window,window))throw std::runtime_error("Ordinary editor capture accepted as screen sample");
    ReleaseCapture();
    if(!beginShapeEyedrop())throw std::runtime_error("Eyedropper did not arm");
    // Transparent space inside the menu window must NOT count as a menu surface,
    // so auto canvas sampling works right up to the visible color panel edge.
    // While in exclusive/dirty editing mode (pie hidden), the former pie center
    // must NOT remain an invisible dead zone.
    const POINT panelInside{(shapeEditor.bounds.left+shapeEditor.bounds.right)/2,(shapeEditor.bounds.top+shapeEditor.bounds.bottom)/2};
    const POINT pieInside{LONG(pieCenter.x),LONG(pieCenter.y)};
    RECT menuWinRect{};GetWindowRect(window,&menuWinRect);
    const POINT glassCorner{menuWinRect.left+4,menuWinRect.bottom-4};
    const POINT beyondMenu{menuWinRect.left-15,menuWinRect.bottom+8};
    if(shapeScreenSamplePoint(panelInside) || !shapeScreenSamplePoint(pieInside) ||
       !shapeScreenSamplePoint(glassCorner) || !shapeScreenSamplePoint(beyondMenu))
        throw std::runtime_error("Automatic sampling must cover transparent space and other windows");
    if(!shapeMenuSurfaceHit(panelInside) || shapeMenuSurfaceHit(pieInside) || shapeMenuSurfaceHit(glassCorner))
        throw std::runtime_error("shapeMenuSurfaceHit misclassified visible controls vs hidden pie/transparent backdrop");
    {
        // When the pie is visible (auto-expanded, clean), both the color panel
        // and the visible pie center ring must register as menu surfaces, while
        // transparent glass outside them remains open for canvas sampling.
        const bool savedAuto=shapeAutoExpanded,savedDirty=shapeEditor.dirty,savedPreview=maskPreviewStarted;
        shapeAutoExpanded=true;shapeEditor.dirty=false;maskPreviewStarted=false;
        numberFrame(ImGuiKey_None,false);
        if(!shapeMenuSurfaceHit(panelInside) || !shapeMenuSurfaceHit(pieInside) || shapeMenuSurfaceHit(glassCorner))
            throw std::runtime_error("shapeMenuSurfaceHit lost visible pie center or misclassified transparent backdrop");
        shapeAutoExpanded=savedAuto;shapeEditor.dirty=savedDirty;maskPreviewStarted=savedPreview;
        numberFrame(ImGuiKey_None,false);
    }
    {
        // Failed mask.preview must clear lastPreview, degrade livePreview to draft-only,
        // and surface interactionError without corrupting taskFailed/taskHasResult.
        const bool savedLive=shapeEditor.livePreview,savedDraft=shapeDraftOnly,savedPreview=maskPreviewStarted;
        const auto savedLast=shapeEditor.lastPreview;const auto savedErr=interactionError;
        maskPreviewStarted=true;shapeEditor.lastPreview=shapeEditor.draft;
        accept({{"type","mask.preview"},{"active",false},{"failed",true},{"message","实时预览暂不可用"}});
        if(maskPreviewStarted || !shapeEditor.lastPreview.is_null() || shapeEditor.livePreview || !shapeDraftOnly ||
           interactionError!="实时预览暂不可用" || taskFailed || taskHasResult)
            throw std::runtime_error("Failed mask.preview did not degrade cleanly or corrupted task state");
        shapeEditor.livePreview=savedLive;shapeDraftOnly=savedDraft;maskPreviewStarted=savedPreview;
        shapeEditor.lastPreview=savedLast;interactionError=savedErr;
    }
    pointer(pieCenter.x,pieCenter.y);if(!shapePanelOpen)throw std::runtime_error("Sampling collapsed editor");
    // A memory DC is not used: read an actual visible pixel, then compare the consumed click.
    POINT pixelPoint{10,10};ClientToScreen(window,&pixelPoint);
    HDC sampleDC=GetDC(nullptr);const auto pixel=GetPixel(sampleDC,pixelPoint.x,pixelPoint.y);ReleaseDC(nullptr,sampleDC);
    if(pixel==CLR_INVALID)throw std::runtime_error("Desktop pixel not readable");
    if(!shapeEyedropMessage(WM_LBUTTONDOWN,0,MAKELPARAM(10,10)) || !shapeEyedropMessage(WM_LBUTTONUP,0,MAKELPARAM(10,10)))throw std::runtime_error("Sample click was not consumed");
    numberFrame(ImGuiKey_None,false);
    if(shapeEyedropActive || !shapePanelOpen || shapeReturning || shapeEditor.current()["rgb"]!=Json::array({GetRValue(pixel),GetGValue(pixel),GetBValue(pixel)}) || shapeEditor.original!=sampleOriginal)
        throw std::runtime_error("Screen sample lost color, original, or expanded panel");
    for(size_t n=beforeSample;n<testedMaskEvents.size();++n)if(testedMaskEvents[n]["action"]!="mask.preview.update")throw std::runtime_error("Sample implicitly committed");
    if(!beginShapeEyedrop())throw std::runtime_error("Cannot resume sampling");
    shapeCanvasSample=true;
    // The bottom corner can lie outside a 1080p desktop or in the gap
    // between two monitors. Still check the transparent corner above, but
    // exercise the actual drag at a visible pixel after the layout refresh.
    POINT dragPixel=glassCorner;
    if(!MonitorFromPoint(dragPixel,MONITOR_DEFAULTTONULL) || !shapeScreenSamplePoint(dragPixel)){
        MONITORINFO screen{sizeof(screen)};
        if(!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&screen))
            throw std::runtime_error("No screen for sample drag");
        const auto work=screen.rcWork;
        bool found=false;
        for(LONG y=work.top+12;y<work.bottom && !found;y+=48)
            for(LONG x=work.left+12;x<work.right;x+=48)
                if(shapeScreenSamplePoint({x,y})){dragPixel={x,y};found=true;break;}
        if(!found)throw std::runtime_error("No visible sampling surface");
    }
    POINT sampleClient=dragPixel;
    if(!ScreenToClient(window,&sampleClient))throw std::runtime_error("Cannot translate sample point");
    const auto sampleClick=MAKELPARAM(sampleClient.x,sampleClient.y);
    const auto screenColor=readScreenSample(dragPixel);
    if(screenColor==CLR_INVALID)throw std::runtime_error("Sample drag pixel not readable");
    const auto beforeScreenDrag=shapeEditor.draft;
    if(!shapeEyedropMessage(WM_LBUTTONDOWN,0,sampleClick) || !shapeEyedropDown)
        throw std::runtime_error("Sample drag press lost ownership");
    if(shapeDragColor!=screenColor || !shapeRing || shapeEditor.draft!=beforeScreenDrag)
        throw std::runtime_error("Sample drag lost its cursor, read a different pixel or edited before release");
    if(!shapeEyedropMessage(WM_MOUSEMOVE,MK_LBUTTON,sampleClick) ||
       !shapeEyedropMessage(WM_RBUTTONDOWN,0,sampleClick) ||
       shapeRing || shapeDragColor!=CLR_INVALID || shapeEditor.draft!=beforeScreenDrag)
        throw std::runtime_error("Eyedropper drag preview or cancellation changed the draft");
    if(!beginShapeEyedrop() || !shapeEyedropMessage(WM_LBUTTONDOWN,0,sampleClick))
        throw std::runtime_error("Cannot start guarded drag");
    ++menuEpoch;
    const bool staleUp=shapeEyedropMessage(WM_LBUTTONUP,0,sampleClick);
    --menuEpoch;
    if(!staleUp || shapeEyedropActive || shapeRing || shapeEditor.draft!=beforeScreenDrag)
        throw std::runtime_error("Stale sample drag touched new menu");
    if(!beginShapeEyedrop())throw std::runtime_error("Cannot resume screen sampling");
    shapeCanvasSample=true;
    if(screenColor==CLR_INVALID || !shapeEyedropMessage(WM_LBUTTONDOWN,0,sampleClick) ||
       !shapeEyedropMessage(WM_LBUTTONUP,0,sampleClick) || !shapeCanvasSample || shapeEyedropDown ||
       shapeEditor.current()["rgb"]!=Json::array({GetRValue(screenColor),GetGValue(screenColor),GetBValue(screenColor)}))
        throw std::runtime_error("Automatic sample outside PS image lost color or capture");
    for(auto color:{RGB(1,2,3),RGB(20,30,40)}){
        shapeEyedropDown=true;
        if(!applyShapeSample(color) || !shapeEyedropActive || shapeEyedropDown)
            throw std::runtime_error("Solid canvas sample interrupted capture between clicks");
    }
    stopShapeEyedrop();
    const auto sampledDraft=shapeEditor.draft;beginShapeEyedrop();shapeEyedropMessage(WM_RBUTTONDOWN,0,0);
    if(shapeEyedropActive || shapeEditor.draft!=sampledDraft)throw std::runtime_error("Eyedrop cancellation changed paint");
    beginShapeEyedrop();if(shapeEyedropMessage(WM_KEYDOWN,VK_ESCAPE,0) || shapeEyedropActive || shapeEditor.draft!=sampledDraft)throw std::runtime_error("Eyedropper swallowed menu Esc rollback");
    beginShapeEyedrop();++menuEpoch;if(applyShapeSample(RGB(1,2,3)) || shapeEditor.draft!=sampledDraft)throw std::runtime_error("Stale sample session accepted");--menuEpoch;
    beginShapeEyedrop();shapeEditor.draft["revision"]="changed";if(applyShapeSample(RGB(1,2,3)))throw std::runtime_error("Stale sample revision accepted");shapeEditor.draft=sampledDraft;
    beginShapeEyedrop();if(applyShapeSample(CLR_INVALID) || shapeEditor.draft!=sampledDraft)throw std::runtime_error("Failed pixel read changed paint");
    beginShapeEyedrop();inputFocused=true;if(applyShapeSample(RGB(1,2,3)))throw std::runtime_error("Input protection accepted screen sample");inputFocused=false;
    beginShapeEyedrop();panelKind=0;if(applyShapeSample(RGB(1,2,3)))throw std::runtime_error("Canvas accepted shape screen sample");panelKind=2;
    beginShapeEyedrop();shapeEyedropMessage(WM_CAPTURECHANGED,0,0);if(shapeEyedropActive)throw std::runtime_error("Lost capture retained sampling");
    // Gradient sampling changes only the selected stop, preserving order and source rollback.
    shapeEditor.mode(1);shapeEditor.stop=1;const auto gradientBefore=shapeEditor.current();
    beginShapeEyedrop();if(!applyShapeSample(RGB(63,127,191)))throw std::runtime_error("Gradient sample rejected");
    if(shapeEditor.current()["stops"][0]!=gradientBefore["stops"][0] || shapeEditor.current()["stops"][1]["location"]!=gradientBefore["stops"][1]["location"] || shapeEditor.current()["stops"][1]["rgb"]!=Json({63,127,191}) || shapeEditor.original!=sampleOriginal)
        throw std::runtime_error("Sampling changed gradient neighbours, order or rollback");
    shapeEditor.mode(0);numberFrame(ImGuiKey_None,false);
    const auto afterSamples=testedMaskEvents.size();
    for(int n=0;n<6;++n){pointer(shapeEditor.bounds.left+10*scale,shapeEditor.bounds.top+10*scale);pointer(pieCenter.x,pieCenter.y);pointer(-1000,-1000);}
    if(!shapePanelOpen || shapeReturning || testedMaskEvents.size()!=afterSamples)throw std::runtime_error("Returning and leaving after screen sample implicitly confirmed");
    // Sample exactly over the collapse icon via the real WndProc:
    // this click must be consumed, never becoming an icon click.
    beginShapeEyedrop();const auto sampleIcon=shapeExpansion.bounds;
    pointer((sampleIcon.left+sampleIcon.right)*.5f,(sampleIcon.top+sampleIcon.bottom)*.5f);
    const auto samplePoint=MAKELPARAM((sampleIcon.left+sampleIcon.right)/2,(sampleIcon.top+sampleIcon.bottom)/2);
    procedure(window,WM_LBUTTONDOWN,MK_LBUTTON,samplePoint);procedure(window,WM_LBUTTONUP,0,samplePoint);numberFrame(ImGuiKey_None,false);
    if(!shapePanelOpen || shapeReturning || shapeEyedropActive)throw std::runtime_error("Screen sample leaked to collapse icon");
    toggleEditor();if(shapePanelOpen || shapeReturning)throw std::runtime_error("Fresh return after screen sample did not collapse cleanly");
    // The hidden compatibility draft remains available for an explicit Caps confirmation.
    taskBusy=busyFeedback=false;allowed=capable=true;
    auto localCollapse=shapeFixture;localCollapse["live_preview"]=false;
    shapeEditor.prepare(localCollapse);setHoldMode(true);pointer(-1000,-1000);toggleEditor();
    shapeEditor.current()["rgb"]={32,64,128};shapeEditor.changed();numberFrame(ImGuiKey_None,false);
    const auto localActions=testedActions.size(),localEvents=testedMaskEvents.size();const auto localDraft=shapeEditor.draft;
    toggleEditor();
    if(shapePanelOpen || shapeReturning || shapeEditor.draft!=localDraft || testedActions.size()!=localActions || testedMaskEvents.size()!=localEvents)
        throw std::runtime_error("Returning implicitly submitted or lost the local draft");
    procedure(window,WM_APP+22,0,0);procedure(window,WM_APP+22,0,0);
    if(!holdFinished || testedActions.size()!=localActions+1 || testedShapePaint!=localDraft || testedMaskEvents.size()!=localEvents)
        throw std::runtime_error("Local draft explicit confirmation did not submit exactly once");
    // Enter applies all Tab color/mask edits, including when canvas eyedropping is armed.
    taskBusy=busyFeedback=false;allowed=capable=true;
    shapeEditor.prepare(localCollapse);setHoldMode(true);expandCurrentShapeFill();numberFrame(ImGuiKey_None,false);
    shapeEditor.current()["rgb"]={12,96,210};shapeEditor.changed();numberFrame(ImGuiKey_None,false);
    if(!beginShapeEyedrop())throw std::runtime_error("Eyedropper did not arm before Enter apply test");
    shapeCanvasSample=true;
    const auto enterActions=testedActions.size();const auto enterDraft=shapeEditor.draft;
    const bool enterWasVisible=IsWindowVisible(window)!=FALSE;
    if(!enterWasVisible)ShowWindow(window,SW_SHOWNOACTIVATE);
    if(procedure(window,WM_KEYDOWN,VK_RETURN,0)!=0 || !holdFinished || shapeEyedropActive ||
       testedActions.size()!=enterActions+1 || testedShapePaint!=enterDraft)
        throw std::runtime_error("Enter key did not stop eyedropper and apply Tab shape changes");
    procedure(window,WM_KEYUP,VK_RETURN,0);
    if(procedure(window,WM_KEYDOWN,VK_RETURN,0)!=0 || testedActions.size()!=enterActions+1)
        throw std::runtime_error("Second Enter key double-submitted Tab shape changes");
    procedure(window,WM_KEYUP,VK_RETURN,0);
    if(!enterWasVisible)ShowWindow(window,SW_HIDE);
    taskBusy=busyFeedback=false;allowed=capable=true;shapeEditor.prepare(shapeFixture);setHoldMode(true);
    shapePanelOpen=true;numberFrame(ImGuiKey_None,false);
    std::cout<<"Screen eyedropper and hover regression passed: neutral corridor, drag release hold, actual desktop pixel, WndProc consumed icon click, cancel/stale/failed read rejection\n";
    testedMaskEvents.resize(switchEvents);testedActions.resize(switchActions);
    std::cout<<"Hover editor path passed: original entry and menu layout restored, stationary pointer safe, draft and active preview preserved, explicit confirmation once\n";
    if(!shapeEditor.ready() || shapeEditor.bounds.right<=shapeEditor.bounds.left || ImGui::GetDrawData()->TotalVtxCount<=0)
        throw std::runtime_error("Shape editor did not render through production window path");
    if(shapeTipRows[8].top!=shapeTipRows[9].top || shapeTipRows[8].right!=shapeTipRows[9].left)
        throw std::runtime_error("Black and white swatches no longer share their own row");
    {
        const RECT fillRow=shapeTipRows[0],swapBtn=shapeTipRows[10],fillEye=shapeTipRows[shapeFillEyeTip];
        const RECT strokeRow=shapeTipRows[1],strokeW=shapeEditor.strokeWidthBounds,strokeEye=shapeTipRows[shapeStrokeEyeTip];
        const RECT dropper=shapeTipRows[shapeEyedropTip];
        if(IsRectEmpty(&fillRow) || IsRectEmpty(&swapBtn) || IsRectEmpty(&fillEye) ||
           IsRectEmpty(&strokeRow) || IsRectEmpty(&strokeW) || IsRectEmpty(&strokeEye) || IsRectEmpty(&dropper) ||
           fillRow.top!=fillEye.top || fillRow.top!=swapBtn.top ||
           strokeRow.top!=strokeEye.top || std::abs(strokeRow.top-fillRow.bottom)>1 ||
           std::abs(fillEye.left-strokeEye.left)>1 || strokeW.right>=strokeEye.left ||
           dropper.top<strokeRow.bottom)
            throw std::runtime_error("Figma-style Fill/Stroke two-row header lost alignment or inline controls");
    }
    {
        // Inline stroke width editing while Fill is active must auto-enable stroke and emit live preview.
        const auto wEvents=testedMaskEvents.size();
        const RECT wRect=shapeEditor.strokeWidthBounds;
        GImGui->Time+=io.MouseDoubleClickTime+.1f;
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        io.AddMousePosEvent((wRect.left+wRect.right)*.5f,(wRect.top+wRect.bottom)*.5f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);numberFrame(ImGuiKey_None,false);
        if(!ImGui::TempInputIsActive(shapeEditor.strokeWidthInputID))
            throw std::runtime_error("Inline stroke width did not enter numeric input on double-click");
        io.AddInputCharactersUTF8("6.5");numberFrame(ImGuiKey_None,false);
        numberFrame(ImGuiKey_Enter,true);numberFrame(ImGuiKey_Enter,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);
        if(shapeEditor.channel!=0 || shapeEditor.draft["stroke"]["enabled"]!=true ||
           std::abs(shapeEditor.draft["stroke"]["width"].get<double>()-6.5)>.01 ||
           testedMaskEvents.size()<=wEvents || testedMaskEvents.back()["action"]!="mask.preview.update")
            throw std::runtime_error("Inline stroke width edit did not auto-enable stroke or emit live preview");
        // X switches channel; Shift+X swaps Fill and Stroke.
        numberFrame(ImGuiKey_X,true);numberFrame(ImGuiKey_X,false);
        if(shapeEditor.channel!=1)throw std::runtime_error("X shortcut did not switch to Stroke");
        const auto beforeSwapFill=shapeEditor.draft["fill"]["rgb"],beforeSwapStroke=shapeEditor.draft["stroke"]["rgb"];
        io.AddKeyEvent(ImGuiMod_Shift,true);numberFrame(ImGuiKey_X,true);numberFrame(ImGuiKey_X,false);io.AddKeyEvent(ImGuiMod_Shift,false);
        if(shapeEditor.draft["fill"]["rgb"]!=beforeSwapStroke || shapeEditor.draft["stroke"]["rgb"]!=beforeSwapFill)
            throw std::runtime_error("Shift+X shortcut did not swap Fill and Stroke");
        testedMaskEvents.resize(wEvents);shapeEditor.prepare(shapeFixture);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);
    }
    for(int i=15;i<=21;++i)if(shapeTipRows[i].right || shapeTipRows[i].bottom)
        throw std::runtime_error("Removed harmony mode retained a hidden hit target");
    if(PerceptualPickerState::markerRadius(0)<1.9f*PerceptualPickerState::markerRadius(1))
        throw std::runtime_error("Main perceptual color marker lost its emphasis");
    const auto beforePaintEvents=testedMaskEvents.size();const auto beforePaintDraft=shapeEditor.draft;
    auto clickPaintChoice=[&](int tip){const auto r=shapeTipRows[tip];
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent((r.left+r.right)*.5f,(r.top+r.bottom)*.5f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);};
    {
        Json expected=beforePaintDraft;
        const RECT toolbar=shapeEditor.channelBounds;
        size_t frames=beforePaintEvents;
        for(int tip:{shapeFillEyeTip,shapeStrokeEyeTip,shapeFillEyeTip,shapeStrokeEyeTip}){
            auto& paint=expected.at(tip==shapeFillEyeTip?"fill":"stroke");
            paint["enabled"]=!paint.at("enabled").get<bool>();
            clickPaintChoice(tip);
            if(shapeEditor.channel!=0 || shapeEditor.draft!=expected || !EqualRect(&toolbar,&shapeEditor.channelBounds) ||
               testedActions.size()!=shapeCount || testedMaskEvents.size()!=++frames ||
               testedMaskEvents.back().at("action")!="mask.preview.update" || testedMaskEvents.back().at("params")!=expected)
                throw std::runtime_error("Paint visibility changed another channel, moved the toolbar or committed early");
        }
        if(shapeEditor.dirty)throw std::runtime_error("Toggling paint twice did not restore the draft");
        testedMaskEvents.resize(beforePaintEvents);shapeEditor.prepare(shapeFixture);numberFrame(ImGuiKey_None,false);
    }
    {
        const auto& part=shapeTipRows[4];
        const RECT divider{part.left,part.top,part.right,part.top};
        io.AddMousePosEvent((divider.left+divider.right)*.5f,float(divider.top));
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(shapeEditor.draft!=beforePaintDraft || beforePaintEvents!=testedMaskEvents.size())
            throw std::runtime_error("Paint divider changed the draft");
    }
    clickPaintChoice(5);
    if(shapeEditor.current().value("enabled",true) || shapeEditor.current()["rgb"]!=beforePaintDraft["fill"]["rgb"] ||
       shapeEditor.draft["stroke"]!=beforePaintDraft["stroke"] || testedActions.size()!=shapeCount)
        throw std::runtime_error("No-paint icon lost retained paint or submitted an action");
    clickPaintChoice(2);
    if(shapeEditor.draft!=beforePaintDraft || testedMaskEvents.size()!=beforePaintEvents+2)
        throw std::runtime_error("Solid icon failed to restore retained paint in the owning preview");
    testedMaskEvents.resize(beforePaintEvents);shapeEditor.prepare(shapeFixture);numberFrame(ImGuiKey_None,false);
    if(shapeEditor.rgbBounds[0].top!=shapeEditor.rgbBounds[2].top || shapeEditor.rgbBounds[2].top!=shapeEditor.hexBounds.top ||
       shapeEditor.rgbBounds[0].right!=shapeEditor.rgbBounds[1].left || shapeEditor.rgbBounds[1].right!=shapeEditor.rgbBounds[2].left ||
       shapeEditor.rgbBounds[2].right>=shapeEditor.hexBounds.left || shapeEditor.copyBounds.right>=shapeEditor.hexBounds.right ||
       shapeEditor.copyBounds.top<=shapeEditor.hexBounds.top)
        throw std::runtime_error("RGB/Hex must share one row with inset copy inside Hex");
    const auto valueEvents=testedMaskEvents.size();const auto redRect=shapeEditor.rgbBounds[0];
    auto valueMouse=[&](const RECT& r,bool down){io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        io.AddMousePosEvent((r.left+r.right)*.5f,(r.top+r.bottom)*.5f);io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);numberFrame(ImGuiKey_None,false);};
    GImGui->Time+=io.MouseDoubleClickTime+.1f;valueMouse(redRect,false);valueMouse(redRect,true);valueMouse(redRect,false);valueMouse(redRect,true);
    if(!ImGui::TempInputIsActive(shapeEditor.rgbInputIDs[0]))throw std::runtime_error("RGB scalar did not enter numeric input: "+Json{
        {"rect",{redRect.left,redRect.top,redRect.right,redRect.bottom}},
        {"mouse",{io.MousePos.x,io.MousePos.y}},{"clicks",io.MouseClickedCount[0]},
        {"active",ImGui::GetActiveID()},{"expected",shapeEditor.rgbInputIDs[0]},
        {"hovered",GImGui->HoveredWindow?GImGui->HoveredWindow->Name:"none"},
        {"font",uiFontSize},{"scale",scale},{"panel",{shapeEditor.bounds.left,shapeEditor.bounds.top,shapeEditor.bounds.right,shapeEditor.bounds.bottom}}}.dump());
    io.AddInputCharactersUTF8("73");numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_Enter,true);numberFrame(ImGuiKey_Enter,false);valueMouse(redRect,false);
    if(shapeEditor.current()["rgb"]!=Json({73,34,56}) || testedActions.size()!=shapeCount)
        throw std::runtime_error("RGB numeric entry changed other channels or submitted an action");
    auto enterHex=[&](const char* text){auto r=shapeEditor.hexBounds;r.right-=LONG(figmaDisplayIconWidth*scale);
        GImGui->Time+=io.MouseDoubleClickTime+.1f;valueMouse(r,false);valueMouse(r,true);valueMouse(r,false);
        io.AddKeyEvent(ImGuiMod_Ctrl,true);numberFrame(ImGuiKey_A,true);numberFrame(ImGuiKey_A,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);
        io.AddInputCharactersUTF8(text);numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_Enter,true);numberFrame(ImGuiKey_Enter,false);};
    enterHex("#30d86f");
    if(shapeEditor.current()["rgb"]!=Json({48,216,111}) || std::string(shapeEditor.hexInput)!="30D86F")
        throw std::runtime_error("Hex entry failed to filter hash and uppercase digits");
    copyShapeHex(shapeEditor.current()["rgb"]);if(testedCopiedHex!="#30D86F")throw std::runtime_error("Hex copy lost canonical hash prefix");
    enterHex("112233");
    if(shapeEditor.current()["rgb"]!=Json({17,34,51}) || testedActions.size()!=shapeCount || testedMaskEvents.size()<=valueEvents)
        throw std::runtime_error("Unprefixed Hex failed to update only the owning preview");
    for(const auto& model:std::vector<std::string>{"cmyk","lab","gray"}){
        auto nativeFixture=shapeFixture;nativeFixture["live_preview"]=false;nativeFixture["native_model"]=model;
        const Json values=model=="cmyk"?Json::array({12.345,20,30,4}):model=="lab"?Json::array({55.5,-12.75,27}):Json::array({62.5});
        nativeFixture["fill"]=Json{{"kind","solid"},{"enabled",true},{"native",{{"model",model},{"values",values}}}};
        shapeEditor.prepare(nativeFixture);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_None,false);
        if(shapeEditor.hexBounds.right || shapeEditor.rgbBounds[values.size()-1].right<=shapeEditor.rgbBounds[0].left || beginShapeEyedrop())
            throw std::runtime_error("Native color channels retained RGB conversion controls or lost inputs");
        const int index=model=="lab"?1:0;const auto rect=shapeEditor.rgbBounds[index];
        GImGui->Time+=io.MouseDoubleClickTime+.1f;valueMouse(rect,false);valueMouse(rect,true);valueMouse(rect,false);valueMouse(rect,true);
        if(!ImGui::TempInputIsActive(shapeEditor.rgbInputIDs[index]))throw std::runtime_error("Native color scalar did not enter numeric input");
        io.AddInputCharactersUTF8(model=="lab"?"-25.75":"37.25");numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_Enter,true);numberFrame(ImGuiKey_Enter,false);valueMouse(rect,false);
        if(std::abs(shapeEditor.current()["native"]["values"][index].get<double>()-(model=="lab"?-25.75:37.25))>.001 || !shapeEditor.dirty)
            throw std::runtime_error("Native color scalar lost fractional or negative channel value");
        shapeEditor.mode(1);numberFrame(ImGuiKey_None,false);
        if(!shapeEditor.current()["stops"][0].contains("native") || !shapeEditor.current()["stops"][1].contains("native"))
            throw std::runtime_error("Native gradient conversion changed the color model");
    }
    shapeEditor.prepare(shapeFixture);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);
    const auto idleDraft=shapeEditor.draft;const auto idleEvents=testedMaskEvents.size();
    for(int frame=0;frame<120;++frame)numberFrame(ImGuiKey_None,false);
    if(shapeEditor.draft!=idleDraft || testedMaskEvents.size()!=idleEvents)
        throw std::runtime_error("Idle perceptual picker issued a preview without input");
    // Reproduce the live 60ms handoff, not only a final static tip.
    const auto tipDraft=shapeEditor.draft;const auto tipEvents=testedMaskEvents.size();
    hoverTip.reset();auto firstTipPoint=perceptualPicker.points[1];
    io.AddMousePosEvent(firstTipPoint.x,firstTipPoint.y);numberFrame(ImGuiKey_None,false);
    hoverTip.pendingSince=GetTickCount64()-200;numberFrame(ImGuiKey_None,false);
    if(hoverTip.shown!=226 || !tipVisual.ready)throw std::runtime_error("First adjacent tooltip missing");
    const auto heldTipTarget=tipVisual.to;auto nextTipPoint=perceptualPicker.points[2];
    io.AddMousePosEvent(nextTipPoint.x,nextTipPoint.y);numberFrame(ImGuiKey_None,false);
    if(shapeTipCandidate!=227 || hoverTip.shown!=226 || tipVisual.to.x!=heldTipTarget.x || tipVisual.to.y!=heldTipTarget.y ||
       tipVisual.to.z!=heldTipTarget.z || tipVisual.to.w!=heldTipTarget.w)
        throw std::runtime_error("Retained adjacent tooltip lost its anchor during the 60ms handoff");
    hoverTip.pendingSince=GetTickCount64()-80;numberFrame(ImGuiKey_None,false);
    if(hoverTip.shown!=227)throw std::runtime_error("Adjacent tooltip did not switch after stable hover");
    const auto hueTipRect=perceptualPicker.hueBounds,svTipRect=perceptualPicker.squareBounds;
    io.AddMousePosEvent((hueTipRect.left+hueTipRect.right)*.5f,(hueTipRect.top+hueTipRect.bottom)*.5f);numberFrame(ImGuiKey_None,false);
    if(shapeTipCandidate!=223 || shapeTipRows[23].left!=hueTipRect.left || shapeTipRows[23].right!=hueTipRect.right)
        throw std::runtime_error("Hue tooltip uses the whole picker instead of its strip");
    io.AddMousePosEvent(hueTipRect.right+2*scale,nextTipPoint.y);numberFrame(ImGuiKey_None,false);
    if(shapeTipCandidate>=0 || hoverTip.shown!=-1 || tipVisual.ready)throw std::runtime_error("Neutral picker gap advertised a hue tooltip");
    io.AddMousePosEvent((svTipRect.left+svTipRect.right)*.5f,(svTipRect.top+svTipRect.bottom)*.5f);numberFrame(ImGuiKey_None,false);
    if(shapeTipCandidate!=224 || shapeTipRows[24].left!=svTipRect.left)throw std::runtime_error("SV tooltip shares the hue target");
    if(shapeEditor.draft!=tipDraft || testedMaskEvents.size()!=tipEvents)throw std::runtime_error("Tooltip handoff wrote the preview");
    std::cout<<"Picker tooltip handoff passed: retained adjacent anchor during delay, stable text change, independent hue/SV, neutral gap without false hue, no preview writes\n";
    for(int i=0;i<perceptual::wheelCount;++i){
        const auto point=perceptualPicker.points[i];const auto base=perceptualPicker.base;
        io.AddMousePosEvent(point.x,point.y);numberFrame(ImGuiKey_None,false);
        if(shapeTipCandidate!=225+i)throw std::runtime_error("Wheel point tooltip did not identify its visible role");
        // Start each pickup outside the previous marker's 30 ms coalescing
        // window. Its first legitimate update must precede the idle count.
        maskPreviewSentAt=GetTickCount64()-31;
        const auto beforePickup=testedMaskEvents.size();
        const auto previousColor=shapeEditor.draft;
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        const auto heldDraft=shapeEditor.draft;const auto heldEvents=testedMaskEvents.size();
        if(heldEvents!=beforePickup+size_t(heldDraft!=previousColor))
            throw std::runtime_error("Wheel point pickup preview count did not match the draft change");
        maskPreviewSentAt=GetTickCount64()-31;
        for(int frame=0;frame<30;++frame)numberFrame(ImGuiKey_None,false);
        if(shapeEditor.draft!=heldDraft || testedMaskEvents.size()!=heldEvents)
            throw std::runtime_error("Stationary wheel handle issued repeated previews");
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(perceptualPicker.active!=i || perceptualPicker.base!=base || testedActions.size()!=shapeCount)
            throw std::runtime_error("Wheel point pickup changed the base or dispatched a second task");
    }
    // A hovered, still-editable color control must retain its
    // read-only tip after the first write starts the shared preview.
    hoverTip.reset();const auto roleHover=perceptualPicker.points[3];
    io.AddMousePosEvent(roleHover.x,roleHover.y);numberFrame(ImGuiKey_None,false);
    hoverTip.pendingSince=GetTickCount64()-200;numberFrame(ImGuiKey_None,false);
    if(!maskPreviewStarted || canExecute() || !shapeEditor.ready() || hoverTip.shown!=228 || !tipVisual.ready)
        throw std::runtime_error("Owning live preview recognized hover but suppressed its visible tooltip");
    const auto tipTestTheme=uiTheme,tipTestFont=uiFontSize;auto* tipTestDefault=io.FontDefault;
    for(const char* themeName:{"light","light-gray","dark-gray","dark"})for(const char* fontName:{"small","large"})for(float panelHeight:{500.f,620.f}){
        uiTheme=themeName;theme();uiFontSize=fontName;io.FontDefault=menuFont(MenuTextRole::Body);
        SetWindowPos(window,nullptr,0,0,int(920*scale),int(panelHeight*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();numberFrame(ImGuiKey_None,false);
        for(int i=0;i<perceptual::wheelCount;++i){
            const auto p=perceptualPicker.points[i];hoverTip.reset();io.AddMousePosEvent(p.x,p.y);numberFrame(ImGuiKey_None,false);
            hoverTip.pendingSince=GetTickCount64()-200;numberFrame(ImGuiKey_None,false);
            if(hoverTip.shown!=225+i || !tipVisual.ready || tipVisual.bounds.z<=tipVisual.bounds.x ||
               tipOverlaps(tipVisual.bounds,shapeEditor.bounds) || tipOverlaps(tipVisual.bounds,shapeEditor.maskBounds))
                throw std::runtime_error("Live preview tooltip clipped or missing in theme/font/height matrix: "+std::to_string(i)+" "+themeName+" "+fontName+" "+std::to_string(panelHeight));
            const auto marker=shapeTipRows[25+i];const auto tip=tipVisual.bounds;
            const float tipDx=std::max({tip.x-marker.right,float(marker.left)-tip.z,0.f});
            const float tipDy=std::max({tip.y-marker.bottom,float(marker.top)-tip.w,0.f});
            if(std::hypot(tipDx,tipDy)>60*scale)throw std::runtime_error("Harmony tooltip drifted away from its marker");
            if(canExecute() || capsEnabled(0) || holdActionAt({LONG((tipVisual.bounds.x+tipVisual.bounds.z)*.5f),LONG((tipVisual.bounds.y+tipVisual.bounds.w)*.5f)})!=-1)
                throw std::runtime_error("Tooltip display changed input or operation permissions");
        }
    }
    uiTheme=tipTestTheme;theme();uiFontSize=tipTestFont;io.FontDefault=tipTestDefault;
    SetWindowPos(window,nullptr,0,0,int(920*scale),int(menuShapeWindowHeight*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    ImGui_ImplWin32_NewFrame();numberFrame(ImGuiKey_None,false);
    inputFocused=true;numberFrame(ImGuiKey_None,false);
    if(tipVisual.ready || hoverTip.shown!=-1)throw std::runtime_error("Input protection retained a visible editing tooltip");
    inputFocused=false;numberFrame(ImGuiKey_None,false);
    const auto wheelDraft=shapeEditor.draft;const auto dot=perceptualPicker.points[3];
    io.AddMousePosEvent(dot.x,dot.y);numberFrame(ImGuiKey_None,false);io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    const auto wb=perceptualPicker.hueBounds;
    io.AddMousePosEvent(dot.x,dot.y+(wb.bottom-wb.top)*.2f);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    if(shapeEditor.draft==wheelDraft || testedActions.size()!=shapeCount || !maskPreviewStarted || perceptualPicker.active!=3)
        throw std::runtime_error("Perceptual companion drag did not update only its owning preview");
    const auto hb=perceptualPicker.hueBounds;
    if(hb.left<=perceptualPicker.squareBounds.right ||
       perceptualPicker.points[0].x-PerceptualPickerState::markerExtent(0)*scale<=hb.right)
        throw std::runtime_error("Hue, SV and harmony markers overlap");
    const auto hueBase=perceptualPicker.base;
    io.AddMousePosEvent((hb.left+hb.right)*.5f,hb.top+(hb.bottom-hb.top)*.2f);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    io.AddMousePosEvent((hb.left+hb.right)*.5f,hb.top+(hb.bottom-hb.top)*.7f);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    if(std::abs(perceptualPicker.base[0]-hueBase[0])>.0001 || std::abs(perceptualPicker.base[1]-hueBase[1])>.0001 ||
       std::abs(perceptualPicker.base[2]-hueBase[2])<1 || perceptualPicker.active!=0 || testedActions.size()!=shapeCount)
        throw std::runtime_error("Independent hue strip changed lightness/chroma or dispatched another task");
    const auto square=perceptualPicker.squareBounds;
    if(square.right-square.left<40*scale || perceptualPicker.lightnessBounds.right)
        throw std::runtime_error("Large square or retired lightness hit bounds are wrong");
    io.AddMousePosEvent(square.left+(square.right-square.left)*.8f,square.top+(square.bottom-square.top)*.3f);
    numberFrame(ImGuiKey_None,false);io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
    const auto squareDraft=shapeEditor.draft;
    io.AddMousePosEvent(square.left+(square.right-square.left)*.3f,square.top+(square.bottom-square.top)*.6f);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
    if(shapeEditor.draft==squareDraft || perceptualPicker.active!=0 || testedActions.size()!=shapeCount)
        throw std::runtime_error("Square value drag failed or dispatched another task");
    const auto stillDraft=shapeEditor.draft;const auto stillEvents=testedMaskEvents.size();
    for(int frame=0;frame<30;++frame)numberFrame(ImGuiKey_None,false);
    if(shapeEditor.draft!=stillDraft || testedMaskEvents.size()!=stillEvents)
        throw std::runtime_error("Idle square issued repeated previews");
    testedMaskEvents.resize(valueEvents);shapeEditor.prepare(shapeFixture);shapePanelOpen=false;shapeExpansion={};
    pointer(-1000,-1000);
    const auto featherRect=shapeEditor.featherBounds,densityRect=shapeEditor.densityBounds;
    const float maskHitHeight=shapeMaskControlHeight(menuFont(MenuTextRole::Control)->LegacySize);
    RECT shapeWindow;GetWindowRect(window,&shapeWindow);
    if(featherRect.right<=featherRect.left || densityRect.right<=densityRect.left || densityRect.bottom>shapeEditor.maskBounds.bottom ||
       featherRect.left!=densityRect.left || featherRect.left<=shapeEditor.maskBounds.left+menuCompactGap*scale ||
       std::abs(featherRect.bottom-featherRect.top-maskHitHeight)>1 ||
       std::abs(densityRect.bottom-densityRect.top-maskHitHeight)>1 ||
       featherRect.right!=densityRect.right || shapeEditor.maskBounds.right-featherRect.right>menuControlPadding*scale+2 ||
       shapeTipRows[13].right!=featherRect.right || shapeTipRows[14].right!=densityRect.right ||
       !IsRectEmpty(&shapeEditor.bounds) ||
       featherRect.top<shapeEditor.maskBounds.top || shapeEditor.maskBounds.bottom>shapeWindow.bottom)
        throw std::runtime_error("Vector mask sliders are clipped or have no hit bounds");
    for(const auto& knot:shapeFeatherKnots){
        if(std::abs(shapeFeatherScale.ratioFromValue(knot.value)-knot.ratio)>1e-5f ||
           std::abs(shapeFeatherScale.valueFromRatio(knot.ratio)-knot.value)>.05f)
            throw std::runtime_error("Feather slider knot round-trip mismatch");
    }
    if(std::abs(shapeFeatherScale.valueFromRatio(.25f)-4.6f)>.05f ||
       std::abs(shapeFeatherScale.valueFromRatio(.50f)-36.7f)>.05f ||
       std::abs(shapeFeatherScale.valueFromRatio(.75f)-161.1f)>.05f ||
       std::abs(shapeFeatherScale.ratioFromValue(50.f)-.55f)>1e-5f ||
       std::abs(shapeFeatherScale.ratioFromValue(200.f)-.82f)>1e-5f)
        throw std::runtime_error("Feather slider scale diverged from Photoshop native proportions");
    auto maskMouse=[&](const RECT& r,float portion,bool down){io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        io.AddMousePosEvent(r.left+(r.right-r.left)*portion,(r.top+r.bottom)*.5f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);numberFrame(ImGuiKey_None,false);};
    maskMouse(featherRect,.5f,false);maskMouse(featherRect,.5f,true);maskMouse(featherRect,.5f,false);
    const float midFeather=shapeEditor.draft["mask"]["feather"].get<float>();
    if(std::abs(midFeather-36.7f)>1.5f)
        throw std::runtime_error("Feather slider midpoint did not match Photoshop native proportion (~36.7 px), got "+std::to_string(midFeather));
    maskMouse(featherRect,.6f,false);maskMouse(featherRect,.6f,true);maskMouse(featherRect,.7f,true);maskMouse(featherRect,.7f,false);
    maskMouse(densityRect,.35f,false);maskMouse(densityRect,.35f,true);maskMouse(densityRect,.4f,true);maskMouse(densityRect,.4f,false);
    if(!shapeEditor.dirty || shapeEditor.draft["mask"]["feather"].get<float>()<=80.f ||
        shapeEditor.draft["mask"]["density"].get<float>()>=100 || testedActions.size()!=shapeCount)
        throw std::runtime_error("Mask sliders must change the local draft without submitting");
    if(!maskPreviewStarted || !shapeEditor.ready() || canExecute() || capsEnabled(0))
        throw std::runtime_error("Preview must preserve only its owning editor, rejecting other actions");
    GImGui->Time+=ImGui::GetIO().MouseDoubleClickTime+.1f;
    const RECT featherTitle={shapeEditor.maskBounds.left,featherRect.top,featherRect.left,featherRect.bottom};
    maskMouse(featherTitle,.65f,false);maskMouse(featherTitle,.65f,true);maskMouse(featherTitle,.65f,false);maskMouse(featherTitle,.65f,true);
    if(!ImGui::TempInputIsActive(shapeEditor.maskInputIDs[0]))throw std::runtime_error("Feather title double click must open numeric input");
    io.AddInputCharactersUTF8("17.25");numberFrame(ImGuiKey_None,false);
    const auto inputPaintKind=shapeEditor.current().at("kind");numberFrame(ImGuiKey_Tab,true);numberFrame(ImGuiKey_Tab,false);
    if(shapeEditor.current().at("kind")!=inputPaintKind)throw std::runtime_error("Numeric input Tab switched paint type");
    numberFrame(ImGuiKey_Enter,true);numberFrame(ImGuiKey_Enter,false);
    maskMouse(featherRect,.65f,false);
    if(std::abs(shapeEditor.draft["mask"]["feather"].get<float>()-17.25f)>.01f)throw std::runtime_error("Numeric feather input did not update preview");
    io.AddKeyEvent(ImGuiMod_Ctrl,true);maskMouse(featherRect,.65f,true);maskMouse(featherRect,.65f,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);
    if(!ImGui::TempInputIsActive(shapeEditor.maskInputIDs[0]))throw std::runtime_error("Feather Ctrl+click must open numeric input");
    numberFrame(ImGuiKey_Escape,true);numberFrame(ImGuiKey_Escape,false);
    if(ImGui::TempInputIsActive(shapeEditor.maskInputIDs[0]) || std::abs(shapeEditor.draft["mask"]["feather"].get<float>()-17.25f)>.01f)
        throw std::runtime_error("Feather numeric cancel must preserve exact pixel value");
    POINT maskPoint={(densityRect.left+densityRect.right)/2,(densityRect.top+densityRect.bottom)/2};
    const auto maskDraft=shapeEditor.draft;const auto maskGrants=testedShapeGrants;renderedHit=100;finishHold(maskPoint,true,&maskPoint);const auto maskSubmitted=testedActions.size();finishHold(maskPoint);
    if(testedShapeGrants!=maskGrants+1)throw std::runtime_error("Preview confirmation must grant its backend focus exactly once");
    if(testedShapePaint!=maskDraft || testedActions.back()!="shape.paint" || testedActions.size()!=maskSubmitted)
        throw std::runtime_error("Mask slider release must submit its exact draft once");
    if(testedMaskEvents.size()<3 || testedMaskEvents.front()["action"]!="mask.preview.update" ||
       testedMaskEvents.back()["action"]!="mask.preview.commit" || testedMaskEvents.back()["params"]!=maskDraft)
        throw std::runtime_error("Mask preview must stream updates then commit its exact final draft");
    const auto oldBatchTheme=uiTheme;
    Json batchFixture={{"available",true},{"mask_batch",true},{"revision","batch:1"},{"layer_ids",{30,31}},
        {"active_layer_id",31},{"mask",{{"feather",1},{"density",80}}},{"mixed",{{"feather",true},{"density",true}}},{"live_preview",true}};
    for(const char* name:{"light","light-gray","dark-gray","dark"}) {
        uiTheme=name;theme();shapeEditor.prepare(batchFixture);setHoldMode(true);layerCount=2;layerKind=8;numberFrame(ImGuiKey_None,false);holdMoved=true;
        if(!shapeEditor.ready() || !IsRectEmpty(&shapeModeBounds) || shapeEditor.bounds.right ||
           shapeEditor.maskBounds.right<=shapeEditor.maskBounds.left || shapeEditor.dirty)
            throw std::runtime_error("Batch mask panel must show only sliders with untouched mixed values: "+Json{{"ready",shapeEditor.ready()},{"color_right",shapeEditor.bounds.right},{"mask_left",shapeEditor.maskBounds.left},{"mask_right",shapeEditor.maskBounds.right},{"dirty",shapeEditor.dirty},{"draft",shapeEditor.draft},{"want_input",ImGui::GetIO().WantTextInput},{"input_guard",inputFocused}}.dump());
        const auto batchFeather=shapeEditor.featherBounds;
        maskMouse(batchFeather,.5f,false);maskMouse(batchFeather,.5f,true);
        const Json press={{"active",GImGui->ActiveId},{"hovered",GImGui->HoveredId},{"double",ImGui::IsMouseDoubleClicked(0)},
            {"owner",ImGui::GetKeyOwner(ImGuiKey_MouseLeft)},{"ctrl",io.KeyCtrl},{"numeric",GImGui->TempInputId}};
        maskMouse(batchFeather,.7f,true);maskMouse(batchFeather,.7f,false);
        if(!shapeEditor.dirty || !shapeEditor.draft["mask"].contains("feather") || shapeEditor.draft["mask"].contains("density") || shapeEditor.draft.contains("fill"))
            throw std::runtime_error("Batch feather must not overwrite per-layer density or paint: "+Json{
                {"theme",name},{"draft",shapeEditor.draft},{"rect",{batchFeather.left,batchFeather.top,batchFeather.right,batchFeather.bottom}},
                {"point",{io.MousePos.x,io.MousePos.y}},{"over",GImGui->HoveredWindow?GImGui->HoveredWindow->Name:""},
                {"press",press}}.dump());
        const auto batchDensity=shapeEditor.densityBounds;
        maskMouse(batchDensity,.4f,false);maskMouse(batchDensity,.4f,true);maskMouse(batchDensity,.6f,true);maskMouse(batchDensity,.6f,false);
        if(!shapeEditor.draft["mask"].contains("density") || testedMaskEvents.back()["params"]!=shapeEditor.draft)
            throw std::runtime_error("Batch mask changes must share one latest preview");
        inputFocused=true;if(shapeEditor.ready())throw std::runtime_error("Batch editor ignored input protection");inputFocused=false;
        layerLocked=true;if(shapeEditor.ready())throw std::runtime_error("Batch editor ignored locked target");layerLocked=false;
        panelKind=0;if(shapeEditor.ready())throw std::runtime_error("Batch editor leaked into canvas");panelKind=2;
        layerCount=1;if(shapeEditor.ready())throw std::runtime_error("Batch editor accepted changed selection count");layerCount=2;
        const auto finalBatch=shapeEditor.draft;POINT point={(batchDensity.left+batchDensity.right)/2,(batchDensity.top+batchDensity.bottom)/2};
        renderedHit=100;finishHold(point,true,&point);const auto completed=testedActions.size();finishHold(point);
        if(testedActions.size()!=completed || testedShapePaint!=finalBatch || testedMaskEvents.back()["action"]!="mask.preview.commit")
            throw std::runtime_error("Batch confirmation must submit once");
        testedActions.resize(shapeCount);
    }
    uiTheme=oldBatchTheme;theme();layerCount=1;layerKind=6;
    testedActions.resize(shapeCount);shapeEditor.prepare(shapeFixture);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);holdMoved=true;
    shapeEditor.mode(1);shapeEditor.mode(2);shapeEditor.mode(0);
    if(testedActions.size()!=shapeCount || shapeEditor.dirty)throw std::runtime_error("Local type switching wrote or lost original draft");
    Json parsed;
    if(!parseShapeHex("#3a8185",parsed) || parsed!=Json({58,129,133}) || shapeHex(parsed)!="#3A8185" ||
        !parseShapeHex("FFFFFF",parsed) || parseShapeHex("#12345",parsed) || parseShapeHex("#XX8185",parsed))
        throw std::runtime_error("Hex input validation failed");
    copyShapeHex(shapeEditor.current()["rgb"]);
    if(testedCopiedHex!="#0C2238" || testedActions.size()!=shapeCount || shapeEditor.dirty)
        throw std::runtime_error("Hex copy changed the draft or submitted Photoshop action");
    for(int context:{0,1,3,4}){panelKind=context;numberFrame(ImGuiKey_None,false);
        if(shapeEditor.ready() || shapeEditor.bounds.right || shapeEditor.maskBounds.right)throw std::runtime_error("Shape editor escaped Layers context");}
    panelKind=2;
    for(int kind:{0,1,2,3,4,5,7,8,9}){layerKind=kind;numberFrame(ImGuiKey_None,false);
        if(shapeEditor.ready() || shapeEditor.bounds.right)throw std::runtime_error("Stale shape metadata enabled a nonshape layer");}
    layerKind=6;layerCount=2;numberFrame(ImGuiKey_None,false);
    if(shapeEditor.ready())throw std::runtime_error("Multiple shapes enabled color application");
    layerCount=1;layerLocked=true;numberFrame(ImGuiKey_None,false);
    if(shapeEditor.ready())throw std::runtime_error("Locked shape enabled color application");
    layerLocked=false;numberFrame(ImGuiKey_None,false);
    testedCopiedHex.clear();pinned=true;
    const auto copyRect=shapeEditor.copyBounds;
    io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
    io.AddMousePosEvent((copyRect.left+copyRect.right)*.5f,(copyRect.top+copyRect.bottom)*.5f);
    numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left,true);numberFrame(ImGuiKey_None,false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left,false);numberFrame(ImGuiKey_None,false);
    if(testedCopiedHex!="#0C2238" || shapeEditor.dirty || testedActions.size()!=shapeCount)
        throw std::runtime_error("Hex copy widget changed paint or failed its local click");
    pinned=false;
    shapeEditor.mode(1);shapeEditor.current()["stops"]=Json::array({
        Json{{"rgb",{0,0,0}},{"location",0}},Json{{"rgb",{200,40,80}},{"location",2048}},Json{{"rgb",{255,255,255}},{"location",4096}}});
    shapeEditor.original=shapeEditor.draft;shapeEditor.changed();pinned=true;numberFrame(ImGuiKey_None,false);
    if(shapeEditor.gradientBounds.right<=shapeEditor.gradientBounds.left || gradientPosition(-10,0,100)!=0 || gradientPosition(200,0,100)!=4096)
        throw std::runtime_error("Gradient bar bounds or edge positions invalid");
    auto gradientRect=shapeEditor.gradientBounds;
    const float marker=menuGradientHandleSize*scale,left=gradientRect.left+marker*.5f,width=gradientRect.right-gradientRect.left-marker;
    const float markerY=gradientRect.top+(menuGradientBarHeight+menuCompactGap+menuGradientHandleSize*.5f)*scale;
    auto gradientMouse=[&](float x,bool down){io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(x,markerY);io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);numberFrame(ImGuiKey_None,false);};
    gradientMouse(left+width*.5f,false);gradientMouse(left+width*.5f,true);
    gradientMouse(left+width*.75f,true);gradientMouse(left+width*.75f,false);
    const float actualStopX=left+shapeEditor.current()["stops"][1]["location"].get<float>()/4096.f*width+shapeEditor.gradientDragOffset;
    if(shapeEditor.stop!=1 || std::abs(actualStopX-io.MousePos.x)>1.f ||
       std::abs(shapeEditor.current()["stops"][1]["location"].get<int>()-3072)>std::ceil(4096.f/width) || !shapeEditor.dirty || testedActions.size()!=shapeCount)
        throw std::runtime_error("Gradient marker drag did not update only its local position: stop="+std::to_string(shapeEditor.stop)+
            " location="+shapeEditor.current()["stops"][1]["location"].dump()+" dirty="+std::to_string(shapeEditor.dirty));
    shapeEditor.stop=0;moveGradientStop(4096);
    if(shapeEditor.current()["stops"][0]["location"]!=shapeEditor.current()["stops"][1]["location"])
        throw std::runtime_error("Gradient markers crossed their neighbours");
    shapeEditor.prepare(shapeFixture);pinned=false;numberFrame(ImGuiKey_None,false);
    POINT paintPoint={(shapeEditor.bounds.left+shapeEditor.bounds.right)/2,(shapeEditor.bounds.top+shapeEditor.bounds.bottom)/2};
    renderedHit=100;finishHold(paintPoint,true,&paintPoint);
    if(testedActions.back()!="hide")throw std::runtime_error("Unchanged paint submitted");
    {
        GradientPanel offer;
        offer.setInvitation({{"invitation","split"}});
        offer.invitationBounds={0,0,500,210};
        if(offer.invitationHit({100,10},false,1)!=-1 || offer.invitationHit({100,10},false,182)!=0 ||
           offer.invitationHit({100,105},false,184)!=-1 || offer.invitationHit({100,180},false,190)!=-1 ||
           offer.invitationHit({100,180},false,400)!=1)throw std::runtime_error("Gradient invitation rows crossed");
        offer.invitation="convert";offer.plusBounds={6,6,54,54};
        if(offer.invitationHit({15,15},false,600)!=-1 || offer.invitationHit({15,90},true,700)!=-1 ||
           offer.invitationHit({15,15},true,800)!=2)throw std::runtime_error("Gradient conversion requires a plus click");
        if(offer.invitationHit({15,90},false,900)!=-1 || offer.invitationHit({15,90},false,1080)!=0 ||
           offer.invitationHit({15,15},false,1090)!=-1 || offer.invitationHit({15,90},false,1100)!=-1 ||
           offer.invitationHit({15,90},false,1179)!=-1 || offer.invitationHit({15,90},false,1180)!=0)
            throw std::runtime_error("Left end of the gradient timeline was blocked by conversion");
        const Json fillOffer={{"kind","gradient"},{"stops",Json::array({1,2})}};
        const Json styleOffer={{"kind","gradient"},{"stops",Json::array({3,4})}};
        for(const auto& type:{"style","split"}){
            offer.setInvitation({{"invitation",type},{"style_paint",styleOffer}});
            offer.offeredPaint=std::string(type)=="split"?fillOffer:Json();
            offer.refreshBar=false;
            offer.acceptInvitation(1);
            if(offer.offeredPaint.at("stops")!=styleOffer.at("stops") ||
               !offer.offeredPaint.at("opacity_stops").empty() || !offer.refreshBar || offer.ready())
                throw std::runtime_error("Waiting gradient lost the accepted style");
        }
        offer.setInvitation({{"invitation","split"}});
        offer.offeredPaint=fillOffer;
        offer.acceptInvitation(1);
        if(!offer.offeredPaint.is_null())throw std::runtime_error("Missing style exposed fill");
        for(int route:{0,2}){
            offer.setInvitation({{"invitation","convert"}});
            offer.offeredPaint=fillOffer;
            offer.acceptInvitation(route);
            if(offer.offeredPaint!=fillOffer)throw std::runtime_error("Lost conversion source");
        }
        shapeEditor.prepare(shapeFixture);
        shapeEditor.channel=1;shapeEditor.current()["width"]=0.;
        const auto originalFill=shapeEditor.draft.at("fill");
        shapeEditor.setRgb(Json::array({91,42,16}));
        if(shapeEditor.draft.at("fill")!=originalFill || shapeEditor.current().at("width")!=1. ||
           shapeEditor.current().at("enabled")!=true)throw std::runtime_error("Invisible stroke color change");
    }
    auto resetShape=[&]{shapeEditor.prepare(shapeFixture);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);holdMoved=true;};
    resetShape();
    for(const bool live:{false,true}){
        auto gradientShape=shapeFixture;gradientShape["live_preview"]=live;gradientShape["gradient_editor"]=true;
        shapeEditor.prepare(gradientShape);setHoldMode(true);shapePanelOpen=true;
        shapeEditor.channel=1;shapeEditor.mode(1);shapeEditor.current()["stops"][0]["rgb"]={160,70,95};shapeEditor.changed();
        const auto draft=shapeEditor.draft;
        const auto actions=testedActions.size();
        numberFrame(ImGuiKey_None,false);
        const RECT entry=shapeTipRows[shapeGradientConfirmTip];
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        io.AddMousePosEvent((entry.left+entry.right)*.5f,(entry.top+entry.bottom)*.5f);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        const Json expected={{"channel","stroke"},{"draft",draft},{"preview",live}};
        if(!gradientLaunching || testedActions.size()!=actions+1 || testedActions.back()!="gradient.open" || testedGradientOpen!=expected)
            throw std::runtime_error("Adjusted Caps gradient did not request a single confirmed handoff: "+testedGradientOpen.dump());
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch-1}});
        if(!gradientLaunching)throw std::runtime_error("A stale launch failure unlocked the current gradient handoff");
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
        if(gradientLaunching)throw std::runtime_error("Current gradient launch failure did not clear its pending state");
        testedActions.resize(actions);
    }
    std::cout<<"Adjusted Caps gradient handoff passed for live and draft-only paths\n";
    {
        ShapeColorEditor prepared;prepared.prepare(shapeFixture);prepared.mode(1);
        auto fixture=shapeFixture;fixture["fill"]=prepared.current();fixture["gradient_editor"]=true;
        const auto actions=testedActions.size(),updates=testedMaskEvents.size();
        for(bool direct:{false,true}){
            shapeEditor.prepare(fixture);setHoldMode(true);shapeDirectGradient=direct;
            pointer(-1000,-1000);
            const auto top=shapeModeRows[0],middle=shapeModeRows[1],bottom=shapeModeRows[2];
            if(top.left!=middle.left || top.right!=bottom.right || top.bottom!=middle.top || middle.bottom!=bottom.top ||
               std::abs((middle.top+middle.bottom)*.5f-pieCenter.y)>1 || top.top<=holdRows[2].bottom ||
               bottom.bottom>=holdRows[1].top)
                throw std::runtime_error("Shape hover entries lost their vertical alignment");
            pointer((top.left+top.right)*.5f,(top.top+top.bottom)*.5f);
            if(gradientLaunching || testedActions.size()!=actions ||
               shapePanelOpen==direct || shapeHoverMode!=1 || bool(shapeDirectHoverSince)!=direct ||
               bool(shapeEditor.bounds.right)==direct)
                throw std::runtime_error("Shape gradient hover did not honor the selected mode and dwell");
            if(!direct)continue;
            pointer(-1000,-1000);
            if(shapeDirectHoverSince || gradientLaunching)
                throw std::runtime_error("Leaving the gradient row did not cancel the dwell");
            pointer((middle.left+middle.right)*.5f,(middle.top+middle.bottom)*.5f);
            shapeDirectHoverSince=ImGui::GetTime()-.15;
            numberFrame(ImGuiKey_None,false);
            if(gradientLaunching || !gradientOffered || testedActions.size()!=actions+1 ||
               testedActions.back()!="gradient.offer")
                throw std::runtime_error("Gradient dwell must offer the panel without starting the editor");
            numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_None,false);
            if(testedActions.size()!=actions+1 || gradientLaunching)
                throw std::runtime_error("A stationary pointer loaded the gradient");
            openShapeGradient();
            const Json expected={{"channel","fill"},{"draft",nullptr},{"preview",false}};
            if(!gradientLaunching || gradientOffered || testedActions.size()!=actions+2 || testedActions.back()!="gradient.open" ||
               testedGradientOpen!=expected || testedMaskEvents.size()!=updates)
                throw std::runtime_error("Direct gradient hover did not open once without a paint write");
            finishHold({middle.left+1,middle.top+1});
            if(!pinned || holdFinished || testedActions.size()!=actions+2)
                throw std::runtime_error("Caps release interrupted the pending gradient handoff");
            testedActions.resize(actions);
        }
        shapeEditor.prepare(fixture);setHoldMode(true);shapeDirectGradient=true;
        expandCurrentShapeFill();
        pointer(-1000,-1000);
        numberFrame(ImGuiKey_None,false);
        if(shapePanelOpen || !gradientOffered || gradientLaunching || !IsRectEmpty(&shapeModeBounds) ||
           IsRectEmpty(&shapeEditor.bounds) || IsRectEmpty(&shapeEditor.channelBounds) ||
           testedActions.size()!=actions+1 ||
           testedActions.back()!="gradient.offer" || testedMaskEvents.size()!=updates)
            throw std::runtime_error("Current gradient must offer the dock with compact Fill/Stroke header before hover, without starting an edit");
        const auto solidButton=shapeTipRows[2];
        if(IsRectEmpty(&solidButton) || solidButton.bottom>shapeEditor.bounds.bottom+1)
            throw std::runtime_error("Gradient invitation hid the solid fill control");
        pointer((solidButton.left+solidButton.right)*.5f,(solidButton.top+solidButton.bottom)*.5f);
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_None,false);
        if(!shapePanelOpen || gradientOffered || gradientLaunching || shapeHoverMode!=0 ||
           shapeEditor.current()["kind"]!="solid" || shapeEditor.current()["rgb"]!=fixture["fill"]["stops"][0]["rgb"] ||
           shapeEditor.draft["stroke"]!=fixture["stroke"] || testedActions.size()!=actions+1)
            throw std::runtime_error("Gradient invitation did not switch cleanly to solid");
        std::cout<<"Gradient invitation to solid and interpolation round-trip passed\n";
        testedActions.resize(actions);
        shapeDirectGradient=false;
    }
    resetShape();
    // The documented 128 patterns x 128 characters is valid
    // editor data. Python's ASCII JSON encoding can exceed 64KiB;
    // its completed snapshot may replace the brief basic result.
    {
        Json largeShape=shapeFixture;largeShape["patterns"]=Json::array();
        std::string longName;for(int n=0;n<64;++n)longName+=u8"图案";
        for(int n=0;n<128;++n)largeShape["patterns"].push_back(longName);
        Json update={{"epoch",menuEpoch},{"flags",uint64_t(64)|(uint64_t(15)<<8)|
            (uint64_t(6)<<12)|(uint64_t(1)<<17)|(uint64_t(127)<<32)},{"shape",largeShape}};
        const auto payload=update.dump(-1,' ',true);
        if(payload.size()<=65536)throw std::runtime_error("Large layer-context fixture too small");
        layerAware=true;layerMask=0;layerKind=0;quickMask=0;
        COPYDATASTRUCT packet{0x4d435458,DWORD(payload.size()+1),const_cast<char*>(payload.c_str())};
        frameDirty=false;
        if(!SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&packet)) ||
           !frameDirty || layerMask!=15 || layerKind!=6 || quickMask!=127 || !shapeEditor.available)
            throw std::runtime_error("Valid completed layer snapshot rejected; all layer actions remain disabled: bytes="+std::to_string(payload.size()+1));
        const auto eventCount=testedActions.size(),previewCount=testedMaskEvents.size();
        numberFrame(ImGuiKey_None,false);
        if(ImGui::GetDrawData()->TotalVtxCount<=0 || !rowEnabled(0) ||
           testedActions.size()!=eventCount || testedMaskEvents.size()!=previewCount)
            throw std::runtime_error("Large snapshot did not enable visible controls without executing an action");
        auto stale=update;stale["epoch"]=menuEpoch-1;const auto stalePayload=stale.dump(-1,' ',true);
        COPYDATASTRUCT stalePacket{0x4d435458,DWORD(stalePayload.size()+1),const_cast<char*>(stalePayload.c_str())};
        frameDirty=false;
        if(SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&stalePacket)) || frameDirty)
            throw std::runtime_error("Large snapshot bypassed the current-menu epoch guard");
        auto oversized=update;oversized["padding"]=std::string(256*1024,'x');const auto oversizedPayload=oversized.dump();
        COPYDATASTRUCT oversizedPacket{0x4d435458,DWORD(oversizedPayload.size()+1),const_cast<char*>(oversizedPayload.c_str())};
        if(SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&oversizedPacket)))
            throw std::runtime_error("Oversized snapshot bypassed the packet bound");
        std::cout<<"Large completed layer snapshot passed: bytes="<<payload.size()+1<<", full pattern catalog, visible actions, zero execution\n";
        resetShape();
    }
    // Old/missing host capability keeps the entire editor local.
    for(const bool missing:{false,true}) {
        auto local=shapeFixture;
        if(missing)local.erase("live_preview");else local["live_preview"]=false;
        shapeEditor.prepare(local);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);holdMoved=true;
        const auto events=testedMaskEvents.size(),actions=testedActions.size();
        shapeEditor.current()["rgb"]={93,72,51};shapeEditor.draft["mask"]["feather"]=7.5;shapeEditor.changed();
        numberFrame(ImGuiKey_None,false);
        if(maskPreviewStarted || testedMaskEvents.size()!=events || !shapeDraftOnly || !shapeEditor.ready())
            throw std::runtime_error("Draft-only host published a live preview or disabled editing");
        renderedHit=100;finishHold(paintPoint,true,&paintPoint);finishHold(paintPoint);
        if(testedActions.size()!=actions+1 || testedActions.back()!="shape.paint" || testedMaskEvents.size()!=events)
            throw std::runtime_error("Draft-only confirmation did not submit exactly once");
        shapeEditor.prepare(local);setHoldMode(true);shapePanelOpen=true;numberFrame(ImGuiKey_None,false);holdMoved=true;
        shapeEditor.current()["rgb"]={42,62,82};shapeEditor.changed();
        POINT centre={LONG(pieCenter.x),LONG(pieCenter.y)};renderedHit=100;finishHold(paintPoint,true,&centre);
        if(testedActions.back()!="hide" || testedMaskEvents.size()!=events)
            throw std::runtime_error("Draft-only centre cancellation submitted a change");
        testedActions.resize(shapeCount);
    }
    resetShape();const auto colorEvents=testedMaskEvents.size();
    shapeEditor.current()["rgb"]={91,82,73};shapeEditor.changed();numberFrame(ImGuiKey_None,false);
    if(testedMaskEvents.size()!=colorEvents+1 || !maskPreviewStarted || !shapeEditor.ready() || canExecute() ||
       testedMaskEvents.back()["params"]["fill"]["rgb"]!=Json({91,82,73}))
        throw std::runtime_error("Fill color must preview through its owning editor");
    shapeEditor.channel=1;copyShapeHex(shapeEditor.current()["rgb"]);numberFrame(ImGuiKey_None,false);
    if(testedMaskEvents.size()!=colorEvents+1)throw std::runtime_error("Channel selection or copying wrote Photoshop");
    shapeEditor.current()["rgb"]={19,28,37};shapeEditor.current()["enabled"]=true;
    shapeEditor.draft["mask"]["density"]=61;shapeEditor.changed();numberFrame(ImGuiKey_None,false);
    if(testedMaskEvents.size()!=colorEvents+2 || testedMaskEvents.back()["params"]!=shapeEditor.draft)
        throw std::runtime_error("Stroke and mask changes must coalesce to one frame payload");
    renderedHit=100;finishHold(paintPoint,true,&paintPoint);
    if(testedMaskEvents.back()["action"]!="mask.preview.commit" || testedShapePaint!=shapeEditor.draft)
        throw std::runtime_error("Color preview confirmation lost its final draft");
    testedActions.resize(shapeCount);
    resetShape();shapeEditor.current()["rgb"]={200,30,10};shapeEditor.changed();
    renderedHit=100;finishHold(paintPoint,true,&paintPoint);auto paintSubmitted=testedActions.size();finishHold(paintPoint);
    if(testedActions.back()!="shape.paint" || testedShapePaint["fill"]["rgb"]!=Json({200,30,10}) || testedActions.size()!=paintSubmitted)
        throw std::runtime_error("Paint release payload or single submission failed");
    resetShape();shapeEditor.current()["rgb"]={17,81,191};shapeEditor.changed();
    pieStarted=GetTickCount64()-120000;pieAnimating=false;
    const auto longDraft=shapeEditor.draft;
    const auto delayed=Json{{"epoch",menuEpoch},{"flags",uint64_t(0)},{"shape",Json{{"available",false}}}}.dump();
    COPYDATASTRUCT delayedPacket{0x4d435458,DWORD(delayed.size()+1),const_cast<char*>(delayed.c_str())};
    if(SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&delayedPacket)) || shapeEditor.draft!=longDraft)
        throw std::runtime_error("Delayed metadata replaced a dirty long-held paint draft");
    renderedHit=100;const auto longCount=testedActions.size();finishHold(paintPoint,true,&paintPoint);finishHold(paintPoint);
    if(testedActions.size()!=longCount+1 || testedActions.back()!="shape.paint" || testedShapePaint!=longDraft)
        throw std::runtime_error("Long-held paint draft did not dispatch exactly once");
    resetShape();shapeEditor.current()["rgb"]={200,30,10};shapeEditor.changed();
    POINT neutral={LONG(pieCenter.x),LONG(pieCenter.y)};renderedHit=100;finishHold(paintPoint,true,&neutral);
    if(testedActions.back()!="hide")throw std::runtime_error("Paint stale cursor bypassed centre cancellation");
    resetShape();shapeEditor.current()["rgb"]={200,30,10};shapeEditor.changed();pinned=true;
    SendMessageW(window,WM_APP+22,0,0);auto pinnedSubmitted=testedActions.size();SendMessageW(window,WM_APP+22,0,0);
    if(testedActions.back()!="shape.paint" || testedActions.size()!=pinnedSubmitted)throw std::runtime_error("Pinned paint repeated");
    resetShape();inputFocused=true;numberFrame(ImGuiKey_None,false);
    if(shapeEditor.ready() || shapeEditor.bounds.right || shapeEditor.maskBounds.right)throw std::runtime_error("Input protection retained shape editor");
    inputFocused=false;shapeEditor.prepare(Json{{"available",false}});testedActions.resize(shapeCount);
    for(int kind:{0,1,2}){
        shapeEditor.prepare(shapeFixture);shapeEditor.mode(kind);
        auto fill=shapeFixture;fill["vector"]=false;fill["fill"]=shapeEditor.current();
        shapeEditor.prepare(fill);setHoldMode(true);pointer(-1000,-1000);
        const auto entry=shapeModeRows[kind];
        const float x=(entry.left+entry.right)*.5f,y=(entry.top+entry.bottom)*.5f;
        if(IsRectEmpty(&entry) || !EqualRect(&entry,&shapeModeBounds) || std::abs(y-pieCenter.y)>1.f)
            throw std::runtime_error("Plain fill lost its single centered entry");
        for(int unsupported:{0,1,2})if(unsupported!=kind && !IsRectEmpty(&shapeModeRows[unsupported]))
            throw std::runtime_error("Plain fill exposed an unsupported paint hit");
        pointer(x,y-menuControlHeight*scale);
        if(shapePanelOpen || shapeHoverEntry>=0)throw std::runtime_error("A hidden paint row retained hover");
        const auto actions=testedActions.size(),events=testedMaskEvents.size();const auto draft=shapeEditor.draft;
        pointer(x,y);
        if(!shapePanelOpen || shapeHoverMode!=kind || shapeEditor.channel || IsRectEmpty(&shapeEditor.bounds) ||
           !IsRectEmpty(&shapeEditor.maskBounds) || shapeTipRows[2].right || shapeTipRows[3].right || shapeTipRows[4].right ||
           shapeTipRows[shapeFillEyeTip].right || shapeTipRows[shapeStrokeEyeTip].right)
            throw std::runtime_error("Plain paint did not open its own editor or exposed other paint controls");
        pointer(x,y+menuControlHeight*scale);pointer(x,y);
        if(shapePanelOpen || shapeEditor.draft!=draft || testedActions.size()!=actions || testedMaskEvents.size()!=events)
            throw std::runtime_error("Plain fill return changed the draft or committed it");
    }
    std::cout<<"Plain fill entries passed: only the existing paint type, one centered hit, no hidden switches or implicit writes\n";
    shapeEditor.prepare(Json{{"available",false}});
    const auto previousRenderMode=renderMode;
    for(const char* mode:{"cpu","gpu","auto"}){
        renderMode=mode;
        if(!recoverRenderer() || !menuShadow::texture || (renderMode=="cpu" && activeRenderMode!="cpu"))
            throw std::runtime_error("Graphics mode switch failed");
        numberFrame(ImGuiKey_None,false);
        if(!IsWindowVisible(window) || ImGui::GetDrawData()->TotalVtxCount<=0)
            throw std::runtime_error("Graphics mode lost visible menu content");
    }
    renderMode=shapeBenchmarkOutput.empty()?previousRenderMode:benchmarkRenderMode;
    if(!recoverRenderer())throw std::runtime_error("Unable to restore requested benchmark graphics mode");
    shapeFixture["vector"]=true;
    benchmarkShapeEditor(shapeFixture);
    if(!running)return;
    capsReady=true;panelKind=2;layerAware=true;layerKind=2;layerMask=15;layerCount=1;layerLocked=layerBackground=layerCrossParents=false;
    shapeEditor.prepare(Json{{"available",false}});taskBusy=busyFeedback=false;
    {
        const auto originalEpoch=menuEpoch;
        menuEpoch=std::max<LPARAM>(1,menuEpoch);
        setHoldMode(true);
        const auto actionCount=testedActions.size();
        const uint64_t flags=uint64_t(64)|(uint64_t(15)<<8)|(uint64_t(7)<<12)|(uint64_t(1)<<17);
        const auto packet=[](const Json& update){
            const auto payload=update.dump();
            COPYDATASTRUCT data{0x4d435458,DWORD(payload.size()+1),const_cast<char*>(payload.c_str())};
            return SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&data));
        };
        Json update{{"epoch",menuEpoch-1},{"flags",flags},{"shape",{{"available",false}}},{"gradient_map",true}};
        if(packet(update) || gradientMapMenuTarget())throw std::runtime_error("A stale layer snapshot exposed Gradient Map");
        // Exercise the production basic -> completed packet transition. Direct
        // prepare() tests alone miss flags and the menu's expansion state.
        {
            const bool savedDirect=shapeDirectGradient;
            const auto savedUpdates=testedMaskEvents.size();
            ShapeColorEditor current;current.prepare(shapeFixture);current.mode(1);
            auto fill=shapeFixture;fill["fill"]=current.current();fill["gradient_editor"]=true;
            for(const std::string route:{"convert","batch","split","batch"}){
                setHoldMode(true);shapeDirectGradient=true;pointer(-1000,-1000);
                const bool batch=route=="batch";
                const uint64_t targetFlags=uint64_t(64)|(uint64_t(15)<<8)|(uint64_t(6)<<12)|
                    (uint64_t(batch?2:1)<<17);
                Json context{{"epoch",menuEpoch},{"flags",targetFlags},{"shape",{{"available",false}}}};
                if(!packet(context))throw std::runtime_error("Basic shape packet was rejected");
                numberFrame(ImGuiKey_None,false);
                if(shapeEditor.ready() || gradientOffered || !IsRectEmpty(&shapeEditor.maskBounds))
                    throw std::runtime_error("Basic shape packet retained an old editor");
                context["shape"]=batch?batchFixture:fill;
                if(!batch)context["gradient_invitation"]=route;
                if(!packet(context))throw std::runtime_error("Completed shape packet was rejected");
                numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_None,false);
                if(!shapeEditor.ready() || IsRectEmpty(&shapeEditor.featherBounds) || IsRectEmpty(&shapeEditor.densityBounds) ||
                   shapeEditor.batchMask!=batch || shapeEditor.dirty || testedMaskEvents.size()!=savedUpdates)
                    throw std::runtime_error("Completed packet lost feather or density: "+route);
                if(batch){
                    if(!shapeEditor.maskMixed.value("feather",false) || gradientOffered || !gradientInvitation.empty() ||
                       !IsRectEmpty(&shapeEditor.bounds) || testedActions.size()!=actionCount)
                        throw std::runtime_error("Mixed masks inherited a gradient entry");
                }else{
                    if(!gradientOffered || gradientLaunching || shapePanelOpen || gradientInvitation!=route ||
                       testedActions.size()!=actionCount+1 || testedActions.back()!="gradient.offer")
                        throw std::runtime_error("Completed gradient packet lost its direct invitation: "+route);
                    testedActions.resize(actionCount);
                }
            }
            for(int channel=0;channel<2;++channel){
                setHoldMode(true);shapeDirectGradient=true;pointer(-1000,-1000);
                layerKind=6;layerCount=1;
                auto solid=shapeFixture;solid["gradient_editor"]=true;
                shapeEditor.prepare(solid);shapeEditor.channel=channel;expandCurrentShapeFill();
                numberFrame(ImGuiKey_None,false);numberFrame(ImGuiKey_None,false);
                const auto hit=shapeEditor.gradientKindBounds;
                if(IsRectEmpty(&hit))throw std::runtime_error("Missing gradient kind segment");
                pointer((hit.left+hit.right)/2,(hit.top+hit.bottom)/2);
                numberFrame(ImGuiKey_None,false);
                if(gradientLaunching || shapeEditor.dirty)throw std::runtime_error("Browsing converted a solid");
                io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
                io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
                if(!gradientLaunching || shapePanelOpen || !shapeEditor.dirty || shapeEditor.channel!=channel ||
                   shapeEditor.current().at("kind")!="gradient" || testedActions.size()!=actionCount+1 ||
                   testedActions.back()!="gradient.open" || testedMaskEvents.size()!=savedUpdates)
                    throw std::runtime_error("Gradient switch did not hand off directly on channel "+std::to_string(channel));
                // Discard this synthetic menu's draft before resetting the next session.
                shapeEditor.prepare(Json{{"available",false}});
                accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
                testedActions.resize(actionCount);
            }
            shapeEditor.prepare(Json{{"available",false}});pointer(-1000,-1000);
            shapeDirectGradient=savedDirect;setHoldMode(true);
            std::cout<<"Shape menu packets passed: basic, conversion, mixed feather, split gradient, mixed feather again\n";
        }
        update["epoch"]=menuEpoch;
        if(!packet(update) || !gradientMapMenuTarget())throw std::runtime_error("A verified Gradient Map snapshot did not enable its entry");
        send("gradient.map.open",Json::object());
        send("gradient.map.open");
        if(testedActions.size()!=actionCount+1 || testedActions.back()!="gradient.map.open")
            throw std::runtime_error("Gradient Map must dispatch exactly the current target without parameters");
        const bool originalSide=shapePanelRight;
        auto mapPoint=[](){return POINT{(gradientMapToolRow.left+gradientMapToolRow.right)/2,
                                       (gradientMapToolRow.top+gradientMapToolRow.bottom)/2};};
        for(bool selectionOnLeft:{false,true}){
            shapePanelRight=selectionOnLeft;holdMoved=true;numberFrame(ImGuiKey_None,false);
            const auto row=gradientMapToolRow,selectionRow=holdRows[0];
            RECT overlap{};
            if(IsRectEmpty(&row) || !IsRectEmpty(&toolRow) || row.top!=selectionRow.top ||
               (selectionOnLeft?row.left<=pieCenter.x:row.right>=pieCenter.x) ||
               IntersectRect(&overlap,&row,&selectionRow) || holdActionAt(mapPoint())!=gradientMapToolAction)
                throw std::runtime_error("Gradient Map must draw a distinct, hittable row opposite the selection near either edge");
        }
        shapePanelRight=originalSide;numberFrame(ImGuiKey_None,false);
        const auto hit=mapPoint();
        pinned=true;pointer(float(hit.x),float(hit.y));
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(!gradientLaunching || testedActions.size()!=actionCount+2 || testedActions.back()!="gradient.map.open")
            throw std::runtime_error("Pinned Caps click did not enter the verified Gradient Map editor");
        openGradientMapMenu();
        if(testedActions.size()!=actionCount+2 || holdActionAt(hit)==gradientMapToolAction)
            throw std::runtime_error("A pending Gradient Map open retained a repeatable target");
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
        pinned=false;holdMoved=true;numberFrame(ImGuiKey_None,false);
        finishHold(mapPoint());
        if(!gradientLaunching || !pinned || testedActions.size()!=actionCount+3 || testedActions.back()!="gradient.map.open")
            throw std::runtime_error("Caps release on the visible Gradient Map action did not dispatch once");
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
        update["flags"]=flags|(uint64_t(1)<<25);
        if(!packet(update) || gradientMapMenuTarget())throw std::runtime_error("A locked Gradient Map still exposes editing");
        numberFrame(ImGuiKey_None,false);
        if(!IsRectEmpty(&gradientMapToolRow) || holdActionAt(hit)==gradientMapToolAction)
            throw std::runtime_error("A locked Gradient Map retained a visible or hittable row");
        update["flags"]=flags+(uint64_t(1)<<17);
        if(!packet(update) || gradientMapMenuTarget())throw std::runtime_error("A multi-selection still exposes Gradient Map");
        update["flags"]=flags;
        update.erase("gradient_map");
        if(!packet(update) || gradientMapMenuTarget())throw std::runtime_error("A new layer snapshot retained a Gradient Map grant");
        update["gradient_map"]=true;
        if(!packet(update) || !gradientMapMenuTarget())throw std::runtime_error("Gradient Map could not receive a new grant");
        setHoldMode(true);
        if(gradientMapMenuTarget() || !IsRectEmpty(&gradientMapToolRow))
            throw std::runtime_error("A reopened menu retained a Gradient Map grant or row");
        update["gradient_invitation"]="style";
        const auto prior=testedActions.size();
        const bool originalDirect=shapeDirectGradient;
        shapeDirectGradient=true;
        for(int kind:{2,3,4,5,7}){
            update["flags"]=(flags&~(uint64_t(15)<<12))|(uint64_t(kind)<<12);
            if(!packet(update))throw std::runtime_error("Style grant rejected");
            pinned=true;holdMoved=true;
            for(bool side:{false,true}){
                shapePanelRight=side;numberFrame(ImGuiKey_None,false);
                const RECT row=gradientStyleRow;
                const POINT button{(row.left+row.right)/2,(row.top+row.bottom)/2},title{button.x,row.top-2};
                RECT overlap{};
                if(IsRectEmpty(&row) || !PtInRect(&gradientStyleGroup,title) || holdActionAt(title)!=-1 ||
                   holdActionAt(button)!=gradientStyleToolAction || IntersectRect(&overlap,&gradientStyleGroup,&toolRow) ||
                   IntersectRect(&overlap,&gradientStyleGroup,&gradientMapToolRow))
                    throw std::runtime_error("Style heading or gradient button hit test failed");
                pointer(float(button.x),float(button.y));numberFrame(ImGuiKey_None,false);
                if(gradientOffered || gradientLaunching || testedActions.size()!=prior)
                    throw std::runtime_error("Hover opened a layer style without explicit activation");
            }
        }
        const auto row=gradientStyleRow;
        const POINT button{(row.left+row.right)/2,(row.top+row.bottom)/2};
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        openGradientStyle();
        if(testedActions.size()!=prior+1 || testedActions.back()!="gradient.effect.open" || !gradientLaunching)
            throw std::runtime_error("A gradient style click did not dispatch exactly once");
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
        pinned=false;holdMoved=true;numberFrame(ImGuiKey_None,false);finishHold(button);
        if(!pinned || !gradientLaunching || testedActions.size()!=prior+2 || testedActions.back()!="gradient.effect.open")
            throw std::runtime_error("Release on a gradient style button did not dispatch once");
        accept({{"type","gradient.open.failed"},{"epoch",menuEpoch}});
        update["flags"]=flags|(uint64_t(1)<<25);
        if(!packet(update) || gradientStyleTarget())throw std::runtime_error("Locked target exposed a gradient entry");
        update["flags"]=flags;
        if(!packet(update) || layerLocked || !gradientStyleTarget())
            throw std::runtime_error("An unlocked style target did not recover");
        setHoldMode(true);shapePanelRight=originalSide;shapeDirectGradient=originalDirect;
        menuEpoch=originalEpoch;layerKind=2;testedActions.resize(actionCount);
    }
    setHoldMode(true);shapePanelOpen=true;holdMoved=true;numberFrame(ImGuiKey_None,false);
    if(!IsRectEmpty(&capsRows[0]))throw std::runtime_error("Non-Caps trigger displayed the shortcut row");
    capsTrigger=true;numberFrame(ImGuiKey_None,false);
    const auto shortcut=capsRows[0];
    pinned=true;
    if(holdActionAt({(shortcut.left+shortcut.right)/2,(shortcut.top+shortcut.bottom)/2})==40 || actionTipText(40))
        throw std::runtime_error("Pinned menu retained shortcut hit or tip before redraw");
    numberFrame(ImGuiKey_None,false);
    for(int i=0;i<capsBottomCount();++i)if(!IsRectEmpty(&capsRows[i]))throw std::runtime_error("Pinned menu retained shortcut row");
    pinned=false;numberFrame(ImGuiKey_None,false);
    auto* shortcutFont=menuFont(MenuTextRole::Shortcut);
    for(int i=0;i<7;++i){
        const auto r=capsRows[i];POINT centre={(r.left+r.right)/2,(r.top+r.bottom)/2};
        if(r.right<=r.left || holdActionAt(centre)!=40+i || !actionTipText(40+i))throw std::runtime_error("Caps bar geometry/hit/tooltip mismatch");
        if(i!=0 && holdActionAt({r.left,centre.y})!=-1)throw std::runtime_error("Caps separator gained a hit");
        if(i<5){
            const auto textWidth=shortcutFont->CalcTextSizeA(shortcutFont->LegacySize,FLT_MAX,0,capsKeys[i]).x;
            const auto width=std::max(menuShortcutMinWidth*scale,textWidth+2*menuShortcutTextInset*scale);
            if(std::abs(r.right-r.left-width)>1.f)throw std::runtime_error("Bottom shortcut width does not match its text and inset");
        }
    }
    if(capsRows[5].top!=holdRows[2].top || capsRows[5].bottom!=holdRows[2].bottom || capsRows[5].left!=holdRows[3].right || capsRows[6].left!=capsRows[5].right || capsRows[4].top<=capsRows[5].bottom ||
       std::abs((capsRows[5].bottom-capsRows[5].top)-menuControlHeight*scale)>1)
        throw std::runtime_error("Top/bottom and step controls must share one contiguous row");
    if(std::abs((capsRows[0].bottom-capsRows[0].top)-menuShortcutHeight*scale)>1 || capsRows[0].bottom-capsRows[0].top>=menuControlHeight*scale)
        throw std::runtime_error("Bottom shortcut buttons lost their compact height");
    if(tipFamily(40)==tipFamily(45) || tipGroupRect(45).top!=capsRows[5].top || tipFamily(45)!=tipFamily(2) || tipGroupRect(45).right!=capsRows[6].right ||
       tipGroupRect(40).right!=capsRows[4].right)
        throw std::runtime_error("Sorting tooltip must share the four-segment row");
    for(int i:{5,6}){
        const auto r=capsRows[i];const auto before=testedActions.size();
        renderedHit=40+i;holdFinished=false;
        finishHold({(r.left+r.right)/2,(r.top+r.bottom)/2});
        if(testedActions.size()!=before+1 || testedActions.back()!=capsActions[i])
            throw std::runtime_error("Upper step gesture must dispatch once");
        setHoldMode(true);capsTrigger=true;shapePanelOpen=true;holdMoved=true;numberFrame(ImGuiKey_None,false);
    }
    const auto capsRect=capsRows[0];const auto count=testedActions.size();
    renderedHit=40;holdFinished=false;finishHold({(capsRect.left+capsRect.right)/2,(capsRect.top+capsRect.bottom)/2});
    if(testedActions.size()!=count+1 || testedActions.back()!="copyStyle")throw std::runtime_error("Caps bar did not dispatch copy once");
    for(int scope:{0,1}){
    holdFinished=false;panelKind=scope;numberFrame(ImGuiKey_None,false);
    if(rowVisible(2) || rowVisible(3) || rowEnabled(2) || rowEnabled(3) || capsEnabled(5) || capsEnabled(6) ||
       capsRows[5].right || capsRows[6].right || capsCount()!=5)
        throw std::runtime_error("Generic menu retained layer reorder controls");
    const auto genericCount=testedActions.size();
    for(const char* action:{"moveToTop","moveToBottom","moveUp","moveDown","moveDocumentTop","moveDocumentBottom"})send(action);
    numberFrame(ImGuiKey_8,true);numberFrame(ImGuiKey_8,false);
    numberFrame(ImGuiKey_2,true);numberFrame(ImGuiKey_2,false);
    if(testedActions.size()!=genericCount)throw std::runtime_error("Generic menu reordered layers through hidden input");
    const RECT lastGeneric=capsRows[4];
    const RECT genericTipGroup=tipGroupRect(40);
    if(genericTipGroup.left!=capsRows[0].left || genericTipGroup.right!=lastGeneric.right ||
       genericTipGroup.bottom!=lastGeneric.bottom || genericTipGroup.right<=genericTipGroup.left)
        throw std::runtime_error("Compact generic Caps tooltip group retained removed segments");
    if(holdActionAt({lastGeneric.right-LONG(2*scale),(lastGeneric.top+lastGeneric.bottom)/2})!=44)
        throw std::runtime_error("Compact generic Caps bar lost final segment hit");
    }
    panelKind=2;holdFinished=false;numberFrame(ImGuiKey_None,false);
    if(!rowVisible(2) || !rowVisible(3) || !capsEnabled(5) || !capsEnabled(6) || !capsRows[6].right)
        throw std::runtime_error("Layers menu lost its reorder controls after generic transition");
    {
        const auto count=testedActions.size();individualSmartReady=true;
        for(int kind:{0,1,2}){
            panelKind=kind;layerKind=8;layerCount=2;layerCrossParents=true;setHoldMode(true);holdMoved=true;numberFrame(ImGuiKey_None,false);
            const auto r=capsRows[9];const POINT middle={(r.left+r.right)/2,(r.top+r.bottom)/2};
            if(r.right<=r.left || std::abs(r.right-(holdRows[1].left-quickGroupGap*scale))>1 || capsRows[10].top!=holdRows[1].top ||
               holdActionAt(middle)!=49 || !actionTipText(49) || tipGroupRect(49).left!=capsRows[10].left || tipFamily(49)==tipFamily(40))
                throw std::runtime_error("Individual Smart Object button lost capability/hit/independent tooltip");
            renderedHit=49;finishHold(middle);
            if(testedActions.back()!=capsActions[9])throw std::runtime_error("Individual Smart Object gesture failed");
            holdFinished=false;layerLocked=true;numberFrame(ImGuiKey_None,false);
            const auto before=testedActions.size();send(capsActions[9]);
            if(capsEnabled(9) || holdActionAt(middle)!=-1 || testedActions.size()!=before)throw std::runtime_error("Locked individual Smart Object dispatched");
            layerLocked=false;inputFocused=true;if(capsEnabled(9))throw std::runtime_error("Input enabled individual Smart Object");inputFocused=false;
        }
        panelKind=2;layerKind=2;layerCount=2;layerCrossParents=true;holdFinished=false;numberFrame(ImGuiKey_None,false);
        if(capsEnabled(10) || !capsEnabled(9))throw std::runtime_error("Cross-parent selection enabled combined Smart Object");
        layerCrossParents=false;numberFrame(ImGuiKey_None,false);
        const auto merged=capsRows[10];const POINT mergePoint={(merged.left+merged.right)/2,(merged.top+merged.bottom)/2};
        const POINT divider={mergePoint.x,merged.bottom};
        if(merged.left!=capsRows[9].left || merged.right!=capsRows[9].right || merged.bottom!=capsRows[9].top ||
           holdActionAt(mergePoint)!=50 || holdActionAt(divider)!=-1 || holdActionAt({mergePoint.x,merged.bottom-1})!=-1 || tipFamily(50)!=tipFamily(49) || !actionTipText(50) || tipGroupRect(50).bottom!=capsRows[9].bottom)
            throw std::runtime_error("Smart Object pair geometry/hit/divider/tooltip mismatch");
        auto pairCount=testedActions.size();renderedHit=50;finishHold(mergePoint);
        if(testedActions.size()!=pairCount+1 || testedActions.back()!="convertSmartObject")throw std::runtime_error("Combined Smart Object gesture did not use F5 action once");
        setHoldMode(true);pinned=true;holdMoved=true;numberFrame(ImGuiKey_None,false);
        pairCount=testedActions.size();io.AddMousePosEvent(float(mergePoint.x),float(mergePoint.y));numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(testedActions.size()!=pairCount+1 || testedActions.back()!="convertSmartObject")throw std::runtime_error("Pinned combined Smart Object click failed");
        holdFinished=false;layerLocked=true;numberFrame(ImGuiKey_None,false);pairCount=testedActions.size();send(capsActions[10]);
        if(capsEnabled(10) || testedActions.size()!=pairCount)throw std::runtime_error("Locked combined Smart Object dispatched");
        layerLocked=false;inputFocused=true;if(capsEnabled(10))throw std::runtime_error("Input enabled combined Smart Object");inputFocused=false;
        panelKind=2;layerKind=4;layerCount=1;layerCrossParents=false;holdFinished=false;numberFrame(ImGuiKey_None,false);
        if(capsRows[9].right || capsEnabled(9) || capsRows[10].top!=holdRows[1].top || std::abs(capsRows[10].right-(holdRows[1].left-quickGroupGap*scale))>1 ||
           capsRows[10].right>=holdRows[1].left || capsRows[10].top<=toolRow.bottom)
            throw std::runtime_error("Lower-left Smart Object overlaps selection, labels or text tool");
        for(int kind:{3,4}){panelKind=kind;numberFrame(ImGuiKey_None,false);if(capsRows[9].right || capsRows[10].right || capsEnabled(9) || capsEnabled(10))throw std::runtime_error("Input/home retained Smart Object controls");}
        panelKind=2;individualSmartReady=false;numberFrame(ImGuiKey_None,false);
        const auto before=testedActions.size();send(capsActions[9]);send(capsActions[10]);
        if(capsRows[9].right || capsRows[10].right || capsEnabled(9) || capsEnabled(10) || testedActions.size()!=before)throw std::runtime_error("Old UXP retained individual Smart Object");
        testedActions.resize(count);layerKind=2;numberFrame(ImGuiKey_None,false);
    }
    holdFinished=false;inputFocused=true;numberFrame(ImGuiKey_None,false);
    if(capsEnabled(0))throw std::runtime_error("Input protection enabled Caps bar");
    inputFocused=false;capsReady=false;
    // Real client messages at empty space, independent of the hook.
    // Cancellation must never become a late release/paint commit.
    const auto rightActions=testedActions.size();
    for(int kind:{0,1,2,4}){
        panelKind=kind;taskBusy=busyFeedback=false;setHoldMode(true);
        SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
        const auto before=testedActions.size();
        procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(2,2));
        procedure(window,WM_RBUTTONUP,0,MAKELPARAM(2,2));
        finishHold({LONG(pieCenter.x),LONG(pieCenter.y)});
        if(!holdFinished || pieReady || testedActions.size()!=before+1 || testedActions.back()!="hide" || hostSurface.opacity!=0.f)
            throw std::runtime_error("Blank right-click failed cancellation or allowed a late release");
    }
    panelKind=2;layerAware=true;layerKind=6;layerCount=1;layerLocked=layerBackground=false;
    allowed=capable=true;maskPreviewStarted=false;
    shapeEditor.prepare(shapeFixture);setHoldMode(true);shapePanelOpen=true;
    const auto sampleCancelCount=testedActions.size();
    if(!beginShapeEyedrop())throw std::runtime_error("Right-cancel sampler did not arm");
    procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(2,2));
    procedure(window,WM_RBUTTONUP,0,MAKELPARAM(2,2));
    if(shapeEyedropActive || !shapePanelOpen || holdFinished || testedActions.size()!=sampleCancelCount)
        throw std::runtime_error("Sampler right-click closed the menu or leaked its up");
    shapeEditor.current()["rgb"]={11,22,33};shapeEditor.changed();
    const auto dirtyEvents=testedMaskEvents.size();
    procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(2,2));
    procedure(window,WM_RBUTTONUP,0,MAKELPARAM(2,2));
    finishHold({LONG(shapeEditor.bounds.left+5),LONG(shapeEditor.bounds.top+5)});
    if(testedActions.size()!=sampleCancelCount+1 || testedActions.back()!="hide" || testedMaskEvents.size()!=dirtyEvents)
        throw std::runtime_error("Dirty editor blank right-click confirmed instead of cancelling");
    taskBusy=true;busyFeedback=true;const auto busyRight=testedActions.size();
    procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(2,2));procedure(window,WM_RBUTTONUP,0,MAKELPARAM(2,2));
    if(!taskBusy || !busyFeedback || testedActions.size()!=busyRight+1 || testedActions.back()!="hide")
        throw std::runtime_error("Feedback right-click cleared operation protection");
    testedActions.resize(rightActions);taskBusy=busyFeedback=false;
    {
        const auto before=testedActions.size();
        panelKind=2;layerAware=true;layerKind=4;layerCount=1;layerLocked=false;
        layerSearchReady=textSplitReady=capsReady=capable=allowed=true;taskHasResult=false;taskRecovery.clear();
        shapeEditor.prepare(Json{{"available",false}});setHoldMode(true);holdMoved=true;
        ImGui::ClearActiveID();numberFrame(ImGuiKey_None,false);
        numberFrame(ImGuiKey_F,true);
        if(menuToolsVisible())throw std::runtime_error("Bare F must not open layer search");
        numberFrame(ImGuiKey_F,false);io.AddKeyEvent(ImGuiMod_Ctrl,true);numberFrame(ImGuiKey_None,false);
        numberFrame(ImGuiKey_F,true);
        if(!menuToolsVisible() || menuTools.mode!="search")throw std::runtime_error("Ctrl+F must open layer search from the menu");
        numberFrame(ImGuiKey_F,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);menuTools.reset();numberFrame(ImGuiKey_None,false);
        setHoldMode(true);holdMoved=true;
        const bool savedTextSide=shapePanelRight;
        for(bool dockRight:{false,true})for(int kind:{0,1,2,3,4}){
            shapePanelRight=dockRight;
            panelKind=kind;layerKind=2;numberFrame(ImGuiKey_None,false);
            const auto checkDimensions=[&](){
                if(kind!=1){
                    if(!IsRectEmpty(&dimensionToolRow))throw std::runtime_error("Dimensions leaked outside the canvas menu");
                    return;
                }
                const auto r=dimensionToolRow;
                const POINT center={(r.left+r.right)/2,(r.top+r.bottom)/2};
                if(IsRectEmpty(&r) || r.bottom>newTextToolRow.top || holdActionAt(center)!=dimensionToolAction)
                    throw std::runtime_error("Canvas dimension row missing, overlapping or not selectable");
                panelKind=2;
                const auto staleHit=holdActionAt(center);
                panelKind=kind;
                if(staleHit==dimensionToolAction)throw std::runtime_error("Layer menu accepted a stale canvas hit");
            };
            checkDimensions();
            if(toolRow.right)throw std::runtime_error("Caps retained a search entry or a non-text split entry");
            layerKind=4;numberFrame(ImGuiKey_None,false);
            checkDimensions();
            const bool textMenu=kind<3;
            if(bool(toolRow.right)!=textMenu || toolEnabled(1)!=textMenu)
                throw std::runtime_error("Text tool eligibility depends on mouse panel instead of selected layer");
            if(textMenu){
                const auto select=holdRows[0],typeset=toolRow;
                if((dockRight?(select.right>=pieCenter.x || typeset.left<=pieCenter.x):
                              (select.left<=pieCenter.x || typeset.right>=pieCenter.x)) ||
                   typeset.top!=select.top || typeset.bottom!=select.bottom ||
                   holdActionAt({(select.left+select.right)/2,(select.top+select.bottom)/2})!=0 ||
                   holdActionAt({(typeset.left+typeset.right)/2,(typeset.top+typeset.bottom)/2})!=71)
                    throw std::runtime_error("Typeset and adjacent selection lost their left/right positions or hit targets");
                if(kind==1){
                    for(const auto& row:{newTextToolRow,tableToolRow,dimensionToolRow})
                        if(IsRectEmpty(&row) || (dockRight?row.left!=typeset.left:row.right!=typeset.right))
                            throw std::runtime_error("Canvas text tools must follow the fill side together");
                }
                layerKind=5;textSourceLayer=false;numberFrame(ImGuiKey_None,false);
                if(toolRow.right || toolEnabled(1))throw std::runtime_error("An ordinary smart object exposed a text source");
                textSourceLayer=true;numberFrame(ImGuiKey_None,false);
                if(std::strcmp(textToolLabel(),"文字源") || (dockRight?toolRow.left!=typeset.left:toolRow.right!=typeset.right) ||
                   toolRow.top!=typeset.top || holdRows[0].left!=select.left)
                    throw std::runtime_error("Opening an existing text object moved the side controls");
                tableSourceLayer=true;numberFrame(ImGuiKey_None,false);
                if(std::strcmp(textToolLabel(),"编辑表格") || (dockRight?toolRow.left!=typeset.left:toolRow.right!=typeset.right) || toolRow.top!=typeset.top ||
                   holdActionAt({(toolRow.left+toolRow.right)/2,(toolRow.top+toolRow.bottom)/2})!=71)
                    throw std::runtime_error("Opening an existing table lost its own label or action");
                layerKind=4;textSourceLayer=tableSourceLayer=false;
            }
            layerCount=2;numberFrame(ImGuiKey_None,false);
            if(bool(toolRow.right)!=textMenu || toolEnabled(1)!=textMenu || (textMenu && std::strcmp(textToolLabel(),"批量文字排版")))
                throw std::runtime_error("Multi-selected text layers must enable batch typeset only on valid panels");
            layerKind=8;numberFrame(ImGuiKey_None,false);
            if(toolRow.right || toolEnabled(1))throw std::runtime_error("Mixed multi-selection enabled text tools");
            layerKind=5;textSourceLayer=true;numberFrame(ImGuiKey_None,false);
            if(toolRow.right || toolEnabled(1))throw std::runtime_error("Multi-selected smart text objects enabled typeset");
            layerKind=4;textSourceLayer=false;layerLocked=true;numberFrame(ImGuiKey_None,false);
            if(toolEnabled(1))throw std::runtime_error("Locked multi-selected text enabled typeset");
            layerCount=1;numberFrame(ImGuiKey_None,false);
            if(toolEnabled(1))throw std::runtime_error("Locked text enabled split");
            layerLocked=false;
        }
        shapePanelRight=savedTextSide;
        panelKind=2;layerKind=4;
        numberFrame(ImGuiKey_None,false);
        if(toolRow.right!=LONG(std::lround(pieCenter.x-menuQuickGroupOffset*scale)) || toolRow.top!=holdRows[0].top)
            throw std::runtime_error("Typeset must align with adjacent selection across the ring");
        if(capsRows[5].top!=holdRows[2].top || capsRows[6].bottom>=toolRow.top)throw std::runtime_error("Move controls must share sorting row above the text tool");
        for(int i=0;i<7;++i){const auto tip=quickTipBounds(i);if(tip.z>tip.x && tipOverlaps(tip,toolRow,2*scale))throw std::runtime_error("Creation tooltip covers relocated split");}
        const auto r=toolRow;if(r.right<=r.left || !toolEnabled(1))throw std::runtime_error("Text Caps entry unavailable");
        const POINT textPoint={(r.left+r.right)/2,(r.top+r.bottom)/2};
        const auto writes=testedActions.size();pinned=true;
        io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);io.AddMousePosEvent(float(textPoint.x),float(textPoint.y));
        numberFrame(ImGuiKey_None,false);io.AddMouseButtonEvent(0,true);numberFrame(ImGuiKey_None,false);
        io.AddMouseButtonEvent(0,false);numberFrame(ImGuiKey_None,false);
        if(!menuTools.opening || testedActions.size()!=writes+1 || testedActions.back()!="menu.tools.open")
            throw std::runtime_error("Pinned typeset click failed at its left-side position");
        setHoldMode(true);holdMoved=true;numberFrame(ImGuiKey_None,false);
        renderedHit=71;finishHold({(r.left+r.right)/2,(r.top+r.bottom)/2});
        if(!menuTools.opening || !pinned || testedActions.back()!="menu.tools.open")throw std::runtime_error("Caps tool gesture did not pin an editor");
        menuTools.receive(Json{{"type","menu.tools.opened"},{"epoch",menuEpoch},{"mode","split"}});
        const int request=menuTools.request;
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch-1},{"request",request},{"action","text.read"},{"ok",true},{"result",Json::object()}});
        if(!menuTools.pending)throw std::runtime_error("Stale Caps tool response accepted");
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",request},{"action","text.read"},{"ok",true},
            {"result",{{"text","a\rb"},{"name","source"},{"revision","r"}}}});
        if(menuTools.pending || menuTools.split.breaks!=Json({2,3}) || canExecute())throw std::runtime_error("Caps text preview is not isolated");
        menuTools.textTab=3;std::snprintf(menuTools.draft,sizeof(menuTools.draft),"one\ntwo\nthree\nfour");
        if(menuTools.grouping[0] || menuTools.textParams().at("groups")!="1,2,3,4" || menuDefaultGroups("a\r\nb\nc\rd")!="1,2,3,4")
            throw std::runtime_error("Automatic split groups did not follow actual draft line breaks");
        std::snprintf(menuTools.grouping,sizeof(menuTools.grouping),"1");menuTools.error="invalid grouping";
        if(!menuTools.canWriteText() || !menuTools.planId.empty() || menuTools.textStatus().find("仍可写回当前文字")==std::string::npos)
            throw std::runtime_error("Invalid split disabled writing the current draft");
        menuTools.pending=true;if(menuTools.canWriteText())throw std::runtime_error("Direct write overlapped pending work");menuTools.pending=false;
        menuTools.error.clear();menuTools.grouping[0]=0;std::snprintf(menuTools.draft,sizeof(menuTools.draft),"a\nb");
        menuTools.textTab=1;std::snprintf(menuTools.find,sizeof(menuTools.find),"a");std::snprintf(menuTools.replacement,sizeof(menuTools.replacement),"猫");
        if(menuTools.textParams().at("operation")!="replace" || menuTools.textParams().at("draft")!="a\nb")throw std::runtime_error("Text editor parameters lost source or operation");
        menuTools.changedText();const double textChanged=menuTools.textChanged;
        if(menuTools.textDue(textChanged+.11) || !menuTools.textDue(textChanged+.13))throw std::runtime_error("Text live preview debounce failed");
        menuTools.pending=true;if(menuTools.textDue(textChanged+1))throw std::runtime_error("Text live preview overlapped pending work");menuTools.pending=false;
        menuTools.error="拆分需要2至64组非空文字";
        if(menuTools.textStatus()!=menuTools.error)throw std::runtime_error("Disabled text plan hid its reason");
        menuTools.error.clear();menuTools.pending=true;menuTools.pendingAction="text.preview";
        if(menuTools.textStatus().find("可继续编辑")==std::string::npos)throw std::runtime_error("Preview editing status lost");
        menuTools.pending=false;
        for(int tab=0;tab<5;++tab){menuTools.textTab=tab;if(!menuTools.textDue(textChanged+.19))throw std::runtime_error("Text tab did not auto preview");}
        menuTools.textTab=4;
        const char* listKinds[]={"bullet","numbered","remove"};
        for(int mode=0;mode<3;++mode){menuTools.listMode=mode;const auto params=menuTools.textParams();if(params.at("operation")!="list" || params.at("kind")!=listKinds[mode])throw std::runtime_error("List operation parameters lost");}
        const Json savedList={{"kind","numbered"},{"marker","custom"},{"custom_marker","✓"},{"numbering","hierarchical"},{"start",7}};
        menuTools.restoreList(savedList);
        {
            auto history=std::make_unique<MenuToolsPanel>();
            auto& h=*history;
            h.mode="typeset";h.managedList=true;h.draftList=savedList;h.restoreList(savedList);
            h.setDraft("7.\t甲\n8.\t乙");
            h.selectionStart=3;h.cursorPos=h.selectionEnd=6;
            h.listMode=0;h.listMarker=1;h.resultValue="•\t甲\n•\t乙";h.continueTextResult();
            h.textTab=4;h.listMode=1;h.listNumbering=0;
            std::snprintf(h.listStart,sizeof(h.listStart),"12");
            h.resultValue="12.\t甲\n13.\t乙";h.continueTextResult();
            h.checkpointDraft();h.setDraft("12.\t甲\n新\n13.\t乙");
            h.textTab=4;h.listReflowGeneration=h.draftGeneration;
            h.resultValue="12.\t甲\n13.\t新\n14.\t乙";h.continueTextResult();
            if(h.undoDrafts.size()!=3)throw std::runtime_error("List renumbering created an intermediate history state");
            h.restoreDraft(false);
            if(std::string(h.draft)!="12.\t甲\n13.\t乙" || h.listMode!=1 || std::string(h.listStart)!="12")
                throw std::runtime_error("List edit undo lost original numbering");
            h.restoreDraft(false);
            if(h.listMode!=0 || h.listMarker!=1 || std::string(h.draft)!="•\t甲\n•\t乙")
                throw std::runtime_error("Undo lost bullet controls");
            h.restoreDraft(false);
            if(h.draftListChanged || h.listMode!=1 || h.listNumbering!=7 || std::string(h.listStart)!="7" ||
               h.selectionStart!=3 || h.selectionEnd!=6 || h.cursorPos!=6 || std::string(h.draft)!="7.\t甲\n8.\t乙")
                throw std::runtime_error("Undo lost original saved list or selection");
            for(int i=0;i<3;++i)h.restoreDraft(true);
            if(std::string(h.draft)!="12.\t甲\n13.\t新\n14.\t乙" || h.listMode!=1 || h.listNumbering!=0 ||
               std::string(h.listStart)!="12" || !h.redoDrafts.empty())throw std::runtime_error("List redo diverged");
        }
        if(menuTools.textTab!=4 || menuTools.listMode!=1 || menuTools.listMarker!=6 || menuTools.listNumbering!=7 || std::string(menuTools.listStart)!="7" || std::string(menuTools.listCustom)!="✓")throw std::runtime_error("Saved list options were not restored");
        menuTools.draftList=savedList;menuTools.draftListChanged=true;menuTools.textTab=0;
        if(menuTools.textParams().at("list_options")!=savedList)throw std::runtime_error("Continuing a list draft dropped options");
        menuTools.draftListChanged=false;
        menuTools.textTab=3;menuTools.splitMode=1;
        if(menuTools.textDue(textChanged+1))throw std::runtime_error("Empty split delimiter auto submitted");
        menuTools.splitMode=0;menuTools.textTab=1;menuTools.find[0]=0;
        if(menuTools.textDue(textChanged+1))throw std::runtime_error("Empty search auto submitted");
        std::snprintf(menuTools.find,sizeof(menuTools.find),"a");
        menuTools.submit("text.preview",menuTools.textParams());const auto previewRequest=menuTools.request;menuTools.changedText();
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",previewRequest},{"action","text.preview"},{"ok",true},{"result",Json::object()}});
        if(menuTools.pending || !menuTools.planId.empty())throw std::runtime_error("Late text plan accepted after an edit");
        menuTools.submit("text.preview",menuTools.textParams());
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.preview"},{"ok",true},{"result",{{"plan_id","bounded"},{"value","猫\rb"},{"preview","猫\nb"},{"kind","replace"},{"count",1},{"matches",Json::array({Json::array({0,1})})}}}});
        if(menuTools.textMatches!=std::vector<MenuControls::TextRange>{{0,1}})throw std::runtime_error("Text match range was not accepted");
        if(menuTools.planId!="bounded" || menuTools.resultValue!="猫\nb")throw std::runtime_error("Text plan preview was not usable");
        menuTools.changedText();if(!menuTools.textMatches.empty() || !menuTools.planId.empty())throw std::runtime_error("Text edit retained stale highlights or apply plan");
        std::snprintf(menuTools.draft,sizeof(menuTools.draft),"猫a");menuTools.submit("text.preview",menuTools.textParams());
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.preview"},{"ok",true},{"result",{{"matches",Json::array({Json::array({1,3})})}}}});
        if(!menuTools.planId.empty() || !menuTools.textMatches.empty() || menuTools.error.empty())throw std::runtime_error("Broken UTF-8 match accepted");
        menuTools.changedText();menuTools.textTab=0;
        numberFrame(ImGuiKey_None,false);
        if(pieReady || holdRows[0].right || capsRows[0].right || quickRows[0].right || holdActionAt(POINT{LONG(pieCenter.x),LONG(pieCenter.y)})!=-1)
            throw std::runtime_error("Tool editor retained radial command hits");
        const auto count=testedActions.size();finishHold({(r.left+r.right)/2,(r.top+r.bottom)/2});
        if(testedActions.size()!=count)throw std::runtime_error("Opening split submitted a write");
        const auto editorWindow=window;
        const auto editorEpoch=menuEpoch;
        if(!MenuToolsPanel::canReturnFocus(window,window) ||
           MenuToolsPanel::canReturnFocus(window,GetDesktopWindow()) || MenuToolsPanel::canReturnFocus(window,nullptr))
            throw std::runtime_error("Continuation focus can leave the bound Photoshop workspace");
        accept({{"type","operation"},{"action","layers.focus"},{"busy",true}});
        numberFrame(ImGuiKey_None,false);
        Json opening={{"type","menu.tools.opened"},{"epoch",menuEpoch-1},{"mode","typeset"}};
        accept(opening);
        if(retainTypesetOnCompletion || !busyFeedback)throw std::runtime_error("Stale tool open changed the busy owner");
        opening["epoch"]=menuEpoch;accept(opening);
        numberFrame(ImGuiKey_None,false);
        if(!retainTypesetOnCompletion || !taskBusy || !busyFeedback)
            throw std::runtime_error("Fresh editor unlocked a running layer focus");
        accept({{"type","operation"},{"busy",false}});
        completionStarted=GetTickCount64()-600;
        if(SendMessageW(window,WM_APP+24,0,0))
            throw std::runtime_error("Previous layer focus closed the new typeset window");
        numberFrame(ImGuiKey_None,false);
        if(busyFeedback || !menuTools.active || !menuTools.ready || menuTools.mode!="typeset" ||
           window!=editorWindow || menuEpoch!=editorEpoch)
            throw std::runtime_error("Idle fresh editor is covered by the previous busy ring");
        POINT glyph{12,12};
        if(!ClientToScreen(window,&glyph))throw std::runtime_error("Missing draft window");
        menuTools.draftContextAreas={ImRect(float(glyph.x-1),float(glyph.y-1),float(glyph.x+2),float(glyph.y+2))};
        const auto beforeContextClick=testedActions.size();
        procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(12,12));
        procedure(window,WM_RBUTTONUP,0,MAKELPARAM(12,12));
        if(testedActions.size()!=beforeContextClick || !menuTools.active || !IsWindowVisible(window))
            throw std::runtime_error("Right-click on editable draft dismissed the standalone editor");
        menuTools.draftContextAreas.clear();
        std::cout<<"Fresh typeset open passed: stale open rejected, active focus guarded, previous busy ring cleared in current HWND/epoch\n";
        for(bool nativeWrite:{true,false}){
            menuTools.reset();menuTools.active=menuTools.ready=true;menuTools.mode="typeset";
            menuTools.submit("text.apply",Json::object());
            const int applyRequest=menuTools.request;
            accept({{"type","operation"},{"action","text.split"},{"busy",true}});
            numberFrame(ImGuiKey_None,false);
            Json result={{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",applyRequest+(nativeWrite?0:1000)},
                {"action","text.apply"},{"ok",true},{"result",{{"continue_editing",true}}}};
            result["epoch"]=menuEpoch-1;accept(result);
            if(retainTypesetOnCompletion)throw std::runtime_error("Stale split result retained a different editor");
            result["epoch"]=menuEpoch;accept(result);
            if(!retainTypesetOnCompletion || !taskBusy || menuTools.pendingAction!=(nativeWrite?"text.read":"text.apply"))
                throw std::runtime_error("Split handoff changed native request ownership or unlocked an active write");
            accept({{"type","notice"},{"scope","operation"},{"ok",true},{"message","split finished"}});
            accept({{"type","operation"},{"busy",false}});
            completionStarted=GetTickCount64()-600;
            if(SendMessageW(window,WM_APP+24,0,0))throw std::runtime_error("Desktop would close the continuing editor");
            numberFrame(ImGuiKey_None,false);
            if(busyFeedback || !menuTools.active || window!=editorWindow || menuEpoch!=editorEpoch || !IsWindowVisible(window))
                throw std::runtime_error("Split feedback replaced the continuing editor or its epoch");
            if(nativeWrite){
                accept({{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.read"},
                    {"ok",true},{"result",{{"text","first group"},{"name","first group"},{"revision","child-revision"}}}});
                if(menuTools.revision!="child-revision" || std::string(menuTools.draft)!="first group")
                    throw std::runtime_error("First split text layer did not load in the same window");
            }
        }
        std::cout<<"Split continuation passed: current HWND/epoch, matched first-child read, independent RPC, stale result, foreground guard and 450ms desktop completion query\n";
        menuTools.reset();menuTools.active=menuTools.ready=true;menuTools.mode="typeset";
        menuTools.submit("text.proof",Json::object());
        accept(Json{{"type","operation"},{"busy",true},{"action","text.proof"}});
        if(!showingTextProof() || busyFeedback || !taskBusy || canExecute())
            throw std::runtime_error("Text proof replaced the editing window or released task protection");
        accept(Json{{"type","operation"},{"busy",false}});
        accept(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.proof"},{"ok",false},{"error","test"}});
        if(showingTextProof() || busyFeedback || !menuTools.active)
            throw std::runtime_error("Text proof completion did not retain the editor");
        std::strcpy(menuTools.draft,"abcde");menuTools.scopeSupported=true;
        menuTools.selectionStart=1;menuTools.selectionEnd=3;menuTools.setFont("SelectedFace");
        const auto styled=menuTools.styleChanges();
        if(styled.at("range")!=Json({1,3}))throw std::runtime_error("Font change lost its selected range");
        menuTools.selectionStart=menuTools.selectionEnd=4;menuTools.cursorPos=4;
        procedure(window,WM_SHOWWINDOW,FALSE,0);procedure(window,WM_SHOWWINDOW,TRUE,0);
        if(!menuTools.active || menuTools.mode!="typeset" || std::string(menuTools.draft)!="abcde" || menuTools.styleChanges()!=styled)
            throw std::runtime_error("Selection or visibility changed the applied draft");
        std::strcpy(menuTools.draft,"Zabcde");menuTools.changedText();
        if(menuTools.styleChanges().at("range")!=Json({2,4}))throw std::runtime_error("A draft insertion moved a style off its original characters");
        menuTools.receive(Json{{"type","menu.tools.opened"},{"epoch",menuEpoch},{"mode","typeset"}});
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.read"},{"ok",true},
            {"result",{{"text","before"},{"name","source"},{"revision","r"},{"canvas_edit_available",true}}}});
        if(!menuTools.draftInCanvas() || !menuTools.pending || menuTools.canWriteText())
            throw std::runtime_error("Background pending did not leave a local editor with writes blocked");
        std::strcpy(menuTools.draft,"edited");menuTools.changedText();
        menuTools.selectionStart=1;menuTools.selectionEnd=4;menuTools.cursorPos=4;
        const int canvasRequest=menuTools.request;
        const int draftGeneration=menuTools.draftGeneration;
        for(int i=0;i<100;++i){
            menuTools.canvasPicking=menuTools.canvasPanning=menuTools.canvasZoomDragging=true;
            menuTools.dragging=menuTools.canvasRotating=menuTools.pickFromLayout=true;
            menuTools.resizeHandle=3;menuTools.windowResize=1;
            frameDirty=false;
            procedure(window,i%2?WM_CANCELMODE:WM_ACTIVATEAPP,FALSE,0);
            if(!frameDirty || menuTools.canvasPicking || menuTools.canvasPanning || menuTools.canvasZoomDragging ||
               menuTools.dragging || menuTools.canvasRotating || menuTools.pickFromLayout ||
               menuTools.resizeHandle || menuTools.windowResize || menuTools.request!=canvasRequest ||
               !menuTools.pending || std::string(menuTools.draft)!="edited" || menuTools.draftGeneration!=draftGeneration ||
               menuTools.selectionStart!=1 || menuTools.selectionEnd!=4 || menuTools.cursorPos!=4)
                throw std::runtime_error("Interrupted text gesture persisted or damaged the draft");
        }
        std::cout<<"100 text gesture interruptions preserved draft, selection and request\n";
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",canvasRequest},
            {"action","text.canvas"},{"ok",false},{"canvas_state","limited"},{"error","Background unavailable"}});
        if(!menuTools.draftInCanvas() || menuTools.canvasState!=MenuToolsPanel::CanvasState::limited ||
            menuTools.selectionStart!=1 || menuTools.selectionEnd!=4 || menuTools.cursorPos!=4 ||
            std::string(menuTools.draft)!="edited" || menuTools.draftGeneration!=draftGeneration)
            throw std::runtime_error("Background failure replaced the open draft or selection");
        menuTools.requestCanvas();
        if(menuTools.request!=canvasRequest+1 || menuTools.pendingAction!="text.canvas")
            throw std::runtime_error("Retry did not use a new background-only request");
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",canvasRequest},
            {"action","text.canvas"},{"ok",false},{"canvas_state","stale"}});
        if(!menuTools.pending || menuTools.canvasState!=MenuToolsPanel::CanvasState::waiting)
            throw std::runtime_error("Old background response completed the retry");
        menuTools.planId="current-plan";
        const std::string mapping="482f10338ea04965b7ba3e3f69940748";
        const auto mappingName="Local\\151500px-menu-canvas-"+mapping;
        const auto pixels=CreateFileMappingA(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,4,mappingName.c_str());
        if(!pixels)throw std::runtime_error("Could not create the background self-test mapping");
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},
            {"action","text.canvas"},{"ok",true},{"result",{{"revision","r"},{"mapping",mapping},{"width",1},{"height",1}}}});
        CloseHandle(pixels);
        if(menuTools.canvasState!=MenuToolsPanel::CanvasState::ready || menuTools.planId!="current-plan" ||
            menuTools.draftGeneration!=draftGeneration || std::string(menuTools.draft)!="edited")
            throw std::runtime_error("Same-revision background invalidated a newer local draft or plan");
        menuTools.receive(Json{{"type","menu.tools.opened"},{"epoch",menuEpoch},{"mode","typeset"}});
        if(!menuTools.pending || menuTools.pendingAction!="text.read" || menuTools.thumbnail || !menuTools.revision.empty())
            throw std::runtime_error("Reopening typeset retained the previous canvas");
        menuTools.reset();menuTools.active=menuTools.ready=true;menuTools.mode="search";
        menuTools.changeSearch(1);
        if(menuTools.searchDue(1.17) || !menuTools.searchDue(1.19))throw std::runtime_error("Search debounce failed");
        menuTools.searchDirty=false;menuTools.submit("layers.search",Json::object());
        menuTools.changeSearch(2);
        if(menuTools.searchDue(3))throw std::runtime_error("Search overlapped a pending read");
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","layers.search"},{"ok",true},{"result",{{"items",Json::array()}}}});
        if(menuTools.pending || !menuTools.results.is_null() || !menuTools.searchDue(3))throw std::runtime_error("Stale search became selectable or latest query lost");
        menuTools.results=Json{{"search_id","current"},{"items",Json::array()}};
        menuTools.previewPending=true;menuTools.previewQuery="current";menuTools.previewHovered=menuTools.previewTarget=0;menuTools.previewRequest=1;
        const Json tile={{"available",true},{"width",2},{"height",1},{"pixels",Json({255,0,0,255,0,255,0,128})}};
        accept(Json{{"type","operation"},{"busy",true},{"action","layer.thumbnail"}});
        accept(Json{{"type","operation"},{"busy",false}});
        accept(Json{{"type","menu.tools.preview.result"},{"epoch",menuEpoch-1},{"request",1},{"ok",true},{"result",tile}});
        if(!menuTools.previewPending || menuTools.thumbnail || !busyFeedback)throw std::runtime_error("Stale image changed preview protection");
        accept(Json{{"type","menu.tools.preview.result"},{"epoch",menuEpoch},{"request",1},{"ok",true},{"result",tile}});
        if(menuTools.previewPending || !menuTools.thumbnail || !menuTools.previewVisible || menuTools.thumbnailSize.x!=2 || busyFeedback || taskBusy)
            throw std::runtime_error("Completed image did not create a visible texture and release preview-only feedback");
        menuTools.previewPending=true;menuTools.previewRequest=2;
        accept(Json{{"type","operation"},{"busy",true},{"action","layer.thumbnail"}});
        accept(Json{{"type","menu.tools.preview.result"},{"epoch",menuEpoch},{"request",2},{"ok",false},{"error","unknown"}});
        if(!taskBusy || !busyFeedback)throw std::runtime_error("Unknown preview released busy protection");
        accept(Json{{"type","operation"},{"busy",false}});busyFeedback=false;
        menuTools.changeSearch(4);
        if(menuTools.thumbnail || menuTools.previewTarget!=-1)throw std::runtime_error("Old search retained its image");
        if(menuTools.loadPreview(Json{{"available",true},{"width",129},{"height",1},{"pixels",Json::array()}}))throw std::runtime_error("Unbounded thumbnail accepted");
        menuTools.reset();testedActions.resize(before);layerSearchReady=textSplitReady=false;
    }
    {
        // DimensionMath & standalone DimensionPanel V2 self-test:
        // Perspective Box (default), Perspective Cylinder (Ø/R/H), Multi-Rig, Unique Group Names & UID
        DimensionMath::DocumentModel model;
        const std::string fullUid=model.groupUid;
        model.existingGroupNames={"尺寸标注 · 透视盒 ["+fullUid+"]","尺寸标注 · 多物体 ["+fullUid+"]"};
        model.refreshAutoGroupName();
        if(model.groupName!="尺寸标注 · 透视盒 ["+fullUid+"] #2" || model.groupUid.size()<24)
            throw std::runtime_error("Dimension unique group name or UID generation failed");
        model.activeRig().resetForDocument(1200,900,DimensionMath::Projection::OrthoAxes);
        model.activeRig().refLength[0]=200.0;
        const double xLen=model.activeRig().measure(model.activeRig().origin,model.activeRig().axisEnd[0],0,2);
        if(std::abs(xLen-200.0)>1e-3)throw std::runtime_error("Dimension ortho X measurement mismatch");
        const auto triad=DimensionMath::generateTriadDimensions(model.activeRig(),model.nextId,40.0);
        if(triad.size()!=3)throw std::runtime_error("Dimension triad did not produce 3 items");
        model.items=triad;
        const auto geom=DimensionMath::computeGeometry(model.activeRig(),model.items[0],model.style);
        if(geom.strokeSegments.size()<3 || geom.fillPolygons.size()!=2 || geom.displayText.empty())
            throw std::runtime_error("Dimension geometry missing segments, arrowheads or text");
        // Verify arrowheads lie flat on the 3D parallel face (base edge parallel to face extension direction)
        const auto arrowBase=(geom.fillPolygons[0][1]-geom.fillPolygons[0][2]).normalized();
        const auto extDir0=(geom.q1-model.items[0].p1).normalized();
        if(std::abs(arrowBase.cross(extDir0))>1e-3)
            throw std::runtime_error("Dimension arrowhead base is not aligned to the 3D parallel face");
        // Verify FaceAligned 3D text affine matrix (positive determinant, sheared along XY plane)
        const double det=geom.textMatrix[0]*geom.textMatrix[3]-geom.textMatrix[1]*geom.textMatrix[2];
        if(det<0.35 || (std::abs(geom.textMatrix[1])<0.05 && std::abs(geom.textMatrix[2])<0.05))
            throw std::runtime_error("FaceAligned 3D text affine matrix invalid");
        // Verify dashed face-angle adjustment snaps to Z vertical face (XZ plane) and supports custom free angle
        DimensionMath::Item faceTest=model.items[0];
        const auto midFace=(faceTest.p1+faceTest.p2)*0.5;
        DimensionMath::adjustItemFaceFromPointer(model.activeRig(),faceTest,midFace+DimensionMath::Vec2{0,-80},false);
        if(faceTest.customExt || faceTest.extAxis!=2)
            throw std::runtime_error("Dashed face guide did not snap to XZ vertical face");
        DimensionMath::adjustItemFaceFromPointer(model.activeRig(),faceTest,midFace+DimensionMath::Vec2{45,-65},true);
        if(!faceTest.customExt)
            throw std::runtime_error("Dashed face guide free-angle mode did not set customExt");

        {
            DimensionMath::Item fine;
            fine.p1={10.,15.};fine.p2={110.,15.};fine.rigId=0;fine.offset=-7.5;
            const auto& ir=model.activeRig();
            DimensionMath::dragFaceHandle(ir,fine,{0.,-100.},{1.,0.},false,false);
            if(!fine.customExt || fine.customExtDir.x<.0099 || std::abs(fine.offset-7.5)>1e-8)
                throw std::runtime_error("Free diamond drag snapped or changed short offset");
            DimensionMath::dragFaceHandle(ir,fine,{0.,-100.},{1.,0.},true,false);
            if(fine.customExt || std::abs(fine.offset+7.5)>1e-8)
                throw std::runtime_error("Explicit perpendicular snap lost side or length");
            DimensionMath::dragFaceHandle(ir,fine,{0.,-100.},{1.,0.},true,true);
            if(!fine.customExt || std::abs(fine.customExtDir.x-.001)>1e-8)
                throw std::runtime_error("Alt precision drag was not continuous");
            const auto oldAngle=DimensionMath::directionDegrees(fine.customExtDir);
            DimensionMath::rotateDirectDimension(fine,-.01);
            if(std::abs(DimensionMath::directionDegrees(fine.p2-fine.p1)+.01)>1e-8 ||
               std::abs((fine.p2-fine.p1).length()-100.)>1e-8 ||
               std::abs(DimensionMath::directionDegrees(fine.customExtDir)-oldAngle+.01)>1e-8)
                throw std::runtime_error("Dimension rotation lost precision or length");
            const auto oldP2=faceTest.p2;
            DimensionMath::rotateDirectDimension(faceTest,17.);
            if((faceTest.p2-oldP2).length()>1e-8)throw std::runtime_error("Bound axis rotated during 2D edit");
        }

        // Perspective box projective cross-ratio verification:
        auto project3d=[](double x,double y,double z)->DimensionMath::Vec2{
            const double cx=x*0.85-y*0.52, cy=x*0.30+y*0.42-z*0.88, cz=600.0+x*0.43+y*0.74+z*0.47;
            const double f=900.0/cz;
            return {600.0+cx*f,500.0+cy*f};
        };
        DimensionMath::Rig persp;
        persp.id=1;
        persp.projection=DimensionMath::Projection::PerspectiveBox;
        persp.origin=project3d(0,0,0);
        persp.axisEnd[0]=project3d(100,0,0);
        persp.axisEnd[1]=project3d(0,80,0);
        persp.axisEnd[2]=project3d(0,0,60);
        persp.corner[0]=project3d(100,80,0);
        persp.corner[1]=project3d(100,0,60);
        persp.corner[2]=project3d(0,80,60);
        persp.refLength={100.0,80.0,60.0};
        const double halfX=persp.measure(project3d(0,0,0),project3d(50,0,0),0,2);
        const double farHalfX=persp.measure(project3d(50,0,0),project3d(100,0,0),0,2);
        if(std::abs(halfX-50.0)>0.5 || std::abs(farHalfX-50.0)>0.5)
            throw std::runtime_error("Perspective cross-ratio measurement accuracy failed");
        // Whole-rig move, uniform scale, and interior body hit-test verification:
        const auto origCenter=persp.center();
        if(!persp.hitBody(origCenter) || persp.hitBody({origCenter.x+2000.0,origCenter.y+2000.0}))
            throw std::runtime_error("Perspective rig hitBody failed");
        DimensionMath::Rig movedPersp=persp;
        movedPersp.translate({45.0,-30.0});
        if(std::abs(movedPersp.center().x-(origCenter.x+45.0))>1e-3 ||
           std::abs(movedPersp.center().y-(origCenter.y-30.0))>1e-3)
            throw std::runtime_error("Rig translate failed");
        DimensionMath::Rig scaledPersp=persp;
        const double origEdge=(persp.axisEnd[0]-persp.origin).length();
        scaledPersp.scaleAround(origCenter,1.5);
        if(std::abs((scaledPersp.axisEnd[0]-scaledPersp.origin).length()-origEdge*1.5)>1e-2 ||
           std::abs(scaledPersp.center().x-origCenter.x)>1e-2)
            throw std::runtime_error("Rig uniform scaleAround failed");

        // Perspective Cylinder + Multi-Rig verification:
        auto& cylRig=model.addRig(DimensionMath::Projection::Cylinder,1200,900);
        cylRig.refLength={80.0,80.0,160.0};
        model.refreshAutoGroupName();
        if(model.groupName!="尺寸标注 · 多物体 ["+fullUid+"] #2")
            throw std::runtime_error("Multi-rig auto group name deduplication failed");
        const auto cylItems=DimensionMath::generateTriadDimensions(cylRig,model.nextId,40.0);
        if(cylItems.size()!=2 || cylItems[0].measureKind!=int(DimensionMath::MeasureKind::Diameter))
            throw std::runtime_error("Cylinder one-click Ø+H generation failed");
        const auto cylDiamGeom=DimensionMath::computeGeometry(cylRig,cylItems[0],model.style);
        const auto cylHeightGeom=DimensionMath::computeGeometry(cylRig,cylItems[1],model.style);
        if(std::abs(cylDiamGeom.measuredValue-80.0)>0.5 || cylDiamGeom.displayText.find("Ø ")!=0 ||
           std::abs(cylHeightGeom.measuredValue-160.0)>0.5)
            throw std::runtime_error("Cylinder Ø or H measurement failed");
        // Local top diameter on tapered cylinder should still compensate to 80.0 mm
        const auto topLR=cylRig.cylLeftRight(1.0);
        const double topDiam=cylRig.measure(topLR[0],topLR[1],0,2);
        if(std::abs(topDiam-80.0)>0.5)
            throw std::runtime_error("Cylinder perspective-compensated top diameter failed");
        for(const auto& ci:cylItems)model.items.push_back(ci);

        // Schema v2 multi-rig JSON round-trip & commit payload verification (including extended styles!)
        model.style.arrow=DimensionMath::ArrowStyle::Diamond;
        model.style.lineStyle=DimensionMath::LineStyle::DashDot;
        model.style.textBadge=DimensionMath::TextBadge::Accent;
        model.style.textBold=true;
        const auto styledGeom=DimensionMath::computeGeometry(model.activeRig(),model.items[0],model.style);
        if(!styledGeom.hasBadge || styledGeom.badgePolygon.size()!=4 || styledGeom.fillPolygons.size()!=2)
            throw std::runtime_error("Extended Diamond + Accent badge geometry failed");
        const Json saved=model.toJson();
        DimensionMath::DocumentModel restored;
        if(!restored.fromJson(saved) || restored.rigs.size()!=2 || restored.items.size()!=5 ||
           restored.style.arrow!=DimensionMath::ArrowStyle::Diamond ||
           restored.style.lineStyle!=DimensionMath::LineStyle::DashDot ||
           restored.style.textBadge!=DimensionMath::TextBadge::Accent || !restored.style.textBold ||
           !restored.style.placeInSizeGroup || !restored.style.autoLockGroup ||
           restored.groupUid!=model.groupUid || restored.groupName!=model.groupName)
            throw std::runtime_error("Dimension v2 multi-rig JSON round-trip failed");
        const Json payload=restored.toCommitPayload(72.0,false);
        if(!payload.contains("rendered") || payload["rendered"].size()!=5 ||
           payload["rendered"][0].value("line_style",std::string())!="dashdot" ||
           !payload["rendered"][0].contains("badge_polygon") ||
           payload.value("parent_group_name",std::string())!="SIZE" ||
           !payload.value("lock_group",false) ||
           !payload.contains("group_uid") || !payload.contains("source"))
            throw std::runtime_error("Dimension v2 commit payload incomplete");
        // Reset style back to default CAD solid arrow before UI passes
        model.style.arrow=DimensionMath::ArrowStyle::SolidArrow;
        model.style.lineStyle=DimensionMath::LineStyle::Solid;
        model.style.textBadge=DimensionMath::TextBadge::None;
        model.style.textBold=false;

        // Render standaloneDimension panel in ImGui across Direct Mode (0 rigs), PerspectiveBox, Cylinder, and OrthoAxes
        const size_t beforeDim=testedActions.size();
        menuTools.reset();
        menuTools.receive(Json{{"type","menu.tools.opened"},{"epoch",menuEpoch},{"mode","dimension"}});
        if(!menuTools.standaloneDimension || menuTools.pendingAction!="dimension.read")
            throw std::runtime_error("Dimension open did not trigger dimension.read");
        // Verify V2.2 fresh open defaults to Direct 2D Mode (0 rigs) while exposing discovered existing groups & local presets
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},
            {"action","dimension.read"},{"ok",true},{"result",{
                {"revision","s:dim:1"},{"document",{1200,900,72}},{"canvas_available",true},
                {"canvas_reference_available",true},{"existing_group_id",0},
                {"existing_group_names",{"尺寸标注 · 多物体 #01"}},
                {"existing_groups",Json::array({{{"id",42},{"name","尺寸标注 · 多物体 #01"},{"source",saved}}})},
                {"saved_rigs",Json::array({{{"id","preset01"},{"name","机位A"},{"rig",cylRig.toJson()}}})}
            }}});
        if(!menuTools.dimensionModel.rigs.empty() || menuTools.dimensionToolMode!=1 || menuTools.dimensionEditingGroupId!=0)
            throw std::runtime_error("Fresh dimension session should start in 0-rig Direct Mode");
        // Direct 2D mode bare-number actual-distance formatting & scale calibration verification:
        DimensionMath::Item directItem{1,0,{100,200},{383.4645,200},3,3,-40.0,0,false,{0,-1},"185"};
        menuTools.dimensionModel.items.push_back(directItem);
        const auto bareGeom=DimensionMath::computeGeometry(menuTools.dimensionModel.rigForItem(directItem),directItem,menuTools.dimensionModel.style);
        if(bareGeom.displayText!="185 mm")
            throw std::runtime_error("Bare numeric actual-distance input did not auto-append unit: "+bareGeom.displayText);
        {
            auto check=menuTools.dimensionModel;
            check.style.uppercaseUnits=true;
            check.setDirectScale(DimensionMath::Unit::cm,1,10.);
            auto& measure=check.items[0];
            measure.customLabel="Width 20cm × 3 mm model 7mini";
            const auto label=[&](){return DimensionMath::computeGeometry(check.directRig,measure,check.style).displayText;};
            if(label()!="Width 20CM × 3 MM model 7mini" || measure.customLabel!="Width 20cm × 3 mm model 7mini")
                throw std::runtime_error("Unit display changed the draft or unrelated words");
            measure.customLabel="20";measure.measureKind=2;
            if(label()!="R 20 CM")throw std::runtime_error("Bare radius lost uppercase unit");
            measure.customLabel.clear();
            DimensionMath::EllipseGuide ellipse{{300,300},{80,60},43};
            ellipse.measure(measure,1,1.2,true);
            const auto saved=check.toJson();
            DimensionMath::DocumentModel loaded;
            if(label()!="Ø 20.0 CM" || saved.at("direct_unit")!="cm" || !loaded.fromJson(saved) ||
               !loaded.style.uppercaseUnits || loaded.toCommitPayload(72.,false).at("rendered")[0].at("text")!=label())
                throw std::runtime_error("Dimension preview, units or commit diverged");
            const auto guide=DimensionMath::EllipseGuide::fromItem(loaded.items[0]);
            if((guide.radius-ellipse.radius).length()>.01 || std::abs(guide.depth-ellipse.depth)>.01 ||
               (guide.point(loaded.items[0].ellipseAngle)-measure.p2).length()>.01)
                throw std::runtime_error("Ellipse guide changed on reopening an oblique measurement");
            check.style.uppercaseUnits=false;
            if(label()!="Ø 20.0 cm")throw std::runtime_error("Case toggle changed measurement");
            menuTools.dimensionTextClickPending=true;
            menuTools.dimensionDragPending=true;menuTools.dimensionDragKind=2;
            menuTools.dimensionCorner=1;menuTools.dimensionEllipse.drag=3;
            menuTools.canvasPanning=true;menuTools.panBefore={10.f,12.f};menuTools.canvasPan={51.f,72.f};
            procedure(window,WM_ACTIVATEAPP,FALSE,0);
            if(menuTools.dimensionDragKind || menuTools.dimensionDragPending || menuTools.dimensionCorner!=-1 ||
               menuTools.dimensionEllipse.drag!=-1 ||
               !menuTools.dimensionWaitRelease || menuTools.canvasPanning || menuTools.dimensionTextClickPending ||
               menuTools.canvasPan.x!=10.f || menuTools.canvasPan.y!=12.f || !menuTools.standaloneDimension ||
               menuTools.dimensionModel.items.size()!=1 || !menuTools.dimensionUndo.empty())
                throw std::runtime_error("Dimension focus loss leaked a gesture or changed the draft");
            menuTools.canvasPan={};
            IdleQueueGuard idle;
            for(int n=0;n<8;++n)if(idle.burst(120))throw std::runtime_error("Early idle pacing");
            if(!idle.burst(121) || idle.burst(153))throw std::runtime_error("Idle wake guard burst");
            idle.reset();
            if(idle.burst(153))throw std::runtime_error("Idle pacing leaked into active frame");
            auto group=menuTools.dimensionModel;
            auto& style=group.style;
            style.arrow=DimensionMath::ArrowStyle::OpenArrow;
            style.axisColorCoding=true;style.axisInks[3]={10,20,30};
            style.fontPS="ArialMT";
            style.textInk=DimensionMath::Ink{4,5,6};
            style.arrowInk=DimensionMath::Ink{7,8,9};
            style.textBadge=DimensionMath::TextBadge::Light;
            style.badgeInk=DimensionMath::Ink{20,30,40};
            style.borderInk=DimensionMath::Ink{50,60,70};
            auto frame=group.perspectiveFrame();
            const auto initial=frame.corners;
            frame.corners[0].x+=frame.size.x*.12;
            frame.corners[2].y+=frame.size.y*.16;
            if(!frame.enabled || !frame.solve() || !group.acceptsPerspective(frame))
                throw std::runtime_error("Dimension perspective rejected a valid quad");
            for(int k=0;k<4;++k){
                DimensionMath::Vec2 p;
                if((frame.map(initial[k])-frame.corners[k]).length()>1e-6 ||
                   !frame.inverse(frame.corners[k],p) || (p-initial[k]).length()>1e-6)
                    throw std::runtime_error("Dimension perspective inverse hit test mismatch");
            }
            group.perspective=frame;
            DimensionMath::DocumentModel savedGroup;
            if(!savedGroup.fromJson(group.toJson()) || !savedGroup.perspective.enabled)
                throw std::runtime_error("Cannot reopen dimension perspective");
            const Json row=savedGroup.toCommitPayload()["rendered"][0];
            if(row.at("font_ps")!="ArialMT" || row.at("text")!=bareGeom.displayText ||
               row.at("color")!=Json::array({10,20,30}) || row.at("arrow_color")!=Json::array({7,8,9}) ||
               row.at("text_color")!=Json::array({4,5,6}) || row.at("badge_fill")!=Json::array({20,30,40}) ||
               row.at("badge_stroke")!=Json::array({50,60,70}) || row.at("arrow_segments").empty() ||
               row.at("text_matrix")==Json::array({1,0,0,1}))
                throw std::runtime_error("Dimension transformed appearance or measurement changed");
            std::swap(frame.corners[0],frame.corners[1]);
            if(frame.solve())throw std::runtime_error("Crossed dimension perspective accepted");
            const auto before=menuTools.dimensionModel.style.fontSize;
            menuTools.dimensionLastFrame=menuTools.dimensionModel;
            menuTools.dimensionModel.style.fontSize=before+3;
            menuTools.dimensionPanelChanged();
            menuTools.dimensionUndoRedo(false);
            if(menuTools.dimensionModel.style.fontSize!=before)throw std::runtime_error("Dimension style undo");
            menuTools.dimensionUndoRedo(true);
            if(menuTools.dimensionModel.style.fontSize!=before+3)throw std::runtime_error("Dimension style redo");
            menuTools.dimensionUndoRedo(false);
        }
        {
            using namespace DimensionMath;
            DocumentModel model;
            model.rigs.clear();
            auto& style=model.style;
            style.canvasSize={500,400};
            model.items.push_back({1,0,{200,200},{340,200},3,3,-40.,0,false,{0,-1},"185"});
            auto& line=model.items.front();
            auto layout=[&](double length){
                line.p2=line.p1+Vec2{length,0.};
                return computeGeometry(model.rigForItem(line),line,style);
            };
            auto g=layout(140.);
            if (g.arrowsOutside || (g.textPos-(g.q1+g.q2)*.5).length()>.01)
                throw std::runtime_error("Long dimension lost center");
            g=layout(110.);
            if (!g.arrowsOutside || g.placement!=LabelLayout::OutsideArrows ||
                g.fillPolygons.size()!=2 || g.fillPolygons[0][1].x>=g.q1.x || g.fillPolygons[1][1].x<=g.q2.x ||
                (g.textPos-(g.q1+g.q2)*.5).length()>.01)
                throw std::runtime_error("Dimension arrow flip");
            g=layout(60.);
            if (g.placement!=LabelLayout::End || g.textPos.x<=g.q2.x || g.arrowsOutside)
                throw std::runtime_error("Dimension end text");
            line.p1.x=410.;
            g=layout(12.);
            if (g.placement!=LabelLayout::Leader || !g.arrowsOutside || g.textPos.x>=g.q1.x ||
                g.arrowStart!=g.extraLineStart+4 || g.textPos.y==g.q1.y)
                throw std::runtime_error("Short dimension leader near right edge");
            const auto measured=g.measuredValue;
            style.labelFit={LabelLayout::End,LabelSide::Right};
            line.labelFit=LabelFit{LabelLayout::Leader,LabelSide::Left};
            g=layout(-12.);
            if (g.textPos.x>=g.q2.x || std::abs(measured-g.measuredValue)>.001)
                throw std::runtime_error("Reversed dimension end or value");
            line.labelFit->side=LabelSide::Right;
            g=layout(-12.);
            if (g.textPos.x<=g.q1.x || g.displayText!="185 mm")
                throw std::runtime_error("Manual right leader");
            style.arrow=ArrowStyle::OpenDot;
            style.arrowInk=Ink{20,30,40};
            g=layout(20.);
            const auto payload=model.toCommitPayload();
            const auto& row=payload.at("rendered").at(0);
            if (row.at("stroke_segments").size()!=g.arrowStart || row.at("arrow_segments").size()!=24 ||
                std::abs(row.at("text_pos")[0].get<double>()-g.textPos.x)>.01)
                throw std::runtime_error("Dimension leader export lost geometry");
            DocumentModel restored;
            auto saved=model.toJson();
            if (!restored.fromJson(saved) || restored.style.labelFit.layout!=LabelLayout::End ||
                !restored.items.front().labelFit || restored.items.front().labelFit->layout!=LabelLayout::Leader ||
                restored.items.front().labelFit->side!=LabelSide::Right)
                throw std::runtime_error("Dimension layout round trip");
            saved["items"][0]["label_fit"]=Json::array({3,99});
            if (restored.fromJson(saved)) throw std::runtime_error("Invalid dimension side accepted");
            saved["items"][0].erase("label_fit");
            saved["style"].erase("label_fit");
            if (!restored.fromJson(saved) || restored.style.labelFit.layout!=LabelLayout::Classic ||
                restored.items.front().labelFit)
                throw std::runtime_error("Legacy dimension layout changed");
        }
        {
            menuTools.dimensionCheckpoint();
            menuTools.dimensionModel.items.front().labelFit=DimensionMath::LabelFit{
                DimensionMath::LabelLayout::Leader,DimensionMath::LabelSide::Left};
            menuTools.dimensionUndoRedo(false);
            if(menuTools.dimensionModel.items.front().labelFit)throw std::runtime_error("Dimension placement undo");
            menuTools.dimensionUndoRedo(true);
            if(!menuTools.dimensionModel.items.front().labelFit ||
               menuTools.dimensionModel.items.front().labelFit->side!=DimensionMath::LabelSide::Left)
                throw std::runtime_error("Dimension placement redo");
            menuTools.dimensionUndoRedo(false);
        }
        if(!menuTools.dimensionCalibrateFromItem(0,185.0))
            throw std::runtime_error("dimensionCalibrateFromItem failed");
        const auto calibGeom=DimensionMath::computeGeometry(menuTools.dimensionModel.rigForItem(menuTools.dimensionModel.items[0]),menuTools.dimensionModel.items[0],menuTools.dimensionModel.style);
        if(std::abs(calibGeom.measuredValue-185.0)>0.5)
            throw std::runtime_error("Calibrated Direct 2D measurement mismatch after setting actual distance");
        // Reset direct scale back to 72 DPI for existing round-trip checks
        menuTools.dimensionModel.setDirectScale(DimensionMath::Unit::mm,1,DimensionMath::DocumentModel::defaultPxPerUnit(DimensionMath::Unit::mm,72.0));
        const auto directGeom=DimensionMath::computeGeometry(menuTools.dimensionModel.rigForItem(menuTools.dimensionModel.items[0]),menuTools.dimensionModel.items[0],menuTools.dimensionModel.style);
        if(std::abs(directGeom.measuredValue-100.0)>0.5)
            throw std::runtime_error("Direct 2D mode DPI measurement mismatch");
        DimensionMath::DocumentModel directRestored;
        if(!directRestored.fromJson(menuTools.dimensionModel.toJson()) || !directRestored.rigs.empty() || directRestored.items.size()!=1)
            throw std::runtime_error("Direct 2D mode empty-rigs JSON round-trip failed");
        // Complete pending initial text.canvas, then switch into editing existing group #42 -> must request exclude_group_id=42
        menuTools.pending=false;menuTools.pendingAction.clear();
        menuTools.dimensionSwitchTargetGroup(42);
        if(menuTools.dimensionEditingGroupId!=42 || menuTools.dimensionModel.rigs.size()!=2 || menuTools.dimensionModel.items.size()!=5)
            throw std::runtime_error("Switching to existing dimension group did not load its model");
        if(!menuTools.pending || menuTools.pendingAction!="text.canvas")
            throw std::runtime_error("Switching target group did not trigger reference canvas refresh");
        menuTools.pending=false;menuTools.pendingAction.clear();

        RECT beforeRect{};GetWindowRect(window,&beforeRect);
        SetWindowPos(window,nullptr,0,0,LONG(1040*scale),LONG(680*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();
        for(int pass=0;pass<4;++pass){
            if(pass==0){
                menuTools.dimensionSwitchTargetGroup(0);
                menuTools.pending=false;menuTools.pendingAction.clear();
            }else{
                if(pass==1){
                    menuTools.dimensionSwitchTargetGroup(42);
                    menuTools.pending=false;menuTools.pendingAction.clear();
                }
                menuTools.dimensionModel.activeRig().projection=
                    pass==1?DimensionMath::Projection::PerspectiveBox:
                    pass==2?DimensionMath::Projection::Cylinder:DimensionMath::Projection::OrthoAxes;
            }
            ImGui::NewFrame();
            const auto vp=ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(vp->Pos);ImGui::SetNextWindowSize(vp->Size);
            ImGui::Begin("##dim-self-test",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground);
            if(pass==0){
                const auto id=ImGui::GetID("##dim-test-drag");
                ImGui::SetActiveID(id,ImGui::GetCurrentWindow());
                const auto before=menuTools.dimensionModel.style.strokeWidth;
                const auto steps=menuTools.dimensionUndo.size();
                for(int k=0;k<5;++k){
                    menuTools.dimensionLastFrame=menuTools.dimensionModel;
                    menuTools.dimensionModel.style.strokeWidth+=.25;
                    menuTools.dimensionPanelChanged();
                }
                ImGui::ClearActiveID();
                if(menuTools.dimensionUndo.size()!=steps+1 || !menuTools.needsIdleTick())
                    throw std::runtime_error("Dimension style drag must create one step and wake autosave");
                menuTools.dimensionUndoRedo(false);
                if(menuTools.dimensionModel.style.strokeWidth!=before)
                    throw std::runtime_error("Dimension drag undo lost the original width");
            }
            menuTools.dimensionInspector=pass%3;
            menuTools.dimensionPerspectiveMode=pass==2;
            if(pass==2)menuTools.dimensionModel.perspective=menuTools.dimensionModel.perspectiveFrame();
            menuTools.draw(scale,{vp->Pos.x+vp->Size.x*.5f,vp->Pos.y+vp->Size.y*.5f},true,true,IM_COL32(42,42,42,255));
            ImGui::End();
            ImGui::Render();finishPlatformFrame();
        }
        // Right-click inside standaloneDimension must NOT dismiss the window (even when holdMode is active)
        const bool prevHoldDim=holdMode;
        holdMode=true;
        SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
        const size_t beforeDimRight=testedActions.size();
        procedure(window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(80,80));
        procedure(window,WM_RBUTTONUP,0,MAKELPARAM(80,80));
        if(testedActions.size()!=beforeDimRight || !menuTools.active || !menuTools.standaloneDimension)
            throw std::runtime_error("Right-click unexpectedly dismissed standaloneDimension");
        holdMode=prevHoldDim;
        // Deleting a rig via dimensionDeleteRig(keepItems=true) preserves bound annotations with frozen labels,
        // and dimensionDeleteRig(keepItems=false) removes the rig cleanly down to Direct Mode!
        if(!menuTools.dimensionModel.rigs.empty()){
            const int firstRigId=menuTools.dimensionModel.rigs.front().id;
            const size_t beforeItems=menuTools.dimensionModel.items.size();
            menuTools.dimensionDeleteRig(firstRigId,true);
            if(menuTools.dimensionModel.findRig(firstRigId) || menuTools.dimensionModel.items.size()!=beforeItems)
                throw std::runtime_error("dimensionDeleteRig(keepItems=true) failed to preserve items");
        }
        while(!menuTools.dimensionModel.rigs.empty()){
            menuTools.dimensionDeleteRig(menuTools.dimensionModel.rigs.front().id,false);
        }
        if(menuTools.dimensionModel.hasRigs() || menuTools.dimensionToolMode!=1)
            throw std::runtime_error("Deleting last rig did not return cleanly to Direct Mode");
        if(!menuTools.dimensionModel.addRigFromPreset(cylRig.toJson(),"机位A") || menuTools.dimensionModel.rigs.size()!=1)
            throw std::runtime_error("Adding rig from local preset failed");
        // Verify real-time part draft auto-save flush & auto-restore on reopen (without touching PSD)
        menuTools.dimensionEditingGroupId=0;
        const size_t beforeDraftFlush=testedActions.size();
        menuTools.dimensionModel.activeRig().translate({33.0,-17.0});
        menuTools.dimensionMarkChanged();
        menuTools.dimensionFlushAutoSave(true);
        if(testedActions.size()<=beforeDraftFlush || testedActions.back()!="menu.tools.preferences" || menuTools.dimensionAutoSaveDirty)
            throw std::runtime_error("dimensionFlushAutoSave did not dispatch non-blocking preferences save");
        const Json autosavedDraft=menuTools.dimensionSavedDrafts.at("new");
        menuTools.pending=true;menuTools.pendingAction="dimension.read";
        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},
            {"action","dimension.read"},{"ok",true},{"result",{
                {"revision","s:dim:2"},{"document",{1200,900,72}},{"canvas_available",true},
                {"canvas_reference_available",true},{"existing_group_id",0},
                {"existing_group_names",Json::array()},{"existing_groups",Json::array()},
                {"saved_rigs",Json::array()},
                {"saved_drafts",Json{{"new",autosavedDraft}}}
            }}});
        if(!menuTools.dimensionDraftRestored || menuTools.dimensionModel.rigs.size()!=1)
            throw std::runtime_error("dimensionReceiveRead did not auto-restore saved part draft");
        menuTools.dimensionDiscardDraft();
        if(menuTools.dimensionDraftRestored || menuTools.dimensionModel.hasRigs())
            throw std::runtime_error("dimensionDiscardDraft did not clear restored part draft");
        SetWindowPos(window,nullptr,0,0,beforeRect.right-beforeRect.left,beforeRect.bottom-beforeRect.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        ImGui_ImplWin32_NewFrame();
        menuTools.reset();testedActions.resize(beforeDim);
        std::cout<<"Dimension V2.2 math (0-rig direct mode + group switcher + local presets + perspective/cylinder) and UI layout self-test passed\n";
    }
    {
        // Menu context sync state & one-click retry UI self-test
        const size_t beforeSync=testedActions.size();
        setHoldMode(true);panelKind=2;allowed=capable=true;layerAware=true;layerKind=0;layerMask=0;quickMask=0;
        taskBusy=busyFeedback=false;taskRecovery.clear();
        accept(Json{{"type","menu.context.state"},{"epoch",menuEpoch},{"phase","failed"},{"message","图层状态读取超时"},{"retryable",true}});
        if(menuSyncPhase!="failed" || !menuSyncRetryable)
            throw std::runtime_error("menu.context.state did not record failed retryable status");
        numberFrame(ImGuiKey_None,false);
        if(IsRectEmpty(&menuSyncRetryBounds))
            throw std::runtime_error("Retry button did not render when layer context sync failed");
        numberFrame(ImGuiKey_R,true);numberFrame(ImGuiKey_R,false);
        if(testedActions.size()<=beforeSync || testedActions.back()!="menu.context.retry")
            throw std::runtime_error("R shortcut did not dispatch menu.context.retry");
        if(menuSyncPhase!="reading" || menuSyncRetryable)
            throw std::runtime_error("menu.context.retry did not transition sync state back to reading");
        // Stale epoch event must be ignored
        accept(Json{{"type","menu.context.state"},{"epoch",menuEpoch-1},{"phase","failed"},{"message","old"},{"retryable",true}});
        if(menuSyncPhase!="reading")
            throw std::runtime_error("Stale menu.context.state epoch overwrote current sync state");
        resetMenu();testedActions.resize(beforeSync);
        std::cout<<"Menu context sync state and retry recovery self-test passed\n";
    }
    {
        ArrangementPanel panel;
        const Json a={{"id",1},{"x",100},{"y",125},{"width",42},{"height",21},{"opacity",100},{"rgb",nullptr}};
        const Json b={{"id",2},{"x",300},{"y",200},{"width",60},{"height",40},{"opacity",20},{"rgb",nullptr}};
        panel.receive("arrange.read",Json{{"revision","test:1"},{"layers",Json::array({a,b})}});
        panel.useSpine=true;panel.morph=true;
        const Json params=panel.params();
        if(params.at("mode")!="blend" || params.at("path").at(2)!=Json::array({300,200}))
            throw std::runtime_error("Blend source lost endpoint");
        panel.receive("arrange.read",Json{{"revision","test:2"},{"layers",Json::array({a,b})},{"saved",params},{"vector_sources",true}});
        if(panel.params()!=params || !panel.morph || !panel.vectorSources)throw std::runtime_error("Reopening arrangement lost its source");
        {
            ArrangementPanel fitted;
            auto preview=Json::parse(R"([[[[0,0,0,0],[1,0,1,0],[1,1,0.5,1],[0,1,0,0.5]]]])");
            Json read={{"revision","fit"},{"layers",Json::array({a,b})},{"vector_sources",true},{"fit_preview",preview},{"smart_output",true}};
            fitted.receive("arrange.read",read);
            if(!fitted.fitting() || fitted.smartObject || !fitted.params().value("include_sources",false))
                throw std::runtime_error("New shape selection did not fit into a group");
            fitted.smartObject=true;read["saved"]=fitted.params();
            fitted.receive("arrange.read",read);
            fitted.sent=fitted.params();fitted.dirty=false;
            fitted.receive("arrange.plan",Json{{"revision","fit"},{"items",Json::array({Json{{"source",1},{"fraction",.5}}})}});
            if(!fitted.accepted.value("smart_object",false) || fitted.copyContours.at(0).at(0).at(2).x!=.5f ||
                fitted.sourceContours.size()!=2)throw std::runtime_error("Fitted outline or output lost on reopen");
            const auto square=Json::parse(R"([[0,0,0,0,0,0,0],[250000,1,0,1,0,1,0],[500000,1,1,1,1,1,1],[750000,0,1,0,1,0,1]])");
            read["fit_guides"]=Json::array({Json::array({Json::array({square,square})})});
            fitted.receive("arrange.read",read);
            auto& editor=fitted.pins;
            if(!editor.suggest() || editor.links.size()!=4 ||
                editor.update({{0,0,0,0},{0,0,250000,750000},{0,0,750000,250000}}))
                throw std::runtime_error("Invalid cyclic pin matching");
            ContourPins::Plot plot;const auto& side=editor.guides.at(0).at(0).at(0);
            plot.add(side);plot.fit({150,150},200,200);
            if(plot.pick(side,{50,150},1,false,false)!=875000 || plot.pick(side,{54,54},1,false,false)!=0 ||
                plot.pick(side,{150,150},1,false,false)!=-1)
                throw std::runtime_error("Pin picking or snap failed");
            if(!editor.update({{0,0,0,0},{0,0,500000,500000},{0,0,875000,812500}}))
                throw std::runtime_error("Manual correspondence rejected");
            const auto middle=editor.shape(0,0,.5);
            if(!std::any_of(middle.begin(),middle.end(),[](ImVec2 v){return std::abs(v.x)<1e-6f && std::abs(v.y-.625f)<1e-6f;}))
                throw std::runtime_error("Pinned intermediate missing");
            read["saved"]=fitted.params();
            fitted.receive("arrange.read",read);
            if(fitted.params()!=read["saved"] || fitted.pins.links.size()!=3 || !fitted.pins.rotate)
                throw std::runtime_error("Pair settings lost on reopen");
        }
        panel.dirty=false;panel.sent=params;
        panel.receive("arrange.plan",Json{{"revision","test:1"},{"items",Json::array({a})}});
        if(!panel.items.empty())throw std::runtime_error("Old plan crossed target boundary");
        panel.receive("arrange.plan",Json{{"revision","test:2"},{"items",Json::array({a})}});
        if(panel.items.size()!=1 || panel.accepted!=params)throw std::runtime_error("Live arrangement preview missing");
        panel.insertPoint();panel.insertPoint();
        const Json curve=panel.params();
        if(curve.at("path").size()!=5)throw std::runtime_error("Spine insert failed");
        panel.receive("arrange.read",Json{{"revision","curve"},{"layers",Json::array({a,b})},{"saved",curve},{"vector_sources",true}});
        if(panel.params()!=curve)throw std::runtime_error("Lost spine points on reopen");
        {
            ArrangementPanel edit;
            Json read={{"revision","edit"},{"layers",Json::array({a,b})},{"modifier",true}};
            edit.receive("arrange.read",read);edit.useSpine=true;
            edit.moveControl(1,{130,70},true);
            const auto paired=edit.controls.at(1)[0];
            edit.moveControl(1,{155,40},false);
            if(edit.controls[1][0].x!=paired.x || edit.controls[1][0].y!=paired.y)
                throw std::runtime_error("Split tangents should move independently");
            edit.insertPoint();
            read["saved"]=edit.params();read["edit_group_id"]=23;
            edit.receive("arrange.read",read);
            if(!edit.ownsSources() || edit.params()!=read["saved"] || edit.controls.size()!=3)
                throw std::runtime_error("Cubic array modifier did not round-trip");
            auto middle=a;middle["id"]=124;
            read["layers"]=Json::array({a,middle,b});
            read["relays"]=Json::array({Json{{"id",124},{"changed",true}}});
            read["keys"]=Json::array({124});
            edit.receive("arrange.read",read);
            if(!edit.pathMode() || edit.params()!=read["saved"] || edit.keyLayers.size()!=1)
                throw std::runtime_error("Key shape changed the saved spine");
            edit.removePoint(0);
            if(!edit.curved())throw std::runtime_error("Lost handles on anchor removal");
        }
        for(int n=0;n<68;++n)panel.insertPoint();
        if(panel.params().at("path").size()!=64)throw std::runtime_error("Invalid spine budget");
        panel.useStep(Json{{"step",{200,75}},{"scale",150},{"scale_y",80},{"opacity",-10},{"hue",0}});
        if(!panel.addCopy() || panel.count!=2 || panel.params().at("mode")!="repeat" ||
            panel.params().contains("path") || panel.params().contains("morph"))throw std::runtime_error("Invalid repeat preview");
        panel.rotation=5;panel.remember();
        const auto repeat=panel.params();
        panel.receive("arrange.read",Json{{"revision","repeat"},{"layers",Json::array({a,b})},{"saved",repeat}});
        if(panel.params()!=repeat)throw std::runtime_error("Lost independent scale");
        panel.receive("arrange.read",Json{{"revision","single"},{"layers",Json::array({a})}});
        panel.useStep(ArrangementPanel::lastStep());
        if(panel.kind || panel.count!=1 || panel.rotation!=5 || panel.heightScale!=80 ||
            panel.step[0]!=200 || panel.step[1]!=75 || panel.params().contains("revision"))
            throw std::runtime_error("Reused invalid step information");
        panel.count=128;
        if(panel.addCopy())throw std::runtime_error("Repeat exceeded budget");
        panel.sent=panel.params();panel.dirty=true;
        panel.receive("arrange.plan",Json{{"revision","single"},{"items",Json::array({a})}});
        if(!panel.accepted.empty() || panel.items.size()!=1)throw std::runtime_error("Pending preview authorized a write");
        ArrangementPanel::lastStep()=Json();
        std::cout<<"Arrangement parameters, reopen, preview ownership and stale plan passed\n";
    }
    std::cout<<"Blank right-click client cancellation passed: canvas/layers/home/general, late Caps release, dirty draft, sampler pair and busy protection\n";
    std::cout<<"Dear ImGui self-test passed: original radial/focus/input/cancel matrix; shape local draft, types, single release, stale cursor, pinned commit; production SHOWWINDOW content and 100 hidden frames"<<std::endl;
}
