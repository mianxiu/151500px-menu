// Shared Caps/tool surfaces and widgets; inherit the current PS palette.
namespace MenuControls {
enum class Emphasis {Accent,Neutral};
inline constexpr ImGuiCol primaryFill=ImGuiCol_TabDimmed;
inline constexpr ImGuiCol primaryHover=ImGuiCol_TabDimmedSelected;
inline constexpr ImGuiCol primaryActive=ImGuiCol_TabDimmedSelectedOverline;
inline constexpr ImGuiCol primaryText=ImGuiCol_NavWindowingHighlight;
inline constexpr ImGuiCol warningText=ImGuiCol_PlotHistogramHovered;
inline void tip(const char* text,float scale,const ImRect* bounds=nullptr);
inline void drawControlIcon(ImDrawList* draw,int icon,ImVec2 position,float size,ImU32 ink,ImU32 surface){
    drawStyledMenuIcon(draw,icon,position,size,ink,surface);
}
inline float controlIconSize(float width,float height,float scale){
    return std::max(scale,std::min(menuIconContent*scale,std::min(width,height)-2*menuCompactGap*scale));
}
inline void iconText(ImDrawList* draw,ImVec2 at,float height,int icon,const char* label,ImFont* font,
                     float scale,ImU32 ink,ImU32 surface){
    const float size=figmaBasicIconSize*scale;
    drawControlIcon(draw,icon,{at.x+figmaBasicLeftPadding*scale,std::round(at.y+(height-size)*.5f)},size,ink,surface);
    draw->AddText(font,font->LegacySize,{at.x+(figmaBasicLeftPadding+figmaBasicIconSize+figmaBasicIconGap)*scale,
        std::round(at.y+(height-font->LegacySize)*.5f)},ink,label);
}
inline void surface(ImDrawList* draw,ImVec2 a,ImVec2 b,float scale,bool shadow=true) {
    const auto rounding=ImGui::GetStyle().FrameRounding;
    if(shadow)menuShadow::draw(draw,a,b,rounding,scale);
    draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_Button),rounding);
}
inline void outline(ImDrawList* draw,ImVec2 a,ImVec2 b,float scale) {
    draw->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_Border),ImGui::GetStyle().FrameRounding,0,menuControlBorder*scale);
}
inline void panelFrame(ImDrawList* draw,ImVec2 a,ImVec2 b,float scale) {
    draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_WindowBg),ImGui::GetStyle().FrameRounding);
    const float inset=menuControlBorder*scale*.5f;
    outline(draw,{a.x+inset,a.y+inset},{b.x-inset,b.y-inset},scale);
}
struct SliderKnot { float ratio, value; };
struct SliderScale {
    const SliderKnot* knots=nullptr;
    int count=0;
    float step=0.f;
    bool valid() const {return knots && count>=2;}
    float ratioFromValue(float value) const {
        if(!valid())return 0.f;
        if(value<=knots[0].value)return knots[0].ratio;
        for(int i=1;i<count;++i){
            if(value<=knots[i].value){
                const float span=knots[i].value-knots[i-1].value;
                const float part=span>0.f?(value-knots[i-1].value)/span:0.f;
                return knots[i-1].ratio+(knots[i].ratio-knots[i-1].ratio)*part;
            }
        }
        return knots[count-1].ratio;
    }
    float valueFromRatio(float ratio) const {
        if(!valid())return 0.f;
        if(ratio<=knots[0].ratio)return knots[0].value;
        for(int i=1;i<count;++i){
            if(ratio<=knots[i].ratio){
                const float span=knots[i].ratio-knots[i-1].ratio;
                const float part=span>0.f?(ratio-knots[i-1].ratio)/span:0.f;
                const float mapped=knots[i-1].value+(knots[i].value-knots[i-1].value)*part;
                return step>0.f?std::round(mapped/step)*step:mapped;
            }
        }
        return knots[count-1].value;
    }
};
inline bool labeledSliderRail(const char* label,const char* id,float& value,float maximum,const char* format,
                              ImGuiSliderFlags flags,float railHeight,float labelSpace,ImRect& rail,float minimum=0.f,
                              const SliderScale* customScale=nullptr) {
    const auto origin=ImGui::GetCursorScreenPos();
    const auto width=ImGui::CalcItemWidth(),height=ImGui::GetFrameHeight();
    const auto field=ImGui::GetID(id);
    const bool ctrlClick=ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        ImGui::IsMouseHoveringRect({origin.x+labelSpace,origin.y},{origin.x+width,origin.y+height});
    const bool editing=ImGui::TempInputIsActive(field) ||
        (GImGui->NavActivateId==field && (GImGui->NavActivateFlags&ImGuiActivateFlags_PreferInput)) || ctrlClick;
    auto* draw=ImGui::GetWindowDrawList();
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos({origin.x+labelSpace,origin.y});
    ImGui::SetNextItemWidth(width-labelSpace);
    const int first=draw->VtxBuffer.Size;
    if(!editing)ImGui::PushStyleColor(ImGuiCol_Text,ImU32(0));
    bool changed=false;
    if(!editing && customScale && customScale->valid()){
        float ratio=customScale->ratioFromValue(value);
        const ImGuiSliderFlags railFlags=(flags & ~ImGuiSliderFlags_Logarithmic)|ImGuiSliderFlags_NoRoundToFormat|ImGuiSliderFlags_AlwaysClamp;
        if(ImGui::SliderFloat(id,&ratio,0.f,1.f,"%.4f",railFlags)){
            const float mapped=std::clamp(customScale->valueFromRatio(ratio),minimum,maximum);
            if(mapped!=value){value=mapped;changed=true;}
        }
    } else {
        changed=ImGui::SliderFloat(id,&value,minimum,maximum,format,flags);
    }
    if(!editing)ImGui::PopStyleColor();
    rail={ImGui::GetItemRectMin(),ImGui::GetItemRectMax()};
    if(!editing){
        const float centre=origin.y+height*.5f,factor=railHeight/std::max(1.f,height);
        for(int i=first;i<draw->VtxBuffer.Size;++i)
            draw->VtxBuffer[i].pos.y=centre+(draw->VtxBuffer[i].pos.y-centre)*factor;
    }
    ImGui::EndGroup();
    const float textY=std::round(origin.y+(height-ImGui::GetFontSize())*.5f);
    draw->AddText({origin.x,textY},ImGui::GetColorU32(ImGuiCol_Text),label);
    return changed;
}
inline void segment(ImDrawList* draw,ImVec2 a,ImVec2 b,bool first,bool last,bool highlighted,float scale,bool vertical=false,ImGuiCol fill=ImGuiCol_ButtonHovered) {
    if(highlighted)draw->AddRectFilled(a,b,ImGui::GetColorU32(fill),ImGui::GetStyle().FrameRounding,
        first && last?ImDrawFlags_RoundCornersAll:first?(vertical?ImDrawFlags_RoundCornersTop:ImDrawFlags_RoundCornersLeft):last?(vertical?ImDrawFlags_RoundCornersBottom:ImDrawFlags_RoundCornersRight):ImDrawFlags_RoundCornersNone);
    if(!first)draw->AddLine(a,vertical?ImVec2{b.x,a.y}:ImVec2{a.x,b.y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
}
inline ImU32 quickSegment(ImDrawList* draw,ImVec2 a,ImVec2 b,bool first,bool last,
                          bool hover,float scale,bool selected=false){
    const ImGuiCol fill=selected?ImGuiCol_Header:hover?ImGuiCol_HeaderHovered:ImGuiCol_Button;
    segment(draw,a,b,first,last,hover || selected,scale,false,fill);
    return ImGui::GetColorU32(fill);
}
struct PanelStyle {
    bool stableVisual;
    static float padding(float scale,bool compact=false){return (compact?menuDenseGap:menuControlPadding)*scale;}
    explicit PanelStyle(float scale,bool compact=false,bool stableVisual=false,bool propertyPanel=false):stableVisual(stableVisual) {
        const float padding=PanelStyle::padding(scale,compact);
        const float gap=(compact?menuDenseGap:menuPanelGap)*scale;
        ImGui::PushFont(compact?menuFont(MenuTextRole::Shortcut):menuFont(MenuTextRole::Control));
        const float textInset=compact?menuDenseGap:propertyPanel?menuControlPadding:menuControlTextInset;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{textInset*scale,std::max(0.f,((compact?menuShortcutHeight:menuControlHeight)*scale-ImGui::GetFontSize())*.5f)});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,menuControlBorder*scale);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize,menuControlBorder*scale);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,ImGui::GetStyle().FrameRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{padding,padding});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{gap,gap});
        if(stableVisual)ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha,1.f);
    }
    ~PanelStyle(){ImGui::PopStyleVar(stableVisual?7:6);ImGui::PopFont();}
};
struct PropertyRowSpacing {
    explicit PropertyRowSpacing(float scale){ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{menuPanelGap*scale,menuCompactGap*scale});}
    ~PropertyRowSpacing(){ImGui::PopStyleVar();}
};
struct CompactInspectorStyle {
    explicit CompactInspectorStyle(float scale){
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{5.f*scale,std::max(0.f,(22.f*scale-ImGui::GetFontSize())*.5f)});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6.f*scale,5.f*scale});
    }
    ~CompactInspectorStyle(){ImGui::PopStyleVar(2);}
};
struct CompactToolRailStyle {
    explicit CompactToolRailStyle(float scale){
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{3.f*scale,4.f*scale});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{4.f*scale,4.f*scale});
    }
    ~CompactToolRailStyle(){ImGui::PopStyleVar(2);}
};
struct LayerListStyle {
    LayerListStyle(){
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0.f,0.f});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0.f,0.f});
    }
    ~LayerListStyle(){ImGui::PopStyleVar(2);}
};
struct CharacterRibbonStyle {
    explicit CharacterRibbonStyle(float scale){
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{8.f*scale,7.f*scale});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{menuPanelGap*scale,menuCompactGap*scale});
    }
    ~CharacterRibbonStyle(){ImGui::PopStyleVar(2);}
};
inline bool beginCharacterRibbonTable(const char* id,int columns,float scale){
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,{9.f*scale,0.f});
    const ImGuiTableFlags flags=ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_BordersInnerV|
        ImGuiTableFlags_NoPadOuterX|ImGuiTableFlags_NoSavedSettings|ImGuiTableFlags_NoHostExtendX;
    if(!ImGui::BeginTable(id,columns,flags)){
        ImGui::PopStyleVar();
        return false;
    }
    if(columns==4){
        ImGui::TableSetupColumn("##c0",ImGuiTableColumnFlags_WidthStretch,0.88f);
        ImGui::TableSetupColumn("##c1",ImGuiTableColumnFlags_WidthStretch,1.12f);
        ImGui::TableSetupColumn("##c2",ImGuiTableColumnFlags_WidthStretch,0.96f);
        ImGui::TableSetupColumn("##c3",ImGuiTableColumnFlags_WidthStretch,1.04f);
    }
    return true;
}
inline void endCharacterRibbonTable(){
    ImGui::EndTable();
    ImGui::PopStyleVar();
}
struct ToolbarStyle {
    explicit ToolbarStyle(float height){
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{ImGui::GetStyle().FramePadding.x,
            std::max(0.f,(height-ImGui::GetFontSize())*.5f)});
    }
    ~ToolbarStyle(){ImGui::PopStyleVar();}
};
template<class Left,class Right>
void propertyPair(const char* id,float scale,bool compact,const Left& left,const Right& right,float leftWeight=1.f,float rightWeight=1.f,bool keepRow=false){
    const float gap=(compact?menuPanelGap:menuCompactGap)*scale;
    const float minimum=menuIconContent*scale+menuCompactGap*scale+ImGui::GetFrameHeight()+ImGui::CalcTextSize("沿用").x+
        2*ImGui::GetStyle().FramePadding.x;
    if(compact && !keepRow && ImGui::GetContentRegionAvail().x<2*minimum+gap){left();right();return;}
    if(compact)ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,{gap*.5f,0});
    const bool weighted=std::abs(leftWeight-rightWeight)>.001f;
    const ImGuiTableFlags flags=ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_NoSavedSettings|
        ImGuiTableFlags_NoHostExtendX|(compact?ImGuiTableFlags_NoPadOuterX:0);
    if(ImGui::BeginTable(id,2,flags)){
        if(weighted){
            ImGui::TableSetupColumn("##p0",ImGuiTableColumnFlags_WidthStretch,leftWeight);
            ImGui::TableSetupColumn("##p1",ImGuiTableColumnFlags_WidthStretch,rightWeight);
        }
        ImGui::TableNextColumn();left();
        ImGui::TableNextColumn();right();
        ImGui::EndTable();
    }
    if(compact)ImGui::PopStyleVar();
}
inline void buttonCursor() {
    if(!ImGui::IsItemHovered() || GetCapture())return;
    POINT at{};
    if(GetCursorPos(&at) && WindowFromPoint(at)==ImGui::GetWindowViewport()->PlatformHandleRaw)
        SetCursor(LoadCursorW(nullptr,IDC_HAND));
}
inline bool button(const char* label,float scale,bool compact=false,float height=0.f,float width=0.f) {
    const bool clicked=ImGui::Button(label,{width,height>0?height:(compact?menuShortcutHeight:menuControlHeight)*scale});
    buttonCursor();return clicked;
}
inline bool primaryButton(const char* label,float width=0.f,bool enabled=true,const char* disabledTip=nullptr) {
    enabled=enabled && !(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled);
    ImGui::BeginDisabled(!enabled);
    if(enabled){
        ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(primaryFill));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImGui::GetStyleColorVec4(primaryHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImGui::GetStyleColorVec4(primaryActive));
        ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(primaryText));
    }
    const bool clicked=ImGui::Button(label,{width,ImGui::GetFrameHeight()});
    if(enabled){ImGui::PopStyleColor(4);buttonCursor();}
    if(!enabled && disabledTip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled|ImGuiHoveredFlags_ForTooltip))
        tip(disabledTip,ImGui::GetStyle().FrameRounding/figmaCornerRadius);
    ImGui::EndDisabled();
    return clicked && enabled;
}
inline void fieldLabel(const char* label,float width) {
    const float left=ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);
    ImGui::SameLine();ImGui::SetCursorPosX(left+width);
}
inline bool number(const char* label,double& value,float width,float step,double low,double high,const char* format) {
    ImGui::SetNextItemWidth(width);
    return ImGui::DragScalar(label,ImGuiDataType_Double,&value,step,&low,&high,format,ImGuiSliderFlags_AlwaysClamp);
}
inline bool selectAllInput(const char* id,char* value,size_t capacity,float width=-1,bool autoFocus=false) {
    if(autoFocus)ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(width);
    const bool enter=ImGui::InputText(id,value,capacity,ImGuiInputTextFlags_AutoSelectAll|ImGuiInputTextFlags_EnterReturnsTrue);
    requireText(value);
    return enter;
}
inline bool clickNumber(const char* id,double& value,float width,float step,double low,double high,const char* format,
                        float scale,int editDecimals,ImGuiID& editId,bool& editFocus,char* editBuf,size_t editCap) {
    const ImGuiID itemId=ImGui::GetID(id);
    if(editId==itemId){
        const bool focusNow=editFocus;
        editFocus=false;
        const bool enter=selectAllInput(id,editBuf,editCap,width,focusNow);
        const bool esc=ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        const bool done=enter || ImGui::IsItemDeactivatedAfterEdit();
        const bool lost=ImGui::IsItemDeactivated();
        if(esc){
            editId=0;
            ImGui::ClearActiveID();
            return false;
        }
        if(done){
            char* endPtr=nullptr;
            const double parsed=std::strtod(editBuf,&endPtr);
            editId=0;
            if(endPtr && endPtr!=editBuf && std::isfinite(parsed)){
                const double next=std::clamp(parsed,low,high);
                if(std::abs(next-value)>1e-9){value=next;return true;}
            }
            return false;
        }
        if(lost)editId=0;
        return false;
    }
    const bool changed=number(id,value,width,step,low,high,format);
    if(ImGui::IsItemDeactivated() && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left,3.f*scale)){
        editId=itemId;
        editFocus=true;
        char dfmt[16];
        std::snprintf(dfmt,sizeof(dfmt),"%%.%df",std::clamp(editDecimals,0,4));
        std::snprintf(editBuf,editCap,dfmt,value);
    }
    return changed;
}
template<size_t N> bool choice(const char* label,const char* const (&names)[N],size_t& selected,const char* preview=nullptr) {
    if(!ImGui::BeginCombo(label,preview?preview:names[selected]))return false;
    const size_t previous=selected;
    for(size_t i=0;i<N;++i)if(ImGui::Selectable(names[i],i==selected))selected=i;
    ImGui::EndCombo();return selected!=previous;
}
inline bool input(const char* id,const char* hint,char* value,size_t capacity,Emphasis emphasis=Emphasis::Accent,float width=-1) {
    ImGui::SetNextItemWidth(width);
    if(emphasis==Emphasis::Neutral)ImGui::PushStyleColor(ImGuiCol_NavCursor,ImGui::GetStyleColorVec4(ImGuiCol_Border));
    const bool enter=ImGui::InputTextWithHint(id,hint,value,capacity,ImGuiInputTextFlags_EnterReturnsTrue);
    if(emphasis==Emphasis::Neutral)ImGui::PopStyleColor();
    requireText(value);
    return enter;
}
inline bool gridCellInput(const char* id,char* value,size_t capacity,ImVec2 size,float inset,float em,ImU32 ink,
                          bool allowNewline,bool multipleLines) {
    const auto& io=ImGui::GetIO();
    const ImGuiID owner=ImGui::GetID(id);
    const bool pressed=allowNewline && ImGui::GetActiveID()==owner && !io.KeySuper &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter,ImGuiInputFlags_None,ImGuiKeyOwner_Any) ||
         ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,ImGuiInputFlags_None,ImGuiKeyOwner_Any));
    bool altEnter=pressed && io.KeyAlt && !io.KeyCtrl && !io.KeyShift;
    const bool modifiedCommit=pressed && !io.KeyAlt && io.KeyCtrl!=io.KeyShift;
    const auto edit=[](ImGuiInputTextCallbackData* event){
        if(event->EventFlag==ImGuiInputTextFlags_CallbackCharFilter)return event->EventChar=='\n'?1:0;
        if(!*static_cast<const bool*>(event->UserData))return 0;
        const int start=std::min(event->SelectionStart,event->SelectionEnd);
        const int end=std::max(event->SelectionStart,event->SelectionEnd);
        const int at=start==end?event->CursorPos:start;
        if(start!=end)event->DeleteChars(start,end-start);
        event->InsertChars(at,"\n");
        event->SelectionStart=event->SelectionEnd=event->CursorPos;
        return 0;
    };
    ImGui::PushFont(menuFont(MenuTextRole::Body),em);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{inset,multipleLines?0.f:std::max(0.f,(size.y-ImGui::GetFontSize())*.5f)});
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_Text,ink);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,0.f);
    const bool enter=ImGui::InputTextMultiline(id,value,capacity,size,
        ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_NoUndoRedo|
        ImGuiInputTextFlags_CtrlEnterForNewLine|ImGuiInputTextFlags_CallbackAlways|ImGuiInputTextFlags_CallbackCharFilter,edit,&altEnter);
    ImGui::PopStyleColor(4);ImGui::PopStyleVar(4);ImGui::PopFont();
    return enter || modifiedCommit;
}
inline void propertyInput(const char* id,const char* hint,char* value,size_t capacity,const char* unit,float scale,float reserveRight=0.f) {
    const float available=std::max(1.f,ImGui::GetContentRegionAvail().x-reserveRight),gap=menuCompactGap*scale;
    float unitWidth;
    {
        MenuTextStyle text(MenuTextRole::Secondary);
        unitWidth=ImGui::CalcTextSize(unit).x;
    }
    const bool showUnit=unit && *unit && available>=unitWidth+gap+menuControlHeight*scale;
    input(id,hint,value,capacity,Emphasis::Accent,showUnit?available-unitWidth-gap:available);
    if(showUnit){
        const auto at=ImGui::GetItemRectMax();
        const float center=(ImGui::GetItemRectMin().y+at.y)*.5f;
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::GetWindowDrawList()->AddText({at.x+gap,center-ImGui::GetTextLineHeight()*.5f},ImGui::GetColorU32(ImGuiCol_PlotLines),unit);
        if(reserveRight>0.f){
            ImGui::SameLine(0,0);
            ImGui::Dummy({gap+unitWidth,ImGui::GetFrameHeight()});
        }
    }
}
inline int listChoice(const char* id,const char* current,const std::vector<std::pair<std::string,std::string>>& rows,ImGuiTextFilter* filter=nullptr,bool* open=nullptr,int* hovered=nullptr,
                      const std::function<void(int,ImVec2,ImVec2)>& sample={},float scale=0,
                      const char* emptyText="正在读取字体…",const char* filterHint="搜索字体",const char* selectedKey=nullptr,
                      const std::function<void(int,ImVec2)>& prefetch={},float itemWidth=-1.f) {
    ImGui::SetNextItemWidth(itemWidth);
    // Font rows and their async previews must share the same width from the
    // first frame, even before ImGui knows whether the list needs a scrollbar.
    const float popupWidth=ImGui::CalcItemWidth();
    if(sample)ImGui::SetNextWindowSize({popupWidth,0});
    if(!ImGui::BeginCombo(id,current,ImGuiComboFlags_HeightLarge)){
        if(scale>0 && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) &&
            ImGui::CalcTextSize(current).x>ImGui::GetItemRectSize().x-ImGui::GetFrameHeight()-2*ImGui::GetStyle().FramePadding.x)
            tip(current,scale);
        return -1;
    }
    if(open)*open=true;
    const bool appearing=ImGui::IsWindowAppearing();
    if(rows.empty())ImGui::TextUnformatted(emptyText);
    else if(filter){
        if(appearing)ImGui::SetKeyboardFocusHere();
        input("##filter",filterHint,filter->InputBuf,sizeof(filter->InputBuf));
        if(ImGui::IsItemEdited())filter->Build();
    }
    std::vector<int> visible;
    visible.reserve(rows.size());
    int selected=-1;
    for(int i=0;i<int(rows.size());++i){
        if(filter && !filter->PassFilter(rows[i].first.c_str()) && !filter->PassFilter(rows[i].second.c_str()))continue;
        if(selected<0 && (selectedKey?rows[i].second==selectedKey:rows[i].first==current))selected=int(visible.size());
        visible.push_back(i);
    }
    const float lineHeight=ImGui::GetTextLineHeight(),rowInset=menuDenseGap*scale,rowHeight=lineHeight+2*rowInset;
    int chosen=-1;
    int firstVisible=-1,lastVisible=-1;
    ImVec2 sampleSize{};
    ImGuiListClipper clipper;
    clipper.Begin(int(visible.size()),rowHeight+ImGui::GetStyle().ItemSpacing.y);
    if(appearing && selected>=0)clipper.IncludeItemByIndex(selected);
    while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i){
        if(firstVisible<0 || i<firstVisible)firstVisible=i;
        if(i>lastVisible)lastVisible=i;
        const int index=visible[i];
        const auto& name=rows[index].first;
        requireText(name);
        ImGui::PushID(index);
        const auto at=ImGui::GetCursorScreenPos();
        if(ImGui::Selectable("##sample-row",i==selected,0,{0,rowHeight}))chosen=index;
        if(appearing && i==selected)ImGui::SetScrollHereY(.5f);
        if(hovered && ImGui::IsItemHovered())*hovered=index;
        auto itemEnd=ImGui::GetItemRectMax();
        if(sample)itemEnd.x=ImGui::GetWindowPos().x+popupWidth-ImGui::GetStyle().ScrollbarSize;
        const float split=sample?std::round(at.x+(itemEnd.x-at.x)*.57f):itemEnd.x;
        auto* list=ImGui::GetWindowDrawList();
        list->PushClipRect(at,{split-ImGui::GetStyle().ItemSpacing.x,itemEnd.y},true);
        list->AddText({at.x,at.y+rowInset},ImGui::GetColorU32(ImGuiCol_Text),name.c_str());
        list->PopClipRect();
        if(sample){
            const ImVec2 sampleAt{split,at.y+rowInset};
            const ImVec2 sampleEnd{itemEnd.x-ImGui::GetStyle().FramePadding.x,at.y+rowInset+lineHeight};
            sampleSize={sampleEnd.x-sampleAt.x,sampleEnd.y-sampleAt.y};
            sample(index,sampleAt,sampleEnd);
        }
        ImGui::PopID();
    }
    if(prefetch && firstVisible>=0 && sampleSize.x>=8.f && sampleSize.y>=8.f){
        const int total=int(visible.size());
        const int afterEnd=std::min(total,lastVisible+1+10);
        for(int i=lastVisible+1;i<afterEnd;++i)prefetch(visible[i],sampleSize);
        const int beforeStart=std::max(0,firstVisible-6);
        for(int i=firstVisible-1;i>=beforeStart;--i)prefetch(visible[i],sampleSize);
    }
    ImGui::EndCombo();
    return chosen;
}
inline ImU32 previewRGB(const float red,const float green,const float blue,const float alpha) {
    return ImGui::GetColorU32({red/255.f,green/255.f,blue/255.f,alpha});
}
inline bool colorButton(const char* id,ImU32 rgb,ImVec2 size={}) {
    return ImGui::ColorButton(id,ImGui::ColorConvertU32ToFloat4(rgb),
        ImGuiColorEditFlags_NoTooltip|ImGuiColorEditFlags_NoDragDrop,size);
}
inline bool colorSwatch(const char* label,float (&rgb)[3],bool nativeTooltip=true) {
    return ImGui::ColorEdit3(label,rgb,ImGuiColorEditFlags_NoInputs|(nativeTooltip?0:ImGuiColorEditFlags_NoTooltip));
}
inline void sectionHeading(const char* label,float scale,bool spaceBefore=true){
    if(spaceBefore)ImGui::Spacing();
    {
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_PlotLines));
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    const auto at=ImGui::GetCursorScreenPos();
    const float remaining=ImGui::GetContentRegionAvail().x;
    if(remaining>0){
        const float y=(ImGui::GetItemRectMin().y+ImGui::GetItemRectMax().y)*.5f;
        ImGui::GetWindowDrawList()->AddLine({at.x,y},{at.x+remaining,y},
            ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    }
    ImGui::NewLine();
}
inline void compactHeading(const char* label,float scale,bool spaceBefore=true){
    if(spaceBefore)ImGui::Dummy({0.f,5.f*scale});
    const auto origin=ImGui::GetCursorScreenPos();
    const float avail=ImGui::GetContentRegionAvail().x;
    MenuTextStyle text(MenuTextRole::Secondary);
    const auto size=ImGui::CalcTextSize(label);
    const float h=size.y;
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddText(origin,ImGui::GetColorU32(ImGuiCol_PlotLines),label);
    const float lineStart=origin.x+size.x+6.f*scale;
    const float lineEnd=origin.x+avail;
    if(lineEnd>lineStart){
        const float y=std::round(origin.y+h*.5f);
        draw->AddLine({lineStart,y},{lineEnd,y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    }
    ImGui::Dummy({avail,h});
}
inline bool toolRailLabeledButton(const char* id,int icon,const char* label,float scale,float width,bool selected=false,const char* tipText=nullptr){
    const float h=std::round(26.f*scale);
    const auto a=ImGui::GetCursorScreenPos();
    const ImVec2 b={a.x+width,a.y+h};
    const bool clicked=ImGui::InvisibleButton(id,{width,h},ImGuiButtonFlags_EnableNav);
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    if(!disabled)buttonCursor();
    auto* draw=ImGui::GetWindowDrawList();
    const bool active=!disabled && ImGui::IsItemActive();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_WindowBg;
    if(!disabled && (selected || hovered || active)){
        draw->AddRectFilled(a,b,ImGui::GetColorU32(fillRole),ImGui::GetStyle().FrameRounding);
        if(selected){
            const float barW=std::max(2.f,2.5f*scale);
            draw->AddRectFilled({a.x+scale,a.y+4.f*scale},{a.x+scale+barW,b.y-4.f*scale},
                ImGui::GetColorU32(ImGuiCol_CheckMark),barW*.5f);
            outline(draw,a,b,scale);
        }
    }
    const float padL=6.f*scale;
    const float glyph=std::min(13.f*scale,h-10.f*scale);
    const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
    drawControlIcon(draw,icon,{a.x+padL,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
    if(label && *label){
        const float textX=a.x+padL+glyph+5.f*scale;
        const float textY=std::round(a.y+(h-ImGui::GetTextLineHeight())*.5f);
        draw->PushClipRect({textX,a.y},{b.x-3.f*scale,b.y},true);
        draw->AddText({textX,textY},ink,label);
        draw->PopClipRect();
    }
    ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
    if(tipText && *tipText && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
        tip(tipText,scale);
    return clicked && !disabled;
}
inline bool toolRailButton(const char* id,int icon,float scale,float side,bool selected=false,const char* tipText=nullptr,int badgeCount=0){
    const auto a=ImGui::GetCursorScreenPos();
    const ImVec2 b={a.x+side,a.y+side};
    const bool clicked=ImGui::InvisibleButton(id,{side,side},ImGuiButtonFlags_EnableNav);
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    if(!disabled)buttonCursor();
    auto* draw=ImGui::GetWindowDrawList();
    const bool active=!disabled && ImGui::IsItemActive();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
    if(!disabled && (selected || hovered || active)){
        draw->AddRectFilled(a,b,ImGui::GetColorU32(fillRole),ImGui::GetStyle().FrameRounding);
        if(selected){
            const float barW=std::max(2.f,2.f*scale);
            draw->AddRectFilled({a.x+scale,a.y+4.f*scale},{a.x+scale+barW,b.y-4.f*scale},
                ImGui::GetColorU32(ImGuiCol_CheckMark),barW*.5f);
            outline(draw,a,b,scale);
        }
    }
    const float glyph=std::max(scale,std::min(figmaDisplayIconSize*scale,side-8.f*scale));
    const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
    drawControlIcon(draw,icon,{a.x+(side-glyph)*.5f,a.y+(side-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
    if(badgeCount>0 && !disabled){
        char buf[12];
        std::snprintf(buf,sizeof(buf),"%d",std::min(badgeCount,99));
        MenuTextStyle sec(MenuTextRole::Shortcut);
        const auto ts=ImGui::CalcTextSize(buf);
        const ImVec2 bp{b.x-ts.x-1.f*scale,b.y-ts.y};
        draw->AddText(bp,ImGui::GetColorU32(ImGuiCol_CheckMark),buf);
    }
    ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
    if(tipText && *tipText && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
        tip(tipText,scale);
    return clicked && !disabled;
}
inline void toolRailDivider(float width,float scale){
    const auto p=ImGui::GetCursorScreenPos();
    const float pad=2.f*scale;
    const float y=std::round(p.y+pad);
    ImGui::GetWindowDrawList()->AddLine({p.x+pad,y},{p.x+width-pad,y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    ImGui::Dummy({width,2.f*pad});
}
struct PsLayerRowSpec {
    const char* id="##row";
    const char* title="";
    const char* tag="";
    int thumbIcon=128;
    ImU32 colorTag=0;
    int indentLevel=0;
    bool isGroup=false;
    bool expanded=true;
    bool hasEye=false;
    bool visible=true;
    bool selected=false;
    const char* tooltip=nullptr;
};
struct PsLayerRowResult {
    bool clicked=false;
    bool doubleClicked=false;
    bool rightClicked=false;
    bool eyeToggled=false;
    bool expandToggled=false;
};
inline PsLayerRowResult psLayerRow(const PsLayerRowSpec& spec,float width,float scale){
    PsLayerRowResult res{};
    const float h=std::round(26.f*scale);
    const float eyeW=std::round(24.f*scale);
    const float borderW=menuControlBorder*scale;
    const auto origin=ImGui::GetCursorScreenPos();
    const ImVec2 end={origin.x+width,origin.y+h};
    auto* draw=ImGui::GetWindowDrawList();
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;

    ImGui::PushID(spec.id);
    // 1. Left PS Eye / Color-label column
    const ImVec2 eyeEnd={origin.x+eyeW,end.y};
    if(spec.hasEye){
        ImGui::SetCursorScreenPos(origin);
        if(ImGui::InvisibleButton("##eye",{eyeW,h},ImGuiButtonFlags_EnableNav) && !disabled)res.eyeToggled=true;
        if(!disabled)buttonCursor();
        const bool eyeHover=!disabled && ImGui::IsItemHovered();
        if(eyeHover){
            draw->AddRectFilled(origin,eyeEnd,ImGui::GetColorU32(ImGuiCol_ButtonHovered));
            tip(spec.visible?"隐藏此基准体":"显示此基准体",scale);
        }
        if(spec.visible || eyeHover){
            const float g=std::min(12.f*scale,eyeW-8.f*scale);
            const ImU32 eyeInk=ImGui::GetColorU32(spec.visible?(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text):ImGuiCol_PlotLines);
            drawControlIcon(draw,spec.visible?123:124,{origin.x+(eyeW-g)*.5f,origin.y+(h-g)*.5f},g,eyeInk,ImGui::GetColorU32(ImGuiCol_WindowBg));
        }
    }else if(spec.colorTag!=0){
        // Subtle PS layer color-label bar inside the eye gutter
        const float barW=std::max(3.f,3.5f*scale),barH=std::round(h-8.f*scale);
        const float bx=std::round(origin.x+(eyeW-barW)*.5f),by=std::round(origin.y+(h-barH)*.5f);
        draw->AddRectFilled({bx,by},{bx+barW,by+barH},spec.colorTag,1.5f*scale);
    }

    // 2. Main row area (click / double-click / right-click)
    const float bodyX=origin.x+eyeW;
    const float indent=spec.indentLevel*12.f*scale;
    const float triW=spec.isGroup?14.f*scale:0.f;
    if(spec.isGroup){
        ImGui::SetCursorScreenPos({bodyX+indent,origin.y});
        if(ImGui::InvisibleButton("##exp",{triW,h},ImGuiButtonFlags_EnableNav) && !disabled)res.expandToggled=true;
        if(!disabled)buttonCursor();
    }
    const float mainX=bodyX+indent+triW;
    const float mainW=std::max(1.f,end.x-mainX);
    ImGui::SetCursorScreenPos({mainX,origin.y});
    if(ImGui::InvisibleButton("##body",{mainW,h},ImGuiButtonFlags_EnableNav) && !disabled)res.clicked=true;
    if(!disabled)buttonCursor();
    const bool rowHover=!disabled && ImGui::IsMouseHoveringRect({bodyX,origin.y},end) && ImGui::IsWindowHovered();
    const bool rowActive=!disabled && ImGui::IsItemActive();
    if(!disabled && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))res.doubleClicked=true;
    if(!disabled && rowHover && ImGui::IsMouseClicked(ImGuiMouseButton_Right))res.rightClicked=true;

    // Row selection / hover fill (PS full-bleed flat highlight right of eye divider)
    const ImGuiCol fillRole=rowActive?ImGuiCol_ButtonActive:spec.selected?ImGuiCol_Header:rowHover?ImGuiCol_ButtonHovered:ImGuiCol_WindowBg;
    if(spec.selected || rowHover || rowActive)
        draw->AddRectFilled({bodyX,origin.y},end,ImGui::GetColorU32(fillRole));
    if(spec.selected){
        const float markW=std::max(2.f,2.f*scale);
        draw->AddRectFilled({bodyX,origin.y},{bodyX+markW,end.y},ImGui::GetColorU32(ImGuiCol_CheckMark));
    }

    // Disclosure triangle for group rows
    const ImU32 ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
    const ImU32 mutedInk=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_PlotLines);
    if(spec.isGroup){
        const float cx=bodyX+indent+triW*.5f,cy=origin.y+h*.5f,r=3.2f*scale;
        if(spec.expanded){
            draw->AddTriangleFilled({cx-r,cy-r*.55f},{cx+r,cy-r*.55f},{cx,cy+r*.75f},mutedInk);
        }else{
            draw->AddTriangleFilled({cx-r*.55f,cy-r},{cx+r*.75f,cy},{cx-r*.55f,cy+r},mutedInk);
        }
    }

    // Framed PS mini-thumbnail box (18x18)
    const float thumbSide=std::round(18.f*scale);
    const float thumbX=std::round(mainX+3.f*scale);
    const float thumbY=std::round(origin.y+(h-thumbSide)*.5f);
    const ImVec2 tMin{thumbX,thumbY},tMax{thumbX+thumbSide,thumbY+thumbSide};
    draw->AddRectFilled(tMin,tMax,ImGui::GetColorU32(ImGuiCol_FrameBg),2.f*scale);
    const float glyph=std::max(scale,thumbSide-6.f*scale);
    drawControlIcon(draw,spec.thumbIcon,{tMin.x+(thumbSide-glyph)*.5f,tMin.y+(thumbSide-glyph)*.5f},glyph,ink,ImGui::GetColorU32(ImGuiCol_FrameBg));
    if(!spec.isGroup && spec.colorTag!=0){
        draw->AddRectFilled({tMin.x+scale,tMax.y-2.5f*scale},{tMax.x-scale,tMax.y-scale},spec.colorTag);
    }
    draw->AddRect(tMin,tMax,ImGui::GetColorU32(ImGuiCol_Border),2.f*scale,0,borderW);

    // Right-aligned subtle axis/type tag
    float tagSpace=4.f*scale;
    if(spec.tag && *spec.tag){
        MenuTextStyle sec(MenuTextRole::Secondary);
        const auto ts=ImGui::CalcTextSize(spec.tag);
        const float tx=end.x-ts.x-5.f*scale;
        const float ty=std::round(origin.y+(h-ts.y)*.5f);
        if(tx>tMax.x+16.f*scale){
            draw->AddText({tx,ty},mutedInk,spec.tag);
            tagSpace=ts.x+10.f*scale;
        }
    }

    // Layer title text with clean ellipsis
    const float textX=tMax.x+6.f*scale;
    const float textMaxX=std::max(textX+4.f*scale,end.x-tagSpace);
    const float textY=std::round(origin.y+(h-ImGui::GetTextLineHeight())*.5f);
    const char* titleEnd=spec.title+std::strlen(spec.title);
    const auto measured=ImGui::CalcTextSize(spec.title,titleEnd);
    ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text));
    ImGui::RenderTextEllipsis(draw,{textX,textY},{textMaxX,end.y},textMaxX,spec.title,titleEnd,&measured);
    ImGui::PopStyleColor();

    // PS hairline gridlines (eye vertical divider + bottom horizontal divider)
    const ImU32 sepCol=ImGui::GetColorU32(ImGuiCol_Separator);
    draw->AddLine({bodyX,origin.y},{bodyX,end.y},sepCol,borderW);
    draw->AddLine({origin.x,end.y-borderW*.5f},{end.x,end.y-borderW*.5f},sepCol,borderW);
    ImGui::RenderNavCursor(ImRect({bodyX,origin.y},end),ImGui::GetItemID());

    if(spec.tooltip && *spec.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        tip(spec.tooltip,scale);

    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({width,h});
    return res;
}
inline bool psCollapsibleBar(const char* id,const char* label,bool& expanded,float width,float scale){
    const float h=std::round(20.f*scale);
    const auto origin=ImGui::GetCursorScreenPos();
    const ImVec2 end={origin.x+width,origin.y+h};
    auto* draw=ImGui::GetWindowDrawList();
    const bool clicked=ImGui::InvisibleButton(id,{width,h},ImGuiButtonFlags_EnableNav);
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    if(!disabled)buttonCursor();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    if(hovered)draw->AddRectFilled(origin,end,ImGui::GetColorU32(ImGuiCol_ButtonHovered));
    const ImU32 sepCol=ImGui::GetColorU32(ImGuiCol_Border);
    draw->AddLine(origin,{end.x,origin.y},sepCol,menuControlBorder*scale);
    const float cx=origin.x+7.f*scale,cy=origin.y+h*.5f,r=2.8f*scale;
    const ImU32 muted=ImGui::GetColorU32(ImGuiCol_PlotLines);
    if(expanded)draw->AddTriangleFilled({cx-r,cy-r*.55f},{cx+r,cy-r*.55f},{cx,cy+r*.75f},muted);
    else draw->AddTriangleFilled({cx-r*.55f,cy-r},{cx+r*.75f,cy},{cx-r*.55f,cy+r},muted);
    {
        MenuTextStyle sec(MenuTextRole::Secondary);
        const auto ts=ImGui::CalcTextSize(label);
        draw->AddText({origin.x+15.f*scale,std::round(origin.y+(h-ts.y)*.5f)},muted,label);
    }
    ImGui::RenderNavCursor(ImRect(origin,end),ImGui::GetItemID());
    if(clicked && !disabled){expanded=!expanded;return true;}
    return false;
}
inline bool psFooterIconButton(const char* id,int icon,float scale,const char* tipText=nullptr){
    const float side=std::round(menuShortcutHeight*scale);
    const auto a=ImGui::GetCursorScreenPos();
    const ImVec2 b={a.x+side,a.y+side};
    const bool clicked=ImGui::InvisibleButton(id,{side,side},ImGuiButtonFlags_EnableNav);
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    if(!disabled)buttonCursor();
    auto* draw=ImGui::GetWindowDrawList();
    const bool active=!disabled && ImGui::IsItemActive();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:hovered?ImGuiCol_ButtonHovered:ImGuiCol_WindowBg;
    if(!disabled && (hovered || active))
        draw->AddRectFilled(a,b,ImGui::GetColorU32(fillRole),ImGui::GetStyle().FrameRounding);
    const float glyph=std::min(12.f*scale,side-6.f*scale);
    const ImU32 ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
    drawControlIcon(draw,icon,{a.x+(side-glyph)*.5f,a.y+(side-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
    ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
    if(tipText && *tipText && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
        tip(tipText,scale);
    return clicked && !disabled;
}
template<size_t N,class ItemAt,class Activate>
bool stretchedIconStrip(const char* id,float scale,float width,const ItemAt& itemAt,const Activate& activate){
    const auto origin=ImGui::GetCursorScreenPos();
    const float h=std::max(menuShortcutHeight*scale,ImGui::GetFrameHeight());
    const float total=std::max(width,float(N)*14.f*scale);
    const ImVec2 end={origin.x+total,origin.y+h};
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,origin,end,scale,false);
    bool changed=false;
    ImGui::PushID(id);
    const float cellW=std::floor(total/float(N));
    float x=origin.x;
    for(size_t i=0;i<N;++i){
        const auto item=itemAt(int(i));
        const float w=(i+1==N)?(end.x-x):cellW;
        const bool left=i==0,right=i+1==N;
        const ImVec2 a={x,origin.y},b={x+w,origin.y+h};
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(a);
        ImGui::BeginDisabled(!item.enabled);
        const bool clicked=ImGui::InvisibleButton(item.id,{w,h},ImGuiButtonFlags_EnableNav);
        const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
        const float mouse=ImGui::GetIO().MousePos.x;
        const bool seam=(!left && mouse<a.x+scale) || (!right && mouse>=b.x-scale);
        if(!seam && !disabled)buttonCursor();
        const bool active=!disabled && ImGui::IsItemActive();
        const bool hovered=!disabled && !seam && ImGui::IsItemHovered();
        const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:item.selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
        segment(draw,a,b,left,right,!disabled && (hovered || item.selected || active),scale,false,fillRole);
        const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
        if(item.glyph>=0 && item.text && *item.text){
            const float glyph=std::min(11.f*scale,std::min(w,h)-6.f*scale);
            const auto ts=ImGui::CalcTextSize(item.text);
            const float gap=menuDenseGap*scale;
            const float contentW=glyph+gap+ts.x;
            const float sx=a.x+std::max(2.f*scale,(w-contentW)*.5f);
            drawControlIcon(draw,item.glyph,{sx,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
            draw->AddText({sx+glyph+gap,a.y+(h-ts.y)*.5f},ink,item.text);
        }else if(item.text && *item.text){
            const auto ts=ImGui::CalcTextSize(item.text);
            draw->AddText({a.x+(w-ts.x)*.5f,a.y+(h-ts.y)*.5f},ink,item.text);
        }else if(item.glyph>=0){
            const float glyph=std::min(12.f*scale,std::min(w,h)-6.f*scale);
            drawControlIcon(draw,item.glyph,{a.x+(w-glyph)*.5f,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
        }
        ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
        if(!seam && item.tip && *item.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
            tip(item.tip,scale);
        if(clicked && !disabled && (!seam || !ImGui::IsMouseReleased(ImGuiMouseButton_Left))){activate(int(i));changed=true;}
        ImGui::EndDisabled();
        ImGui::PopID();
        x=b.x;
    }
    outline(draw,origin,end,scale);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({total,h});
    return changed;
}
template<size_t N,class ItemAt,class Activate>
bool largeIconStrip(const char* id,float scale,float width,float height,float iconPx,bool stacked,const ItemAt& itemAt,const Activate& activate){
    const auto origin=ImGui::GetCursorScreenPos();
    const float h=std::max(height,menuShortcutHeight*scale);
    const float total=std::max(width,float(N)*18.f*scale);
    const ImVec2 end={origin.x+total,origin.y+h};
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,origin,end,scale,false);
    bool changed=false;
    ImGui::PushID(id);
    const float cellW=std::floor(total/float(N));
    float x=origin.x;
    for(size_t i=0;i<N;++i){
        const auto item=itemAt(int(i));
        const float w=(i+1==N)?(end.x-x):cellW;
        const bool left=i==0,right=i+1==N;
        const ImVec2 a={x,origin.y},b={x+w,origin.y+h};
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(a);
        ImGui::BeginDisabled(!item.enabled);
        const bool clicked=ImGui::InvisibleButton(item.id,{w,h},ImGuiButtonFlags_EnableNav);
        const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
        const float mouse=ImGui::GetIO().MousePos.x;
        const bool seam=(!left && mouse<a.x+scale) || (!right && mouse>=b.x-scale);
        if(!seam && !disabled)buttonCursor();
        const bool active=!disabled && ImGui::IsItemActive();
        const bool hovered=!disabled && !seam && ImGui::IsItemHovered();
        const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:item.selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
        segment(draw,a,b,left,right,!disabled && (hovered || item.selected || active),scale,false,fillRole);
        const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
        const auto mutedInk=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:item.selected?ImGuiCol_Text:ImGuiCol_PlotLines);
        if(item.glyph>=0 && item.text && *item.text && stacked){
            MenuTextStyle sec(MenuTextRole::Secondary);
            const auto ts=ImGui::CalcTextSize(item.text);
            const float gapY=2.f*scale;
            const float maxGlyph=std::max(10.f*scale,std::min({iconPx,w-6.f*scale,h-ts.y-gapY-6.f*scale}));
            const float totalH=maxGlyph+gapY+ts.y;
            const float sy=a.y+(h-totalH)*.5f;
            drawControlIcon(draw,item.glyph,{a.x+(w-maxGlyph)*.5f,sy},maxGlyph,ink,ImGui::GetColorU32(fillRole));
            draw->AddText({a.x+(w-ts.x)*.5f,sy+maxGlyph+gapY},mutedInk,item.text);
        }else if(item.glyph>=0 && item.text && *item.text){
            const float glyph=std::min({iconPx,w-6.f*scale,h-6.f*scale});
            const auto ts=ImGui::CalcTextSize(item.text);
            const float gap=menuCompactGap*scale;
            const float contentW=glyph+gap+ts.x;
            const float sx=a.x+std::max(3.f*scale,(w-contentW)*.5f);
            drawControlIcon(draw,item.glyph,{sx,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
            draw->AddText({sx+glyph+gap,a.y+(h-ts.y)*.5f},ink,item.text);
        }else if(item.text && *item.text){
            const auto ts=ImGui::CalcTextSize(item.text);
            draw->AddText({a.x+(w-ts.x)*.5f,a.y+(h-ts.y)*.5f},ink,item.text);
        }else if(item.glyph>=0){
            const float glyph=std::min({iconPx,w-6.f*scale,h-6.f*scale});
            drawControlIcon(draw,item.glyph,{a.x+(w-glyph)*.5f,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
        }
        if(item.selected && !disabled){
            draw->AddRectFilled({a.x+2.f*scale,b.y-2.f*scale},{b.x-2.f*scale,b.y},ImGui::GetColorU32(ImGuiCol_CheckMark));
        }
        ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
        if(!seam && item.tip && *item.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
            tip(item.tip,scale);
        if(clicked && !disabled && (!seam || !ImGui::IsMouseReleased(ImGuiMouseButton_Left))){activate(int(i));changed=true;}
        ImGui::EndDisabled();
        ImGui::PopID();
        x=b.x;
    }
    outline(draw,origin,end,scale);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({total,h});
    return changed;
}
inline bool section(const char* label,bool expanded=true){return ImGui::CollapsingHeader(label,expanded?ImGuiTreeNodeFlags_DefaultOpen:0);}
inline bool multiline(const char* id,char* value,size_t capacity,ImVec2 size,ImGuiInputTextCallback callback,void* user,bool wrap,bool draftUndo=false) {
    const bool changed=ImGui::InputTextMultiline(id,value,capacity,size,ImGuiInputTextFlags_AllowTabInput|(wrap?ImGuiInputTextFlags_WordWrap:0)|
        (draftUndo?ImGuiInputTextFlags_NoUndoRedo:0)|(callback?ImGuiInputTextFlags_CallbackAlways|ImGuiInputTextFlags_CallbackCharFilter:0),callback,user);
    requireText(value);return changed;
}
inline bool multiline(const char* id,char* value,size_t capacity,float height,ImGuiInputTextCallback callback=nullptr,void* user=nullptr,bool draftUndo=false) {
    MenuTextStyle text(MenuTextRole::Body);
    return multiline(id,value,capacity,{-1,height},callback,user,true,draftUndo);
}
inline bool canvasText(const char* id,char* value,size_t capacity,ImVec2 size,float em,ImU32 color,bool wrap,
                       bool showText,ImGuiInputTextCallback callback,void* user,bool draftUndo=false) {
    // Document text uses canvas pixels. Panel typography is independent of canvas zoom.
    ImGui::PushFont(menuFont(MenuTextRole::Body),em);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,0.f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_Text,showText?color:ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg,showText?ImGui::GetColorU32(ImGuiCol_TextSelectedBg):ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor,showText?ImGui::GetColorU32(ImGuiCol_InputTextCursor):ImU32(0));
    const bool changed=multiline(id,value,capacity,size,callback,user,wrap,draftUndo);
    ImGui::PopStyleColor(4);ImGui::PopStyleVar(3);ImGui::PopFont();
    return changed;
}
inline bool windowDragBar(const char* label,float height,float width,float scale,bool& doubleClick) {
    const auto pos=ImGui::GetCursorScreenPos();
    const ImVec2 max={pos.x+width,pos.y+height};
    ImGui::InvisibleButton("##drag-window",{max.x-pos.x,height});
    auto* draw=ImGui::GetWindowDrawList();
    if(ImGui::IsItemHovered() || ImGui::IsItemActive()){
        draw->AddRectFilled(pos,max,ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered),ImGui::GetStyle().FrameRounding);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    draw->AddLine({pos.x,max.y},max,ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    doubleClick=ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    const auto labelSize=ImGui::CalcTextSize(label);
    draw->AddText({pos.x+(max.x-pos.x-labelSize.x)*.5f,pos.y+(height-labelSize.y)*.5f},ImGui::GetColorU32(ImGuiCol_Text),label);
    return ImGui::IsItemActivated() && !doubleClick;
}
using TextRange=std::pair<int,int>;
struct PreviewLine {const char* begin;const char* end;float x;};
inline std::vector<PreviewLine> previewLines(const char* value,float width,bool list) {
    std::vector<PreviewLine> rows;const char* end=value+strlen(value),*line=value;float indent=0;bool first=true;
    while(line<end) {
        if(first && list) {
            const char* paragraph=std::find(line,end,'\n'),*body=line;
            while(body<paragraph && (*body==' ' || *body=='\t'))++body;
            while(body<paragraph && *body!=' ' && *body!='\t')++body;
            if(body==paragraph)indent=0;
            else {while(body<paragraph && (*body==' ' || *body=='\t'))++body;indent=std::min(ImGui::CalcTextSize(line,body).x,std::max(0.f,width-ImGui::GetFontSize()));}
        }
        const float x=first?0:indent;
        const char* stop=ImFontCalcWordWrapPositionEx(ImGui::GetFont(),ImGui::GetFontSize(),line,end,std::max(1.f,width-x),ImDrawTextFlags_WrapKeepBlanks);
        if(stop==line && *line!='\n'){unsigned int c;stop=line+ImTextCharFromUtf8(&c,line,end);}
        rows.push_back({line,stop,x});first=stop<end && *stop=='\n';line=first?stop+1:stop;
    }
    if(end>value && end[-1]=='\n')rows.push_back({end,end,0});
    return rows;
}
inline void textPreview(const char* id,const char* value,float height,const std::vector<TextRange>& matches={},bool list=false) {
    MenuTextStyle text(MenuTextRole::Body);
    ImGui::BeginChild(id,{0,height},ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
    if(matches.empty() && !list){ImGui::PushTextWrapPos(0);ImGui::TextUnformatted(value);ImGui::PopTextWrapPos();}
    else {
        auto* font=ImGui::GetFont();auto* draw=ImGui::GetWindowDrawList();
        const float size=ImGui::GetFontSize(),lineHeight=ImGui::GetTextLineHeight();
        const auto at=ImGui::GetCursorScreenPos();const float width=std::max(1.f,ImGui::GetContentRegionAvail().x);
        size_t range=0;int row=0;
        for(const auto& layout:previewLines(value,width,list)) {
            const char* line=layout.begin,*stop=layout.end;
            const char* cursor=line;
            while(cursor<stop) {
                const int offset=int(cursor-value);while(range<matches.size() && matches[range].second<=offset)++range;
                const bool accent=range<matches.size() && matches[range].first<=offset;
                const char* next=range<matches.size()?std::min(stop,value+(accent?matches[range].second:matches[range].first)):stop;
                const float x=ImGui::CalcTextSize(line,cursor).x;
                draw->AddText(font,size,{at.x+layout.x+x,at.y+row*lineHeight},ImGui::GetColorU32(accent?ImGuiCol_CheckMark:ImGuiCol_Text),cursor,next);
                cursor=next;
            }
            ++row;
        }
        ImGui::Dummy({width,std::max(1,row)*lineHeight});
    }
    ImGui::EndChild();
}
struct TipStyle {
    explicit TipStyle(float scale) {
        ImGui::PushFont(menuFont(MenuTextRole::Secondary));
        ImGui::PushStyleColor(ImGuiCol_PopupBg,menuTipBackground);
        ImGui::PushStyleColor(ImGuiCol_Text,menuTipText);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{menuControlPadding*scale,menuControlPadding*scale});
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,ImGui::GetStyle().FrameRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0.f);
    }
    ~TipStyle(){ImGui::PopStyleVar(3);ImGui::PopStyleColor(2);ImGui::PopFont();}
};
inline ImVec2 popupPosition(const ImRect& bounds,const ImRect& anchor,ImVec2 size,float gap) {
    const float below=anchor.Max.y+gap;
    const float y=below+size.y<=bounds.Max.y?below:anchor.Min.y-gap-size.y;
    return {std::clamp(anchor.Min.x,bounds.Min.x,std::max(bounds.Min.x,bounds.Max.x-size.x)),
        std::clamp(y,bounds.Min.y,std::max(bounds.Min.y,bounds.Max.y-size.y))};
}
inline void anchoredTip(const char* text,float scale,const ImRect* bounds,const ImRect& anchor) {
    TipStyle style(scale);
    if(bounds){
        const auto pad=ImGui::GetStyle().WindowPadding;
        const auto textSize=ImGui::CalcTextSize(text);
        ImGui::SetNextWindowPos(popupPosition(*bounds,anchor,{textSize.x+2*pad.x,textSize.y+2*pad.y},menuCompactGap*scale));
    }
    ImGui::BeginTooltip();ImGui::TextUnformatted(text);ImGui::EndTooltip();
}
inline void tip(const char* text,float scale,const ImRect* bounds) {
    anchoredTip(text,scale,bounds,{ImGui::GetItemRectMin(),ImGui::GetItemRectMax()});
}
struct FieldScrub {float value,low,high,step,quantum;bool firstChange=false;};
inline bool fieldIcon(const char* label,int icon,float scale,float gap=-1,FieldScrub* scrub=nullptr) {
    const auto a=ImGui::GetCursorScreenPos();
    const float h=ImGui::GetFrameHeight(),glyph=std::min((figmaBasicIconSize+1.f)*scale,controlIconSize(h,h,scale));
    bool changed=false;
    if(scrub && std::isfinite(scrub->value)){
        ImGui::InvisibleButton(label,{glyph,h});
        if(ImGui::IsItemHovered() || ImGui::IsItemActive())ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        auto* state=ImGui::GetStateStorage();const auto id=ImGui::GetItemID();
        const auto first=ImHashStr("##first-change",0,id);
        if(ImGui::IsItemActivated()){state->SetFloat(id,scrub->value);state->SetBool(first,true);}
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left,0)){
            const auto& io=ImGui::GetIO();
            const float value=std::clamp(state->GetFloat(id,scrub->value)+io.MouseDelta.x*scrub->step*(io.KeyShift?.1f:1.f)/scale,scrub->low,scrub->high);
            state->SetFloat(id,value);
            const float next=std::clamp(std::round(value/scrub->quantum)*scrub->quantum,scrub->low,scrub->high);
            if(io.MouseDelta.x && std::abs(next-scrub->value)>=scrub->quantum*.5f){
                scrub->value=next;scrub->firstChange=state->GetBool(first);state->SetBool(first,false);changed=true;
            }
        }
    }else ImGui::Dummy({glyph,h});
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    drawControlIcon(ImGui::GetWindowDrawList(),icon,{a.x,a.y+(h-glyph)*.5f},glyph,
        ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text),ImGui::GetColorU32(ImGuiCol_Button));
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))tip(label,scale);
    ImGui::SameLine(0,gap);
    return changed;
}
inline bool stepNumber(FieldScrub& field,bool composing){
    if(composing || !ImGui::IsItemActive() || !std::isfinite(field.value))return false;
    const int direction=int(ImGui::IsKeyPressed(ImGuiKey_UpArrow))-int(ImGui::IsKeyPressed(ImGuiKey_DownArrow));
    if(!direction)return false;
    field.value=std::clamp(field.value+direction*std::max(field.quantum,field.step*(ImGui::GetIO().KeyShift?.1f:1.f)),field.low,field.high);
    field.firstChange=true;return true;
}
inline void detailLine(const char* value,float scale,float reserve=0,bool warning=false) {
    MenuTextStyle text(MenuTextRole::Secondary);
    const auto at=ImGui::GetCursorScreenPos();
    const float width=std::max(1.f,ImGui::GetContentRegionAvail().x-reserve),height=ImGui::GetTextLineHeight();
    const char* end=value+strcspn(value,"\r\n");
    const auto measured=ImGui::CalcTextSize(value,end);
    ImGui::Dummy({width,height});
    ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(warning?warningText:ImGuiCol_PlotLines));
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(),at,{at.x+width,at.y+height},at.x+width,value,end,&measured);
    ImGui::PopStyleColor();
    if((*end || measured.x>width) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
        TipStyle style(scale);ImGui::BeginTooltip();ImGui::PushTextWrapPos(2*menuPanelWidth*scale);
        ImGui::TextUnformatted(value);ImGui::PopTextWrapPos();ImGui::EndTooltip();
    }
}
inline void countLabel(const char* text,float width,float scale){
    MenuTextStyle style(MenuTextRole::Secondary);
    const auto at=ImGui::GetCursorScreenPos();
    const float height=menuControlHeight*scale;
    const ImVec2 end={at.x+width,at.y+height};
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,at,end,scale,false);outline(draw,at,end,scale);
    const auto size=ImGui::CalcTextSize(text);
    draw->PushClipRect(at,end,true);
    draw->AddText({at.x+std::max(0.f,(width-size.x)*.5f),at.y+(height-size.y)*.5f},ImGui::GetColorU32(ImGuiCol_PlotLines),text);
    draw->PopClipRect();ImGui::Dummy({width,height});
}
inline bool check(const char* label,bool& value) {
    const bool clicked=ImGui::Checkbox(label,&value);buttonCursor();return clicked;
}
inline bool iconButton(const char* label,int icon,float scale,bool compact=false,float height=0,bool selected=false,const char* tipText=nullptr) {
    const auto a=ImGui::GetCursorScreenPos();
    const float side=(compact?menuShortcutHeight:menuControlHeight)*scale;
    const float h=height>0?height:side;
    const float glyph=height>0?controlIconSize(side,h,scale):std::min((figmaBasicIconSize+1.f)*scale,controlIconSize(side,h,scale));
    const float inset=(side-glyph)*.5f;
    const ImVec2 b={a.x+side,a.y+h};
    const bool clicked=ImGui::InvisibleButton(label,{side,h},ImGuiButtonFlags_EnableNav);
    buttonCursor();
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,a,b,scale,false);
    const bool active=!disabled && ImGui::IsItemActive();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
    if(!disabled && (hovered || active || selected))
        segment(draw,a,b,true,true,true,scale,false,fillRole);
    outline(draw,a,b,scale);
    drawControlIcon(draw,icon,{a.x+inset,a.y+(h-glyph)*.5f},glyph,ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text),ImGui::GetColorU32(fillRole));
    ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
    const char* visibleTip=tipText;
    std::string fallbackTip;
    if(!visibleTip && label){
        const char* hash=std::strstr(label,"##");
        if(!hash)visibleTip=label;
        else if(hash>label){fallbackTip.assign(label,hash);visibleTip=fallbackTip.c_str();}
    }
    if(visibleTip && *visibleTip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
        tip(visibleTip,scale);
    return clicked;
}
inline float iconTextButtonWidth(const char* label,float scale,bool compact=false) {
    const char* hash=std::strstr(label,"##");
    const float textW=hash?ImGui::CalcTextSize(label,hash).x:ImGui::CalcTextSize(label).x;
    const float h=(compact?menuShortcutHeight:menuControlHeight)*scale;
    const float pad=(compact?menuCompactGap:menuControlTextInset)*scale;
    const float glyph=std::min((compact?11.f:figmaBasicIconSize)*scale,h-6.f*scale);
    const float gap=(compact?menuDenseGap:menuCompactGap)*scale;
    return pad+glyph+gap+textW+pad;
}
inline bool iconTextButton(const char* label,int icon,float scale,bool compact=false,bool selected=false,const char* tipText=nullptr,float fixedWidth=0.f) {
    const char* hash=std::strstr(label,"##");
    const char* textEnd=hash?hash:label+std::strlen(label);
    const auto a=ImGui::GetCursorScreenPos();
    const float h=(compact?menuShortcutHeight:menuControlHeight)*scale;
    const float pad=(compact?menuCompactGap:menuControlTextInset)*scale;
    const float glyph=std::min((compact?11.f:figmaBasicIconSize)*scale,h-6.f*scale);
    const float gap=(compact?menuDenseGap:menuCompactGap)*scale;
    const auto textSize=ImGui::CalcTextSize(label,textEnd);
    const float w=fixedWidth>0.f?fixedWidth:pad+glyph+gap+textSize.x+pad;
    const ImVec2 b={a.x+w,a.y+h};
    const bool clicked=ImGui::InvisibleButton(label,{w,h},ImGuiButtonFlags_EnableNav);
    buttonCursor();
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,a,b,scale,false);
    const bool active=!disabled && ImGui::IsItemActive();
    const bool hovered=!disabled && ImGui::IsItemHovered();
    const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
    if(!disabled && (hovered || active || selected))
        segment(draw,a,b,true,true,true,scale,false,fillRole);
    outline(draw,a,b,scale);
    const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
    const float contentW=glyph+gap+textSize.x;
    const float startX=a.x+std::max(pad,(w-contentW)*.5f);
    drawControlIcon(draw,icon,{startX,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
    draw->AddText({startX+glyph+gap,a.y+(h-textSize.y)*.5f},ink,label,textEnd);
    ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
    if(tipText && *tipText && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
        tip(tipText,scale);
    return clicked;
}
struct ShortcutStripItem {
    const char* id;
    int glyph=-1;
    const char* text=nullptr;
    const char* tip=nullptr;
    bool selected=false;
    bool enabled=true;
    float minWidth=0.f;
};
template<size_t N,class ItemAt,class Activate>
bool shortcutIconStrip(const char* id,float scale,const ItemAt& itemAt,const Activate& activate,float cellLogicalWidth=menuShortcutHeight) {
    const auto origin=ImGui::GetCursorScreenPos();
    const float h=menuShortcutHeight*scale;
    const float baseW=cellLogicalWidth*scale;
    const float pad=menuCompactGap*scale;
    std::array<ShortcutStripItem,N> items{};
    std::array<float,N> widths{};
    float total=0.f;
    for(size_t i=0;i<N;++i){
        items[i]=itemAt(int(i));
        if(items[i].text && *items[i].text)
            widths[i]=std::max(items[i].minWidth>0.f?items[i].minWidth*scale:baseW,ImGui::CalcTextSize(items[i].text).x+2*pad);
        else
            widths[i]=items[i].minWidth>0.f?items[i].minWidth*scale:baseW;
        total+=widths[i];
    }
    const ImVec2 end={origin.x+total,origin.y+h};
    auto* draw=ImGui::GetWindowDrawList();
    surface(draw,origin,end,scale,false);
    bool changed=false;
    ImGui::PushID(id);
    float x=origin.x;
    for(size_t i=0;i<N;++i){
        const auto& item=items[i];
        const float w=widths[i];
        const bool left=i==0,right=i+1==N;
        const ImVec2 a={x,origin.y},b={x+w,origin.y+h};
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(a);
        ImGui::BeginDisabled(!item.enabled);
        const bool clicked=ImGui::InvisibleButton(item.id,{w,h},ImGuiButtonFlags_EnableNav);
        const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
        const float mouse=ImGui::GetIO().MousePos.x;
        const bool seam=(!left && mouse<a.x+scale) || (!right && mouse>=b.x-scale);
        if(!seam && !disabled)buttonCursor();
        const bool active=!disabled && ImGui::IsItemActive();
        const bool hovered=!disabled && !seam && ImGui::IsItemHovered();
        const ImGuiCol fillRole=active?ImGuiCol_ButtonActive:item.selected?ImGuiCol_Header:hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button;
        segment(draw,a,b,left,right,!disabled && (hovered || item.selected || active),scale,false,fillRole);
        const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
        if(item.text && *item.text){
            const auto ts=ImGui::CalcTextSize(item.text);
            draw->AddText({a.x+(w-ts.x)*.5f,a.y+(h-ts.y)*.5f},ink,item.text);
        }else if(item.glyph>=0){
            const float glyph=std::min(12.f*scale,std::min(w,h)-6.f*scale);
            drawControlIcon(draw,item.glyph,{a.x+(w-glyph)*.5f,a.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(fillRole));
        }
        ImGui::RenderNavCursor(ImRect(a,b),ImGui::GetItemID());
        if(!seam && item.tip && *item.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
            tip(item.tip,scale);
        if(clicked && !disabled && (!seam || !ImGui::IsMouseReleased(ImGuiMouseButton_Left))){activate(int(i));changed=true;}
        ImGui::EndDisabled();
        ImGui::PopID();
        x=b.x;
    }
    outline(draw,origin,end,scale);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({total,h});
    return changed;
}
struct IconGroupItem {
    const char* title;
    int glyph;
    bool selected=false;
    bool enabled=true;
    bool indeterminate=false;
    std::string detail;
    bool showLabel=false;
};
template<size_t N,class ItemAt,class Activate>
bool iconGroup(const char* id,float scale,bool fitContent,const ItemAt& itemAt,const Activate& activate,bool fillRow=false,bool compact=false){
    const auto origin=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    const float h=(compact?menuControlHeight:figmaDisplayWidgetHeight)*scale;
    const float w=(compact?menuControlHeight:figmaDisplayIconWidth)*scale,gap=menuPanelGap*scale;
    std::array<IconGroupItem,N> items{};
    std::array<float,N> widths{};
    for(size_t i=0;i<N;++i){
        items[i]=itemAt(int(i));
        widths[i]=w+(items[i].showLabel?ImGui::CalcTextSize(items[i].title).x+menuCompactGap*scale:0);
    }
    const float minSide=compact?20.f*scale:w;
    if(fillRow && width>=minSide*N){
        // Equal hit areas, with any subpixel remainder assigned to the last segment.
        const float side=std::floor(width/N);
        widths.fill(side);widths.back()=width-side*(N-1);
    }else if(compact && !fillRow && width<w*N && width>=minSide*N){
        // Keep square compact strips on a single row when slightly tight without stretching wider than w.
        const float side=std::floor(width/N);
        widths.fill(side);widths.back()=width-side*(N-1);
    }
    auto* draw=ImGui::GetWindowDrawList();bool changed=false;ImGui::PushID(id);
    float y=origin.y,usedWidth=0;
    for(size_t first=0;first<N;y+=h+gap) {
        size_t end=first+1;
        float rowWidth=widths[first];
        while(end<N && rowWidth+widths[end]<=width)rowWidth+=widths[end++];
        usedWidth=std::max(usedWidth,rowWidth);
        const ImVec2 rowEnd={origin.x+rowWidth,y+h};
        surface(draw,{origin.x,y},rowEnd,scale,false);
        float x=origin.x;
        for(size_t i=first;i<end;++i) {
            const auto& item=items[i];
            const float side=widths[i];
            const bool left=i==first,right=i+1==end;
            const ImVec2 at={x,y},itemEnd={x+side,y+h};
            ImGui::PushID(int(i));ImGui::SetCursorScreenPos(at);
            ImGui::BeginDisabled(!item.enabled);
            const bool clicked=ImGui::InvisibleButton(item.title,{side,h},ImGuiButtonFlags_EnableNav);
            const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
            const float mouse=ImGui::GetIO().MousePos.x;
            const bool seam=(!left && mouse<at.x+scale) || (!right && mouse>=itemEnd.x-scale);
            if(!seam)buttonCursor();
            const auto fill=ImGui::IsItemActive()?ImGuiCol_ButtonActive:item.selected?ImGuiCol_Header:ImGuiCol_ButtonHovered;
            segment(draw,at,itemEnd,left,right,!disabled && ((!seam && ImGui::IsItemHovered()) || item.selected || ImGui::IsItemActive()),scale,false,fill);
            const float icon=compact?std::max(scale,std::min(figmaBasicIconSize*scale,std::min(side,h)-8.f*scale)):controlIconSize(w,h,scale);
            const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
            drawControlIcon(draw,item.glyph,{at.x+((item.showLabel?w:side)-icon)*.5f,at.y+(h-icon)*.5f},icon,ink,ImGui::GetColorU32(ImGuiCol_Button));
            if(item.showLabel)draw->AddText({at.x+w,at.y+(h-ImGui::GetTextLineHeight())*.5f},ink,item.title);
            if(item.indeterminate){
                const float markRight=itemEnd.x-menuCompactGap*scale,markY=itemEnd.y-menuCompactGap*scale;
                draw->AddLine({markRight-3*scale,markY},{markRight,markY},ink,scale);
            }
            ImGui::RenderNavCursor(ImRect(at,itemEnd),ImGui::GetItemID());
            if(!seam && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)){
                if(item.detail.empty())tip(item.title,scale);
                else tip((std::string(item.title)+"\n"+item.detail).c_str(),scale);
            }
            if(clicked && !disabled && (!seam || !ImGui::IsMouseReleased(ImGuiMouseButton_Left))){activate(int(i));changed=true;}
            ImGui::EndDisabled();
            ImGui::PopID();x=itemEnd.x;
        }
        outline(draw,{origin.x,y},rowEnd,scale);
        first=end;
    }
    ImGui::PopID();ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({fitContent?usedWidth:width,y-origin.y-gap});return changed;
}
template<size_t N> bool iconSegments(const char* id,const char* const (&names)[N],const int (&icons)[N],int& selected,float scale,bool fitContent=false,bool showLabels=false,bool compact=false) {
    return iconGroup<N>(id,scale,fitContent,[&](int i){return IconGroupItem{names[i],icons[i],selected==i,true,false,{},showLabels};},
        [&](int i){selected=i;},false,compact);
}
inline bool resultRow(const char* id,int icon,const char* title,const char* detail,float scale,bool& previewHover,ImVec2& previewAnchor,bool* previewClick=nullptr,bool previewAvailable=true,bool* editThumbnail=nullptr) {
    const auto at=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x,h=menuSearchRowHeight*scale,pad=menuControlPadding*scale;
    const float actionWidth=std::max(1.f,width-(previewAvailable?h:0));auto* draw=ImGui::GetWindowDrawList();
    const float glyph=figmaBasicIconSize*scale;
    const float thumbnailWidth=editThumbnail?std::min(actionWidth*.5f,2*pad+glyph):0.f;
    const ImVec2 actionAt={at.x+thumbnailWidth,at.y};
    if(editThumbnail){
        ImGui::InvisibleButton("##text-thumbnail",{thumbnailWidth,h});
        buttonCursor();
        const bool over=ImGui::IsItemHovered() && !(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled);
        *editThumbnail=over && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        if(over)draw->AddRectFilled(at,{actionAt.x,at.y+h},ImGui::GetColorU32(ImGuiCol_ButtonHovered),ImGui::GetStyle().FrameRounding);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))tip("双击编辑文字",scale);
        ImGui::SetCursorScreenPos(actionAt);
    }
    const bool clicked=ImGui::InvisibleButton(id,{actionWidth-thumbnailWidth,h},ImGuiButtonFlags_EnableNav);
    buttonCursor();
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    if(!disabled && (ImGui::IsItemHovered() || ImGui::IsItemActive()))draw->AddRectFilled(actionAt,{at.x+actionWidth,at.y+h},
        ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered),ImGui::GetStyle().FrameRounding);
    const auto ink=ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text),surface=ImGui::GetColorU32(ImGuiCol_Button);
    drawControlIcon(draw,icon,{at.x+pad,at.y+(h-glyph)*.5f},glyph,ink,surface);
    auto* secondary=menuFont(MenuTextRole::Secondary);auto* body=menuFont(MenuTextRole::Body);
    const float meta=std::min(secondary->CalcTextSizeA(secondary->LegacySize,FLT_MAX,0,detail).x,actionWidth*.3f),end=at.x+actionWidth-pad-meta;
    const ImVec4 clip={at.x+pad+glyph+pad,at.y,std::max(at.x+pad+glyph+pad,end-pad),at.y+h};
    draw->AddText(body,body->LegacySize,{clip.x,at.y+(h-body->LegacySize)*.5f},ink,title,nullptr,0,&clip);
    const ImVec4 metaClip={end,at.y,at.x+actionWidth-pad,at.y+h};
    draw->AddText(secondary,secondary->LegacySize,{end,at.y+(h-secondary->LegacySize)*.5f},ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_PlotLines),detail,nullptr,0,&metaClip);
    ImGui::RenderNavCursor(ImRect(actionAt,{at.x+actionWidth,at.y+h}),ImGui::GetItemID());
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))tip((std::string(title)+"\n"+detail).c_str(),scale);
    previewAnchor={at.x+actionWidth,at.y};
    previewHover=false;if(previewClick)*previewClick=false;
    if(previewAvailable) {
        ImGui::SetCursorScreenPos(previewAnchor);
        const bool opened=ImGui::InvisibleButton("##preview",{h,h},ImGuiButtonFlags_EnableNav);
        buttonCursor();
        if(previewClick)*previewClick=opened && !disabled;
        if(!disabled && (ImGui::IsItemHovered() || ImGui::IsItemActive()))draw->AddRectFilled(previewAnchor,{at.x+width,at.y+h},
            ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered),ImGui::GetStyle().FrameRounding);
        drawControlIcon(draw,39,{previewAnchor.x+(h-glyph)*.5f,at.y+(h-glyph)*.5f},glyph,ink,surface);
        previewHover=!disabled && ImGui::IsItemHovered();
    }
    ImGui::SetCursorScreenPos(at);ImGui::Dummy({width,h});return clicked && !disabled;
}
inline void previewTile(ID3D11ShaderResourceView* image,ImVec2 imageSize,const char* message,ImVec2 anchor,ImVec4 limit,float scale) {
    const float padding=menuControlPadding*scale,side=std::max(1.f,std::min(menuLayerPreviewSize*scale,std::min(limit.z-limit.x,limit.w-limit.y)-2*padding));
    const ImVec2 size={side+2*padding,side+2*padding};
    ImGui::SetNextWindowPos({std::clamp(anchor.x-size.x-padding,limit.x,std::max(limit.x,limit.z-size.x)),std::clamp(anchor.y,limit.y,std::max(limit.y,limit.w-size.y))});
    ImGui::SetNextWindowSize(size);TipStyle style(scale);ImGui::BeginTooltip();
    if(image) {
        const float factor=side/std::max(imageSize.x,imageSize.y);const ImVec2 extent={imageSize.x*factor,imageSize.y*factor};
        const auto at=ImGui::GetCursorScreenPos();ImGui::SetCursorScreenPos({at.x+(side-extent.x)*.5f,at.y+(side-extent.y)*.5f});
        ImGui::Image((ImTextureID)(intptr_t)image,extent);
    } else ImGui::TextWrapped("%s",message);
    ImGui::EndTooltip();
}

template<size_t N> float segmentsHeight(const char* const (&names)[N],float width,float scale) {
    width=std::max(1.f,width);float used=0;int rows=1;
    for(const auto* name:names){
        const float item=std::min(width,ImGui::CalcTextSize(name).x+2*menuControlTextInset*scale);
        if(used>0 && used+item>width){++rows;used=0;}
        used+=item;
    }
    return rows*menuControlHeight*scale+(rows-1)*menuPanelGap*scale;
}

template<size_t N,typename IsSelected,typename Activate>
bool textSegments(const char* id,const char* const (&names)[N],float scale,IsSelected isSelected,Activate activate,bool inlineGroup=false,bool stretch=false) {
    const auto origin=ImGui::GetCursorScreenPos();
    float width=ImGui::GetContentRegionAvail().x;
    const float h=inlineGroup?ImGui::GetFrameHeight():menuControlHeight*scale;
    if(width<=0){ImGui::Dummy({0,h});return false;}
    const float inset=inlineGroup?ImGui::GetStyle().FramePadding.x:menuControlTextInset*scale;
    std::array<float,N> widths{};float totalWidth=0;
    for(size_t i=0;i<N;++i){widths[i]=std::min(width,ImGui::CalcTextSize(names[i]).x+2*inset);totalWidth+=widths[i];}
    if(inlineGroup)width=std::min(width,totalWidth);
    auto* draw=ImGui::GetWindowDrawList();float y=origin.y;bool changed=false;ImGui::PushID(id);
    for(size_t first=0;first<N;){
        size_t last=first;float total=widths[first];
        while(last+1<N && total+widths[last+1]<=width){++last;total+=widths[last];}
        if(stretch && !inlineGroup){
            const float equal=width/float(last-first+1);
            const bool fits=*std::max_element(widths.begin()+first,widths.begin()+last+1)<=equal;
            const float extra=(width-total)/float(last-first+1);
            for(size_t i=first;i<=last;++i)widths[i]=fits?equal:widths[i]+extra;
            total=width;
        }
        surface(draw,{origin.x,y},{origin.x+total,y+h},scale,false);
        float x=origin.x;
        for(size_t i=first;i<=last;++i){
            ImGui::SetCursorScreenPos({x,y});ImGui::PushID(int(i));const bool clicked=ImGui::InvisibleButton(names[i],{widths[i],h},ImGuiButtonFlags_EnableNav);
            const auto mouse=ImGui::GetIO().MousePos;
            const bool seam=i>first && mouse.x<x+scale || i<last && mouse.x>=x+widths[i]-scale;
            if(!seam)buttonCursor();
            const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
            const bool selected=isSelected(i);
            const auto fill=ImGui::IsItemActive()?ImGuiCol_ButtonActive:selected?ImGuiCol_Header:ImGuiCol_ButtonHovered;
            segment(draw,{x,y},{x+widths[i],y+h},i==first,i==last,
                !disabled && ((!seam && ImGui::IsItemHovered()) || selected || ImGui::IsItemActive()),scale,false,fill);
            const auto text=ImGui::CalcTextSize(names[i]);
            draw->AddText({x+(widths[i]-text.x)*.5f,y+(h-text.y)*.5f},ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text),names[i]);
            ImGui::RenderNavCursor(ImRect({x,y},{x+widths[i],y+h}),ImGui::GetItemID());
            if(clicked && (!seam || !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) && !disabled){activate(i);changed=true;}
            ImGui::PopID();x+=widths[i];
        }
        outline(draw,{origin.x,y},{origin.x+total,y+h},scale);
        first=last+1;
        if(first<N)y+=h+menuPanelGap*scale;
    }
    ImGui::PopID();ImGui::SetCursorScreenPos(origin);ImGui::Dummy({width,y-origin.y+h});return changed;
}
template<size_t N> bool segments(const char* id,const char* const (&names)[N],int& selected,float scale,bool inlineGroup=false) {
    return textSegments(id,names,scale,[&](size_t i){return selected==int(i);},[&](size_t i){selected=int(i);},inlineGroup);
}
template<size_t N> bool toggles(const char* id,const char* const (&names)[N],std::array<bool,N>& selected,float scale,bool compact=false) {
    return textSegments(id,names,scale,[&](size_t i){return selected[i];},[&](size_t i){selected[i]=!selected[i];},compact);
}
}
