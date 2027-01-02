#pragma once

// Canvas-backed interactive workspace for Array Duplicate & Blend (ArrangementPanel).
// Included by ToolsPanelHost.h after the shared editor declaration.

inline void MenuToolsPanel::drawArrangeCanvas(float scale,ImU32 pasteboard,bool available){
    if(arrangement.revision.empty())return;
    const auto p=ImGui::GetCursorScreenPos(),extent=ImGui::GetContentRegionAvail();
    if(extent.x<=1 || extent.y<=1)return;
    const ImVec2 end={p.x+extent.x,p.y+extent.y};
    const ImVec2 viewportCenter={p.x+extent.x*.5f,p.y+extent.y*.5f};
    const bool hasDoc=arrangement.documentSize[0]>0.f && arrangement.documentSize[1]>0.f;
    float bx0=0,by0=0,bx1=1000,by1=800;
    arrangement.contentBounds(bx0,by0,bx1,by1);
    const ImVec2 document=hasDoc?ImVec2{arrangement.documentSize[0],arrangement.documentSize[1]}:
        ImVec2{std::max(100.f,bx1-bx0+80.f),std::max(100.f,by1-by0+80.f)};
    const ImVec2 docOrigin=hasDoc?ImVec2{0.f,0.f}:ImVec2{bx0-40.f,by0-40.f};
    const float baseFit=std::min(extent.x/std::max(1.f,document.x),extent.y/std::max(1.f,document.y));
    lastBaseFit=baseFit;
    const float minZoom=minCanvasZoom(baseFit),maxZoom=maxCanvasZoom(baseFit);

    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##arrange-canvas",extent);
    const auto& io=ImGui::GetIO();
    const bool over=ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows|ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMouseHoveringRect(p,end);
    const bool navIdle=available && !composingText() && !io.KeyCtrl && !io.KeySuper &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && (!ImGui::IsAnyItemActive() || canvasPanning);
    const bool spacePan=navIdle && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_Space);
    const bool focusKey=navIdle && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F,false);

    if(focusKey || arrangement.focusRequested){
        arrangement.focusRequested=false;
        const float cw=std::max(20.f,bx1-bx0),ch=std::max(20.f,by1-by0);
        if(baseFit>0.f){
            const float targetFit=std::min(extent.x/cw,extent.y/ch)*.78f;
            canvasZoom=std::clamp(targetFit/baseFit,minZoom,maxZoom);
            const float nextFit=baseFit*canvasZoom;
            const ImVec2 contentMid={(bx0+bx1)*.5f,(by0+by1)*.5f};
            const ImVec2 docMid={docOrigin.x+document.x*.5f,docOrigin.y+document.y*.5f};
            canvasPan={-(contentMid.x-docMid.x)*nextFit,-(contentMid.y-docMid.y)*nextFit};
            changedView();
        }
    }
    if(over && available && io.MouseWheel){
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,ImGui::GetCurrentWindow()->ID);
        const float zoom=std::clamp(canvasZoom*std::pow(1.2f,io.MouseWheel),minZoom,maxZoom);
        const float shift=1.f-zoom/canvasZoom;
        canvasPan.x+=(io.MousePos.x-viewportCenter.x-canvasPan.x)*shift;
        canvasPan.y+=(io.MousePos.y-viewportCenter.y-canvasPan.y)*shift;
        canvasZoom=zoom;changedView();
    }
    if(over && available && (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
       (spacePan && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))){
        canvasPanning=true;panGestureStart=io.MousePos;panBefore=canvasPan;
    }
    if(!ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !(spacePan && ImGui::IsMouseDown(ImGuiMouseButton_Left)))canvasPanning=false;
    if(canvasPanning){
        canvasPan={panBefore.x+io.MousePos.x-panGestureStart.x,panBefore.y+io.MousePos.y-panGestureStart.y};
        navigationPointer=CanvasPointer::grabbing;
        canvasCursor=ImGuiMouseCursor_Hand;
    }else if(over && spacePan){
        navigationPointer=CanvasPointer::hand;
        canvasCursor=ImGuiMouseCursor_Hand;
    }

    const float fit=baseFit*canvasZoom;
    const ImVec2 top={viewportCenter.x-document.x*fit*.5f+canvasPan.x,viewportCenter.y-document.y*fit*.5f+canvasPan.y};
    const ImVec2 documentEnd={top.x+document.x*fit,top.y+document.y*fit};
    const auto toScreen=[&](float dx,float dy){return ImVec2{top.x+(dx-docOrigin.x)*fit,top.y+(dy-docOrigin.y)*fit};};
    const auto toDoc=[&](ImVec2 pt){return ImVec2{docOrigin.x+(pt.x-top.x)/std::max(1e-6f,fit),docOrigin.y+(pt.y-top.y)/std::max(1e-6f,fit)};};

    auto& draw=*ImGui::GetWindowDrawList();
    draw.PushClipRect(p,end,true);
    draw.AddRectFilled(p,end,pasteboard);
    const CanvasViewTransform upright({},0);
    const bool composite=hasDoc && backgroundMode==0 && thumbnail;
    if(hasDoc)drawCanvasBackground(draw,upright.quad(top,documentEnd),backgroundMode,composite);

    const auto accent=ImGui::GetColorU32(ImGuiCol_NavCursor);
    const auto borderInk=ImGui::GetColorU32(ImGuiCol_Border);
    const auto textInk=ImGui::GetColorU32(ImGuiCol_Text);
    const auto copyOutline=ImGui::GetColorU32(ImGuiCol_Text,.65f);
    const float sx=arrangement.sourceX(),sy=arrangement.sourceY();

    // Draw guide geometry (radial circle, grid vectors, or path spine).
    if(arrangement.kind==2){
        const ImVec2 cPt=toScreen(arrangement.center[0],arrangement.center[1]);
        const float r=std::hypot(sx-arrangement.center[0],sy-arrangement.center[1])*fit;
        if(r>2.f)draw.AddCircle(cPt,r,ImGui::GetColorU32(ImGuiCol_NavCursor,.45f),64,menuControlBorder*scale);
        draw.AddLine(cPt,toScreen(sx,sy),ImGui::GetColorU32(ImGuiCol_NavCursor,.55f),menuControlBorder*scale);
    }else if(arrangement.kind==0 || arrangement.kind==5){
        const auto& base=arrangement.kind==5?arrangement.source.back():arrangement.source.front();
        const float bx=base.at("x").get<float>(),by=base.at("y").get<float>();
        draw.AddLine(toScreen(bx,by),toScreen(bx+arrangement.step[0],by+arrangement.step[1]),
            ImGui::GetColorU32(ImGuiCol_NavCursor,.65f),1.5f*scale);
    }else if(arrangement.kind==1){
        draw.AddLine(toScreen(sx,sy),toScreen(sx+arrangement.step[0],sy),ImGui::GetColorU32(ImGuiCol_NavCursor,.55f),1.5f*scale);
        draw.AddLine(toScreen(sx,sy),toScreen(sx,sy+arrangement.step[1]),ImGui::GetColorU32(ImGuiCol_NavCursor,.55f),1.5f*scale);
    }

    // Draw planned copies and source layers.
    const auto drawItem=[&](const Json& item,bool isSource,int idx){
        const auto& rgb=item.at("rgb");
        const ImVec2 centerPt=toScreen(item.at("x").get<float>(),item.at("y").get<float>());
        const float theta=item.value("angle",0.f)*.01745329252f,cs=std::cos(theta),sn=std::sin(theta);
        const float hw=item.at("width").get<float>()*.5f*fit,hh=item.at("height").get<float>()*.5f*fit;
        const auto corner=[&](float px,float py){
            const float dx=px*hw,dy=py*hh;
            return ImVec2{centerPt.x+cs*dx-sn*dy,centerPt.y+sn*dx+cs*dy};
        };
        const auto a=corner(-1,-1),b=corner(1,-1),c=corner(1,1),d=corner(-1,1);
        const float alpha=item.at("opacity").get<float>()*.01f;
        const float fillAlpha=isSource && composite?0.f:alpha;
        const auto fillCol=rgb.is_array()?MenuControls::previewRGB(rgb[0],rgb[1],rgb[2],fillAlpha):
            ImGui::GetColorU32(ImGuiCol_ButtonHovered,.12f*fillAlpha);
        // Read layer pixels once per selection. A guide must not tint the document.
        const auto tex=arrangementImages.find(item.at(isSource?"id":"source").get<int>());
        const bool textured=fillAlpha>0 && tex!=arrangementImages.end() && tex->second;
        const auto tint=MenuControls::previewRGB(255,255,255,fillAlpha);
        const auto& outlines=isSource?arrangement.sourceContours:arrangement.copyContours;
        const size_t index=size_t(idx-1);
        if(arrangement.fitting() && index<outlines.size() && !outlines[index].empty()){
            std::vector<ImVec2> polygon;
            for(const auto& loop:outlines[index]){
                polygon.clear();
                for(const auto& v:loop)polygon.push_back(corner(v.x,v.y));
                if(polygon.size()<3)continue;
                if(outlines[index].size()==1 && polygon.size()<=160){
                    float area=0;
                    for(size_t i=0,j=polygon.size()-1;i<polygon.size();j=i++)
                        area+=polygon[j].x*polygon[i].y-polygon[i].x*polygon[j].y;
                    if(area<0)std::reverse(polygon.begin(),polygon.end());
                    if(textured){
                        draw.PushTexture((ImTextureID)(intptr_t)tex->second);
                        int start=draw.VtxBuffer.Size;
                        draw.AddConcavePolyFilled(polygon.data(),int(polygon.size()),tint);
                        for(int k=start;k<draw.VtxBuffer.Size;k++){
                            auto& vert=draw.VtxBuffer[k];
                            const float x=vert.pos.x-centerPt.x,y=vert.pos.y-centerPt.y;
                            vert.uv={std::clamp(.5f+(cs*x+sn*y)/(2*hw),0.f,1.f),std::clamp(.5f+(cs*y-sn*x)/(2*hh),0.f,1.f)};
                        }
                        draw.PopTexture();
                    }else draw.AddConcavePolyFilled(polygon.data(),int(polygon.size()),fillCol);
                }
                draw.AddPolyline(polygon.data(),int(polygon.size()),isSource?accent:copyOutline,
                    ImDrawFlags_Closed,(isSource?2.f:menuControlBorder)*scale);
            }
            return;
        }
        if(textured)draw.AddImageQuad((ImTextureID)(intptr_t)tex->second,a,b,c,d,{0,0},{1,0},{1,1},{0,1},tint);
        else draw.AddQuadFilled(a,b,c,d,fillCol);
        draw.AddQuad(a,b,c,d,isSource?accent:copyOutline,isSource?2.f*scale:menuControlBorder*scale);
        if(!isSource && hw*2>20*scale && hh*2>16*scale){
            char num[12];std::snprintf(num,sizeof(num),"%d",idx);
            const auto sz=ImGui::CalcTextSize(num);
            draw.AddText({centerPt.x-sz.x*.5f,centerPt.y-sz.y*.5f},textInk,num);
        }
    };
    if(arrangement.showCopies && arrangement.items.is_array()){
        int idx=1;
        for(const auto& item:arrangement.items){
            if(!item.value("original",false))drawItem(item,false,idx);
            ++idx;
        }
    }
    if(arrangement.source.is_array()){
        int idx=1;
        for(const auto& item:arrangement.source)drawItem(item,true,idx++);
    }
    if(arrangement.fitting() && arrangement.ownsSources() && !arrangement.relays.empty()){
        const auto& relay=arrangement.relays.at(arrangement.relayIndex);
        const auto pt=toScreen(relay.at("x").get<float>(),relay.at("y").get<float>());
        const float radius=11.f*scale;
        draw.AddCircleFilled(pt,radius,accent);
        char text[12];std::snprintf(text,sizeof(text),"%d",arrangement.relayIndex+1);
        const auto extent=ImGui::CalcTextSize(text);
        draw.AddText({pt.x-extent.x*.5f,pt.y-extent.y*.5f},IM_COL32_WHITE,text);
    }

    // Interactive canvas handles (drag directly to tune step, grid spacing, center, or path!).
    const bool interactive=available && !canvasPanning && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    const float handleR=6.f*scale;
    const float hitR=11.f*scale;
    const ImVec2 mouse=io.MousePos;
    bool handleChanged=false;

    struct Handle { int id; ImVec2 screenPos; const char* tip; };
    std::vector<Handle> handles;
    if(arrangement.kind==0 || arrangement.kind==5){
        const auto& base=arrangement.kind==5?arrangement.source.back():arrangement.source.front();
        const float bx=base.at("x").get<float>(),by=base.at("y").get<float>();
        handles.push_back({1,toScreen(bx+arrangement.step[0],by+arrangement.step[1]),"拖动调整步长 · 按住 Shift 吸附方向"});
    }else if(arrangement.kind==1){
        handles.push_back({2,toScreen(sx+arrangement.step[0],sy),"拖动调整水平列步长"});
        handles.push_back({3,toScreen(sx,sy+arrangement.step[1]),"拖动调整垂直行步长"});
    }else if(arrangement.kind==2){
        handles.push_back({4,toScreen(arrangement.center[0],arrangement.center[1]),"拖动调整环形圆心"});
    }
    if(arrangement.pathMode()){
        const auto screen=[&](ImVec2 pt){return toScreen(pt.x,pt.y);};
        const auto lineCol=ImGui::GetColorU32(ImGuiCol_NavCursor,.85f);
        for(int i=0;i<=int(arrangement.bends.size());i++){
            const auto a=screen(arrangement.node(i)),b=screen(arrangement.node(i+1));
            if(!arrangement.curved()){draw.AddLine(a,b,lineCol,1.5f*scale);continue;}
            const auto c=screen(arrangement.controls[i][0]),d=screen(arrangement.controls[i][1]);
            draw.AddBezierCubic(a,c,d,b,lineCol,1.5f*scale);
            draw.AddLine(a,c,copyOutline,scale);draw.AddLine(b,d,copyOutline,scale);
            for(int j=0;j<2;j++)handles.push_back({200+2*i+j,j?d:c,"拖动贝塞尔手柄 · Alt 单独调一侧"});
        }
        for(int i=0;i<int(arrangement.bends.size());++i)
            handles.push_back({100+i,toScreen(arrangement.bends[i].x,arrangement.bends[i].y),"拖动转折点 · 右键删除"});
        if(arrangement.kind==3)
            handles.push_back({5,toScreen(arrangement.center[0],arrangement.center[1]),"拖动路径终点"});
    }

    int hoveredHandle=0;
    if(interactive && over && !arrangement.dragHandle){
        float closest=hitR;
        for(const auto& h:handles){
            const float distance=std::hypot(mouse.x-h.screenPos.x,mouse.y-h.screenPos.y);
            if(distance<=closest){hoveredHandle=h.id;closest=distance;}
        }
        if(hoveredHandle){
            canvasCursor=ImGuiMouseCursor_ResizeAll;
            ImGui::SetMouseCursor(canvasCursor);
            for(const auto& h:handles)if(h.id==hoveredHandle)MenuControls::tip(h.tip,scale);
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                arrangement.dragHandle=hoveredHandle;
                if(hoveredHandle>=100 && hoveredHandle<200)arrangement.currentBend=hoveredHandle-100;
            }else if(hoveredHandle>=100 && hoveredHandle<200 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
                const int idx=hoveredHandle-100;
                if(idx>=0 && idx<int(arrangement.bends.size())){
                    arrangement.removePoint(idx);
                    handleChanged=true;
                }
            }
        }
    }
    if(arrangement.dragHandle){
        if(!interactive || !ImGui::IsMouseDown(ImGuiMouseButton_Left)){
            arrangement.dragHandle=0;
        }else{
            canvasCursor=ImGuiMouseCursor_ResizeAll;
            ImGui::SetMouseCursor(canvasCursor);
            const ImVec2 docPt=toDoc(mouse);
            const auto clampCoord=[](float v){return std::clamp(std::round(v*2.f)*.5f,-300000.f,300000.f);};
            if(arrangement.dragHandle==1){
                const auto& base=arrangement.kind==5?arrangement.source.back():arrangement.source.front();
                float dx=docPt.x-base.at("x").get<float>(),dy=docPt.y-base.at("y").get<float>();
                if(io.KeyShift){
                    const float ang=std::round(std::atan2(dy,dx)/(3.14159265f/4.f))*(3.14159265f/4.f);
                    const float len=std::hypot(dx,dy);
                    dx=len*std::cos(ang);dy=len*std::sin(ang);
                }
                arrangement.step[0]=clampCoord(dx);arrangement.step[1]=clampCoord(dy);
                handleChanged=true;
            }else if(arrangement.dragHandle==2){
                arrangement.step[0]=clampCoord(docPt.x-sx);handleChanged=true;
            }else if(arrangement.dragHandle==3){
                arrangement.step[1]=clampCoord(docPt.y-sy);handleChanged=true;
            }else if(arrangement.dragHandle==5){
                arrangement.moveNode(int(arrangement.bends.size())+1,{clampCoord(docPt.x),clampCoord(docPt.y)});handleChanged=true;
            }else if(arrangement.dragHandle==4){
                arrangement.center[0]=clampCoord(docPt.x);arrangement.center[1]=clampCoord(docPt.y);handleChanged=true;
            }else if(arrangement.dragHandle>=200){
                arrangement.moveControl(arrangement.dragHandle-200,{clampCoord(docPt.x),clampCoord(docPt.y)},!io.KeyAlt);
                handleChanged=true;
            }else if(arrangement.dragHandle>=100){
                const int idx=arrangement.dragHandle-100;
                if(idx>=0 && idx<int(arrangement.bends.size())){
                    arrangement.moveNode(idx+1,{clampCoord(docPt.x),clampCoord(docPt.y)});handleChanged=true;
                }
            }
        }
    }
    for(const auto& h:handles){
        const bool active=(arrangement.dragHandle==h.id || hoveredHandle==h.id ||
            (h.id>=100 && h.id-100==arrangement.currentBend));
        const float r=(active?handleR*1.25f:handleR)*(h.id>=200?.72f:1.f);
        draw.AddCircleFilled(h.screenPos,r,ImGui::GetColorU32(ImGuiCol_WindowBg));
        draw.AddCircle(h.screenPos,r,active?accent:borderInk,20,2.f*scale);
        if(h.id==4){
            draw.AddLine({h.screenPos.x-r*.55f,h.screenPos.y},{h.screenPos.x+r*.55f,h.screenPos.y},accent,1.5f*scale);
            draw.AddLine({h.screenPos.x,h.screenPos.y-r*.55f},{h.screenPos.x,h.screenPos.y+r*.55f},accent,1.5f*scale);
        }
    }
    if(handleChanged){arrangement.dirty=true;error.clear();arrangement.accepted=Json();}
    draw.PopClipRect();
}

