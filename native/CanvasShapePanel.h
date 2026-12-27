#pragma once

// Local tool options only. Never share a shape.paint draft or its live preview.
struct CanvasShapePanel {
    int tool=-1,channel=0,dash=0;
    LPARAM epoch=0;
    POINT anchor{};
    RECT bounds{};
    enum class Dock { compact, offer, editor };
    Dock dock=Dock::compact;
    RECT compactFrame{},editorFrame{},timelineBounds{};
    bool outsideRail=false;
    bool exitArmed=false,loaded=false;
    POINT hoverAt{};
    ULONGLONG hoverSince=0;
    static constexpr ULONGLONG hoverCommitMs=220;
    ULONGLONG started=0;
    std::string error;
    bool enabled[2]={true,false};
    ShapeColorEditor paints;
    Json& color(){return paints.current().at("rgb");}
    Json value(int index) const {
        if(!enabled[index])return Json();
        Json paint=paints.draft.at(index?"stroke":"fill");
        if(paint.at("kind")=="solid")return paint.at("rgb");
        paint.erase("width");paint["enabled"]=true;
        return paint;
    }
    bool valid() const {
        for(int i=0;i<2;++i){
            const auto& p=paints.draft.at(i?"stroke":"fill");
            if(enabled[i] && p.at("kind")=="pattern" && p.value("name","").empty())return false;
        }
        return enabled[0] || enabled[1];
    }
    double width=1;
    PerceptualPickerState picker;
    char hex[9]{};
    bool active() const {return tool>=0;}
    void syncHex(){
        if(paints.current().at("kind")=="solid")std::snprintf(hex,sizeof(hex),"%s",shapeHex(color()).c_str());
    }
    bool begin(POINT point){
        if(active() || !shapeStyleReady || !shapeToolsEnabled() || !holdMode || !pieReady ||
           pieAnimating || holdFinished || stabilityInspection || menuToolsVisible() || globalSettings.visible)return false;
        for(int i=0;i<int(shapeToolRows.size());++i){
            if(!shapeToolHit(i,point))continue;
            *this={};
            tool=i;epoch=menuEpoch;anchor=point;
            started=GetTickCount64();
            if(!selfTest)send("canvas.shape.read",Json{{"tool",shapeToolActions[i]}});
            pinned=true;renderedHit=pendingHit=-1;pieReady=false;
            hoverTip.reset();tipVisual.reset();
            publishCapsMenuKeys(false);
            return true;
        }
        return false;
    }
    void receive(const Json& event){
        if(!active() || loaded || !error.empty() || epoch!=menuEpoch || holdFinished || !holdMode ||
           epoch!=event.value("epoch",LPARAM(-1)) || event.value("tool","")!=shapeToolActions[tool])return;
        if(!event.contains("style")){
            error="未能读取形状设置，请按 Esc 重试";
            return;
        }
        const auto& options=event.at("style");
        width=options.at("width").get<double>();
        dash=options.at("dash")=="dashed"?1:0;
        for(int i=0;i<2;i++){
            const auto* key=i?"stroke":"fill";
            const auto& value=options.at(key);
            enabled[i]=!value.is_null();
            if(value.is_object()){
                paints.draft[key]=value;
                if(value.at("kind")=="gradient"){
                    paints.methodExplicit[i]=true;
                    paints.lastStops[i]=value.at("stops");
                }
            }else paints.draft[key]={{"kind","solid"},{"enabled",true},
                {"rgb",enabled[i]?value:Json::array({0,0,0})}};
        }
        channel=enabled[1] && (!enabled[0] || shapeToolActions[tool]==std::string_view("tool.line"))?1:0;
        paints.original=paints.draft;
        paints.channel=channel;paints.gradientEditor=true;paints.patterns=canvasPatterns;
        for(const auto& name:paints.patterns)if(name.is_string())requireText(name.get<std::string>());
        syncHex();
        loaded=true;
    }
    Json payload() const {
        return {{"fill",value(0)},{"stroke",value(1)},
            {"width",width},{"dash",dash?"dashed":"solid"}};
    }
    bool current() const {
        return active() && epoch==menuEpoch && holdMode && !holdFinished && shapeStyleReady && panelKind==1 && !inputFocused;
    }
    bool gradient() const {
        return loaded && enabled[channel] && paints.draft.at(channel?"stroke":"fill").at("kind")=="gradient";
    }
    bool wantsEditor(POINT cursor,bool blocked){
        const bool inside=PtInRect(&timelineBounds,cursor);
        if(!inside)outsideRail=true;
        return outsideRail && inside && !blocked;
    }
    // Move the existing menu before the next ImGui frame. Only the visible
    // rail owns input until the pointer enters it, leaving the canvas free.
    void positionDock(){
        if(!current() || !loaded || !IsWindowVisible(window) || !shapeToolsEnabled())return;
        POINT cursor{};
        if(!GetCursorPos(&cursor) || PointerSeam::transient(cursor))return;
        const auto owner=GetWindow(window,GW_OWNER),fg=GetForegroundWindow();
        if(!owner || (fg!=owner && fg!=window))return;
        RECT frame{};
        Dock next=dock;
        if(!gradient()){
            if(dock==Dock::compact)return;
            frame=compactFrame;
            const auto work=gradientWorkArea(editorFrame);
            const auto w=frame.right-frame.left,h=frame.bottom-frame.top;
            const auto x=std::clamp(cursor.x-w/2,work.left,std::max(work.left,work.right-w));
            const auto y=std::clamp(cursor.y-h/2,work.top,std::max(work.top,work.bottom-h));
            frame={x,y,x+w,y+h};anchor=cursor;next=Dock::compact;
        }else if(dock==Dock::compact){
            if(!GetWindowRect(window,&compactFrame))return;
            const auto dpi=UINT(std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(owner)));
            editorFrame=gradientOfferFrame(owner,dpi);
            frame=GradientPanel::dockTimeline(editorFrame,dpi,true);
            timelineBounds={};
            outsideRail=!PtInRect(&frame,cursor);
            next=Dock::offer;
        }else if(dock==Dock::offer && !IsRectEmpty(&timelineBounds) && wantsEditor(cursor,
            WindowFromPoint(cursor)!=window || ((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000)!=0)){
            frame=editorFrame;next=Dock::editor;
        }else return;
        publishExit(false);
        if(!SetWindowPos(window,nullptr,frame.left,frame.top,frame.right-frame.left,frame.bottom-frame.top,
                         SWP_NOACTIVATE|SWP_NOZORDER)){
            holdFinished=true;send("hide");return;
        }
        dock=next;bounds=frame;hoverSince=0;exitArmed=true;
    }
    void publishExit(bool ready){
        if(selfTest || !window)return;
        if(!ready){RemovePropW(window,shapeExitEpoch);return;}
        const auto lo=shapePointHandle(bounds.left,bounds.top),hi=shapePointHandle(bounds.right,bounds.bottom);
        if(GetPropW(window,shapeExitEpoch)==reinterpret_cast<HANDLE>(epoch) &&
           GetPropW(window,shapeExitMin)==lo && GetPropW(window,shapeExitMax)==hi)return;
        RemovePropW(window,shapeExitEpoch);
        if(SetPropW(window,shapeExitMin,lo) && SetPropW(window,shapeExitMax,hi))
            SetPropW(window,shapeExitEpoch,reinterpret_cast<HANDLE>(epoch));
    }
    void apply(){
        if(!current() || !loaded || !shapeToolsEnabled() || !valid())return;
        const auto action=shapeToolActions[tool];
        const auto params=payload();
        tool=-1;holdFinished=true;pieReady=false;
        send(action,params);
        setOpacity(0.f);
    }
    bool applyByEnter(){
        if(!current() || !loaded || !shapeToolsEnabled() || !valid() || paints.gradientDragging)return false;
        apply();
        return true;
    }
    // The opening right-click and a fast pass over the new panel are not
    // choices. A press in the panel arms exit immediately, even during a
    // drag. For hover alone require a settled point away from the opener.
    void observeCompact(POINT cursor,bool blocked,bool foreground,bool pressedInside,ULONGLONG now){
        if(dock!=Dock::compact || exitArmed)return;
        if(foreground && pressedInside){exitArmed=true;return;}
        const auto nearPoint=[&](POINT p){
            return std::abs(cursor.x-p.x)<=menuCompactGap*scale && std::abs(cursor.y-p.y)<=menuCompactGap*scale;
        };
        if(!foreground || blocked || !PtInRect(&bounds,cursor) || nearPoint(anchor)){
            hoverSince=0;return;
        }
        if(!hoverSince || !nearPoint(hoverAt)){hoverAt=cursor;hoverSince=now;return;}
        exitArmed=now-hoverSince>=hoverCommitMs;
    }
    void leave(POINT cursor,bool blocked,bool foreground,bool canvasPress=false){
        if(!current() || !loaded || !shapeToolsEnabled() || !foreground || IsRectEmpty(&bounds))return;
        if(PtInRect(&bounds,cursor) || blocked)return;
        if(!canvasPress && (!exitArmed || dock!=Dock::compact))return;
        apply();
    }
    int paintControls(ImVec2 at,bool inlineRow){
        ImGui::SetCursorScreenPos(at);
        const char* channels[]={"填充","描边"};
        if(MenuControls::segments("##channel",channels,channel,scale,true)){
            paints.channel=channel;paints.stop=0;syncHex();
        }
        const char* types[]={"无","纯色","渐变","图案"};
        if(inlineRow)ImGui::SameLine(0,menuPanelGap*scale);
        else ImGui::SetCursorScreenPos({at.x,at.y+(menuControlHeight+menuPanelGap)*scale});
        int kind=enabled[channel]?shapePaintIndex(paints.current().at("kind"))+1:0;
        if(MenuControls::segments("##paint",types,kind,scale,true)){
            enabled[channel]=kind!=0;
            if(kind && paints.current().at("kind")!=shapePaintKinds[kind-1])paints.mode(kind-1);
            syncHex();
        }
        return kind;
    }
    void lineControls(float right){
        const char* lines[]={"实线","虚线"};
        if(MenuControls::segments("##dash",lines,dash,scale,true))enabled[1]=true;
        ImGui::SameLine();
        if(MenuControls::number("##width",width,right-ImGui::GetCursorScreenPos().x,.1f,.1,1000,"%.1f px"))enabled[1]=true;
    }
    void gradientControls(GradientPanel& g,const ImVec2& pos,const ImVec2& size){
        const float gap=menuPanelGap*scale;
        if(g.primaryColor<0 && !g.selection[0] && !g.selection[1])g.select(1,0,false,false);
        if(!g.baseDraft.is_object())g.baseDraft=paints.draft;
        g.types();
        ImGui::SameLine(0,gap);
        const char* modes[]={"时间轴","参数"};int mode=g.showParameters?1:0;
        if(MenuControls::segments("##view",modes,mode,scale,true))g.showParameters=mode==1;
        if(g.showParameters)g.parameters();
        else{
            ImGui::SameLine(0,gap);
            auto& opts=g.paint()["options"];
            const bool rev=opts.value("reverse",false);
            MenuControls::shortcutIconStrip<4>("##shape-grad-quick",scale,[&](int i){
                if(i==0)return MenuControls::ShortcutStripItem{"##sq-rev",115,nullptr,rev?"已启用反向渐变（点击关闭）":"反向渐变方向",rev,true};
                if(i==1)return MenuControls::ShortcutStripItem{"##sq-dist",116,nullptr,g.canDistributeStops()?"等距分布色标":"等距分布（至少需要 3 个节点）",false,g.canDistributeStops()};
                if(i==2)return MenuControls::ShortcutStripItem{"##sq-fade",117,nullptr,"切换透明淡出（100% → 0%）",false,true};
                return MenuControls::ShortcutStripItem{"##sq-mid",118,nullptr,g.hasCustomMidpoint()?"重置中点为 50%":"中点均为默认 50%",false,g.hasCustomMidpoint()};
            },[&](int i){
                if(i==0){opts["reverse"]=!rev;g.paintChanged();}
                else if(i==1)g.distributeStops();
                else if(i==2)g.fadeOpacity();
                else g.resetMidpoints();
            });
            ImGui::SameLine(0,menuDenseGap*scale);
            ImGui::BeginDisabled(!g.canRemove());
            if(MenuControls::iconButton("##shape-del-stop",126,scale,true,0,false,
                g.canRemove()?"删除当前选中节点（Delete）":"至少保留一个节点"))g.remove();
            ImGui::EndDisabled();
            if(!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyMods &&
               !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) && ImGui::IsKeyPressed(ImGuiKey_Delete,false))g.remove();
            g.timeline(scale);
            g.overview();
            const ImRect area{pos,{pos.x+size.x,pos.y+size.y}};
            if(PaintHistory::drawInlineStrip(g.paint(),scale,GradientPanel::rampColor,10,2,16.f,&area,true,
                                             (menuGradientHandleSize+2*menuPanelGap)*scale)){
                g.selection={};g.primaryColor=g.anchorLane=g.anchorIndex=-1;
                g.picker.key.clear();g.paintChanged();
            }
        }
        paints.gradientDragging=g.gesture!=GradientPanel::none;
        const auto pad=MenuControls::PanelStyle::padding(scale,true);
        ImGui::SetCursorScreenPos({pos.x+pad,pos.y+size.y-pad-menuShortcutHeight*scale});
        if(MenuControls::primaryButton("应用"))apply();
        ImGui::SameLine();
        if(MenuControls::button("取消",scale,true)){holdFinished=true;send("hide");}
        ImGui::SameLine(0,2*gap);
        ImGui::TextDisabled("在画布上拖动绘制   Enter 应用   Esc 取消");
    }
    void drawDock(ImVec2 pos,ImVec2 size){
        MenuControls::PanelStyle compact(scale,true);
        const float pad=MenuControls::PanelStyle::padding(scale,true);
        const bool edit=dock==Dock::editor;
        const float leftWidth=size.x-(edit?(GradientPanel::pickerWidth+menuPanelGap)*scale:0);
        const ImVec2 body={pos.x+pad,pos.y+pad};
        bounds={LONG(pos.x),LONG(pos.y),LONG(pos.x+size.x),LONG(pos.y+size.y)};
        MenuControls::panelFrame(ImGui::GetWindowDrawList(),pos,{pos.x+leftWidth,pos.y+size.y},scale);
        ImGui::SetCursorScreenPos(body);
        ImGui::BeginChild("##tool-timeline",{leftWidth-2*pad,size.y-2*pad});
        if(paintControls(body,true)!=2){ImGui::EndChild();return;}
        if(edit){
            ImGui::SameLine(0,menuPanelGap*scale);
            lineControls(std::min(pos.x+leftWidth-pad,ImGui::GetCursorScreenPos().x+170*scale));
        }else{
            ImGui::SameLine(0,2*menuPanelGap*scale);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("移入渐变条编辑，或直接在画布上绘制");
        }
        // Embed the tool draft only. Never open a layer preview or publish
        // gradient.update while editing the next shape's defaults.
        auto& g=paints.gradients[channel];
        g.overlay=true;g.channel=channel;g.embeddedPaint=&paints.current();
        const auto method=g.paint().at("method");
        if(!edit){
            // Only the timeline expands. Keep the channel and paint buttons
            // stationary for the entire pointer press and release.
            g.timeline(scale,false);
            const auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();
            timelineBounds={LONG(lo.x),LONG(lo.y),LONG(hi.x),LONG(hi.y)};
        }else gradientControls(g,pos,{leftWidth,size.y});
        ImGui::EndChild();
        if(edit){
            const ImVec2 pickerAt={pos.x+leftWidth+menuPanelGap*scale,pos.y};
            MenuControls::panelFrame(ImGui::GetWindowDrawList(),pickerAt,{pos.x+size.x,pos.y+size.y},scale);
            ImGui::SetCursorScreenPos({pickerAt.x+pad,pickerAt.y+pad});
            const float side=GradientPanel::pickerBodyWidth*scale;
            ImGui::BeginChild("##tool-picker",{side,size.y-2*pad});
            if(g.editingOpacity())g.opacityPicker(side);
            else{
                g.colorPicker(side);
                g.colorValues();
                g.hexField(side);
            }
            ImGui::EndChild();
        }
        if(method!=g.paint().at("method"))paints.methodExplicit[channel]=true;
        if(g.dirty){g.dirty=false;paints.changed();}
        g.embeddedPaint=nullptr;
    }
    void draw(ImVec2 pos,ImVec2 size){
        if(!current()){
            if(epoch==menuEpoch && !holdFinished)send("hide");
            tool=-1;holdFinished=true;return;
        }
        MenuControls::PanelStyle style(scale);
        const float pad=MenuControls::PanelStyle::padding(scale),gap=menuPanelGap*scale,h=menuControlHeight*scale;
        if(!loaded || !shapeToolsEnabled()){
            const auto now=GetTickCount64();
            if(!loaded && error.empty() && now-started>6000)error="读取超时，请按 Esc 重试";
            if(error.empty()){
                const auto at=activity::compactCenter({float(anchor.x),float(anchor.y)},pos,size,scale);
                activity::drawCompact(ImGui::GetWindowDrawList(),at,scale,now);
                return;
            }
            const char* message=error.c_str();
            const float w=std::max(menuPanelWidth*scale,ImGui::CalcTextSize(message).x)+2*pad;
            const float x=std::clamp(float(anchor.x)-w*.5f,pos.x,std::max(pos.x,pos.x+size.x-w));
            const float y=std::clamp(float(anchor.y)-pad-h*.5f,pos.y,std::max(pos.y,pos.y+size.y-h-2*pad));
            MenuControls::panelFrame(ImGui::GetWindowDrawList(),{x,y},{x+w,y+h+2*pad},scale);
            ImGui::SetCursorScreenPos({x+pad,y+pad});
            ImGui::TextUnformatted(message);
            return;
        }
        if(paints.patterns.empty() && !canvasPatterns.empty())paints.patterns=canvasPatterns;
        const auto& io=ImGui::GetIO();
        if(!ImGui::IsAnyItemActive() && !io.WantTextInput && !io.KeyMods &&
           !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) &&
           (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false)) &&
           applyByEnter()){
            GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=0;
            publishExit(false);
            return;
        }
        if(dock!=Dock::compact){
            if(gradient())drawDock(pos,size);
            if(!gradient() || !current()){publishExit(false);return;}
        }else drawCompact(pos,size,pad,gap,h);
        POINT point{};
        if(!GetCursorPos(&point) || PointerSeam::transient(point)){hoverSince=0;publishExit(false);return;}
        const auto fg=GetForegroundWindow(),owner=GetWindow(window,GW_OWNER);
        const bool foreground=fg==window || (owner && fg==owner && IsWindowEnabled(owner));
        const bool blocked=ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) || paints.gradientDragging || ImGui::IsAnyItemActive() || ImGui::GetIO().WantTextInput ||
            (GetAsyncKeyState(VK_LBUTTON)&0x8000) || (GetAsyncKeyState(VK_RBUTTON)&0x8000);
        const auto down=ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
        const bool pressedInside=ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            PtInRect(&bounds,{LONG(down.x),LONG(down.y)});
        observeCompact(point,blocked,foreground,pressedInside,GetTickCount64());
        // A verified canvas press can start drawing without a hover delay.
        publishExit(valid() && !blocked && foreground && shapeToolsEnabled());
        leave(point,blocked,foreground);
    }
    void drawCompact(ImVec2 pos,ImVec2 size,float pad,float gap,float h){
        const float base=menuPanelWidth*scale,standard=perceptualSquareSide(base)+5*(h+gap)+2*pad;
        const float inner=base,w=inner+2*pad;
        const float x=std::clamp(float(anchor.x)-w*.5f,pos.x,std::max(pos.x,pos.x+size.x-w));
        const float y=std::clamp(float(anchor.y)-pad-h*.5f,pos.y,std::max(pos.y,pos.y+size.y-standard));
        const float height=std::min(pos.y+size.y-y,standard);
        bounds={LONG(x),LONG(y),LONG(x+w),LONG(y+height)};
        MenuControls::panelFrame(ImGui::GetWindowDrawList(),{x,y},{x+w,y+height},scale);
        ImGui::PushID("canvas-shape-options");
        const int kind=paintControls({x+pad,y+pad},false);
        const float body=y+pad+2*(h+gap);
        float row=y+height-pad-2*h-gap;
        ImGui::SetCursorScreenPos({x+pad,body});
        ImGui::PushID(channel);
        if(kind==1){
            auto& rgb=color();
            if(drawPerceptualPicker(picker,rgb,inner,channel?"tool-stroke":"tool-fill"))syncHex();
            ImGui::SetCursorScreenPos({x+pad,body+perceptualSquareSide(inner)+gap});
            const bool accepted=MenuControls::input("##hex","#RRGGBB",hex,sizeof(hex),MenuControls::Emphasis::Accent,inner);
            if(accepted || ImGui::IsItemDeactivatedAfterEdit()){
                parseShapeHex(hex,rgb);syncHex();
            }
        }else if(kind==3){
            drawPaintPatterns(paints,inner,false);
        }
        ImGui::PopID();
        ImGui::SetCursorScreenPos({x+pad,row});
        lineControls(x+pad+inner);
        ImGui::SetCursorScreenPos({x+pad,row+h+gap});
        MenuTextStyle small(MenuTextRole::Secondary);
        ImGui::TextDisabled("%s",valid()?"移出后绘制   Enter 应用   Esc 取消":"请选择填充或描边");
        ImGui::PopID();
    }
};
static CanvasShapePanel canvasShape;
