#pragma once

// Caps ring layout and rendering.
static float basicLabelSize() {return menuFont(MenuTextRole::Control)->LegacySize;}
static ImVec2 basicLabelExtent(int index) {return menuFont(MenuTextRole::Control)->CalcTextSizeA(basicLabelSize(),FLT_MAX,0,rowLabel(index));}
static float basicTextOffset() {return (figmaBasicLeftPadding+figmaBasicIconSize+figmaBasicIconGap)*scale;}
static void icon(int index,ImVec2 at,bool active=false) {
    auto* draw=ImGui::GetWindowDrawList();const ImU32 ink=tint(rowEnabled(index)?ImGuiCol_Text:ImGuiCol_TextDisabled);
    const ImU32 surface=tint(active?ImGuiCol_HeaderHovered:ImGuiCol_Button);
    const float size=figmaBasicIconSize*scale;
    if(index==2 || index==3)drawFigmaSortIcon(draw,index,at,size,ink);
    else if(index==0 && panelKind==4)drawStyledMenuIcon(draw,8,at,size,ink,surface);
    else if(index==0 && layerAware && layerKind==3)drawStyledMenuIcon(draw,7,at,size,ink,surface);
    else if(index==0)drawFigmaMenuIcon(draw,0,at,size,ink,surface);
    else drawStyledMenuIcon(draw,1,at,size,ink,surface);
}
static void layoutLabels(ImVec2 pos) {
    for (int i=0;i<labelCount;++i) {
        float x=pos.x+(i%labelColumns())*36*scale,y=pos.y+(i/labelColumns())*36*scale;
        labelRows[i]={static_cast<LONG>(x),static_cast<LONG>(y),
            static_cast<LONG>(pos.x+(i%labelColumns()+1)*36*scale),static_cast<LONG>(pos.y+(i/labelColumns()+1)*36*scale)};
    }
}
static void commitLabel(int index) {
    if (index<0 || index>=labelCount || !rowEnabled(1) || (holdMode && holdFinished)) return;
    if (holdMode) {holdFinished=true;pieReady=false;}
    send((std::string("label.")+labelColors[index].id).c_str());
}
static void drawLabels() {
    auto* draw=ImGui::GetWindowDrawList();POINT cursor{};GetCursorPos(&cursor);
    ImVec2 saved=ImGui::GetCursorScreenPos();
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav,true);
    ImGui::BeginDisabled(!rowEnabled(1) || (holdMode && (holdFinished || pieAnimating)));
    for (int i=0;i<labelCount;++i) {
        auto r=labelRows[i];ImVec2 a={static_cast<float>(r.left),static_cast<float>(r.top)},b={static_cast<float>(r.right),static_cast<float>(r.bottom)};
        ImGui::PushID(100+i);ImGui::SetCursorScreenPos(a);
        bool active=rowEnabled(1) && (holdMode?holdActionAt(cursor)==4+i:PtInRect(&r,cursor));
        if (ImGui::InvisibleButton("##label",{b.x-a.x,b.y-a.y})) commitLabel(i);
        ImU32 color=labelColors[i].color;
        if (!rowEnabled(1)) color=labelColors[i].disabled?labelColors[i].disabled:(color&0x00ffffff)|0x66000000;
        draw->AddRectFilled(a,b,color);
        if (active) draw->AddRect({a.x+scale,a.y+scale},{b.x-scale,b.y-scale},tint(ImGuiCol_CheckMark),0,0,2*scale);
        if (i==0) {
            float inset=(b.x-a.x)*.2f;
            draw->AddLine({a.x+inset,b.y-inset},{b.x-inset,a.y+inset},tint(rowEnabled(1)?ImGuiCol_Text:ImGuiCol_TextDisabled),1.5f*scale);
        }
        // Swatches are icon-only, including hover; no detached color tooltip.
        ImGui::PopID();
    }
    ImGui::EndDisabled();ImGui::PopItemFlag();ImGui::SetCursorScreenPos(saved);
}
static void colorGrid() {
    layoutLabels(ImGui::GetCursorScreenPos());drawLabels();ImGui::Dummy({float(labelColumns()*36)*scale,float(labelRowCount()*36)*scale});
}
static constexpr const char* gradientMapMenuLabel="编辑渐变映射…";
static void contextItems() {
    ImGui::TextDisabled("%s",panelTitle());ImGui::Separator();
    if (panelKind==3) {
        ImGui::TextWrapped("正在编辑输入框，请退出输入后执行操作。");
        if (ImGui::MenuItem("后台管理…")) send("control");
        if (ImGui::MenuItem("关闭菜单")) send("hide");
        return;
    }
    if (panelKind==4) {
        if (ImGui::MenuItem("新建文档",nullptr,false,canExecute())) send("document.new");
        if (ImGui::MenuItem("关闭菜单")) send("hide");
        return;
    }
    if (panelKind==1) {
        colorGrid();ImGui::Separator();
        if (ImGui::MenuItem("尺寸标注…",nullptr,false,canExecute())) {pinned=true;pieReady=false;menuTools.open("dimension");}
        if (ImGui::MenuItem("混合与阵列…",nullptr,false,canExecute())) {pinned=true;pieReady=false;menuTools.open("arrange");}
        if (ImGui::BeginMenu("图层操作")) {
            for (int i=0;i<4;++i) if (ImGui::MenuItem(rowLabel(i),nullptr,false,rowEnabled(i))) send(rowAction(i));
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("后台管理…")) send("control");
        if (ImGui::MenuItem("关闭菜单")) send("hide");
        return;
    }
    if (ImGui::MenuItem(rowLabel(0),nullptr,false,rowEnabled(0))) send(actions[0]);
    colorGrid();
    if ((rowVisible(2) || rowVisible(3)) && ImGui::BeginMenu("图层排序")) {
        for (int i=2;i<4;++i) if (ImGui::MenuItem(rowLabel(i),nullptr,false,rowEnabled(i))) send(rowAction(i));
        ImGui::EndMenu();
    }
    if (panelKind==2 && canExecute() && ImGui::MenuItem("尺寸标注…")) {pinned=true;pieReady=false;menuTools.open("dimension");}
    if (panelKind==2 && canExecute() && ImGui::MenuItem("混合与阵列…")) {pinned=true;pieReady=false;menuTools.open("arrange");}
    if (panelKind==2 && capsReady && layerAware && layerCount==1 && !layerBackground &&
        ImGui::MenuItem("编辑叠加渐变…",nullptr,false,capsEnabled(2))) send("gradient.effect.open");
    if (gradientMapMenuTarget() && ImGui::MenuItem(gradientMapMenuLabel)) send("gradient.map.open");
    ImGui::Separator();
    if (ImGui::MenuItem("后台管理…")) send("control");
    if (ImGui::MenuItem("关闭菜单")) send("hide");
}
static void drawRecentPresets() {
    const size_t count=std::min(size_t(9),shownPresets.size());
    recentRows.assign(count,{});
    if(panelKind!=4)return;
    recentPanelBounds={};
    recentTips.assign(count,"");
    auto* draw=ImGui::GetWindowDrawList();
    ImFont* dimensionFont=menuFont(MenuTextRole::PresetDimension);
    ImFont* badgeFont=menuFont(MenuTextRole::PresetTag);
    ImFont* suffixFont=menuFont(MenuTextRole::PresetUnit);
    struct CardText {std::string dimensions,unit,resolution,mode;};
    auto content=[](const RecentPreset& item) {
        CardText value;
        const auto split=item.size.rfind(' ');
        value.dimensions=item.size.substr(0,split);
        value.dimensions.erase(std::remove(value.dimensions.begin(),value.dimensions.end(),' '),value.dimensions.end());
        value.unit=split==std::string::npos?"":item.size.substr(split+1);
        std::string detail=item.detail;
        const auto gray=detail.find("grayscale");
        if(gray!=std::string::npos)detail.replace(gray,9,"灰度");
        const auto separator=detail.find(" · ");
        value.resolution=detail.substr(0,separator);
        value.mode=separator==std::string::npos?"":detail.substr(separator+4);
        return value;
    };
    auto measured=[](ImFont* font,const std::string& text) {return font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,text.c_str()).x;};
    const float padding=7*scale,textOffset=34*scale,columnGap=4*scale,panelPadding=8*scale;
    const float lineGap=3*scale,badgeHeight=badgeFont->LegacySize+2*scale;
    const float rowHeight=std::ceil(std::max(36*scale,10*scale+dimensionFont->LegacySize+lineGap+badgeHeight));
    auto naturalWidth=[&](const RecentPreset& item) {
        const auto value=content(item);
        const auto suffix=value.unit+(value.resolution.empty()?"":" @ "+value.resolution);
        const float first=measured(dimensionFont,value.dimensions)+3*scale+measured(suffixFont,suffix);
        const float second=measured(badgeFont,item.name)+6*scale+(value.mode.empty()?0:4*scale+measured(badgeFont,value.mode)+6*scale);
        return std::ceil(std::clamp(textOffset+std::max(first,second)+padding,154*scale,228*scale));
    };
    std::array<float,2> columnWidths={154*scale,154*scale};
    size_t gridCount=0;
    for(size_t i=0;i<count;++i)if(shownPresets[i].name!="剪贴板") {
        const auto column=gridCount++%2;
        columnWidths[column]=std::max(columnWidths[column],naturalWidth(shownPresets[i]));
    }
    const float width=2*panelPadding+columnWidths[0]+columnGap+columnWidths[1];
    const size_t rows=std::max(size_t(1),(gridCount+1)/2);
    const float height=2*panelPadding+rows*rowHeight+(rows-1)*columnGap;
    // No persistent heading: the first card stays level with the ring.
    const ImVec2 a={pieCenter.x+65*scale,pieCenter.y-panelPadding-rowHeight*.5f};
    const ImVec2 b={a.x+width,a.y+height};
    recentPanelBounds={LONG(a.x),LONG(a.y),LONG(b.x),LONG(b.y)};
    menuShadow::draw(draw,a,b,ImGui::GetStyle().FrameRounding,scale);
    draw->AddRectFilled(a,b,tint(ImGuiCol_WindowBg),ImGui::GetStyle().FrameRounding);
    draw->AddRect(a,b,tint(ImGuiCol_Border),ImGui::GetStyle().FrameRounding,0,scale);
    if(!gridCount) {
        ImGui::SetCursorScreenPos({a.x+panelPadding,a.y+panelPadding});
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+width-2*panelPadding);
        ImGui::TextWrapped("%s",recentMessage.c_str());ImGui::PopTextWrapPos();
    }
    POINT cursor{};GetCursorPos(&cursor);
    auto text=[&](ImFont* font,ImVec2 at,ImU32 color,std::string value,float maxWidth) {
        auto extent=[&](const std::string& s){return font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,s.c_str()).x;};
        if(extent(value)>maxWidth) {
            do {
                size_t last=value.size()-1;
                while(last && (static_cast<unsigned char>(value[last])&0xc0)==0x80)--last;
                value.resize(last);
            } while(!value.empty() && extent(value+"…")>maxWidth);
            value+="…";
        }
        draw->AddText(font,font->LegacySize,{roundf(at.x),roundf(at.y)},color,value.c_str());
        return extent(value);
    };
    size_t gridIndex=0;
    for(size_t i=0;i<count;++i) {
        const auto& item=shownPresets[i];
        const bool clipboard=item.name=="剪贴板";
        // Keep the unavailable clipboard out of both drawing and hit testing.
        if(clipboard && !item.available)continue;
        const float rowWidth=clipboard?naturalWidth(item):columnWidths[gridIndex%2];
        ImVec2 at;
        if(clipboard)at={pieCenter.x-rowWidth*.5f,pieCenter.y-158*scale};
        else {
            at={a.x+panelPadding+(gridIndex%2?columnWidths[0]+columnGap:0),a.y+panelPadding+(rowHeight+columnGap)*(gridIndex/2)};
            ++gridIndex;
        }
        RECT r={LONG(at.x),LONG(at.y),LONG(at.x+rowWidth),LONG(at.y+rowHeight)};
        recentRows[i]=r;
        bool active=item.available && canExecute() && recentReady && !pieAnimating &&
            ((!preview.empty() && previewRecentHover>=0)?previewRecentHover==int(i):PtInRect(&r,cursor));
        ImVec4 fill=ImGui::GetStyle().Colors[active?ImGuiCol_HeaderHovered:ImGuiCol_Button];
        menuShadow::draw(draw,at,{at.x+rowWidth,at.y+rowHeight},ImGui::GetStyle().FrameRounding,scale);
        draw->AddRectFilled(at,{at.x+rowWidth,at.y+rowHeight},ImGui::ColorConvertFloat4ToU32(fill),ImGui::GetStyle().FrameRounding);
        draw->AddRect(at,{at.x+rowWidth,at.y+rowHeight},tint(ImGuiCol_Border),ImGui::GetStyle().FrameRounding,0,scale);
        ImGui::SetCursorScreenPos(at);
        ImGui::PushID(int(i)+400);
        bool clicked=ImGui::InvisibleButton("##preset",{rowWidth,rowHeight});
        if(clicked && pinned && active && !holdFinished) {
            holdFinished=true;send(("document.recent."+item.id).c_str());
        }
        const ImU32 color=tint(canExecute() && recentReady && (item.available || clipboard)?ImGuiCol_Text:ImGuiCol_TextDisabled);
        const auto value=content(item);
        const auto& dimensions=value.dimensions;const auto& unit=value.unit;
        const auto& resolution=value.resolution;const auto& mode=value.mode;
        recentTips[i]=clipboard?"按剪贴板尺寸新建文档":"最近预设："+item.name;
        // Draw a vector outline from the actual preset ratio, without loading images.
        float iconWidth=18*scale,iconHeight=18*scale;
        try {
            const auto cross=dimensions.find("×");
            const double w=std::stod(dimensions.substr(0,cross));
            const double h=std::stod(dimensions.substr(cross+2));
            if(w>0 && h>0 && std::isfinite(w) && std::isfinite(h)) {
                const double factor=std::min(18*scale/w,18*scale/h);
                iconWidth=std::max(float(w*factor),scale);
                iconHeight=std::max(float(h*factor),scale);
            }
        } catch(...) {}
        const ImVec2 iconAt={roundf(at.x+5*scale+(22*scale-iconWidth)*.5f),roundf(at.y+(rowHeight-iconHeight)*.5f)};
        drawStyledPresetIcon(draw,iconAt,iconWidth,iconHeight,color,ImGui::ColorConvertFloat4ToU32(fill),clipboard);
        const float textTop=at.y+(rowHeight-dimensionFont->LegacySize-lineGap-badgeHeight)*.5f;
        const ImVec2 dimensionAt={at.x+textOffset,textTop};
        if(item.available) {
            // Dimension numbers lead; suffix and individual metadata badges are smaller.
            const std::string suffix=unit+(resolution.empty()?"":" @ "+resolution);
            const float suffixWidth=suffixFont->CalcTextSizeA(suffixFont->LegacySize,FLT_MAX,0,suffix.c_str()).x;
            const float gap=3*scale;
            const float numberWidth=text(dimensionFont,dimensionAt,color,dimensions,
                std::max(0.f,rowWidth-textOffset-padding-suffixWidth-gap));
            text(suffixFont,{dimensionAt.x+numberWidth+gap,dimensionAt.y+dimensionFont->GetFontBaked(dimensionFont->LegacySize)->Ascent-suffixFont->GetFontBaked(suffixFont->LegacySize)->Ascent},
                color,suffix,suffixWidth);
        } else text(menuFont(MenuTextRole::Secondary),dimensionAt,color,"复制图像后可用",rowWidth-textOffset-padding);
        // Each metadata value gets a compact badge; unused row space keeps the card fill.
        const bool light=ImGui::GetStyle().Colors[ImGuiCol_WindowBg].x>.5f;
        const bool metric=unit=="mm";
        const ImVec4 badge=light?(metric?ImVec4(.68f,.82f,.61f,1):ImVec4(.66f,.75f,.90f,1)):
            (metric?ImVec4(.18f,.29f,.16f,1):ImVec4(.19f,.25f,.37f,1));
        const ImVec4 ink=light?ImVec4(.10f,.13f,.16f,1):ImVec4(.94f,.96f,.99f,1);
        const ImVec2 infoAt={roundf(at.x+textOffset),roundf(textTop+dimensionFont->LegacySize+lineGap)};
        ImFont* titleFont=badgeFont;
        const float padding=3*scale,gap=4*scale;
        const float modeWidth=mode.empty()?0:titleFont->CalcTextSizeA(titleFont->LegacySize,FLT_MAX,0,mode.c_str()).x+2*padding;
        const float availableWidth=rowWidth-textOffset-padding;
        // Reserve space for the mode badge before truncating a long preset name.
        const float nameLimit=std::max(0.f,availableWidth-modeWidth-(mode.empty()?0:gap)-2*padding);
        auto badgeAt=infoAt;
        auto drawBadge=[&](const std::string& value,float maxTextWidth) {
            const float measured=titleFont->CalcTextSizeA(titleFont->LegacySize,FLT_MAX,0,value.c_str()).x;
            const float width=std::min(measured,maxTextWidth)+2*padding;
            draw->AddRectFilled(badgeAt,{badgeAt.x+width,badgeAt.y+titleFont->LegacySize+2*scale},
                ImGui::ColorConvertFloat4ToU32(badge),ImGui::GetStyle().FrameRounding);
            text(titleFont,{badgeAt.x+padding,badgeAt.y+scale},ImGui::ColorConvertFloat4ToU32(ink),value,maxTextWidth);
            badgeAt.x+=width+gap;
        };
        drawBadge(item.name,nameLimit);
        if(!mode.empty())drawBadge(mode,std::max(0.f,availableWidth-(badgeAt.x-infoAt.x)-2*padding));
        ImGui::PopID();
    }
}
// Read-only footer: never registers a widget or expands a gesture hit region.
static ImVec4 footerBounds{};
// Secondary icons keep the confirmed compact right column beside the ring.
static float quickGroupY(bool lower) {return menuRadialRadius-(14+labelRowCount()*21)*.5f+(lower?figmaDisplayWidgetHeight+quickGroupGap:0.f);}
static const char* actionTipText(int action) {
    if(action>=shapeToolFirst && action<shapeToolFirst+int(shapeToolLabels.size())){
        static std::string label;
        label=shapeToolLabels[action-shapeToolFirst];
        if(shapeStyleReady)label+=" · 右键设置填充和描边";
        return label.c_str();
    }
    if(action==205)return shapeEditor.channel?"无描边":"无填充";
    if(action==222){const auto method=shapeEditor.current().value("method",std::string("classic"));return method=="perceptual"?"感知渐变；点击切换线性":method=="linear"?"线性渐变；点击切换经典":"经典渐变；点击切换感知";}
    if((action==213 || action==214) && shapeEditor.ready()){
        const bool feather=action==213;
        const char* key=feather?"feather":"density";
        const auto& mask=shapeEditor.draft.at("mask");
        if(!mask.contains(key) && shapeEditor.batchMask && shapeEditor.maskMixed.value(key,false))return "混合";
        const float value=mask.contains(key)?mask.at(key).get<float>():shapeEditor.maskValues.value(key,0.f);
        static char number[48];
        std::snprintf(number,sizeof(number),feather?"%.2f px":"%.1f%%",value);
        return number;
    }
    if(action>=200 && action<200+shapeTipCount)return action==207 && shapeEditor.copiedAt && GetTickCount64()-shapeEditor.copiedAt<900?"已复制Hex颜色":shapeTipNames[action-200];
    if(action>=recentActionBase && action<recentActionBase+int(recentTips.size()) && panelKind==4)return recentTips[action-recentActionBase].c_str();
    if(action>=40 && action<40+capsBottomCount() && !showHeldShortcuts())return nullptr;
    if(action>=40 && action<40+int(capsRows.size()))return capsLabels[action-40];
    if(action>=32 && action<32+int(quickLabels.size()))return quickLabels[action-32];
    if(action>=4 && action<4+labelCount)return labelColors[action-4].name;
    if(action==0)return panelKind==4?"打开新建文档窗口":layerAware && layerKind!=3?"选择同一父组中的相邻图层":"选择当前组内的图层";
    if(action==2)return "将所选图层移到顶部";
    if(action==3)return "将所选图层移到底部";
    return nullptr;
}
static bool tipOverlaps(ImVec4 tip,RECT r,float gap=0) {
    return r.right>r.left && r.bottom>r.top && tip.x<r.right+gap && tip.z>r.left-gap && tip.y<r.bottom+gap && tip.w>r.top-gap;
}
static int tipFamily(int action) {
    if(action==49 || action==50)return 49;
    if(action>=200)return action==213 || action==214?213:200;
    if(panelKind==2 && action>=45 && action<47)return 2;
    if(panelKind==2 && (action==2 || action==3))return 2;
    if(action>=40 && action<49)return 40;
    if(action>=32)return 32;
    if(action>=recentActionBase && action<recentActionBase+int(shownPresets.size()))return shownPresets[action-recentActionBase].name=="剪贴板"?80+action:12;
    return action;
}
static RECT tipGroupRect(int action) {
    if(action==49 || action==50)return {capsRows[10].left,capsRows[10].top,capsRows[10].right,layerCount>1?capsRows[9].bottom:capsRows[10].bottom};
    if(action>=200)return action==213 || action==214?shapeEditor.maskBounds:!IsRectEmpty(&shapeEditor.bounds)?shapeEditor.bounds:shapeModeBounds;
    if(panelKind==2 && capsReady && layerAware && tipFamily(action)==2)return {holdRows[2].left,holdRows[2].top,capsRows[6].right?capsRows[6].right:holdRows[3].right,holdRows[3].bottom};
    if(action>=47 && action<49)return {capsRows[7].left,capsRows[7].top,capsRows[8].right,capsRows[8].bottom};
    if(action>=40 && action<49){
        const int first=panelKind==2 && action>=45?5:0;
        const int last=first==5?6:capsBottomCount()-1;
        return {capsRows[first].left,capsRows[first].top,capsRows[last].right,capsRows[last].bottom};
    }
    if(action>=32)return {quickRows[0].left,quickRows[0].top,quickRows[6].right,quickRows[6].bottom};
    if(tipFamily(action)==12)return recentPanelBounds;
    if(action>=recentActionBase)return recentRows[action-recentActionBase];
    if(action>=4)return holdRows[1];
    return holdRows[action];
}
static bool tipGapAt(int action,POINT cursor) {
    if(action<0 || (tipFamily(action)!=12 && tipFamily(action)!=32 && tipFamily(action)!=40 && tipFamily(action)!=45 && tipFamily(action)!=49 && tipFamily(action)!=2))return false;
    const RECT group=tipGroupRect(action);
    if(!PtInRect(&group,cursor))return false;
    // Retain through spacing only, never through disabled buttons or centre.
    for(int i=0;i<int(capsRows.size());++i)if(PtInRect(&capsRows[i],cursor))return capsEnabled(i) && capsDividerAt(i,cursor);
    for(int i=0;i<int(quickRows.size());++i)if(PtInRect(&quickRows[i],cursor))return quickEnabled(i) && quickDividerAt(i,cursor);
    for(int i:{2,3})if(PtInRect(&holdRows[i],cursor))return rowEnabled(i) && std::abs(cursor.x-pieCenter.x)<scale;
    for(auto r:recentRows)if(PtInRect(&r,cursor))return false;
    return true;
}
// Read-only tooltips never create an ImGui widget or a gesture hit region.
static ImVec4 actionTipBounds(int action) {
    const char* text=actionTipText(action);if(!text)return {};
    auto* font=menuFont(MenuTextRole::Secondary);
    const float padding=menuControlPadding*scale,gap=padding;
    auto extent=font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,text);
    const float width=extent.x+2*padding,height=extent.y+2*padding;
    const auto pos=ImGui::GetMainViewport()->Pos,size=ImGui::GetMainViewport()->Size;
    if(action>=200 && action<200+shapeTipCount){
        const RECT group=tipGroupRect(action),anchor=shapeTipRows[action-200];
        const auto heading=menuFont(MenuTextRole::Body)->CalcTextSizeA(menuFont(MenuTextRole::Body)->LegacySize,FLT_MAX,0,panelTitle());
        const RECT centre={LONG(pieCenter.x-std::max(19*scale,heading.x*.5f)),LONG(pieCenter.y-40*scale),
                           LONG(pieCenter.x+std::max(19*scale,heading.x*.5f)),LONG(pieCenter.y+19*scale)};
        const float x=std::clamp((anchor.left+anchor.right-width)*.5f,pos.x+8*scale,std::max(pos.x+8*scale,pos.x+size.x-width-8*scale));
        const ImVec4 above={x,group.top-gap-height,x+width,group.top-gap};
        auto valid=[&](ImVec4 tip){
            if(tip.x<pos.x+8*scale || tip.y<pos.y+8*scale || tip.z>pos.x+size.x-8*scale || tip.w>pos.y+size.y-8*scale)return false;
            if(tipOverlaps(tip,shapeEditor.bounds,2*scale) || tipOverlaps(tip,shapeEditor.maskBounds,2*scale) || tipOverlaps(tip,shapeModeBounds,2*scale) || tipOverlaps(tip,shapeEditor.channelBounds,2*scale))return false;
            if(tipOverlaps(tip,centre,2*scale))return false;
            for(const auto& row:holdRows)if(tipOverlaps(tip,row,2*scale))return false;
            for(const auto& row:quickRows)if(tipOverlaps(tip,row,2*scale))return false;
            for(const auto& row:capsRows)if(tipOverlaps(tip,row,2*scale))return false;
            if(tipOverlaps(tip,{LONG(footerBounds.x),LONG(footerBounds.y),LONG(footerBounds.z),LONG(footerBounds.w)},2*scale))return false;
            return true;
        };
        const bool pickerSideTip=action==223 || action>=225 && action<200+shapeModeTipBase;
        if(pickerSideTip){
            const float nearX=group.right+gap;
            const float nearY=std::clamp((anchor.top+anchor.bottom-height)*.5f,pos.y+8*scale,std::max(pos.y+8*scale,pos.y+size.y-height-8*scale));
            const ImVec4 nearby={nearX,nearY,nearX+width,nearY+height};
            if(valid(nearby))return nearby;
        }
        const float left=group.left-gap-width;
        const float y=std::clamp(float(anchor.top),pos.y+8*scale,std::max(pos.y+8*scale,pos.y+size.y-height-8*scale));
        if(!pickerSideTip){
            if(valid(above))return above;
            for(const auto& candidate:std::array<ImVec4,3>{{{left,y,left+width,y+height},{group.right+gap,y,group.right+gap+width,y+height},{x,group.bottom+gap,x+width,group.bottom+gap+height}}})if(valid(candidate))return candidate;
        }
        // A tall panel can touch the viewport edge. Search free side corridors
        // instead of silently suppressing the tip when all four anchors fail.
        std::vector<float> rows={float(group.top),float(anchor.top),pos.y+8*scale,pos.y+size.y-height-8*scale};
        auto obstacle=[&](RECT r){if(r.right>r.left && r.bottom>r.top){rows.push_back(r.top-gap-height);rows.push_back(r.bottom+gap);}};
        obstacle(centre);obstacle(shapeEditor.bounds);obstacle(shapeEditor.maskBounds);obstacle(shapeModeBounds);obstacle(shapeEditor.channelBounds);
        obstacle({LONG(footerBounds.x),LONG(footerBounds.y),LONG(footerBounds.z),LONG(footerBounds.w)});
        for(const auto& r:holdRows)obstacle(r);
        for(const auto& r:quickRows)obstacle(r);
        for(const auto& r:capsRows)obstacle(r);
        ImVec4 best{};float score=FLT_MAX;
        for(float px:{float(group.right)+gap,left,pos.x+8*scale,pos.x+size.x-width-8*scale})for(float py:rows){
            const ImVec4 candidate={roundf(px),roundf(py),roundf(px+width),roundf(py+height)};
            if(!valid(candidate))continue;
            const float dx=(candidate.x+candidate.z-anchor.left-anchor.right)*.5f,dy=(candidate.y+candidate.w-anchor.top-anchor.bottom)*.5f;
            const float distance=dx*dx+dy*dy;
            if(distance<score){score=distance;best=candidate;}
        }
        return best;
    }
    const bool shapeTool=action>=shapeToolFirst && action<shapeToolFirst+int(shapeToolRows.size());
    RECT anchor=shapeTool?shapeToolRows[action-shapeToolFirst]:action>=40?capsRows[action-40]:action>=32?quickRows[action-32]:action>=recentActionBase?recentRows[action-recentActionBase]:action>=4?labelRows[action-4]:holdRows[action];
    RECT group=anchor;
    if(shapeTool)group={shapeToolRows.front().left,group.top,shapeToolRows.back().right,group.bottom};
    else if(!shapeTool && action>=40)group=tipGroupRect(action);
    else if(!shapeTool && action>=32)group={quickRows[0].left,quickRows[0].top,quickRows[6].right,quickRows[6].bottom};
    if(action>=4 && action<4+labelCount)group=holdRows[1];
    if(action>=recentActionBase && action<32 && shownPresets[action-recentActionBase].name!="剪贴板")group=recentPanelBounds;
    if(tipFamily(action)==2){group=tipGroupRect(action);anchor=group;}
    if(tipFamily(action)==12 || tipFamily(action)==32)anchor=group;
    float basicRight=pieCenter.x+19*scale;
    for(int i:{0,2,3})if(rowVisible(i))basicRight=std::max(basicRight,float(holdRows[i].right));
    const auto heading=menuFont(MenuTextRole::Body)->CalcTextSizeA(menuFont(MenuTextRole::Body)->LegacySize,FLT_MAX,0,panelTitle());
    const RECT centre={LONG(pieCenter.x-std::max(19*scale,heading.x*.5f)),LONG(pieCenter.y-40*scale),LONG(pieCenter.x+std::max(19*scale,heading.x*.5f)),LONG(pieCenter.y+19*scale)};
    auto valid=[&](ImVec4 tip) {
        for(int i=0;i<4;++i)if(rowVisible(i) && tipOverlaps(tip,holdRows[i],2*scale))return false;
        for(auto r:capsRows)if(tipOverlaps(tip,r,2*scale))return false;
        for(auto r:quickRows)if(tipOverlaps(tip,r,2*scale))return false;
        for(auto r:shapeToolRows)if(tipOverlaps(tip,r,2*scale))return false;
        if(tipOverlaps(tip,toolRow,2*scale) || tipOverlaps(tip,tableToolRow,2*scale) || tipOverlaps(tip,newTextToolRow,2*scale) ||
           tipOverlaps(tip,dimensionToolRow,2*scale) || tipOverlaps(tip,gradientMapToolRow,2*scale) || tipOverlaps(tip,gradientStyleGroup,2*scale))return false;
        for(auto r:recentRows)if(tipOverlaps(tip,r,2*scale))return false;
        if(tipOverlaps(tip,shapeModeBounds,2*scale) || tipOverlaps(tip,shapeEditor.channelBounds,2*scale))return false;
        if(tipOverlaps(tip,shapeEditor.maskBounds,2*scale))return false;
        if(tipOverlaps(tip,gradientPasteBounds,2*scale))return false;
        if(panelKind==4 && tipOverlaps(tip,recentPanelBounds,2*scale))return false;
        if(tipOverlaps(tip,centre,2*scale))return false;
        if(footerBounds.z>footerBounds.x && tipOverlaps(tip,{LONG(footerBounds.x),LONG(footerBounds.y),LONG(footerBounds.z),LONG(footerBounds.w)},2*scale))return false;
        return true;
    };
    const float middle=(anchor.left+anchor.right)*.5f;
    const std::array<ImVec2,9> candidates={{{middle-width*.5f,anchor.top-gap-height},
        {middle<pieCenter.x?std::min(middle-width*.5f,centre.left-gap-width):std::max(middle-width*.5f,centre.right+gap),anchor.top-gap-height},
        {middle-width*.5f,group.top-gap-height},
        {middle<pieCenter.x?std::min(middle-width*.5f,centre.left-gap-width):std::max(float(anchor.left),basicRight+gap),group.top-gap-height},
        {group.right+gap,(anchor.top+anchor.bottom-height)*.5f},
        {group.left-gap-width,(anchor.top+anchor.bottom-height)*.5f},
        {middle-width*.5f,anchor.bottom+gap},
        {middle-width*.5f,group.bottom+gap},
        {std::max(float(anchor.left),basicRight+gap),group.bottom+gap}}};
    for(auto at:candidates) {
        float x=std::clamp(at.x,pos.x+8*scale,pos.x+size.x-width-8*scale);
        float y=std::clamp(at.y,pos.y+8*scale,pos.y+size.y-height-8*scale);
        ImVec4 tip={roundf(x),roundf(y),roundf(x+width),roundf(y+height)};
        if(valid(tip))return tip;
    }
    return {}; // Never cover a control when an unusually small viewport has no room.
}
static ImVec4 quickTipBounds(int index) {return actionTipBounds(32+index);}
static void drawActionTip(int action) {
    const auto target=actionTipBounds(action);if(target.z<=target.x) {tipVisual.reset();return;}
    auto* draw=ImGui::GetWindowDrawList();
    auto* font=menuFont(MenuTextRole::Secondary);
    if(!preview.empty())tipVisual.reset(); // Static preview captures final geometry.
    tipVisual.update(actionTipText(action),target,tipFamily(action),GetTickCount64());
    const auto r=tipVisual.bounds;
    draw->AddRectFilled({r.x,r.y},{r.z,r.w},menuTipBackground,ImGui::GetStyle().FrameRounding);
    // Equal padding at rest; clip only the visual transition, never hit tests.
    const float padding=menuControlPadding*scale;
    draw->PushClipRect({r.x+padding,r.y+padding},{r.z-padding,r.w-padding},true);
    auto label=[&](const std::string& value,float alpha) {
        if(value.empty() || alpha<=0)return;
        const auto extent=font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,value.c_str());
        draw->AddText(font,font->LegacySize,{roundf((r.x+r.z-extent.x)*.5f),roundf((r.y+r.w-extent.y)*.5f)},
            ImGui::GetColorU32(menuTipText,alpha),value.c_str());
    };
    label(tipVisual.previous,1-tipVisual.blend);
    label(tipVisual.text,tipVisual.blend);
    draw->PopClipRect();
}
static void drawFooter(const std::vector<std::string>& messages,float y,bool avoidHomeGrid=false,bool settings=false,bool executionHint=false) {
    auto* draw=ImGui::GetWindowDrawList();
    ImFont* font=menuFont(MenuTextRole::Secondary);
    const auto pos=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
    const float padding=figmaPadding*scale,gap=3*scale;
    const float side=menuShortcutHeight*scale;
    const float right=(avoidHomeGrid?pieCenter.x+55*scale:pos.x+size.x-8*scale)-(settings?side+padding:0);
    const float maxWidth=std::min((avoidHomeGrid?300.f:540.f)*scale,right-pos.x-16*scale)-2*padding;
    std::vector<std::string> lines;
    float width=0,height=0;
    for(size_t index=0;index<messages.size();++index) {
        const auto& message=messages[index];
        if(message.empty())continue;
        // Metadata stays on one line; task/result may use two. This reserves
        // the space below the bottom action even for long backend diagnostics.
        std::string text=message;
        auto measure=[&](const std::string& value){return font->CalcTextSizeA(font->LegacySize,FLT_MAX,maxWidth,value.c_str());};
        const float maxLines=index+1==messages.size()?2.f:1.f;
        bool trimmed=false;
        while(!text.empty() && measure(text+(trimmed?"…":"")).y>maxLines*font->LegacySize+.5f) {
            size_t last=text.size()-1;
            while(last && (static_cast<unsigned char>(text[last])&0xc0)==0x80)--last;
            text.resize(last);trimmed=true;
        }
        if(trimmed)text+="…";
        auto extent=measure(text);width=std::max(width,extent.x);
        height+=extent.y+(lines.empty()?0:gap);lines.push_back(text);
    }
    settingsButtonBounds={};
    if(settings){
        const float iconX=lines.empty()
            ?std::clamp(pieCenter.x-side*.5f,pos.x+8*scale,std::max(pos.x+8*scale,pos.x+size.x-side-8*scale))
            :std::min(std::max(pos.x+8*scale,pieCenter.x-(width+2*padding)*.5f)+width+2*padding,right)+padding;
        const float iconY=std::min(y,pos.y+size.y-std::max(lines.empty()?side:height+2*padding,side)-8*scale);
        ImGui::SetCursorScreenPos({roundf(iconX),roundf(iconY)});
        settingsButtonBounds={LONG(roundf(iconX)),LONG(roundf(iconY)),LONG(roundf(iconX+side)),LONG(roundf(iconY+side))};
        globalSettings.draw(scale);
    }
    if(lines.empty()){footerBounds={};return;}
    // The centre owns the one running animation; progress remains truthful text.
    width+=2*padding;height+=2*padding;
    float x=std::min(pieCenter.x-width*.5f,right-width);
    x=std::max(pos.x+8*scale,x);
    y=std::min(y,pos.y+size.y-height-8*scale);
    const ImVec2 a={roundf(x),roundf(y)},b={roundf(x+width),roundf(y+height)};
    footerBounds={a.x,a.y,b.x,b.y};
    menuShadow::draw(draw,a,b,ImGui::GetStyle().FrameRounding,scale);
    draw->AddRectFilled(a,b,executionHint?menuTipBackground:tint(ImGuiCol_WindowBg),ImGui::GetStyle().FrameRounding);
    auto border=ImGui::GetStyleColorVec4(ImGuiCol_Border);border.w=.65f;
    if(!executionHint)draw->AddRect(a,b,ImGui::ColorConvertFloat4ToU32(border),ImGui::GetStyle().FrameRounding,0,scale);
    float textY=a.y+padding;
    for(const auto& line:lines) {
        draw->AddText(font,font->LegacySize,{a.x+padding,roundf(textY)},executionHint?menuTipText:tint(ImGuiCol_Text),line.c_str(),nullptr,maxWidth);
        textY+=font->CalcTextSizeA(font->LegacySize,FLT_MAX,maxWidth,line.c_str()).y+gap;
    }

}
static void quickIcon(int index,ImVec2 at,bool enabled,ImU32 surface) {
    auto* d=ImGui::GetWindowDrawList();const auto color=tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled);
    if(index==4) {
        drawFigmaMenuIcon(d,1,at,menuIconContent*scale,color,surface);
    } else {
        drawStyledMenuIcon(d,index==collapseQuickIndex?129:index,at,menuIconContent*scale,color,surface);
    }
}
// The eighth capability occupies the last cell beside Group. Adjustment
// actions keep their protocol indices and their original lower row.
static int quickColumns(int group) {return group || panelKind==2?menuQuickGroupMaxCount:3;}
static int quickIndexAt(int group,int column) {return group?3+column:column==3?collapseQuickIndex:column;}
static void drawQuickGroups(int selected,float fac) {
    if(panelKind==4 || panelKind==3 || !layerAware)return;
    auto* d=ImGui::GetWindowDrawList();
    for(int group=0;group<2;++group) {
        const int count=quickColumns(group);
        const float cell=figmaDisplayIconWidth*scale,height=figmaDisplayWidgetHeight*scale;
        const ImVec2 a={pieCenter.x+menuQuickGroupOffset*scale,pieCenter.y+quickGroupY(group)*scale};
        const ImVec2 b={a.x+count*cell,a.y+height};
        const int begin=d->VtxBuffer.Size;
        MenuControls::surface(d,a,b,scale);
        for(int n=0;n<count;++n) {
            const int i=quickIndexAt(group,n);const ImVec2 cellA={a.x+n*cell,a.y},cellB={cellA.x+cell,b.y};
            quickRows[i]={LONG(cellA.x),LONG(cellA.y),LONG(cellB.x),LONG(cellB.y)};
            const auto surface=MenuControls::quickSegment(d,cellA,cellB,n==0,n+1==count,selected==32+i,scale);
            quickIcon(i,{cellA.x+(cell-menuIconContent*scale)*.5f,cellA.y+(height-menuIconContent*scale)*.5f},quickEnabled(i),surface);
            if(pinned && !pieAnimating && quickEnabled(i) && !holdFinished) {
                const float leftInset=n?scale:0,rightInset=n+1<count?scale:0;
                ImGui::SetCursorScreenPos({cellA.x+leftInset,cellA.y});ImGui::PushID(400+i);
                if(ImGui::InvisibleButton("##quick-layer",{cell-leftInset-rightInset,height})){holdFinished=true;send(quickActions[i]);}
                ImGui::PopID();
            }
        }
        MenuControls::outline(d,a,b,scale);
        const ImVec2 offset={((a.x+b.x)*.5f-pieCenter.x)*(fac-1),((a.y+b.y)*.5f-pieCenter.y)*(fac-1)};
        for(int v=begin;v<d->VtxBuffer.Size;++v){d->VtxBuffer[v].pos.x+=roundf(offset.x);d->VtxBuffer[v].pos.y+=roundf(offset.y);}
    }
}
static void drawShapeTools(POINT cursor) {
    if(!shapeToolsVisible())return;
    const auto saved=ImGui::GetCursorScreenPos();
    auto* draw=ImGui::GetWindowDrawList();
    const int count=int(shapeToolRows.size())-(shapeStyleReady?0:1);
    const float cell=figmaDisplayIconWidth*scale,width=cell*count;
    const float height=figmaDisplayWidgetHeight*scale;
    const float x=pieCenter.x+menuQuickGroupOffset*scale,y=pieCenter.y+(quickGroupY(false)-quickGroupGap)*scale-height;
    const bool enabled=shapeToolsEnabled() && !holdFinished && !pieAnimating;
    const ImVec2 a={x,y},b={x+width,y+height};
    MenuControls::surface(draw,a,b,scale);
    for(int index=0;index<count;++index){
        const ImVec2 left={x+index*cell,y},right={x+(index+1)*cell,y+height};
        shapeToolRows[index]={LONG(left.x),LONG(left.y),LONG(right.x),LONG(right.y)};
        const bool hover=enabled && shapeToolHit(index,cursor);
        MenuControls::segment(draw,left,right,index==0,index+1==count,hover,scale);
        drawStyledMenuIcon(draw,shapeToolIcons[index],{left.x+(cell-menuIconContent*scale)*.5f,y+(height-menuIconContent*scale)*.5f},
            menuIconContent*scale,tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled),tint(hover?ImGuiCol_HeaderHovered:ImGuiCol_Button));
        if(pinned && enabled){
            const auto& rect=shapeToolRows[index];
            const float hitLeft=rect.left+(index>0?scale:0),hitRight=rect.right-(index+1<count?scale:0);
            ImGui::PushID(index);
            ImGui::SetCursorScreenPos({hitLeft,float(rect.top)});
            if(ImGui::InvisibleButton("##canvas-shape",{hitRight-hitLeft,float(rect.bottom-rect.top)})){
                holdFinished=true;send(shapeToolActions[index]);setOpacity(0.f);
            }
            ImGui::PopID();
        }
    }
    MenuControls::outline(draw,a,b,scale);
    ImGui::SetCursorScreenPos(saved);
}
static void layoutSortSegments() {
    capsRows={};
    if(!capsReady || !layerAware)return;
    if(panelKind==2 && rowVisible(3)){
        float x=float(holdRows[3].right);
        for(int i:{5,6}){
            const float width=menuFont(MenuTextRole::Control)->CalcTextSizeA(basicLabelSize(),FLT_MAX,0,capsKeys[i]).x+basicTextOffset()+figmaBasicRightPadding*scale;
            capsRows[i]={LONG(std::lround(x)),holdRows[2].top,LONG(std::lround(x+width)),holdRows[2].bottom};x+=width;
        }
        const LONG shift=LONG(std::lround((holdRows[2].left+capsRows[6].right)*.5f-pieCenter.x));
        for(auto* row:{&holdRows[2],&holdRows[3],&capsRows[5],&capsRows[6]}){row->left-=shift;row->right-=shift;}
    }
}
static void drawCapsBar() {
    if(!capsReady || panelKind==4 || !layerAware)return;
    const ImVec2 savedCursor=ImGui::GetCursorScreenPos();
    auto* d=ImGui::GetWindowDrawList();
    const float h=figmaWidgetHeight*scale;
    POINT cursor{};GetCursorPos(&cursor);
    auto drawGroup=[&](int first,int last,float x,float y,bool smart=false) {
        const bool compact=first==0;
        auto* font=menuFont(compact?MenuTextRole::Shortcut:MenuTextRole::Control);
        const float h=(compact?menuShortcutHeight:figmaWidgetHeight)*scale;
        const float minimum=(compact?menuShortcutMinWidth:figmaWidgetHeight)*scale,inset=(compact?2*menuShortcutTextInset:2*figmaBasicLeftPadding)*scale;
        std::array<float,11> widths{};float total=0;
        for(int j=first;j<=last;++j){const int i=smart?19-j:j;const char* label=capsKeys[i];widths[i]=std::max(minimum,font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,label).x+inset);total=smart?std::max(total,widths[i]):total+widths[i];}
        if(first==0 || first==7)x=pieCenter.x-total*.5f;
        if(smart)x-=total;
        const float left=x,height=h*(smart?last-first+1:1);
        MenuControls::surface(d,{x,y},{x+total,y+height},scale);
        for(int j=first;j<=last;++j){
            const int i=smart?19-j:j;const char* label=capsKeys[i];
            const float width=smart?total:widths[i];
            const ImVec2 a={x,y+(smart?(j-first)*h:0)},b={x+width,a.y+h};capsRows[i]={LONG(a.x),LONG(a.y),LONG(b.x),LONG(b.y)};
            const bool enabled=capsEnabled(i),seam=capsDividerAt(i,cursor);
            const bool hover=enabled && ((!preview.empty() && previewCapsHover>=0)?previewCapsHover==i:!seam && PtInRect(&capsRows[i],cursor));
            MenuControls::segment(d,a,b,j==first,j==last,hover,scale,smart);
            const auto extent=font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,label);
            d->AddText(font,font->LegacySize,{a.x+(width-extent.x)*.5f,a.y+(h-extent.y)*.5f},tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled),label);
            if(pinned && !pieAnimating && enabled && !holdFinished){
                const float leading=j>first?scale:0,trailing=j<last?scale:0;
                ImGui::SetCursorScreenPos({a.x+(smart?0:leading),a.y+(smart?leading:0)});ImGui::PushID(450+i);
                if(ImGui::InvisibleButton("##caps",{width-(smart?0:leading+trailing),h-(smart?leading+trailing:0)})){holdFinished=true;send(capsActions[i]);}
                ImGui::PopID();
            }
            if(!smart)x=b.x;
        }
        MenuControls::outline(d,{left,y},{left+total,y+height},scale);
    };
    if(showHeldShortcuts())drawGroup(0,capsBottomCount()-1,0,rowVisible(1)?holdRows[1].bottom+menuControlPadding*scale:pieCenter.y+107*scale);
    if(individualSmartReady && panelKind!=3 && layerCount && layerKind){
        const auto& mask=shapeEditor.maskBounds;
        const auto& paint=shapeEditor.bounds;
        const bool attached=!IsRectEmpty(&mask) && !IsRectEmpty(&paint);
        const float right=attached?paint.right:!IsRectEmpty(&mask)?mask.right:holdRows[1].left-quickGroupGap*scale;
        const bool inlineSmart=attached && mask.right<paint.right;
        const bool belowMask=!IsRectEmpty(&mask) && std::abs(mask.right-right)<=1;
        const float top=inlineSmart?std::round((mask.top+mask.bottom-h)*.5f):
            belowMask?mask.bottom+quickGroupGap*scale:float(holdRows[1].top);
        drawGroup(9,layerCount>1?10:9,right,top,true);
    }
    if(panelKind==2 && documentSortReady)drawGroup(7,8,0,holdRows[2].top-h-menuControlPadding*scale);
    ImGui::SetCursorScreenPos(savedCursor);
}
static void drawToolBar() {
    toolRow={};tableToolRow={};newTextToolRow={};dimensionToolRow={};
    if(panelKind==3 || panelKind==4)return;
    const float h=menuControlHeight*scale;
    auto* draw=ImGui::GetWindowDrawList();POINT cursor{};GetCursorPos(&cursor);
    const auto winPos=ImGui::GetWindowPos(),winSize=ImGui::GetWindowSize();
    const auto heading=menuFont(MenuTextRole::Body)->CalcTextSizeA(menuFont(MenuTextRole::Body)->LegacySize,FLT_MAX,0,panelTitle());
    const RECT centreRect={LONG(std::floor(pieCenter.x-std::max(19*scale,heading.x*.5f))),LONG(std::floor(pieCenter.y-40*scale)),
        LONG(std::ceil(pieCenter.x+std::max(19*scale,heading.x*.5f))),LONG(std::ceil(pieCenter.y+19*scale))};
    auto rectClear=[&](const RECT& candidate,float pad){
        if(candidate.left<winPos.x+4*scale || candidate.top<winPos.y+4*scale ||
           candidate.right>winPos.x+winSize.x-4*scale || candidate.bottom>winPos.y+winSize.y-4*scale)return false;
        const ImVec4 box={float(candidate.left),float(candidate.top),float(candidate.right),float(candidate.bottom)};
        if(tipOverlaps(box,centreRect,pad))return false;
        for(int i=0;i<4;++i)if(rowVisible(i) && tipOverlaps(box,holdRows[i],pad))return false;
        for(const auto& r:capsRows)if(tipOverlaps(box,r,pad))return false;
        for(const auto& r:quickRows)if(tipOverlaps(box,r,pad))return false;
        if(shapeToolsVisible()){
            const int cnt=int(shapeToolRows.size())-(shapeStyleReady?0:1);
            const float cell=figmaDisplayIconWidth*scale,sh=figmaDisplayWidgetHeight*scale;
            const float sx=pieCenter.x+menuQuickGroupOffset*scale,sy=pieCenter.y+(quickGroupY(false)-quickGroupGap)*scale-sh;
            const RECT shapeBar={LONG(sx),LONG(sy),LONG(sx+cell*cnt),LONG(sy+sh)};
            if(tipOverlaps(box,shapeBar,pad))return false;
        }
        if(tipOverlaps(box,shapeEditor.bounds,pad) || tipOverlaps(box,shapeEditor.maskBounds,pad) ||
           tipOverlaps(box,shapeModeBounds,pad) || tipOverlaps(box,shapeEditor.channelBounds,pad) ||
           tipOverlaps(box,gradientPasteBounds,pad))return false;
        if(tipOverlaps(box,toolRow,pad) || tipOverlaps(box,tableToolRow,pad) || tipOverlaps(box,newTextToolRow,pad) ||
           tipOverlaps(box,gradientMapToolRow,pad) || tipOverlaps(box,gradientStyleGroup,pad))return false;
        return true;
    };
    // Keep the editing stack on the fill side, opposite adjacent selection.
    const bool onRight=holdRows[0].right<pieCenter.x;
    const auto measureRow=[&](const char* label,int icon,const char* headingText=nullptr){
        auto* font=menuFont(MenuTextRole::Control);
        const auto extent=font->CalcTextSizeA(basicLabelSize(),FLT_MAX,0,label);
        const float indent=figmaBasicLeftPadding*scale;
        const float iconWidth=icon?menuIconContent*scale+menuCompactGap*scale:0.f;
        auto* secondary=menuFont(MenuTextRole::Secondary);
        const auto title=headingText?secondary->CalcTextSizeA(secondary->LegacySize,FLT_MAX,0,headingText):ImVec2{};
        return LONG(std::ceil(std::max(extent.x+iconWidth,title.x)+2*indent));
    };
    const auto drawRowAt=[&](RECT& bounds,const char* label,const char* id,auto activate,LONG left,LONG top,LONG width,
                             bool enabled,int icon,const char* headingText=nullptr){
        auto* font=menuFont(MenuTextRole::Control);
        const auto extent=font->CalcTextSizeA(basicLabelSize(),FLT_MAX,0,label);
        const float indent=figmaBasicLeftPadding*scale;
        const float iconWidth=icon?menuIconContent*scale+menuCompactGap*scale:0.f;
        auto* secondary=menuFont(MenuTextRole::Secondary);
        const auto title=headingText?secondary->CalcTextSizeA(secondary->LegacySize,FLT_MAX,0,headingText):ImVec2{};
        bounds={left,top,left+width,top+LONG(std::lround(h))};
        const ImVec2 a={float(bounds.left),float(top)},b={float(bounds.right),float(bounds.bottom)};
        const bool hover=enabled && !pieAnimating && PtInRect(&bounds,cursor);
        const ImVec2 start={a.x,headingText?a.y-std::ceil(title.y+2*menuCompactGap*scale):a.y};
        MenuControls::surface(draw,start,b,scale);
        if(headingText){
            gradientStyleGroup={left,LONG(start.y),bounds.right,bounds.bottom};
            draw->AddText(secondary,secondary->LegacySize,{start.x+indent,start.y+menuCompactGap*scale},
                tint(ImGuiCol_Text),headingText);
        }
        MenuControls::segment(draw,a,b,!headingText,true,hover,scale,headingText!=nullptr);
        const auto ink=tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled);
        if(icon)drawStyledMenuIcon(draw,icon,{a.x+indent,a.y+(h-menuIconContent*scale)*.5f},menuIconContent*scale,ink,tint(ImGuiCol_Button));
        draw->AddText(font,basicLabelSize(),{a.x+indent+iconWidth,a.y+(h-extent.y)*.5f},ink,label);
        if(pinned && !pieAnimating && enabled && !holdFinished){
            ImGui::SetCursorScreenPos(a);
            if(ImGui::InvisibleButton(id,{b.x-a.x,b.y-a.y}))activate();
        }
        MenuControls::outline(draw,start,b,scale);
    };
    const auto row=[&](RECT& bounds,const char* label,const char* id,auto activate,LONG top,bool enabled,int icon,
                      bool requireVisible=false,const char* headingText=nullptr){
        const LONG width=measureRow(label,icon,headingText);
        const LONG anchor=LONG(std::lround(pieCenter.x+(onRight?menuQuickGroupOffset:-menuQuickGroupOffset)*scale));
        const LONG left=onRight?anchor:anchor-width;
        if(requireVisible && (left<winPos.x || left+width>winPos.x+winSize.x))return;
        drawRowAt(bounds,label,id,activate,left,top,width,enabled,icon,headingText);
    };
    if(hasTextToolTarget())row(toolRow,textToolLabel(),"##typeset-tool",[]{menuTools.open("typeset");},holdRows[0].top,toolEnabled(1),0);
    if(gradientMapMenuTarget())row(gradientMapToolRow,gradientMapMenuLabel,"##gradient-map-tool",openGradientMapMenu,
        holdRows[0].top,!gradientLaunching,14,true);
    if(gradientStyleTarget()){
        const bool occupied=!IsRectEmpty(&toolRow) || !IsRectEmpty(&gradientMapToolRow);
        const auto top=holdRows[0].top-(occupied?LONG(std::ceil(h+quickGroupGap*scale)):0);
        row(gradientStyleRow,"渐变","##gradient-style",openGradientStyle,top,true,14,true,"图层样式");
    }
    if(panelKind==1){
        const LONG step=LONG(std::ceil(h+menuCompactGap*scale));
        const auto top=holdRows[0].top-(toolRow.right?step:0);
        row(tableToolRow,"表格","##canvas-table-tool",[]{menuTools.open("table");},top,canExecute(),86);
        row(newTextToolRow,"新建文字","##canvas-new-text",[]{menuTools.open("new-text");},top-step,canExecute(),0);
        row(dimensionToolRow,"尺寸标注","##canvas-dimension-tool",[]{menuTools.open("dimension");},top-2*step,canExecute(),128);
    }else if(panelKind==2 && layerAware){
        const LONG step=LONG(std::ceil(h+menuCompactGap*scale));
        const LONG dimW=measureRow("尺寸标注",128);
        const LONG dimH=LONG(std::lround(h));
        const LONG fillAnchor=LONG(std::lround(pieCenter.x+(onRight?menuQuickGroupOffset:-menuQuickGroupOffset)*scale));
        const LONG fillLeft=onRight?fillAnchor:fillAnchor-dimW;
        LONG defaultTop=holdRows[0].top;
        if(!IsRectEmpty(&toolRow) || !IsRectEmpty(&gradientMapToolRow))defaultTop-=step;
        if(!IsRectEmpty(&gradientStyleGroup))defaultTop=gradientStyleGroup.top-step;
        const LONG quickLeft=LONG(std::lround(pieCenter.x+menuQuickGroupOffset*scale));
        const LONG oppAnchor=LONG(std::lround(pieCenter.x+(onRight?-menuQuickGroupOffset:menuQuickGroupOffset)*scale));
        const LONG oppLeft=onRight?oppAnchor-dimW:oppAnchor;
        std::vector<POINT> candidates;
        const bool shapeOccupying=!IsRectEmpty(&shapeEditor.bounds) || !IsRectEmpty(&shapeModeBounds) ||
            !IsRectEmpty(&shapeEditor.channelBounds) || !IsRectEmpty(&gradientPasteBounds);
        if(!shapeOccupying)candidates.push_back({fillLeft,defaultTop});
        if(!IsRectEmpty(&quickRows[0]))
            candidates.push_back({quickLeft,quickRows[0].top-LONG(std::ceil(menuCompactGap*scale))-dimH});
        if(!IsRectEmpty(&holdRows[0])){
            candidates.push_back({oppLeft,holdRows[0].top-step});
            candidates.push_back({oppLeft,holdRows[0].bottom+LONG(std::ceil(menuCompactGap*scale))});
        }
        if(!IsRectEmpty(&shapeEditor.bounds))
            candidates.push_back({shapeEditor.bounds.left,shapeEditor.bounds.top-step});
        if(shapeOccupying)candidates.push_back({fillLeft,defaultTop});
        const float clearance=std::max(1.f,menuCompactGap*scale-.5f);
        for(const auto& pt:candidates){
            const RECT cand={pt.x,pt.y,pt.x+dimW,pt.y+dimH};
            if(rectClear(cand,clearance)){
                drawRowAt(dimensionToolRow,"尺寸标注","##layers-dimension-tool",[]{menuTools.open("dimension");},
                    pt.x,pt.y,dimW,canExecute(),128);
                break;
            }
        }
    }
}
static void drawPie() {
    gradientMapToolRow={};gradientStyleRow=gradientStyleGroup={};
    auto* draw=ImGui::GetWindowDrawList();
    ImVec2 pos=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
    pieCenter={pos.x+size.x*.5f,pos.y+size.y*.5f};
    if((panelKind==2 || menuToolsVisible()) && size.x>700*scale)pieCenter.x=pos.x+std::max(size.x*.5f,std::min(650*scale,size.x-270*scale));
    if(panelKind==4)pieCenter.x=pos.x+270*scale;
    if(pieAnchorX>=0)pieCenter.x=pos.x+pieAnchorX;
    if(clipboardChoice.waiting || clipboardChoice.active){
        holdRows={};labelRows={};capsRows={};quickRows={};toolRow={};tableToolRow={};newTextToolRow={};dimensionToolRow={};pieReady=false;pieAnimating=false;
        pieFrameOpacity=clipboardChoice.active && IsWindowVisible(window) && !holdFinished?1.f:0.f;
        if(clipboardChoice.active)clipboardChoice.draw(pieCenter,scale,canExecute() && taskRecovery.empty() && !holdFinished);
        return;
    }
    if (!pieStarted) pieStarted=GetTickCount64();
    float elapsed=previewAnimationMs>=0?previewAnimationMs:selfTest?60.f:float(GetTickCount64()-pieStarted);
    const float fac=pieAnimation(elapsed);
    pieAnimating=fac<1;
    // A sent hide/release may arrive during rendering. A late draw must not
    // restore opacity after that transition while the backend closes HWND.
    // SetWindowPos(SWP_SHOWWINDOW), our production entry, need not deliver
    // WM_SHOWWINDOW. Query the HWND instead of relying on that message's cache.
    pieFrameOpacity=IsWindowVisible(window) && !holdFinished?fac:0.f;
    if(canvasShape.active()){
        canvasShape.draw(pos,size);
        return;
    }
    if(menuToolsVisible()) {
        holdRows={};labelRows={};capsRows={};quickRows={};toolRow={};tableToolRow={};newTextToolRow={};dimensionToolRow={};pieReady=false;
        const bool localEditing=allowed || (capable && showingTextProof());
        const HWND foreground=GetForegroundWindow(),owner=GetWindow(window,GW_OWNER);
        DWORD foregroundPid=0;
        GetWindowThreadProcessId(foreground,&foregroundPid);
        const bool hostForeground=selfTest || foregroundPid==GetCurrentProcessId() ||
            (owner && IsWindowEnabled(owner) && (foreground==owner ||
             (GetAncestor(foreground,GA_ROOTOWNER)==owner && (GradientNavigation::windowClass(foreground,L"OWL.Dock") ||
                GradientNavigation::windowClass(foreground,L"OWL.DocumentWindow")))));
        menuTools.draw(scale,pieCenter,localEditing && !busyFeedback && !inputFocused && !maskPreviewStarted,hostForeground,photoshopPasteboardColor());
        if(!selfTest && !editorColors.sampleWindow)menuTools.applyCanvasCursor(window);
        if(menuTools.mode!="typeset")drawFooter({menuTools.error},pos.y+size.y-60*scale);
        return;
    }
    if(toolEnabled(0) && !shapeExclusiveEditor() && !shapeEyedropActive && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
        ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyShift && !ImGui::GetIO().KeySuper &&
        !(GetAsyncKeyState(VK_CAPITAL)&0x8000) && ImGui::IsKeyPressed(ImGuiKey_F,false))menuTools.open("search");
    const float rowHeight=figmaWidgetHeight*scale,padding=figmaPadding*scale,rounding=ImGui::GetStyle().FrameRounding;
    const ImGuiKey numberKeys[]={ImGuiKey_4,ImGuiKey_None,ImGuiKey_8,ImGuiKey_2};
    const ImGuiKey keypadKeys[]={ImGuiKey_Keypad4,ImGuiKey_None,ImGuiKey_Keypad8,ImGuiKey_Keypad2};
    // Direction accelerators are local to an open pie, never global PS keys.
    if (canExecute() && !shapeExclusiveEditor() && !holdFinished && !ImGui::GetIO().KeyCtrl &&
        !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyShift && !ImGui::GetIO().KeySuper) {
        for (int i:{0,2,3}) if (rowVisible(i) && rowEnabled(i) &&
            (ImGui::IsKeyPressed(numberKeys[i],false) || ImGui::IsKeyPressed(keypadKeys[i],false))) {
            holdFinished=true;send(rowAction(i));break;
        }
    }
    std::array<ImVec2,4> offsets{};
    RECT shapeAnchor{};
    holdRows={};labelRows={};quickRows={};
    for (int i=0;i<4;++i) {
        if (!rowVisible(i)) continue;
        float width=i==1?(14+labelColumns()*21)*scale:basicLabelExtent(i).x+basicTextOffset()+figmaBasicRightPadding*scale;
        float height=i==1?(14+labelRowCount()*21)*scale:rowHeight;
        // Each primary group uses its centre on the same circle. Peripheral
        // controls attach to that group after these anchors have been laid out.
        const float radius=menuRadialRadius*scale;
        offsets[i]=i==0?ImVec2(-radius,0):i==1?ImVec2(0,radius):
            ImVec2((i==2?-1.f:1.f)*width*.5f,-radius);
        if(i==0 && panelKind!=4){
            const float side=shapePanelRight?-1.f:1.f;
            offsets[0]={side*radius,0};
            const float anchorX=pieCenter.x-side*radius;
            shapeAnchor={LONG(std::lround(anchorX-width*.5f)),LONG(std::lround(pieCenter.y-height*.5f)),
                LONG(std::lround(anchorX+width*.5f)),LONG(std::lround(pieCenter.y+height*.5f))};
        }
        ImVec2 a={pieCenter.x+offsets[i].x-width*.5f,pieCenter.y+offsets[i].y-height*.5f};
        holdRows[i]={LONG(std::lround(a.x)),LONG(std::lround(a.y)),LONG(std::lround(a.x+width)),LONG(std::lround(a.y+height))};
        if(i==0 && panelKind==4)shapeAnchor=holdRows[0];
        // Both sort segments share one pixel seam even with fractional glyph widths.
        if(i==2)holdRows[i].right=LONG(std::lround(pieCenter.x));
        if(i==3)holdRows[i].left=LONG(std::lround(pieCenter.x));
    }
    if (rowVisible(1)) {
        auto r=holdRows[1];
        for (int i=0;i<labelCount;++i) labelRows[i]={LONG(r.left+(7+(i%labelColumns())*21)*scale),LONG(r.top+(7+(i/labelColumns())*21)*scale),
            LONG(r.left+(7+(i%labelColumns()+1)*21)*scale),LONG(r.top+(7+(i/labelColumns()+1)*21)*scale)};
    }
    pieReady=!holdFinished;
    layoutSortSegments();
    // A canvas tool always starts with a plain tool selection. Never render
    // the selected layer's fill editor during a canvas menu refresh.
    if(panelKind!=1)drawShapeEditor(shapeAnchor);
    const bool editing=shapeExclusiveEditor() || shapeReturning ||
        ((shapePanelVisible() || shapeDefaultMaskVisible()) && (shapeEditor.dirty || maskPreviewStarted));
    shapeToolRows={};
    if(editing){holdRows={};labelRows={};quickRows={};capsRows={};}
    drawRecentPresets();
    // Build final hit rectangles before sampling, independent of animation.
    if(!editing && panelKind!=4 && panelKind!=3 && layerAware)for(int group=0;group<2;++group)for(int n=0;n<quickColumns(group);++n){
        const int i=quickIndexAt(group,n);
        float x=pieCenter.x+(menuQuickGroupOffset+figmaDisplayIconWidth*n)*scale,y=pieCenter.y+quickGroupY(group)*scale;
        quickRows[i]={LONG(x),LONG(y),LONG(x+figmaDisplayIconWidth*scale),LONG(y+figmaDisplayWidgetHeight*scale)};}
    if(!editing){
        drawCapsBar();
        drawToolBar();
    }else {toolRow={};tableToolRow={};newTextToolRow={};dimensionToolRow={};}
    POINT cursor{};GetCursorPos(&cursor);
    if(!editing)drawShapeTools(cursor);
    if(window && shapeStyleReady && shapeToolsEnabled() && !editing && !pieAnimating && !holdFinished &&
       shapeToolRows.front().right && !GetPropW(window,canvasShapeProperty))
        SetPropW(window,canvasShapeProperty,window);
    int selected=holdActionAt(cursor);
    if(!preview.empty() && previewCapsHover>=0 && previewCapsHover<int(capsRows.size()) && capsEnabled(previewCapsHover))selected=40+previewCapsHover;
    if(!preview.empty() && previewQuickHover>=0 && previewQuickHover<int(quickRows.size()) && quickEnabled(previewQuickHover))selected=32+previewQuickHover;
    if(!preview.empty() && previewRecentHover>=0 && previewRecentHover<int(recentRows.size()) && shownPresets[previewRecentHover].available)selected=recentActionBase+previewRecentHover;
    if(!preview.empty() && previewActionHover>=0 && previewActionHover<4 && rowVisible(previewActionHover) && rowEnabled(previewActionHover))selected=previewActionHover;
    pendingHit=selected;
    auto captionX=[&](float textWidth) {
        const float centered=pieCenter.x-textWidth*.5f;
        return panelKind==4?std::min(centered,pieCenter.x+55*scale-textWidth):centered;
    };
    auto caption=[&](const char* text,float y) {
        auto extent=ImGui::CalcTextSize(text);
        ImVec2 at={roundf(captionX(extent.x)),roundf(y)};
        // A theme-colored second copy looks embossed on a transparent HWND.
        // Draw once with the same contrast as action labels.
        draw->AddText(at,tint(ImGuiCol_Text),text);
    };
    if(!editing)caption(panelTitle(),pieCenter.y-40*scale);
    // Blender's centre is a 12..19-unit annulus with a direction segment.
    const bool previewWorking=previewProgress.active && previewProgress.stage!="ready" && taskRecovery.empty();
    if(!editing || previewWorking)drawMenuRingBackground(draw,pieCenter,scale);
    if(previewWorking)activity::draw(draw,pieCenter,15.5f*scale,scale,tint(ImGuiCol_Border),tint(ImGuiCol_CheckMark),previewAnimationMs>=0?ULONGLONG(previewAnimationMs):GetTickCount64());
    else if(!editing && !holdFinished)drawMenuRingDirection(draw,pieCenter,scale,cursor,selected>=0);
    if(!editing || previewWorking)drawMenuRingOutline(draw,pieCenter,scale);
    for (int i=0;i<4;++i) {
        if (editing || !rowVisible(i)) continue;
        if(i>=2 && panelKind==2 && capsReady && layerAware)continue;
        int vertexStart=draw->VtxBuffer.Size;
        ImVec2 a={float(holdRows[i].left),float(holdRows[i].top)},b={float(holdRows[i].right),float(holdRows[i].bottom)};
        bool active=i==selected || (i==1 && selected>=4 && selected<4+labelCount);
        if (pinned && i!=1 && !pieAnimating && rowEnabled(i) && !holdFinished) {
            ImGui::SetCursorScreenPos(a);ImGui::PushID(200+i);
            if (ImGui::InvisibleButton("##pinned-action",{b.x-a.x,b.y-a.y})) {holdFinished=true;send(rowAction(i));}
            ImGui::PopID();
        }
        if(i<2){menuShadow::draw(draw,a,b,rounding,scale);draw->AddRectFilled(a,b,active?tint(ImGuiCol_HeaderHovered):tint(i==1?ImGuiCol_WindowBg:ImGuiCol_Button),rounding);draw->AddRect(a,b,tint(ImGuiCol_Border),rounding,0,scale);}
        else {
            draw->AddRectFilled(a,b,active?tint(ImGuiCol_HeaderHovered):tint(ImGuiCol_Button),rounding,i==2?ImDrawFlags_RoundCornersLeft:ImDrawFlags_RoundCornersRight);
            if(i==2)draw->AddLine({b.x,a.y},{b.x,b.y},tint(ImGuiCol_Border),scale);
        }
        if (i==1) {
            drawLabels();
        } else {
            icon(i,{a.x+figmaBasicLeftPadding*scale,a.y+(rowHeight-figmaBasicIconSize*scale)*.5f},active);
            float textY=roundf(a.y+(rowHeight-basicLabelSize())*.5f);
            draw->AddText(menuFont(MenuTextRole::Control),basicLabelSize(),{roundf(a.x+basicTextOffset()),textY},rowEnabled(i)?tint(ImGuiCol_Text):tint(ImGuiCol_TextDisabled),rowLabel(i));
        }
        // Keep hit regions at their final positions so fast gestures don't
        // accidentally select a different card while visual cards overlap.
        for (int v=vertexStart;v<draw->VtxBuffer.Size;++v) {
            draw->VtxBuffer[v].pos.x+=i>=2?0:roundf(offsets[i].x*(fac-1));
            draw->VtxBuffer[v].pos.y+=roundf(offsets[i].y*(fac-1));
        }
    }
    if(!editing && panelKind==2 && capsReady && layerAware && rowVisible(2)){
        auto drawSortGroup=[&](int first,int last,RECT group){
        MenuControls::surface(draw,{float(group.left),float(group.top)},{float(group.right),float(group.bottom)},scale);
        for(int n=first;n<=last;++n){
            const int action=n<2?n+2:n+43;
            const RECT r=n<2?holdRows[n+2]:capsRows[n+3];
            const bool enabled=n<2?rowEnabled(n+2):capsEnabled(n+3),active=enabled && selected==action;
            const ImVec2 a={float(r.left),float(r.top)},b={float(r.right),float(r.bottom)};
            MenuControls::segment(draw,a,b,n==first,n==last,active,scale);
            const ImU32 ink=tint(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled);
            const float height=b.y-a.y;
            const ImVec2 at={a.x+figmaBasicLeftPadding*scale,a.y+(height-figmaBasicIconSize*scale)*.5f};
            if(n<2)drawFigmaSortIcon(draw,n+2,at,figmaBasicIconSize*scale,ink);
            else drawStyledMenuIcon(draw,n+7,at,figmaBasicIconSize*scale,ink,tint(active?ImGuiCol_HeaderHovered:ImGuiCol_Button));
            draw->AddText(menuFont(MenuTextRole::Control),basicLabelSize(),{a.x+basicTextOffset(),roundf(a.y+(height-basicLabelSize())*.5f)},ink,n<2?rowLabel(n+2):capsKeys[n+3]);
            if(pinned && !pieAnimating && enabled && !holdFinished){
                ImGui::SetCursorScreenPos({a.x+(n>first?scale:0),a.y});ImGui::PushID(460+n);
                if(ImGui::InvisibleButton("##reorder",{b.x-a.x-(n>first?scale:0)-(n<last?scale:0),b.y-a.y})){
                    holdFinished=true;send(n<2?rowAction(n+2):capsActions[n+3]);
                }
                ImGui::PopID();
            }
        }
        MenuControls::outline(draw,{float(group.left),float(group.top)},{float(group.right),float(group.bottom)},scale);
        };
        drawSortGroup(0,3,tipGroupRect(2));
    }
    else if(!editing && rowVisible(2) && rowVisible(3)) {
        const auto left=holdRows[2],right=holdRows[3];
        ImVec2 a={float(left.left),float(left.top)},b={float(right.right),float(right.bottom)};
        a.y+=roundf(offsets[2].y*(fac-1));b.y+=roundf(offsets[3].y*(fac-1));
        // Both outer ends expand from their own centre; outline joins them at rest.
        draw->AddRect(a,b,tint(ImGuiCol_Border),rounding,0,scale);
    }
    if(!editing)drawQuickGroups(selected,fac);
    // Keep the pie clean: omit routine document/layer/preview status cards and only surface real errors.
    std::vector<std::string> messages;
    if(shapeEditor.ready() && shapeEditor.copyFailed)messages.push_back("剪贴板暂时不可用，未复制颜色");
    if(!taskRecovery.empty())messages.push_back(taskRecovery);
    else if(taskHasResult && taskFailed)messages.push_back(taskStatus()+(!taskError.empty()?"\n"+taskError:""));
    else if(!interactionError.empty())messages.push_back(interactionError);
    const bool syncWaiting=!editing && menuLayerSyncWaiting();
    if(syncWaiting && messages.empty()){
        if(menuSyncPhase=="failed"){
            const std::string msg=menuSyncMessage.empty()?std::string("图层状态读取超时，可点下方重新读取"):menuSyncMessage;
            requireText(msg);messages.push_back(msg);
        }else if(menuSyncPhase=="retrying" || menuSyncPhase=="reading"){
            const std::string msg=menuSyncMessage.empty()?std::string("正在同步 Photoshop 图层状态…"):menuSyncMessage;
            requireText(msg);messages.push_back(msg);
        }else if(menuOpenedAt && GetTickCount64()-menuOpenedAt>=350){
            const std::string msg="正在读取 Photoshop 图层状态…";
            requireText(msg);messages.push_back(msg);
        }
    }
    float clearFooter=pieCenter.y+116.f*scale;
    if(!editing){
        for(const RECT* group:{&holdRows[1],&capsRows[0],&capsRows[9],&capsRows[10]}){
            if(!IsRectEmpty(group))clearFooter=std::max(clearFooter,group->bottom+quickGroupGap*scale);
        }
    }
    drawFooter(messages,clearFooter,panelKind==4,
        !editing && !inputFocused && panelKind!=3 && !taskBusy && !busyFeedback && !maskPreviewStarted && !gradientLaunching);
    menuSyncRetryBounds={};
    if(syncWaiting && menuSyncPhase=="failed" && menuSyncRetryable && !pieAnimating){
        const char* retryLabel="重新读取 (R)";
        requireText(retryLabel);
        const float btnW=ImGui::CalcTextSize(retryLabel).x+2.f*figmaPadding*scale+12.f*scale;
        const float btnH=menuShortcutHeight*scale;
        const float baseY=footerBounds.w>0.f?footerBounds.w+4.f*scale:clearFooter+4.f*scale;
        const float btnX=roundf(std::clamp(pieCenter.x-btnW*.5f,pos.x+8.f*scale,pos.x+size.x-btnW-8.f*scale));
        const float btnY=roundf(std::min(baseY,pos.y+size.y-btnH-6.f*scale));
        ImGui::SetCursorScreenPos({btnX,btnY});
        const bool keyRetry=!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_R,false);
        if(MenuControls::button(retryLabel,scale,true,btnH,btnW) || keyRetry){
            menuSyncPhase="reading";
            menuSyncMessage="正在重新读取 Photoshop 图层状态…";
            menuSyncRetryable=false;
            requireText(menuSyncMessage);
            send("menu.context.retry");
        }
        menuSyncRetryBounds={LONG(btnX),LONG(btnY),LONG(std::ceil(btnX+btnW)),LONG(std::ceil(btnY+btnH))};
    }
    const int tipAction=shapeEditor.ready() && shapeTipCandidate>=200?shapeTipCandidate:actionTipText(selected)?selected:-1;
    const bool ownEditorTip=tipAction>=200 && tipAction<200+shapeTipCount && shapeEditor.ready();
    const bool showTip=!pieAnimating && !holdFinished && !inputFocused && !ImGui::IsAnyItemActive() && (ownEditorTip || canExecute());
    const int displayed=!preview.empty()?(showTip?tipAction:-1):hoverTip.update(tipAction,tipFamily(tipAction),GetTickCount64(),tipGapAt(hoverTip.shown,cursor),showTip);
    if(displayed>=0)drawActionTip(displayed);else tipVisual.reset();
    // Commit ONLY controls that are actually visible on this frame so canvas
    // eyedropping matches the rendered UI with zero ghost/corridor dead zones.
    shapeMenuSurface.clear();
    const LONG surfacePad=LONG(std::ceil(2*scale));
    const LONG seamGap=LONG(std::ceil((menuPanelGap+quickGroupGap+2)*scale));
    shapeMenuSurface.addRect(shapeEditor.channelBounds,surfacePad);
    shapeMenuSurface.addRect(shapeEditor.bounds,surfacePad);
    shapeMenuSurface.addRect(shapeEditor.maskBounds,surfacePad);
    shapeMenuSurface.addRect(shapeModeBounds,surfacePad);
    shapeMenuSurface.addRect(gradientPasteBounds,surfacePad);
    shapeMenuSurface.addRect(settingsButtonBounds,surfacePad);
    shapeMenuSurface.addRect(menuSyncRetryBounds,surfacePad);
    shapeMenuSurface.addHSeam(shapeModeBounds,shapeEditor.bounds,seamGap,surfacePad);
    shapeMenuSurface.addHSeam(shapeEditor.channelBounds,shapeEditor.bounds,seamGap,surfacePad);
    shapeMenuSurface.addVSeam(shapeEditor.channelBounds,shapeModeBounds,seamGap,surfacePad);
    shapeMenuSurface.addVSeam(shapeEditor.bounds,shapeEditor.maskBounds,seamGap,surfacePad);
    if(!editing){
        shapeMenuSurface.addRect(toolRow,surfacePad);
        shapeMenuSurface.addRect(tableToolRow,surfacePad);
        shapeMenuSurface.addRect(newTextToolRow,surfacePad);
        shapeMenuSurface.addRect(dimensionToolRow,surfacePad);
        shapeMenuSurface.addRect(gradientMapToolRow,surfacePad);
        shapeMenuSurface.addRect(gradientStyleGroup,surfacePad);
        for(const auto& r:holdRows)shapeMenuSurface.addRect(r,surfacePad);
        for(const auto& r:labelRows)shapeMenuSurface.addRect(r,surfacePad);
        for(const auto& r:quickRows)shapeMenuSurface.addRect(r,surfacePad);
        for(const auto& r:capsRows)shapeMenuSurface.addRect(r,surfacePad);
        for(const auto& r:shapeToolRows)shapeMenuSurface.addRect(r,surfacePad);
        shapeMenuSurface.addVSeam(shapeEditor.bounds,capsRows[10],seamGap,surfacePad);
        shapeMenuSurface.addHSeam(shapeEditor.maskBounds,capsRows[10],seamGap,surfacePad);
        const auto titleSize=ImGui::CalcTextSize(panelTitle());
        const float titleX=roundf(captionX(titleSize.x)),titleY=roundf(pieCenter.y-40*scale);
        shapeMenuSurface.addRect({LONG(titleX),LONG(titleY),LONG(std::ceil(titleX+titleSize.x)),LONG(std::ceil(titleY+titleSize.y))},surfacePad);
    }
    if(!editing || previewWorking){
        shapeMenuSurface.ringVisible=true;
        shapeMenuSurface.ringCenter=pieCenter;
        shapeMenuSurface.ringRadius=19.f*scale+float(surfacePad);
    }
    syncShapeCanvasSample();
}
static void drawBusyFeedback() {
    hoverTip.reset();tipVisual.reset();
    busyFeedback=true;quickRows={};capsRows={};
    pieReady=false;pieAnimating=false;holdRows={};labelRows={};renderedHit=pendingHit=-1;
    auto* draw=ImGui::GetWindowDrawList();
    const auto pos=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
    pieCenter={pos.x+size.x*.5f,pos.y+size.y*.5f};
    if(panelKind==2 && size.x>700*scale)pieCenter.x=pos.x+std::max(size.x*.5f,std::min(650*scale,size.x-270*scale));
    if(pieAnchorX>=0)pieCenter.x=pos.x+pieAnchorX;
    if (!feedbackStarted) feedbackStarted=GetTickCount64();
    float fade=selfTest?1.f:pieAnimation(float(GetTickCount64()-feedbackStarted));
    pieFrameOpacity=IsWindowVisible(window) && !holdFinished?fade:0.f;
    drawMenuRingBackground(draw,pieCenter,scale);
    if (taskBusy) {
        activity::draw(draw,pieCenter,15.5f*scale,scale,tint(ImGuiCol_Border),tint(ImGuiCol_CheckMark),
            previewAnimationMs>=0?ULONGLONG(previewAnimationMs):GetTickCount64());
    } else if (taskHasResult) {
        if (taskFailed) {
            draw->AddLine({pieCenter.x-5*scale,pieCenter.y-5*scale},{pieCenter.x+5*scale,pieCenter.y+5*scale},tint(ImGuiCol_Text),2*scale);
            draw->AddLine({pieCenter.x-5*scale,pieCenter.y+5*scale},{pieCenter.x+5*scale,pieCenter.y-5*scale},tint(ImGuiCol_Text),2*scale);
        } else {
            draw->AddLine({pieCenter.x-6*scale,pieCenter.y},{pieCenter.x-2*scale,pieCenter.y+4*scale},tint(ImGuiCol_CheckMark),2*scale);
            draw->AddLine({pieCenter.x-2*scale,pieCenter.y+4*scale},{pieCenter.x+6*scale,pieCenter.y-5*scale},tint(ImGuiCol_CheckMark),2*scale);
        }
    }
    draw->AddCircle(pieCenter,12*scale,tint(ImGuiCol_Border),40,scale);
    draw->AddCircle(pieCenter,19*scale,tint(ImGuiCol_Border),40,scale);
    std::vector<std::string> busyMessages;
    if(!taskRecovery.empty())busyMessages.push_back(taskRecovery);
    else if(taskHasResult && taskFailed)busyMessages.push_back(taskStatus()+(!taskError.empty()?"\n"+taskError:""));
    drawFooter(busyMessages,pieCenter.y+32*scale,false,false,true);
}
static void drawMenu() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
    ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    // The chooser is bound to a new backend-verified target. An earlier busy
    // snapshot may still be in the renderer queue. Keep the chooser pending
    // while busy and replace the terminal feedback as soon as it clears.
    const bool clipboardReady=holdMode && clipboardChoice.active && !taskBusy && taskRecovery.empty() && !maskPreviewStarted;
    const bool typesetReady=retainTypesetOnCompletion && !taskBusy && !taskFailed && taskRecovery.empty() && !maskPreviewStarted;
    // The style query is a protected Photoshop operation. Its busy snapshot
    // must not displace the editor or leave the generic spinner on screen.
    const bool canvasReading=canvasShape.current() && taskRecovery.empty() && !taskFailed && !maskPreviewStarted;
    if((clipboardReady || typesetReady || (canvasReading && !taskBusy)) && busyFeedback){
        busyFeedback=taskHasResult=taskFailed=false;
        completionStarted=0;notice.clear();taskError.clear();previewProgress.clear();
    }
    const bool feedback=!canvasReading && ((taskBusy && !showingTextProof()) || busyFeedback);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,holdMode || feedback?0.f:scale);
    ImGui::Begin("##menu",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|((holdMode || feedback)?ImGuiWindowFlags_NoBackground:0));
    ImGui::PopStyleVar();
    if (feedback) {drawBusyFeedback();ImGui::End();return;}
    if (holdMode) {drawPie();ImGui::End();return;}
    {MenuTextStyle text(MenuTextRole::Control);
    ImGui::TextWrapped("%s",taskStatus().c_str());
    if (contextMode) {
        contextItems();
    } else {
        ImGui::TextDisabled("%s",panelTitle());ImGui::SameLine();ImGui::TextDisabled("QUICK MENU");
        if (panelKind!=3 && !holdMode) {
            ImGui::SetNextItemWidth(-1);
            if (focusSearch) {ImGui::SetKeyboardFocusHere();focusSearch=false;}
            if (ImGui::InputTextWithHint("##search","搜索操作…",search,sizeof(search))) selection=0;
        }
        ImGui::Separator();std::array<int,4> results{};int count=0;
        for (int i=0;i<4;++i) {
            if (rowVisible(i) && matches(i,search)) results[count++]=i;
        }
        if (count && !holdMode) {
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) selection=(selection+1)%count;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) selection=(selection+count-1)%count;
            selection=std::clamp(selection,0,count-1);
        }
        bool popupOpen=ImGui::IsPopupOpen("context");
        if (!holdMode && count && rowEnabled(results[selection]) && !popupOpen && ImGui::IsKeyPressed(ImGuiKey_Enter,false)) send(rowAction(results[selection]));
        // Quick-menu keyboard navigation is explicit. Letting Selectable also
        // receive ImGui nav activation can dispatch a second, different row.
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav,true);
        ImGui::BeginDisabled(!canExecute());
        holdRows={};
        for (int r=0;r<count;++r) {
            int i=results[r];ImVec2 pos=ImGui::GetCursorScreenPos();
            ImGui::PushID(i);ImGui::BeginDisabled(!rowEnabled(i));
            POINT cursor{};GetCursorPos(&cursor);
            RECT row={static_cast<LONG>(pos.x),static_cast<LONG>(pos.y),
                static_cast<LONG>(pos.x+ImGui::GetContentRegionAvail().x),static_cast<LONG>(pos.y+27*scale)};
            bool highlighted=holdMode?PtInRect(&row,cursor):selection==r;
            if (ImGui::Selectable("##row",highlighted,0,{0,27*scale}) && !holdMode) send(rowAction(i));
            ImVec2 minimum=ImGui::GetItemRectMin(),maximum=ImGui::GetItemRectMax();
            holdRows[i]={static_cast<LONG>(minimum.x),static_cast<LONG>(minimum.y),static_cast<LONG>(maximum.x),static_cast<LONG>(maximum.y)};
            if (i==3) bottomRow={pos.x+70*scale,pos.y+13*scale};
            if (!holdMode && ImGui::IsItemHovered() && (ImGui::GetIO().MouseDelta.x!=0 || ImGui::GetIO().MouseDelta.y!=0)) selection=r;
            icon(i,{pos.x+figmaBasicLeftPadding*scale,pos.y+(27-figmaBasicIconSize)*scale*.5f},highlighted);auto* draw=ImGui::GetWindowDrawList();
            draw->AddText(menuFont(MenuTextRole::Control),basicLabelSize(),{pos.x+basicTextOffset(),pos.y+(27*scale-basicLabelSize())*.5f},tint(rowEnabled(i)?ImGuiCol_Text:ImGuiCol_TextDisabled),rowLabel(i));
            ImGui::EndDisabled();ImGui::PopID();
        }
        ImGui::EndDisabled();
        if (!count) ImGui::TextDisabled(panelKind==3?"输入框编辑中，图层操作已暂停":"没有匹配的操作");
        if (inputFocused && panelKind!=3) ImGui::TextDisabled("输入框仍有焦点，图层操作已暂停");
        ImGui::Separator();if (!holdMode && ImGui::MenuItem("后台管理…")) send("control");
        ImGui::PopItemFlag();
        ImGui::TextDisabled("%s",document.c_str());
        if (!notice.empty()) { ImGui::PushTextWrapPos();ImGui::TextColored(ImGui::GetStyle().Colors[ImGuiCol_Text],"%s",notice.c_str());ImGui::PopTextWrapPos(); }
        if (!holdMode && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (rightHide || !ImGui::IsAnyItemHovered()) send("hide");else ImGui::OpenPopup("context");
        }
        if (ImGui::BeginPopup("context")) {contextItems();ImGui::EndPopup();}
    }
    if (contextMode && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) send("hide");
    }
    ImGui::End();
}