inline void MenuToolsPanel::drawStandaloneArrange(float scale,float gap,float h,ImU32 pasteboardColor,bool available,bool hostForeground,
        bool toolbarInTitle,ImVec2 titleStart,float windowButtonsX,float titleHeight){
    if(arrangement.revision.empty()){
        if(!error.empty()){
            ImGui::TextWrapped("%s",error.c_str());
            ImGui::BeginDisabled(pending || !available);
            if(MenuControls::button("重新读取选层",scale)){
                error.clear();canvasMessage.clear();canvasState=CanvasState::idle;
                submit("arrange.read",Json::object());
            }
            ImGui::EndDisabled();
        }else ImGui::TextUnformatted("正在读取阵列选层…");
        return;
    }
    const float iconWidth=figmaDisplayIconWidth*scale;
    const float toolbarHeight=figmaDisplayWidgetHeight*scale;
    {
        MenuControls::ToolbarStyle toolbarStyle(toolbarHeight);
        if(toolbarInTitle)ImGui::SetCursorScreenPos(titleStart);
        const auto toolbarStart=ImGui::GetCursorScreenPos();
        const float fullEnd=toolbarStart.x+ImGui::GetContentRegionAvail().x;
        float firstRowEnd=toolbarStart.x;
        const auto recordFirstRow=[&]{
            if(ImGui::GetItemRectMin().y<toolbarStart.y+toolbarHeight)
                firstRowEnd=std::max(firstRowEnd,ImGui::GetItemRectMax().x);
        };
        const auto joinToolbar=[&](float width,bool divider=true){
            recordFirstRow();
            const auto previous=ImGui::GetItemRectMax();
            const bool first=ImGui::GetItemRectMin().y<toolbarStart.y+toolbarHeight;
            const float toolbarEnd=toolbarInTitle && first?windowButtonsX-titleHeight-gap:fullEnd;
            if(previous.x+gap+width>toolbarEnd)return;
            ImGui::SameLine(0,gap);
            if(divider){
                const auto at=ImGui::GetCursorScreenPos();
                const float x=at.x-gap*.5f;
                ImGui::GetWindowDrawList()->AddLine({x,at.y+menuCompactGap*scale},{x,at.y+toolbarHeight-menuCompactGap*scale},
                    ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
            }
        };
        const auto toolbarWidth=[&](const auto& labels){
            float width=0;
            for(const auto* label:labels)width+=ImGui::CalcTextSize(label).x+2*ImGui::GetStyle().FramePadding.x;
            return width;
        };
        ImGui::PushID("##arrange-toolbar");
        const char* zoomLabels[]={"缩小","放大","适合窗口"};const int zoomIcons[]={75,76,77};int zoom=-1;
        if(MenuControls::iconSegments("##arrange-zoom",zoomLabels,zoomIcons,zoom,scale,true)){
            if(zoom==2){canvasZoom=1;canvasPan={};}
            else canvasZoom=std::clamp(canvasZoom*(zoom==0?1.f/1.2f:1.2f),minCanvasZoom(lastBaseFit),maxCanvasZoom(lastBaseFit));
            changedView();
        }
        {
            const float shownZoom=lastBaseFit>0.f?(lastBaseFit*canvasZoom):canvasZoom;
            char zoomText[16];std::snprintf(zoomText,sizeof(zoomText),"%.0f%%",shownZoom*100.f);
            const float zoomPillW=ImGui::CalcTextSize("1600%").x+2*ImGui::GetStyle().FramePadding.x;
            joinToolbar(zoomPillW,false);
            if(MenuControls::button(zoomText,scale,false,toolbarHeight)){canvasZoom=1;canvasPan={};changedView();}
        }
        {
            const char* focusLabel[]={"聚焦阵列"};
            joinToolbar(toolbarWidth(focusLabel));
            MenuControls::textSegments("##arrange-focus",focusLabel,scale,[](size_t){return false;},
                [&](size_t){arrangement.focusRequested=true;},true);
        }
        {
            joinToolbar(3*iconWidth);
            const char* backgrounds[]={"文档背景","透明背景","纯色背景"};const int icons[]={78,79,13};
            if(MenuControls::iconSegments("##arrange-background",backgrounds,icons,backgroundMode,scale,true))changedView();
            if(backgroundMode==2){
                joinToolbar(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.x+editorColors.hexWidth(),false);
                if(editorColor("##arrange-canvas-color",backgroundRgb))changedView();
            }
        }
        {
            const char* reloadLabel[]={"重读选层"};
            joinToolbar(toolbarWidth(reloadLabel));
            ImGui::BeginDisabled(pending);
            if(MenuControls::button("重读选层",scale,false,toolbarHeight)){
                arrangement.revision.clear();arrangement.dirty=false;clearPreview();canvasState=CanvasState::idle;
                submit("arrange.read",Json::object());
            }
            ImGui::EndDisabled();
        }
        if(toolbarInTitle){
            recordFirstRow();
            const auto bodyStart=ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({firstRowEnd+gap,titleStart.y});
            const float dragWidth=windowButtonsX-firstRowEnd-2*gap;
            if(dragWidth>0){
                bool doubleClick=false;
                if(MenuControls::windowDragBar("",titleHeight,dragWidth,scale,doubleClick) && !maximized){
                    dragging=true;GetCursorPos(&dragPointer);
                }
                if(doubleClick)toggleMaximized();
            }
            ImGui::SetCursorScreenPos(bodyStart);
        }
        ImGui::PopID();
    }

    const auto body=ImGui::GetContentRegionAvail();
    const float inspector=std::floor(std::min(body.x*.34f,252*scale));
    const float centerWidth=std::max(1.f,body.x-inspector-gap);
    const bool editable=available && hostForeground && (!pending || pendingAction=="arrange.plan" || pendingAction=="text.canvas");

    ImGui::BeginChild("##standalone-arrange-canvas",{centerWidth,body.y},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    if(arrangement.fitting() && arrangement.pins.editing){
        if(arrangement.pins.draw(arrangement.fitPreview,scale,editable && !composingText())){
            arrangement.dirty=true;arrangement.accepted=Json();error.clear();
        }
    }else{
    if(canvasState==CanvasState::limited || canvasState==CanvasState::failed){
        ImGui::BeginDisabled(pending || !hostForeground);
        if(MenuControls::button("重试背景",scale))requestCanvas();
        ImGui::EndDisabled();
        if(!canvasMessage.empty()){ImGui::SameLine();MenuTextStyle st(MenuTextRole::Secondary);ImGui::TextWrapped("%s",canvasMessage.c_str());}
    }else if(canvasState==CanvasState::waiting){
        MenuTextStyle st(MenuTextRole::Secondary);ImGui::TextUnformatted("正在读取画布背景…");
    }
    drawArrangeCanvas(scale,pasteboardColor,editable);
    }
    ImGui::EndChild();ImGui::SameLine();

    const auto edge=ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine({edge.x-gap*.5f,edge.y},{edge.x-gap*.5f,edge.y+body.y},
        ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);

    const float footerGap=ImGui::GetStyle().ItemSpacing.y;
    const float tipLineH=menuFont(MenuTextRole::Secondary)->LegacySize;
    const float tipsBoxH=std::ceil(tipLineH*2.f+menuDenseGap*scale+6.f*scale);
    const float footerButtonH=std::max(h,ImGui::GetFrameHeight());
    const bool canReplace=arrangement.editGroupId>0 && !arrangement.smartObject;
    const bool canSaveCopy=canReplace && !arrangement.ownsSources();
    const float footerHeight=tipsBoxH+(canSaveCopy?2.f:1.f)*footerButtonH+(canSaveCopy?3.f:2.f)*footerGap+menuDenseGap*scale+4.f*scale;

    ImGui::BeginGroup();
    ImGui::BeginChild("##standalone-arrange-inspector",{inspector,std::max(h,body.y-footerHeight)},ImGuiChildFlags_None,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    const bool changed=arrangement.drawInspector(scale,pending,editable && !composingText(),error);
    if(!pending && arrangement.keyRequest.is_object()){
        auto request=std::move(arrangement.keyRequest);
        arrangement.keyRequest=Json();
        arrangement.accepted=Json();arrangement.dirty=false;error.clear();
        submit("arrange.read",request);
    }
    if(changed){arrangement.dirty=true;error.clear();arrangement.accepted=Json();}
    if(arrangement.dirty && !pending && arrangement.pins.drag<0 && ImGui::GetTime()>=arrangement.nextPlan){
        arrangement.sent=arrangement.params();arrangement.dirty=false;arrangement.nextPlan=ImGui::GetTime()+.04;
        submit("arrange.plan",Json{{"revision",arrangement.revision},{"params",arrangement.sent}});
    }
    ImGui::EndChild();

    const auto sepAt=ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(sepAt,{sepAt.x+inspector,sepAt.y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    ImGui::Dummy({0.f,menuDenseGap*scale});

    {
        MenuTextStyle st(MenuTextRole::Secondary);
        if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
        else if(arrangement.dirty || (pending && pendingAction=="arrange.plan"))ImGui::TextUnformatted("正在更新阵列预览…");
        else if(pending && pendingAction=="arrange.apply")ImGui::TextUnformatted("正在写入 Photoshop…");
        else ImGui::TextWrapped("共 %d 个副本%s · 拖动手柄直调",
            int(arrangement.items.is_array()?arrangement.items.size():0),
            arrangement.byCount()?" · Ctrl+D +1":"");
    }

    const bool readyToApply=!pending && !arrangement.pins.incomplete() && !arrangement.dirty && arrangement.items.is_array() && !arrangement.items.empty() &&
        error.empty() && arrangement.accepted==arrangement.params();
    const char* disabledReason=pending?"正在处理中":arrangement.pins.incomplete()?"请完成或取消当前配对":arrangement.dirty?"正在同步最新预览":
        !error.empty()?error.c_str():"请先确认有效阵列参数";
    if(canReplace){
        if(MenuControls::primaryButton("更新当前阵列组",inspector,readyToApply,disabledReason)){
            auto p=arrangement.accepted;p["replace_group"]=true;
            submit("arrange.apply",Json{{"revision",arrangement.revision},{"params",std::move(p)}});
        }
        ImGui::BeginDisabled(!readyToApply);
        if(canSaveCopy && MenuControls::button("另存为新组",scale))
            submit("arrange.apply",Json{{"revision",arrangement.revision},{"params",arrangement.accepted}});
        ImGui::EndDisabled();
    }else{
        const char* label=arrangement.smartObject?"生成智能对象":arrangement.kind==4?"生成混合组":"生成阵列组";
        if(MenuControls::primaryButton(label,inspector,readyToApply,disabledReason))
            submit("arrange.apply",Json{{"revision",arrangement.revision},{"params",arrangement.accepted}});
    }
    ImGui::EndGroup();
}
