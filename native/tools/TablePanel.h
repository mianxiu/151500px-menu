#pragma once

// Table draft, canvas, geometry, and cell and style controls.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline void MenuToolsPanel::captureTable(){
    lastTableEdit=-1;
    tableSnapshot=std::make_shared<TableDraft>(TableDraft{cells,tableWidth,tableHeight,tablePosition,tableAlign,
        tablePlaced,cells.empty()?Json::object():tableStyle()});
}

inline void MenuToolsPanel::tableChanged(std::optional<int> priorSelection){
    checkpointDraft(nullptr,true);
    if(!undoDrafts.empty() && undoDrafts.back().table==tableSnapshot){
        undoDrafts.back().tableSelection=priorSelection.value_or(tableCell);
        if(tableRange.multiple())undoDrafts.back().tableRangeSelection=tableRange;
    }
    captureTable();
    tablePasteStatus.clear();
    tableLayoutDirty=true;
    tableWrapError.clear();
    tableWrapCommitPending=false;
    tableWrapDirtyAt=ImGui::GetTime();
}

inline void MenuToolsPanel::finishTableColumnDrag(){
    if(tableColumnChanged){tableChanged();tableColumnChanged=false;}
    tableColumnDrag=-1;
}

inline void MenuToolsPanel::tableCellChanged(size_t row,size_t column){
    const int cell=TableGrid::index(int(row),int(column));
    if(lastTableEdit==cell && tableSnapshot.use_count()==1){
        tableSnapshot->grid[row][column]=cells[row][column];
        tablePasteStatus.clear();
        tableLayoutDirty=true;
        tableWrapError.clear();
        tableWrapCommitPending=false;
        tableWrapDirtyAt=ImGui::GetTime();
    }else tableChanged();
    lastTableEdit=cell;
}

inline int MenuToolsPanel::tableDimension(const char* field){
    if(!field[0])return 0;
    char* end=nullptr;
    const long value=std::strtol(field,&end,10);
    return end!=field && !*end && value>=1 && value<=30000?int(value):-1;
}

inline bool MenuToolsPanel::tableCellHasInk(const std::string& value){
    const char* at=value.data();
    const char* end=at+value.size();
    while(at<end){
        unsigned c=0;
        const int bytes=ImTextCharFromUtf8(&c,at,end);
        if(!bytes)break;
        at+=bytes;
        const bool space=(c>=9 && c<=13) || (c>=28 && c<=32) || c==0x85 || c==0xa0 ||
            c==0x1680 || (c>=0x2000 && c<=0x200d) || c==0x2028 || c==0x2029 ||
            c==0x202f || c==0x205f || c==0x3000 || c==0xfeff;
        if(!space)return true;
    }
    return false;
}

inline bool MenuToolsPanel::editTableCell(size_t row,size_t column,ImVec2 size,float inset,float em,ImU32 ink){
    char value[513];
    auto& cell=cells[row][column];
    std::snprintf(value,sizeof(value),"%s",cell.c_str());
    const bool enter=MenuControls::gridCellInput("##cell",value,sizeof(value),size,inset,em,ink,
        !composingText(),TableCellText::lines(cell)>1);
    for(char* ch=value;*ch;++ch)if(static_cast<unsigned char>(*ch)<32 && *ch!='\n')*ch=' ';
    if(cell!=value){
        const char* end=value+std::strlen(value);
        const char* limit=value;
        for(int count=0;limit<end && count<128;++count){
            unsigned codepoint=0;
            limit+=ImTextCharFromUtf8(&codepoint,limit,end);
        }
        cell.assign(value,size_t(limit-value));requireText(cell);tableCellChanged(row,column);
    }
    return enter;
}

inline void MenuToolsPanel::loadTableStyle(const Json& style){
    tableWeights.fill(1024);tableColumnAlign.fill(0);tableColumnDrag=-1;
    tableMode=style.value("mode",std::string())=="tags"?1:0;
    tableRadius=style.value("radius",0);
    tablePadding=style.value("padding",-1);
    tableMargin=style.value("margin",-1);
    const auto readSides=[&](const char* key,std::array<int,4>& sides){
        sides={};
        if(!style.contains(key) || !style.at(key).is_array() || style.at(key).size()!=sides.size())return false;
        for(size_t i=0;i<sides.size();++i)sides[i]=style.at(key).at(i).get<int>();
        return true;
    };
    tablePaddingPerSide=readSides("padding_sides",tablePaddingSides);
    tableMarginPerSide=readSides("margin_sides",tableMarginSides);
    tableFontFamily=0;
    const auto family=style.value("font_family",std::string());
    for(int i=1;i<IM_ARRAYSIZE(tableFontFamilies);++i)if(family==tableFontFamilies[i])tableFontFamily=i;
    tableFontSize=style.value("font_size",0);
    tableVertical=-1;
    const auto vertical=style.value("vertical_align",std::string());
    for(int i=0;i<IM_ARRAYSIZE(tableVerticalKeys);++i)if(vertical==tableVerticalKeys[i])tableVertical=i;
    const auto fill=style.value("fill",Json(nullptr));
    const auto alternate=style.value("alternate_fill",Json(nullptr));
    const auto textColor=style.value("text_color",Json(nullptr));
    const auto validColor=[](const Json& color){
        return color.is_array() && color.size()==3 &&
            std::all_of(color.begin(),color.end(),[](const Json& c){return c.is_number() && c>=0 && c<=255;});
    };
    tableFillEnabled=validColor(fill);
    tableAlternateEnabled=validColor(alternate);
    tableTextColorEnabled=validColor(textColor);
    for(int i=0;i<3;++i){
        tableFill[i]=tableFillEnabled?fill.at(i).get<float>()/255.f:.9f;
        tableAlternate[i]=tableAlternateEnabled?alternate.at(i).get<float>()/255.f:(i==2?.97f:.94f);
        tableTextColor[i]=tableTextColorEnabled?textColor.at(i).get<float>()/255.f:.125f;
    }
    tableWrap=style.value("wrap",false);
    tableHeaderDrag={};tableCellDrag={};tableRowDrag={};tableRowWeights.clear();
    const auto rowWeights=style.value("row_weights",Json::array());
    if(tableWrap && rowWeights.is_array() && rowWeights.size()==cells.size() &&
       std::all_of(rowWeights.begin(),rowWeights.end(),[](const auto& weight){
           return weight.is_number_integer() && weight>=1 && weight<=100000;
       }))tableRowWeights=rowWeights.get<std::vector<int>>();
    tableHeader=style.value("header",false);
    tableHeaderBold=style.value("header_bold",false);
    tableHeaderRule=style.value("header_rule",false);
    const auto readColor=[&](const char* key,std::array<float,3>& result,std::array<float,3> fallback){
        const auto color=style.value(key,Json(nullptr));
        result=fallback;
        if(!validColor(color))return false;
        for(size_t i=0;i<result.size();++i)result[i]=color.at(i).get<float>()/255.f;
        return true;
    };
    tableHeaderFillEnabled=readColor("header_fill",tableHeaderFill,{.88f,.92f,.98f});
    tableHeaderTextEnabled=readColor("header_text_color",tableHeaderText,{.125f,.125f,.125f});
    tableBorderColorEnabled=readColor("border_color",tableBorderColor,{.125f,.125f,.125f});
    tableBorderWidth=style.value("border_width",0.);
    tableTagBorder=style.value("tag_border",true);
    tableBorderStyle=0;
    const auto border=style.value("border_style",std::string());
    for(int i=1;i<IM_ARRAYSIZE(tableBorderKeys);++i)if(border==tableBorderKeys[i])tableBorderStyle=i;
    const size_t columns=cells.empty()?0:std::min(cells.front().size(),tableWeights.size());
    const auto weights=style.value("weights",Json::array());
    if(weights.is_array())
        for(size_t i=0;i<std::min(columns,weights.size());++i)
            if(weights[i].is_number_integer() && weights[i]>=1 && weights[i]<=100000)tableWeights[i]=weights[i].get<int>();
    const auto alignments=style.value("alignments",Json::array());
    if(alignments.is_array())
        for(size_t i=0;i<std::min(columns,alignments.size());++i)
            for(int index=1;index<IM_ARRAYSIZE(tableColumnAlignKeys);++index)
                if(alignments[i]==tableColumnAlignKeys[index])tableColumnAlign[i]=index;
    tableCellFills.clear();
    const auto cellFills=style.value("cell_fills",Json::object());
    if(cellFills.is_object()){
        const int rowCount=int(cells.size()),colCount=int(columns);
        for(const auto& [coord,color]:cellFills.items()){
            int r=-1,c=-1;char extra=0;
            if(std::sscanf(coord.c_str(),"%d,%d%c",&r,&c,&extra)!=2 || r<0 || r>=rowCount || c<0 || c>=colCount || !validColor(color))continue;
            tableCellFills[{r,c}]={color.at(0).get<int>(),color.at(1).get<int>(),color.at(2).get<int>()};
        }
    }
}

inline Json MenuToolsPanel::tableStyle()const{
    Json alignments=Json::array();
    const size_t columns=cells.front().size();
    for(size_t i=0;i<columns;++i)alignments.push_back(tableColumnAlignKeys[tableColumnAlign[i]]);
    const auto rgb=[](const float* color,bool enabled)->Json{
        if(!enabled)return nullptr;
        return {int(std::lround(color[0]*255)),int(std::lround(color[1]*255)),int(std::lround(color[2]*255))};
    };
    Json style={{"mode",tableMode?"tags":"grid"},{"radius",tableRadius},{"fill",rgb(tableFill,tableFillEnabled)},
        {"alternate_fill",rgb(tableAlternate,tableAlternateEnabled)},{"alignments",alignments},
        {"weights",std::vector<int>(tableWeights.begin(),tableWeights.begin()+columns)}};
    if(tablePaddingPerSide)style["padding_sides"]=tablePaddingSides;
    else if(tablePadding>=0)style["padding"]=tablePadding;
    if(tableMarginPerSide)style["margin_sides"]=tableMarginSides;
    else if(tableMargin>=0)style["margin"]=tableMargin;
    if(tableFontFamily)style["font_family"]=tableFontFamilies[tableFontFamily];
    if(tableFontSize)style["font_size"]=tableFontSize;
    if(tableVertical>=0)style["vertical_align"]=tableVerticalKeys[tableVertical];
    if(tableTextColorEnabled)style["text_color"]=rgb(tableTextColor.data(),true);
    if(tableWrap){
        style["wrap"]=true;
        if(!tableRowWeights.empty())style["row_weights"]=tableRowWeights;
    }
    if(tableHeader)style["header"]=true;
    if(tableHeaderBold)style["header_bold"]=true;
    if(tableHeaderRule)style["header_rule"]=true;
    if(tableHeaderFillEnabled)style["header_fill"]=rgb(tableHeaderFill.data(),true);
    if(tableHeaderTextEnabled)style["header_text_color"]=rgb(tableHeaderText.data(),true);
    if(tableBorderStyle)style["border_style"]=tableBorderKeys[tableBorderStyle];
    if(tableBorderColorEnabled)style["border_color"]=rgb(tableBorderColor.data(),true);
    if(tableBorderWidth>0)style["border_width"]=tableBorderWidth;
    if(!tableTagBorder)style["tag_border"]=false;
    if(!tableCellFills.empty()){
        Json fills=Json::object();
        const int rowCount=int(cells.size()),colCount=int(columns);
        for(const auto& [coord,color]:tableCellFills){
            if(coord.first>=0 && coord.first<rowCount && coord.second>=0 && coord.second<colCount)
                fills[std::to_string(coord.first)+","+std::to_string(coord.second)]={color[0],color[1],color[2]};
        }
        if(!fills.empty())style["cell_fills"]=std::move(fills);
    }
    return style;
}

inline int MenuToolsPanel::tableVerticalAlign()const{return tableVertical>=0?tableVertical:tablePaddingPerSide?0:1;}

inline void MenuToolsPanel::drawTableTypography(float scale){
    if(tableWrap && !tableNativeTrial())return;
    MenuControls::sectionHeading("文本样式",scale,false);
    const char* families[]={"默认字体","微软雅黑","宋体","黑体","Arial","Calibri","Times New Roman"};
    size_t selected=tableFontFamily;
    MenuControls::fieldLabel("字体",ImGui::CalcTextSize("字体").x+menuControlPadding*scale);
    ImGui::SetNextItemWidth(-1);
    if(MenuControls::choice("##table-font",families,selected)){tableFontFamily=int(selected);tableChanged();}
    bool customSize=tableFontSize>0;
    if(MenuControls::check("固定字号",customSize)){tableFontSize=customSize?12:0;tableChanged();}
    if(customSize){
        double size=tableFontSize;
        if(MenuControls::number("##table-font-size",size,ImGui::GetContentRegionAvail().x,1,1,1296,"%.0f pt")){
            tableFontSize=int(std::lround(size));tableChanged();
        }
    }
    if(MenuControls::check("自定字色",tableTextColorEnabled))tableChanged();
    if(tableTextColorEnabled){
        ImGui::SameLine();
        float textColor[3]={tableTextColor[0],tableTextColor[1],tableTextColor[2]};
        if(editorColor("##table-text-color",textColor)){
            std::copy_n(textColor,3,tableTextColor.begin());tableChanged();
        }
    }
    const char* align[]={"左对齐","居中","右对齐"};
    if(MenuControls::segments("##table-align",align,tableAlign,scale))tableChanged();
    const char* vertical[]={"顶对齐","垂直居中","底对齐"};
    int next=tableVerticalAlign();
    if(MenuControls::segments("##table-vertical-align",vertical,next,scale) && next!=tableVerticalAlign()){
        tableVertical=next;tableChanged();
    }
}

inline void MenuToolsPanel::drawTableColorOption(const char* label,const char* id,bool& enabled,float* rgb){
    if(MenuControls::check(label,enabled))tableChanged();
    if(enabled){
        ImGui::SameLine();
        if(editorColor(id,rgb))tableChanged();
    }
}

inline void applyTablePreset(MenuToolsPanel& panel,const std::string& name,bool canWrap){
    const auto previous=panel.tableStyle();
    auto appearance=panel.tablePresetLibrary.at(name).at("style");
    appearance["weights"]=previous.at("weights");
    appearance["alignments"]=previous.at("alignments");
    if(previous.contains("cell_fills"))appearance["cell_fills"]=previous.at("cell_fills");
    if(previous.contains("row_weights")){
        appearance["wrap"]=true;appearance["row_weights"]=previous.at("row_weights");
    }
    if(appearance.value("wrap",false) && !canWrap){
        panel.tablePresetError="当前表格不支持此预设的自动换行。\nThis table does not support the preset's automatic wrapping.";
        requireText(panel.tablePresetError);
        return;
    }
    panel.loadTableStyle(appearance);
    if(panel.tableWrap && (panel.tableDimension(panel.tableWidth)<=0 || panel.tableDimension(panel.tableHeight)<=0)){
        const auto size=panel.tableSize();
        panel.setTableSize(size.x,size.y);
    }
    panel.selectedTablePreset=name;
    panel.tablePresetError.clear();
    panel.tableChanged();
}

inline void MenuToolsPanel::drawTablePresets(float scale){
    if(!MenuControls::section("表格预设",false))return;
    std::vector<std::pair<std::string,std::string>> rows;
    for(const auto& item:tablePresetLibrary.items())rows.emplace_back(item.key(),item.key());
    const char* label=selectedTablePreset.empty()?"应用表格样式":selectedTablePreset.c_str();
    ImGui::BeginDisabled(tablePresetPending);
    const int index=MenuControls::listChoice("##table-presets",label,rows,nullptr,nullptr,nullptr,{},scale,"暂无表格预设");
    if(index>=0)applyTablePreset(*this,rows[index].second,tableNativeTrial());
    MenuControls::input("##table-preset-name","预设名称",tablePresetName,sizeof(tablePresetName));
    const auto submit=[&](Json command){
        tablePresetPending=true;tablePresetError.clear();
        sendMenuTool("menu.tools.preferences",Json{{"table_preset",std::move(command)}});
    };
    ImGui::BeginDisabled(!tablePresetName[0]);
    if(MenuControls::button("保存当前表格样式",scale)){
        auto appearance=tableStyle();
        appearance.erase("weights");appearance.erase("alignments");appearance.erase("row_weights");appearance.erase("cell_fills");
        submit({{"action","save"},{"name",tablePresetName},{"style",std::move(appearance)}});
    }
    ImGui::EndDisabled();
    const bool editable=tablePresetLibrary.contains(selectedTablePreset) &&
        !tablePresetLibrary.at(selectedTablePreset).value("builtin",true);
    ImGui::BeginDisabled(!editable);
    ImGui::BeginDisabled(!tablePresetName[0]);
    if(MenuControls::button("重命名预设",scale))
        submit({{"action","rename"},{"name",selectedTablePreset},{"new_name",tablePresetName}});
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(MenuControls::button("删除预设",scale))submit({{"action","delete"},{"name",selectedTablePreset}});
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if(!tablePresetError.empty()){MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",tablePresetError.c_str());}
}

inline void MenuToolsPanel::drawTableAppearance(float scale){
    drawTablePresets(scale);
    MenuControls::sectionHeading("表头",scale);
    if(MenuControls::check("首行为表头",tableHeader))tableChanged();
    if(tableHeader){
        if(MenuControls::check("表头加粗",tableHeaderBold))tableChanged();
        if(MenuControls::check("表头底线",tableHeaderRule))tableChanged();
        drawTableColorOption("表头底色","##table-header-fill",tableHeaderFillEnabled,tableHeaderFill.data());
        drawTableColorOption("表头字色","##table-header-text",tableHeaderTextEnabled,tableHeaderText.data());
    }
    MenuControls::sectionHeading("边框",scale);
    if(!tableMode){
        const char* labels[]={"网格","仅横线","三线表","仅外框","无边框"};
        size_t border=tableBorderStyle;
        ImGui::SetNextItemWidth(-1);
        if(MenuControls::choice("##table-border-style",labels,border)){tableBorderStyle=int(border);tableChanged();}
    }else if(MenuControls::check("标签描边",tableTagBorder))tableChanged();
    const bool borderVisible=tableMode?tableTagBorder:tableBorderStyle!=NoBorder;
    ImGui::BeginDisabled(!borderVisible && !(tableHeader && tableHeaderRule));
    drawTableColorOption("自定边框颜色","##table-border-color",tableBorderColorEnabled,tableBorderColor.data());
    bool customWidth=tableBorderWidth>0;
    if(MenuControls::check("自定边框粗细",customWidth)){
        tableBorderWidth=customWidth?std::clamp(tableCanvas[2]/72.f,.5f,12.f):0.f;
        tableChanged();
    }
    if(customWidth){
        double width=tableBorderWidth;
        if(MenuControls::number("##table-border-width",width,ImGui::GetContentRegionAvail().x,.5,.5,12,"%.1f px")){
            tableBorderWidth=width;tableChanged();
        }
    }
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawTableSpacing(const char* title,int& uniform,bool& perSide,std::array<int,4>& sides,int defaultValue,float scale){
    ImGui::PushID(title);
    MenuControls::sectionHeading(title,scale);
    const char* modes[]={"默认","统一","分侧"};
    int mode=perSide?2:uniform>=0?1:0;
    if(MenuControls::segments("##spacing-mode",modes,mode,scale)){
        const int initial=uniform>=0?uniform:defaultValue;
        if(mode==2 && !perSide)sides.fill(initial);
        if(mode==1)uniform=perSide?sides[0]:initial;
        if(mode==0)uniform=-1;
        perSide=mode==2;tableChanged();
    }
    const auto edit=[&](const char* name,int& current){
        double value=current;
        if(*name)MenuControls::fieldLabel(name,ImGui::CalcTextSize(name).x+menuControlPadding*scale);
        ImGui::PushID(name);
        if(MenuControls::number("##spacing",value,std::max(1.f,ImGui::GetContentRegionAvail().x),1,0,15000,"%.0f px")){
            current=int(std::lround(value));tableChanged();
        }
        ImGui::PopID();
    };
    if(mode==1)edit("",uniform);
    if(mode==2){
        MenuControls::propertyPair("##vertical",scale,true,[&]{edit("上",sides[0]);},[&]{edit("下",sides[2]);});
        MenuControls::propertyPair("##horizontal",scale,true,[&]{edit("左",sides[3]);},[&]{edit("右",sides[1]);});
    }
    ImGui::PopID();
}

inline int MenuToolsPanel::tableDividerOffset(double displacement,double span,int total,int before,int after){
    const int desired=int(std::lround(std::clamp(displacement/span,-1.0,1.0)*total));
    return std::clamp(desired,std::max(1-before,after-100000),std::min(after-1,100000-before));
}

inline void MenuToolsPanel::drawTableHeaderLabel(ImDrawList& draw,const ImRect& bounds,const char* value,bool selected,float scale){
    const MenuTextStyle text(MenuTextRole::Secondary);
    draw.AddRectFilled(bounds.Min,bounds.Max,ImGui::GetColorU32(selected?ImGuiCol_ButtonHovered:ImGuiCol_FrameBg));
    draw.AddRect(bounds.Min,bounds.Max,ImGui::GetColorU32(ImGuiCol_Border),0,0,menuControlBorder*scale);
    const auto measured=ImGui::CalcTextSize(value),center=bounds.GetCenter();
    if(measured.x+2>=bounds.GetWidth() || measured.y+2>=bounds.GetHeight())return;
    draw.AddText({center.x-measured.x*.5f,center.y-measured.y*.5f},ImGui::GetColorU32(ImGuiCol_Text),value);
}

inline TableGrid::ColumnEdges MenuToolsPanel::tableEdges(float width)const{
    const size_t cols=cells.front().size();
    const int total=std::accumulate(tableWeights.begin(),tableWeights.begin()+cols,0);
    TableGrid::ColumnEdges edges{};
    int weight=0;
    for(size_t i=0;i<cols;++i){weight+=tableWeights[i];edges[i+1]=width*weight/total;}
    return edges;
}

inline void MenuToolsPanel::selectTableCell(int index,bool edit){
    if(index!=tableCell || !tableEditing || !edit)lastTableEdit=-1;
    if(edit && index>=0 && (index!=tableCell || !tableEditing)){
        tableEditOriginal=cells[TableGrid::row(index)][TableGrid::column(index)];
    }
    tableCell=index;tableRange={};tableFocus=tableEditing=edit;
    if(index>=0){
        const auto it=tableCellFills.find({TableGrid::row(index),TableGrid::column(index)});
        if(it!=tableCellFills.end()){
            tableCellFillDraft={it->second[0]/255.f,it->second[1]/255.f,it->second[2]/255.f};
        }
    }
}

inline TableGrid::Range MenuToolsPanel::selectedTableRange()const{
    if(tableCell<0 || cells.empty())return {};
    const int rows=int(cells.size()),columns=int(cells.front().size());
    const auto cell=TableGrid::between(tableCell,tableCell);
    if(!cell.valid(rows,columns))return {};
    return tableRange.valid(rows,columns) && tableRange.containsRow(cell.top) && tableRange.containsColumn(cell.left)?
        tableRange:cell;
}

inline TableGrid::Range MenuToolsPanel::visibleTableRange()const{
    return tableCellDrag.snapshot && tableCellDrag.preview.multiple()?tableCellDrag.preview:selectedTableRange();
}

inline std::string MenuToolsPanel::tableSelectionTsv()const{
    return TableClipboard::encode(TableGrid::copyRange(cells,selectedTableRange()));
}

inline std::string MenuToolsPanel::tableRangeLabel()const{
    if(tableCell<0 || cells.empty() || cells.front().empty())return "";
    const auto range=selectedTableRange();
    if(!range.valid(int(cells.size()),int(cells.front().size())))return "";
    std::string label=std::string(1,char('A'+range.left))+std::to_string(range.top+1);
    if(range.multiple())label+=":"+std::string(1,char('A'+range.right-1))+std::to_string(range.bottom);
    return label;
}

inline bool MenuToolsPanel::clearTableSelection(){
    if(!TableGrid::clearRange(cells,selectedTableRange()))return false;
    tableChanged();
    return true;
}

inline bool MenuToolsPanel::tableSelectionKeyboard(bool available)const{
    return available && !tableHeaderDrag.snapshot && !tableCellDrag.snapshot && tableRowDrag.edge==0 &&
        !tableGrip && !tableMoving && tableColumnDrag<0 && !canvasPanning && canvasState!=CanvasState::stale &&
        tableCell>=0 && !cells.empty() && selectedTableRange().valid(int(cells.size()),int(cells.front().size())) &&
        !composingText() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && (!ImGui::IsAnyItemActive() || tableEditing);
}

inline void MenuToolsPanel::copySelectedTableCells(){
    const auto& io=ImGui::GetIO();
    if(!tableEditing && io.KeyCtrl && !io.KeyAlt && !io.KeySuper && ImGui::IsKeyPressed(ImGuiKey_C,false))
        ImGui::SetClipboardText(tableSelectionTsv().c_str());
}

inline void MenuToolsPanel::handleTableSelectionKeys(bool available,bool allowDirectType){
    const auto& io=ImGui::GetIO();
    if(available && !tableEditing && !cells.empty() && !cells.front().empty() &&
       !tableHeaderDrag.snapshot && !tableCellDrag.snapshot && tableRowDrag.edge==0 &&
       !tableGrip && !tableMoving && tableColumnDrag<0 && !canvasPanning && canvasState!=CanvasState::stale &&
       !composingText() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
       ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::IsAnyItemActive() &&
       io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper && ImGui::IsKeyPressed(ImGuiKey_A,false)){
        selectTableCell(0,false);
        tableRange={0,0,int(cells.size()),int(cells.front().size())};
        return;
    }
    const bool cellKeyboard=tableSelectionKeyboard(available);
    if(!cellKeyboard)return;
    if(io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper){
        if(ImGui::IsKeyPressed(ImGuiKey_V,ImGuiInputFlags_None,ImGuiKeyOwner_Any)){
            const char* data=ImGui::GetClipboardText();
            if(data && (!tableEditing || std::strpbrk(data,"\t\r\n"))){
                ImGui::ClearActiveID();pasteTableBlock(data);
            }
        }
        if(!tableEditing && ImGui::IsKeyPressed(ImGuiKey_X,false)){
            ImGui::SetClipboardText(tableSelectionTsv().c_str());
            clearTableSelection();
        }
    }
    copySelectedTableCells();
    if(tableEditing || io.KeyCtrl || io.KeyAlt || io.KeySuper)return;
    const int rows=int(cells.size()),columns=int(cells.front().size());
    int row=TableGrid::row(tableCell),col=TableGrid::column(tableCell);
    int dRow=0,dCol=0;
    if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))--dCol;
    if(ImGui::IsKeyPressed(ImGuiKey_RightArrow))++dCol;
    if(ImGui::IsKeyPressed(ImGuiKey_UpArrow))--dRow;
    if(ImGui::IsKeyPressed(ImGuiKey_DownArrow))++dRow;
    const bool tabPressed=ImGui::IsKeyPressed(ImGuiKey_Tab,ImGuiInputFlags_None,ImGuiKeyOwner_Any);
    if(tabPressed){
        const int step=io.KeyShift?-1:1;
        const int flat=std::clamp(row*columns+col+step,0,rows*columns-1);
        selectTableCell(TableGrid::index(flat/columns,flat%columns),false);
        row=TableGrid::row(tableCell);col=TableGrid::column(tableCell);
    }else if(dRow || dCol){
        if(io.KeyShift){
            const auto cur=selectedTableRange();
            const int focusRow=std::clamp((cur.bottom-1==row && cur.top<row?cur.top:cur.bottom-1)+dRow,0,rows-1);
            const int focusCol=std::clamp((cur.right-1==col && cur.left<col?cur.left:cur.right-1)+dCol,0,columns-1);
            tableRange=TableGrid::between(tableCell,TableGrid::index(focusRow,focusCol));
        }else{
            const int index=TableGrid::index(std::clamp(row+dRow,0,rows-1),std::clamp(col+dCol,0,columns-1));
            if(index!=tableCell)selectTableCell(index,false);
        }
    }
    const int index=tableCell;
    if(ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false)){
        clearTableSelection();
    }else if(ImGui::IsKeyPressed(ImGuiKey_F2,false) || ImGui::IsKeyPressed(ImGuiKey_Enter,false)){
        selectTableCell(index,true);
    }else if(allowDirectType && !io.InputQueueCharacters.empty() && !ImGui::IsKeyDown(ImGuiKey_Space)){
        std::string text;
        int count=0;
        for(auto c:io.InputQueueCharacters)if(c>=32 && c!=127 && count<128){
            char bytes[5]{};ImTextCharToUtf8(bytes,c);text+=bytes;++count;
        }
        if(!text.empty()){
            selectTableCell(index,true);
            cells[TableGrid::row(index)][TableGrid::column(index)]=std::move(text);
            requireText(cells[TableGrid::row(index)][TableGrid::column(index)]);tableCellChanged(TableGrid::row(index),TableGrid::column(index));
            ImGui::GetIO().InputQueueCharacters.clear();
        }
    }
}

inline bool MenuToolsPanel::drawTableCellContextMenu(bool available,float scale){
    if(!ImGui::BeginPopup("##table-cell-actions"))return false;
    bool changed=false;
    const int rows=int(cells.size()),cols=int(cells.front().size());
    const int row=std::clamp(TableGrid::row(tableCell),0,rows-1);
    const int col=std::clamp(TableGrid::column(tableCell),0,cols-1);
    const auto range=tableRangeLabel();
    if(!range.empty())MenuControls::detailLine(("选区 "+range).c_str(),scale);
    ImGui::BeginDisabled(!available);
    if(MenuControls::button("复制选区 (Ctrl+C)",scale)){
        ImGui::SetClipboardText(tableSelectionTsv().c_str());ImGui::CloseCurrentPopup();
    }
    if(MenuControls::button("剪切选区 (Ctrl+X)",scale)){
        ImGui::SetClipboardText(tableSelectionTsv().c_str());changed=clearTableSelection();ImGui::CloseCurrentPopup();
    }
    const char* clip=ImGui::GetClipboardText();
    ImGui::BeginDisabled(!clip || !*clip);
    if(MenuControls::button("粘贴 (Ctrl+V)",scale)){
        if(clip)changed=pasteTableBlock(clip);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if(MenuControls::button("清空内容 (Del)",scale)){
        changed=clearTableSelection();ImGui::CloseCurrentPopup();
    }
    ImGui::Separator();
    if(drawTableStructure(true,row,col,scale)){changed=true;ImGui::CloseCurrentPopup();}
    if(drawTableStructure(false,row,col,scale)){changed=true;ImGui::CloseCurrentPopup();}
    ImGui::Separator();
    if(MenuControls::button("填充选区底色",scale)){
        const std::array<int,3> rgb{
            int(std::lround(std::clamp(tableCellFillDraft[0],0.f,1.f)*255.f)),
            int(std::lround(std::clamp(tableCellFillDraft[1],0.f,1.f)*255.f)),
            int(std::lround(std::clamp(tableCellFillDraft[2],0.f,1.f)*255.f))
        };
        changed=applyTableSelectionFill(&rgb);ImGui::CloseCurrentPopup();
    }
    if(MenuControls::button("清除选区底色",scale)){
        changed=applyTableSelectionFill(nullptr);ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
    return changed;
}

inline void MenuToolsPanel::drawTableFooterStatus(float scale,float height)const{
    if(revision.empty() || height<=0.f)return;
    const auto start=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    std::string message;
    if(!error.empty())message=error;
    else if(!tableWrapError.empty())message=tableWrapError;
    else if(!canvasMessage.empty())message=canvasMessage;
    else if(pending && pendingAction=="text.table.layout")message="正在同步自动换行预览…";
    else if(pending && pendingAction=="text.table")message="正在写入表格到 Photoshop…";
    else if(canvasState==CanvasState::waiting)message="正在读取画布背景…";
    else if(!tablePasteStatus.empty())message=tablePasteStatus;
    else if(tableCanvas[0]>0 && tableCanvas[1]>0){
        char info[96];
        std::snprintf(info,sizeof(info),"画布 %.0f × %.0f px · %.0f ppi · F 聚焦 · Z 缩放 · 空格平移",
            tableCanvas[0],tableCanvas[1],tableCanvas[2]>0?tableCanvas[2]:72.f);
        message=info;
    }
    ImGui::PushClipRect(start,{start.x+width,start.y+height},true);
    {
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",message.c_str());
    }
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(start);
    ImGui::InvisibleButton("##table-footer-tip",{std::max(1.f,width),height});
    if(!message.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip(message.c_str(),scale);
}

inline void MenuToolsPanel::cancelTableCellEdit(){
    if(tableEditing && tableCell>=0 && lastTableEdit==tableCell && !undoDrafts.empty()){
        // A cell editing session contributes exactly one table checkpoint.
        if(undoDrafts.back().tableOnly && undoDrafts.back().table){
            cells[TableGrid::row(tableCell)][TableGrid::column(tableCell)]=tableEditOriginal;
            tableSnapshot=undoDrafts.back().table;undoDrafts.pop_back();
            tableLayoutDirty=true;
        }
    }
    lastTableEdit=-1;tableEditing=tableFocus=false;
}

inline int MenuToolsPanel::averageTableRowWeight()const{
    return std::accumulate(tableRowWeights.begin(),tableRowWeights.end(),0)/int(tableRowWeights.size());
}

inline bool MenuToolsPanel::pasteTableBlock(std::string_view text){
    if(tableCell<0 || cells.empty() || cells.front().empty())return false;
    const auto row=size_t(TableGrid::row(tableCell)),column=size_t(TableGrid::column(tableCell)),prior=cells.front().size();
    if(row>=cells.size() || column>=prior)return false;
    auto data=TableClipboard::parse(text,TableGrid::maxRows-row,TableGrid::maxColumns-column);
    const auto columns=std::max(prior,column+data.columns);
    const int weight=std::accumulate(tableWeights.begin(),tableWeights.begin()+prior,0)/int(prior);
    for(size_t j=prior;j<columns;++j){tableWeights[j]=weight;tableColumnAlign[j]=0;}
    cells.resize(std::max(cells.size(),row+data.rows.size()));
    if(!tableRowWeights.empty())tableRowWeights.resize(cells.size(),averageTableRowWeight());
    for(auto& line:cells)line.resize(columns);
    for(size_t i=0;i<data.rows.size();++i)for(size_t j=0;j<data.rows[i].size();++j){
        cells[row+i][column+j]=std::move(data.rows[i][j]);requireText(cells[row+i][column+j]);
    }
    tableEditing=tableFocus=false;tableChanged();
    tablePasteStatus="已粘贴 "+std::to_string(data.rows.size())+" × "+std::to_string(data.columns)+
        (data.clipped?"，超出上限部分已截断":"");
    return true;
}

inline ImVec2 MenuToolsPanel::tableDropPosition(ImVec2 pointer,ImVec2 origin,ImVec2 travel,float fit){
    return {travel.x>0?std::clamp((pointer.x-origin.x)/fit/travel.x,0.f,1.f):0.f,
            travel.y>0?std::clamp((pointer.y-origin.y)/fit/travel.y,0.f,1.f):0.f};
}

inline bool MenuToolsPanel::tableReadPending()const{
    return pendingAction=="text.canvas" || pendingAction=="text.fonts" || pendingAction=="text.preview" ||
        pendingAction=="text.proof" || pendingAction=="text.find" || pendingAction=="text.table.layout";
}

inline void MenuToolsPanel::drawTableInsertion(float scale){
    if(tableWrap)return;
    ImGui::BeginDisabled(tableCanvas[0]<=0 || tableCanvas[1]<=0 || (pending && !tableReadPending()));
    const char* label=tablePlaced?"拖动表格":"新建表格";
    if(MenuControls::button(label,scale) && !tablePlaced){
        tablePlaced=true;tablePosition={.5f,.5f};tableChanged();selectTableCell(0,true);
    }
    if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoDisableHover)){
        ImGui::SetDragDropPayload("TYPESET_TABLE",nullptr,0);
        MenuTextStyle text(MenuTextRole::Control);
        ImGui::TextUnformatted("拖到画布放置表格");
        ImGui::EndDragDropSource();
    }
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        MenuControls::tip(tablePlaced?"拖到画布上的新位置":"单击居中放置，或拖到画布指定位置",scale);
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::changeTableStructure(bool rowAxis,int row,int column,int delta,bool after){
    const int rows=int(cells.size()),cols=int(cells.front().size());
    int& index=rowAxis?row:column;
    const int count=rowAxis?rows:cols,limit=rowAxis?TableGrid::maxRows:TableGrid::maxColumns;
    if(index<0 || index>=count || (delta<0?count<=1:count>=limit))return;
    if(after && delta>0)++index;
    if(rowAxis){
        if(delta>0){
            cells.emplace(cells.begin()+index,cols);
            if(!tableRowWeights.empty())tableRowWeights.insert(tableRowWeights.begin()+index,averageTableRowWeight());
        }else{
            cells.erase(cells.begin()+index);
            if(!tableRowWeights.empty())tableRowWeights.erase(tableRowWeights.begin()+index);
        }
    }else if(delta>0){
        const int average=std::accumulate(tableWeights.begin(),tableWeights.begin()+cols,0)/cols;
        for(auto& line:cells)line.emplace(line.begin()+index);
        std::move_backward(tableWeights.begin()+index,tableWeights.begin()+cols,tableWeights.begin()+cols+1);
        std::move_backward(tableColumnAlign.begin()+index,tableColumnAlign.begin()+cols,tableColumnAlign.begin()+cols+1);
        tableWeights[index]=average;tableColumnAlign[index]=0;
    }else{
        for(auto& line:cells)line.erase(line.begin()+index);
        std::move(tableWeights.begin()+index+1,tableWeights.begin()+cols,tableWeights.begin()+index);
        std::move(tableColumnAlign.begin()+index+1,tableColumnAlign.begin()+cols,tableColumnAlign.begin()+index);
        tableWeights[cols-1]=1024;tableColumnAlign[cols-1]=0;
    }
    remapTableCellFillsForStructure(rowAxis,index,delta);
    if(delta<0)index=std::min(index,count-2);
    selectTableCell(TableGrid::index(row,column),false);tableChanged();
}

inline void MenuToolsPanel::remapTableCellFillsForMove(bool rowAxis,int source,int destination){
    if(tableCellFills.empty())return;
    std::map<std::pair<int,int>,std::array<int,3>> next;
    for(const auto& [coord,color]:tableCellFills){
        int r=coord.first,c=coord.second;
        if(rowAxis)r=TableGrid::movedIndex(r,source,destination);
        else c=TableGrid::movedIndex(c,source,destination);
        next[{r,c}]=color;
    }
    tableCellFills=std::move(next);
}

inline void MenuToolsPanel::remapTableCellFillsForStructure(bool rowAxis,int index,int delta){
    if(tableCellFills.empty())return;
    std::map<std::pair<int,int>,std::array<int,3>> next;
    for(const auto& [coord,color]:tableCellFills){
        int r=coord.first,c=coord.second;
        int& axis=rowAxis?r:c;
        if(delta>0){
            if(axis>=index)++axis;
            next[{r,c}]=color;
        }else if(delta<0){
            if(axis==index)continue;
            if(axis>index)--axis;
            next[{r,c}]=color;
        }
    }
    tableCellFills=std::move(next);
}

inline void MenuToolsPanel::pruneTableCellFills(){
    if(tableCellFills.empty() || cells.empty())return;
    const int rowCount=int(cells.size()),colCount=int(cells.front().size());
    for(auto it=tableCellFills.begin();it!=tableCellFills.end();){
        if(it->first.first<0 || it->first.first>=rowCount || it->first.second<0 || it->first.second>=colCount)
            it=tableCellFills.erase(it);
        else ++it;
    }
}

inline bool MenuToolsPanel::applyTableSelectionFill(const std::array<int,3>* color){
    if(cells.empty() || cells.front().empty() || tableCell<0)return false;
    const auto range=selectedTableRange();
    if(!range.valid(int(cells.size()),int(cells.front().size())))return false;
    bool changed=false;
    for(int r=range.top;r<range.bottom;++r){
        for(int c=range.left;c<range.right;++c){
            if(color){
                auto it=tableCellFills.find({r,c});
                if(it==tableCellFills.end() || it->second!=*color){
                    tableCellFills[{r,c}]=*color;changed=true;
                }
            }else{
                if(tableCellFills.erase({r,c})>0)changed=true;
            }
        }
    }
    if(changed)tableChanged();
    return changed;
}

inline bool MenuToolsPanel::drawTableStructure(bool rowAxis,int row,int col,float scale){
    const int count=int(rowAxis?cells.size():cells.front().size());
    const char* labels[]={rowAxis?"在上方插入行":"在左侧插入列",rowAxis?"在下方添加行":"在右侧添加列",rowAxis?"删除行":"删除列"};
    bool changed=false;
    for(int i=0;i<3;++i){
        if(i)ImGui::SameLine();
        ImGui::BeginDisabled(i==2?count<=1:count>=(rowAxis?TableGrid::maxRows:TableGrid::maxColumns));
        if(MenuControls::iconButton(labels[i],(rowAxis?95:97)+(i==2),scale)){
            changeTableStructure(rowAxis,row,col,i==2?-1:1,i==1);changed=true;
        }
        ImGui::EndDisabled();
    }
    return changed;
}

inline void MenuToolsPanel::fitTableContent(){
    auto* painter=canvasGlyphTarget.prepare(device);
    if(!painter)return;
    const float density=tableCanvas[2]>0?tableCanvas[2]/72.f:1.f,em=(tableFontSize?tableFontSize:12)*density;
    const int cols=int(cells.front().size());
    const int weight=std::accumulate(tableWeights.begin(),tableWeights.begin()+cols,0);
    const auto sides=[&](bool horizontal){
        const int i=horizontal?1:0,j=horizontal?3:2;
        const auto margin=tableMarginPerSide?tableMarginSides[i]+tableMarginSides[j]:2*std::max(0,tableMargin<0?(tableMode?int(std::ceil(3*density)):0):tableMargin);
        const auto padding=tablePaddingPerSide?tablePaddingSides[i]+tablePaddingSides[j]:2*(tablePadding<0?int(std::ceil(4*density)):tablePadding);
        return float(margin+padding)+2*std::max(1.f,density);
    };
    if(tableWrap){
        const float currentWidth=tableSize().x;
        const auto edges=tableEdges(currentWidth);
        const float verticalSide=sides(false),horizontalSide=sides(true);
        float totalHeight=0.f;
        for(size_t row=0;row<cells.size();++row){
            float rowHeight=em*TableCellText::lineHeight;
            for(int i=0;i<cols;++i){
                const auto& text=cells[row][i];
                const float contentW=std::max(1.f,(edges[i+1]-edges[i])-horizontalSide);
                const int explicitLines=TableCellText::lines(text);
                rowHeight=std::max(rowHeight,TableCellText::blockHeight(explicitLines,em));
                if(!tableCellHasInk(text))continue;
                FontSampleRaster::DraftParagraph para;para.text=wideText(text);
                para.leading=em*TableCellText::lineHeight;
                const bool bold=row==0 && tableHeader && tableHeaderBold;
                para.runs.push_back({{0,UINT32(para.text.size())},tablePostScriptFaces[tableFontFamily],em,0,{0,0,0},bold,false,false,false,{}});
                std::vector<FontSampleRaster::DraftLayout> lines;DWRITE_TEXT_METRICS metrics{};
                if(!fontRaster.layoutDraft({para},contentW,30000,em,true,*painter,lines) || FAILED(lines.front().text->GetMetrics(&metrics)))return;
                rowHeight=std::max(rowHeight,std::max(metrics.height,TableCellText::blockHeight(int(std::max<UINT32>(1,metrics.lineCount)),em)));
            }
            totalHeight+=std::ceil(rowHeight+verticalSide+2.f*density);
        }
        const float maxH=tableObject?30000.f:std::min(30000.f,tableCanvas[1]);
        const float areaMaxH=std::floor(64000000.f/std::max(1.f,currentWidth));
        const float limitH=std::max(1.f,std::min(maxH,areaMaxH));
        const float fittedH=std::min(totalHeight,limitH);
        setTableSize(currentWidth,fittedH);tableChanged();
        tablePasteStatus=totalHeight>limitH?"换行内容超出画布高度上限，已适配最大可用高度":"";
        return;
    }
    float width=1,height=em;
    for(size_t row=0;row<cells.size();++row)for(int i=0;i<cols;++i){
        const auto& text=cells[row][i];
        const int linesInCell=TableCellText::lines(text);
        FontSampleRaster::DraftParagraph para;para.text=wideText(text);
        if(linesInCell>1)para.leading=em*TableCellText::lineHeight;
        const bool bold=row==0 && tableHeader && tableHeaderBold;
        para.runs.push_back({{0,UINT32(para.text.size())},tablePostScriptFaces[tableFontFamily],em,0,{0,0,0},bold,false,false,false,{}});
        std::vector<FontSampleRaster::DraftLayout> lines;DWRITE_TEXT_METRICS metrics{};
        if(!fontRaster.layoutDraft({para},30000,30000,em,false,*painter,lines) || FAILED(lines.front().text->GetMetrics(&metrics)))return;
        width=std::max(width,(metrics.widthIncludingTrailingWhitespace+sides(true))*weight/tableWeights[i]);
        height=std::max(height,linesInCell>1?TableCellText::blockHeight(linesInCell,em):metrics.height);
    }
    height=std::ceil((height+sides(false))*cells.size());
    width=std::ceil(width);
    const float cap=std::min({1.f,(tableObject?30000.f:std::min(30000.f,tableCanvas[0]))/width,
        (tableObject?30000.f:std::min(30000.f,tableCanvas[1]))/height,std::sqrt(64000000.f/(width*height))});
    if(cap<=0)return;
    setTableSize(std::floor(width*cap),std::floor(height*cap));tableChanged();
    tablePasteStatus=cap<1?"内容超出可用尺寸，已适合画布":"";
}

inline void MenuToolsPanel::setTableSize(float width,float height){
    const int maxW=!tableObject && tableCanvas[0]>0?std::min(30000,int(std::floor(tableCanvas[0]))):30000;
    const int maxH=!tableObject && tableCanvas[1]>0?std::min(30000,int(std::floor(tableCanvas[1]))):30000;
    std::snprintf(tableWidth,sizeof(tableWidth),"%d",std::clamp(int(std::ceil(width)),1,std::max(1,maxW)));
    std::snprintf(tableHeight,sizeof(tableHeight),"%d",std::clamp(int(std::ceil(height)),1,std::max(1,maxH)));
    tableLayoutDirty=true;
}

inline void MenuToolsPanel::drawTable(float scale){
    if(tableWrap && !tableNativeTrial()){
        ImGui::TextUnformatted("当前画布不支持核对自动换行表格，现有内容已保留");
        return;
    }
    if(cells.empty() || cells.front().empty())return;
    const int cols=int(cells.front().size());
    const int rows=int(cells.size());
    const int selectedRow=tableCell<0?rows-1:std::min(TableGrid::row(tableCell),rows-1);
    const int selectedCol=tableCell<0?cols-1:std::min(TableGrid::column(tableCell),cols-1);
    ImGui::BeginDisabled(pending && !tableReadPending());
    if(!tableObject){
        if(!standaloneTable && tablePlaced && MenuControls::button("撤下表格",scale)){tablePlaced=false;tableChanged();tableCell=-1;tableEditing=false;}
        if(!tablePlaced && tableCanvas[0]>0 && tableCanvas[1]>0){
            MenuTextStyle text(MenuTextRole::Secondary);
            ImGui::TextWrapped("点击「新建表格」居中放置，也可把按钮拖到画布上。");
        }
        if(tableCanvas[0]<=0 || tableCanvas[1]<=0){
            MenuTextStyle text(MenuTextRole::Secondary);
            ImGui::TextWrapped("表格需要 RGB 8 位文档和最新的 Photoshop 插件。");
            ImGui::EndDisabled();return;
        }
    }
    if(tableNativeTrial()){
        if(MenuControls::check("自动换行",tableWrap)){
            if(tableWrap){const auto size=tableSize();setTableSize(size.x,size.y);}
            else {tableRowDrag={};tableRowWeights.clear();}
            tableNativeLayoutId.clear();tableNativePresented=false;tableChanged();
        }
        if(tableWrap)drawWrappedTableControls(scale);
    }
    MenuControls::sectionHeading("结构",scale,false);
    drawTableStructure(true,selectedRow,selectedCol,scale);
    drawTableStructure(false,selectedRow,selectedCol,scale);
    if(MenuControls::button("复制为 TSV",scale))ImGui::SetClipboardText(TableClipboard::encode(cells).c_str());
    if(!tablePasteStatus.empty()){MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",tablePasteStatus.c_str());}
    const char* modes[]={"网格","标签"};
    if(MenuControls::segments("##table-mode",modes,tableMode,scale)){
        if(tableMode && !tableRadius)tableRadius=12;
        if(tableMode && !tableFillEnabled)tableFillEnabled=true;
        tableChanged();
    }
    const auto countControl=[&](bool rowAxis){
        const auto* label=rowAxis?"行数":"列数";
        const int prior=int(cells.front().size());
        double count=rowAxis?cells.size():cells.front().size();
        MenuControls::fieldLabel(label,ImGui::CalcTextSize(label).x+menuCompactGap*scale);
        if(!MenuControls::number(rowAxis?"##table-row-count":"##table-count",count,
            std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,rowAxis?TableGrid::maxRows:TableGrid::maxColumns,"%.0f"))return;
        const int next=int(std::lround(count));
        if(rowAxis){
            cells.resize(next,std::vector<std::string>(prior));
            if(!tableRowWeights.empty())tableRowWeights.resize(cells.size(),averageTableRowWeight());
        }else{
            const int average=std::accumulate(tableWeights.begin(),tableWeights.begin()+prior,0)/prior;
            for(auto& line:cells)line.resize(next);
            for(int index=std::min(prior,next);index<int(tableWeights.size());++index){
                tableWeights[index]=index<next?average:1024;tableColumnAlign[index]=0;
            }
        }
        selectTableCell(TableGrid::index(std::min(selectedRow,int(cells.size())-1),std::min(selectedCol,int(cells.front().size())-1)),false);
        pruneTableCellFills();
        tableChanged();
    };
    MenuControls::propertyPair("##table-counts",scale,true,[&]{countControl(true);},[&]{countControl(false);});
    MenuControls::sectionHeading("尺寸",scale);
    const auto dimensions=tableSize();
    const auto dimension=[&](bool horizontal){
        double value=horizontal?dimensions.x:dimensions.y;
        const double limit=!tableObject && tableCanvas[horizontal?0:1]>0?std::min(30000.0,double(tableCanvas[horizontal?0:1])):30000.0;
        MenuControls::fieldLabel(horizontal?"宽":"高",ImGui::CalcTextSize("宽").x+menuCompactGap*scale);
        if(MenuControls::number(horizontal?"##table-width":"##table-height",value,ImGui::GetContentRegionAvail().x,1,1,limit,"%.0f px")){
            setTableSize(horizontal?float(value):dimensions.x,horizontal?dimensions.y:float(value));tableChanged();
        }
    };
    MenuControls::propertyPair("##table-size",scale,true,[&]{dimension(true);},[&]{dimension(false);});
    if(MenuControls::button(tableWrap?"适配内容高度":"自适应内容",scale))fitTableContent();
    const auto rangeText=tableRangeLabel();
    const std::string colHeading=rangeText.empty()?"当前列（请先点选单元格）":"当前列 · 选区 "+rangeText;
    MenuControls::sectionHeading(colHeading.c_str(),scale);
    ImGui::BeginDisabled(tableCell<0);
    {
        const int columns=int(cells.front().size()),column=std::clamp(TableGrid::column(tableCell),0,columns-1);
        const auto edges=tableEdges(dimensions.x);
        double width=edges[column+1]-edges[column];
        const auto label=std::string(1,char('A'+column))+" 列宽";
        MenuControls::fieldLabel(label.c_str(),ImGui::CalcTextSize(label.c_str()).x+menuControlPadding*scale);
        ImGui::BeginDisabled(columns<2 || dimensions.x<=2);
        if(MenuControls::number("##table-column-width",width,std::max(1.f,ImGui::GetContentRegionAvail().x),1,1,
                               std::max(1.f,dimensions.x-1),"%.0f px")){
            const int others=std::accumulate(tableWeights.begin(),tableWeights.begin()+columns,0)-tableWeights[column];
            const double remaining=std::max(1.0,double(dimensions.x)-width);
            tableWeights[column]=int(std::lround(std::clamp(others*width/remaining,1.0,100000.0)));
            const int maxWeight=*std::max_element(tableWeights.begin(),tableWeights.begin()+columns);
            if(maxWeight>16384){
                const double total=double(std::accumulate(tableWeights.begin(),tableWeights.begin()+columns,0));
                const double target=columns*1024.0;
                for(int i=0;i<columns;++i)
                    tableWeights[i]=std::max(1,int(std::lround(tableWeights[i]*target/total)));
            }
            tableChanged();
        }
        ImGui::EndDisabled();
        const char* columnAlign[]={"继承","靠左","居中","靠右"};
        if(MenuControls::segments("##table-column-align",columnAlign,tableColumnAlign[column],scale))tableChanged();
        MenuControls::sectionHeading("选区单元格底色",scale);
        editorColor("##table-cell-fill",tableCellFillDraft.data());
        bool hasSelectedFill=false;
        if(tableCell>=0 && !tableCellFills.empty()){
            const auto range=selectedTableRange();
            for(int r=range.top;r<range.bottom && !hasSelectedFill;++r)
                for(int c=range.left;c<range.right && !hasSelectedFill;++c)
                    if(tableCellFills.count({r,c}))hasSelectedFill=true;
        }
        MenuControls::propertyPair("##table-cell-fill-actions",scale,true,[&]{
            if(MenuControls::button("填充选区",scale)){
                const std::array<int,3> rgb{
                    int(std::lround(std::clamp(tableCellFillDraft[0],0.f,1.f)*255.f)),
                    int(std::lround(std::clamp(tableCellFillDraft[1],0.f,1.f)*255.f)),
                    int(std::lround(std::clamp(tableCellFillDraft[2],0.f,1.f)*255.f))
                };
                applyTableSelectionFill(&rgb);
            }
        },[&]{
            ImGui::BeginDisabled(!hasSelectedFill);
            if(MenuControls::button("清除底色",scale))applyTableSelectionFill(nullptr);
            ImGui::EndDisabled();
        });
    }
    ImGui::EndDisabled();
    MenuControls::sectionHeading("外观",scale);
    drawTableColorOption("填充色","##table-fill",tableFillEnabled,tableFill);
    drawTableColorOption("交替填色","##table-alternate-fill",tableAlternateEnabled,tableAlternate);
    const float density=std::max(1.f,tableCanvas[2])/72.f;
    drawTableSpacing("单元格内边距",tablePadding,tablePaddingPerSide,tablePaddingSides,int(std::lround(4*density)),scale);
    drawTableSpacing("单元格外间距",tableMargin,tableMarginPerSide,tableMarginSides,tableMode?int(std::lround(3*density)):0,scale);
    double radius=tableRadius;
    MenuControls::fieldLabel("圆角",ImGui::CalcTextSize("圆角").x+menuControlPadding*scale);
    if(MenuControls::number("##table-radius",radius,std::max(1.f,ImGui::GetContentRegionAvail().x),1,0,15000,"%.0f px")){
        tableRadius=int(std::lround(radius));tableChanged();
    }
    drawTableAppearance(scale);
    ImGui::EndDisabled();
}

inline ImVec2 MenuToolsPanel::tableSize()const{
    const float density=tableCanvas[2]>0?tableCanvas[2]/72.f:1.f;
    const float width=tableObject?tableCanvas[0]:std::round(cells.front().size()*110*density);
    const float height=tableObject?tableCanvas[1]:std::round(cells.size()*32*density);
    const auto dimension=[&](const char* field,float automatic,float limit){
        const int specified=tableDimension(field);
        const float requested=std::max(1.f,specified>0?float(specified):automatic);
        return !tableObject && limit>0?std::min(limit,requested):requested;
    };
    return {dimension(tableWidth,width,tableCanvas[0]),dimension(tableHeight,height,tableCanvas[1])};
}

inline bool MenuToolsPanel::tableHasPlacement()const{return tableFrame[2]>tableFrame[0] && tableFrame[3]>tableFrame[1];}

inline ImRect MenuToolsPanel::tableBackgroundBounds(ImVec2 top,ImVec2 localEnd,float fit)const{
    if(!tableObject || !tableHasPlacement())return {top,localEnd};
    const ImVec2 extent={tableCanvas[0]*fit/(tableFrame[2]-tableFrame[0]),tableCanvas[1]*fit/(tableFrame[3]-tableFrame[1])};
    const ImVec2 start={top.x-tableFrame[0]*extent.x,top.y-tableFrame[1]*extent.y};
    return {start,{start.x+extent.x,start.y+extent.y}};
}

inline bool MenuToolsPanel::reorderTable(bool rowAxis,int source,int destination){
    if(!TableGrid::valid(cells) || pending || tableEditing || canvasState==CanvasState::stale)return false;
    const int count=int(rowAxis?cells.size():cells.front().size());
    if(!TableGrid::canReorder(source,destination,count,rowAxis && tableHeader) ||
       (rowAxis && !tableRowWeights.empty() && tableRowWeights.size()!=cells.size()))return false;
    const int selected=tableCell;
    if(rowAxis){
        TableGrid::moveItem(cells,source,destination);
        if(!tableRowWeights.empty())TableGrid::moveItem(tableRowWeights,source,destination);
    }else{
        for(auto& row:cells)TableGrid::moveItem(row,source,destination);
        TableGrid::moveItem(tableWeights,source,destination);
        TableGrid::moveItem(tableColumnAlign,source,destination);
    }
    remapTableCellFillsForMove(rowAxis,source,destination);
    tableChanged(selected);
    if(selected>=0){
        int row=TableGrid::row(selected),column=TableGrid::column(selected);
        auto& coordinate=rowAxis?row:column;
        coordinate=TableGrid::movedIndex(coordinate,source,destination);
        selectTableCell(TableGrid::index(row,column),false);
    }
    return true;
}

inline bool MenuToolsPanel::trackTableHeaderDrag(const ImRect& bounds,float fit,float scale,
        const float* rows,const float* columns,bool available,bool over,bool resizeHit,bool reorderColumns){
    const auto& io=ImGui::GetIO();
    auto& drag=tableHeaderDrag;
    const bool pressed=ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool released=ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    if(!available || pending || tableCellDrag.snapshot || (drag.snapshot && tableEditing) || composingText() ||
       canvasState==CanvasState::stale ||
       ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) ||
       (pressed && !selfTest && GetCapture()!=window)){
        drag={};return false;
    }
    const float width=menuControlHeight*scale;
    const auto mouse=io.MousePos;
    const ImRect rowRail({bounds.Min.x-width,bounds.Min.y},{bounds.Min.x,bounds.Max.y});
    const ImRect columnRail({bounds.Min.x,bounds.Min.y-width},{bounds.Max.x,bounds.Min.y});
    const bool rowHit=over && rowRail.Contains(mouse),columnHit=over && columns && columnRail.Contains(mouse);
    const auto position=[&](bool rowAxis){return rowAxis?mouse.y-bounds.Min.y:mouse.x-bounds.Min.x;};
    if(!drag.snapshot){
        if(resizeHit || (!rowHit && !columnHit))return false;
        const int count=int(rowHit?cells.size():cells.front().size());
        const auto* edges=rowHit?rows:columns;
        const int source=TableGrid::railItem(edges,count,position(rowHit)/fit);
        if(source<0)return false;
        if(!tableEditing && count>1 && (rowHit?(!tableHeader || source>0):reorderColumns)){
            canvasCursor=ImGuiMouseCursor_ResizeAll;
            ImGui::SetMouseCursor(canvasCursor);
        }
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tableSnapshot){
            const bool editing=tableEditing;
            if(editing)selectTableCell(tableCell,false);
            drag={tableSnapshot,bounds,fit,source,rowHit,false,editing};
        }
        return false;
    }
    if(drag.snapshot!=tableSnapshot || drag.fit!=fit || drag.bounds.Min.x!=bounds.Min.x ||
       drag.bounds.Min.y!=bounds.Min.y || drag.bounds.Max.x!=bounds.Max.x || drag.bounds.Max.y!=bounds.Max.y ||
       (!pressed && !released)){
        drag={};return false;
    }
    drag.moving=drag.moving || ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    const bool rowAxis=drag.rowAxis;
    const int count=int(rowAxis?cells.size():cells.front().size());
    const auto* edges=rowAxis?rows:columns;
    if(!drag.moving){
        if(released){
            const int item=(rowAxis?rowHit:columnHit)?TableGrid::railItem(edges,count,position(rowAxis)/fit):-1;
            if(item==drag.source){
                const auto range=TableGrid::railRange(rowAxis,item,int(cells.size()),int(cells.front().size()));
                selectTableCell(TableGrid::index(range.top,range.left),false);
                tableRange=range;
            }
            drag={};
        }
        return false;
    }
    if(count<=1 || drag.selectionOnly || (!rowAxis && !reorderColumns)){
        if(released)drag={};
        return false;
    }
    const int insertion=(rowAxis?rowHit:columnHit)?TableGrid::railInsertion(edges,count,position(rowAxis)/fit):-1;
    const int destination=insertion<0?-1:insertion-(insertion>drag.source);
    const bool pinnedHeader=rowAxis && tableHeader && (drag.source==0 || destination==0);
    const bool canDrop=insertion>=0 && !pinnedHeader;
    canvasCursor=canDrop?ImGuiMouseCursor_ResizeAll:ImGuiMouseCursor_NotAllowed;
    ImGui::SetMouseCursor(canvasCursor);
    if(pinnedHeader)MenuControls::tip("表头行位置固定",scale);
    drag.guide.reset();
    if(canDrop && destination!=drag.source)drag.guide=edges[insertion]*fit;
    if(!released)return false;
    const int source=drag.source;
    drag={};
    return canDrop && reorderTable(rowAxis,source,destination);
}

inline bool MenuToolsPanel::trackTableCellDrag(const ImRect& bounds,float fit,const float* rows,const float* columns,
        ImVec2 pointer,bool available,bool over,bool editOnClick){
    auto& drag=tableCellDrag;
    const bool down=ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool released=ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    if(!available || (pending && pendingAction!="text.canvas") || tableHeaderDrag.snapshot ||
       composingText() || canvasState==CanvasState::stale ||
       ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) ||
       (down && !selfTest && GetCapture()!=window)){
        drag={};return false;
    }
    int cell=-1;
    if(over && bounds.Contains(pointer)){
        const int row=TableGrid::railItem(rows,int(cells.size()),(pointer.y-bounds.Min.y)/fit);
        const int column=TableGrid::railItem(columns,int(cells.front().size()),(pointer.x-bounds.Min.x)/fit);
        if(row>=0 && column>=0)cell=TableGrid::index(row,column);
    }
    if(!drag.snapshot){
        if(cell<0 || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))return false;
        if(tableEditing && cell==tableCell)return true;
        const bool edit=editOnClick || (cell==tableCell && !tableRange.multiple());
        const bool doubleClick=ImGui::GetMouseClickedCount(ImGuiMouseButton_Left)>1;
        selectTableCell(cell,doubleClick);
        if(!doubleClick && tableSnapshot)drag={tableSnapshot,bounds,fit,cell,edit,{}};
        return true;
    }
    if(drag.snapshot!=tableSnapshot || drag.fit!=fit || drag.bounds.Min.x!=bounds.Min.x ||
       drag.bounds.Min.y!=bounds.Min.y || drag.bounds.Max.x!=bounds.Max.x || drag.bounds.Max.y!=bounds.Max.y ||
       (!down && !released)){
        drag={};return true;
    }
    const bool moving=ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    if(moving && cell>=0)drag.preview=TableGrid::between(drag.anchor,cell);
    if(released){
        if(moving && cell>=0)tableRange=drag.preview;
        else if(!moving && cell==drag.anchor && drag.editOnClick)selectTableCell(cell,true);
        drag={};
    }
    return true;
}

inline void MenuToolsPanel::drawTableReorderGuide(ImDrawList& draw,const ImRect& bounds,float scale)const{
    if(!tableHeaderDrag.guide)return;
    const float edge=*tableHeaderDrag.guide,width=menuControlHeight*scale;
    const auto ink=ImGui::GetColorU32(ImGuiCol_NavCursor);
    const auto thickness=menuControlBorder*scale;
    if(tableHeaderDrag.rowAxis)draw.AddLine({bounds.Min.x-width,bounds.Min.y+edge},{bounds.Max.x,bounds.Min.y+edge},ink,thickness);
    else draw.AddLine({bounds.Min.x+edge,bounds.Min.y-width},{bounds.Min.x+edge,bounds.Max.y},ink,thickness);
}


inline void MenuToolsPanel::drawTableCanvas(float scale,ImU32 pasteboard,bool available){
    if((tableWrap && !tableNativeTrial()) || cells.empty() || cells.front().empty() ||
       tableCanvas[0]<=0 || tableCanvas[1]<=0){tableHeaderDrag={};tableCellDrag={};return;}
    const auto p=ImGui::GetCursorScreenPos(),extent=ImGui::GetContentRegionAvail();
    const float header=menuControlHeight*scale;
    const ImVec2 viewportStart={p.x+header,p.y+header};
    const ImVec2 viewportSize={extent.x-header,extent.y-header};
    if(viewportSize.x<=1 || viewportSize.y<=1){tableHeaderDrag={};tableCellDrag={};return;}
    const ImVec2 viewportCenter={viewportStart.x+viewportSize.x*.5f,viewportStart.y+viewportSize.y*.5f};
    const ImVec2 end={p.x+extent.x,p.y+extent.y},size=tableSize();
    const ImVec2 document=tableObject?(tableGrip?tableResizeDocument:size):ImVec2{tableCanvas[0],tableCanvas[1]};
    const float baseFit=document.x>0 && document.y>0?std::min(viewportSize.x/document.x,viewportSize.y/document.y):0.f;
    lastBaseFit=baseFit;
    const float minZoom=minCanvasZoom(baseFit),maxZoom=maxCanvasZoom(baseFit);
    if(applySourceCanvasZoom && sourceCanvasScale>0.f && baseFit>0.f){
        canvasZoom=std::clamp(sourceCanvasScale/baseFit,minZoom,maxZoom);
        canvasPan={};
        applySourceCanvasZoom=false;
    }
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##table-canvas",extent);
    const auto& io=ImGui::GetIO();
    const bool over=ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows|ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(p,end);
    const bool navIdle=available && !tableEditing && !composingText() && !io.KeyCtrl && !io.KeySuper &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && (!ImGui::IsAnyItemActive() || canvasPanning || canvasZoomDragging);
    const bool spacePan=navIdle && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_Space);
    const bool zZoom=!spacePan && (canvasZoomMode || (navIdle && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_Z)));
    const bool focusKey=navIdle && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_F);
    if((focusKey && ImGui::IsKeyPressed(ImGuiKey_F,false)) || tableFocusRequested){
        tableFocusRequested=false;
        applySourceCanvasZoom=false;
        if(size.x>0 && size.y>0 && baseFit>0.f){
            const float targetFit=std::min((viewportSize.x-header)/size.x,(viewportSize.y-header)/size.y)*.88f;
            canvasZoom=std::clamp(targetFit/baseFit,minZoom,maxZoom);
            const float nextFit=baseFit*canvasZoom;
            const ImVec2 travel={document.x-size.x,document.y-size.y};
            const ImVec2 tableCenter={(tablePosition.x*travel.x+size.x*.5f-document.x*.5f)*nextFit,
                (tablePosition.y*travel.y+size.y*.5f-document.y*.5f)*nextFit};
            canvasPan={-tableCenter.x,-tableCenter.y};
            changedView();
        }
    }
    if(over && focusKey)navigationPointer=CanvasPointer::focus;
    if(over && available && !zZoom && io.MouseWheel){
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,ImGui::GetCurrentWindow()->ID);
        const float zoom=std::clamp(canvasZoom*std::pow(1.2f,io.MouseWheel),minZoom,maxZoom);
        const float shift=1.f-zoom/canvasZoom;
        canvasPan.x+=(io.MousePos.x-viewportCenter.x-canvasPan.x)*shift;
        canvasPan.y+=(io.MousePos.y-viewportCenter.y-canvasPan.y)*shift;
        canvasZoom=zoom;applySourceCanvasZoom=false;changedView();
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
    const ImVec2 zoomEnd={std::clamp(io.MousePos.x,p.x,end.x),std::clamp(io.MousePos.y,p.y,end.y)};
    if(zZoom && over && !canvasPanning && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
        canvasZoomDragging=true;canvasZoomStart=zoomEnd;
    }
    if((zZoom && over) || canvasZoomDragging){
        navigationPointer=CanvasPointer::zoom;
        canvasCursor=ImGuiMouseCursor_ResizeAll;
    }
    if(canvasZoomDragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)){
        canvasZoomDragging=false;
        const float zw=std::abs(canvasZoomStart.x-zoomEnd.x),zh=std::abs(canvasZoomStart.y-zoomEnd.y);
        if(ImGui::IsMousePosValid(&io.MousePos) && zw>=6*scale && zh>=6*scale){
            const float next=std::clamp(canvasZoom*std::min(viewportSize.x/zw,viewportSize.y/zh),minZoom,maxZoom);
            canvasPan={(viewportCenter.x+canvasPan.x-(canvasZoomStart.x+zoomEnd.x)*.5f)*next/canvasZoom,
                (viewportCenter.y+canvasPan.y-(canvasZoomStart.y+zoomEnd.y)*.5f)*next/canvasZoom};
            canvasZoom=next;canvasZoomMode=false;applySourceCanvasZoom=false;changedView();
        }else if(zZoom && over){
            const float next=std::clamp(canvasZoom*(io.KeyAlt?1.f/1.2f:1.2f),minZoom,maxZoom);
            const float ratio=next/canvasZoom;
            canvasPan={io.MousePos.x-viewportCenter.x+(viewportCenter.x+canvasPan.x-io.MousePos.x)*ratio,
                io.MousePos.y-viewportCenter.y+(viewportCenter.y+canvasPan.y-io.MousePos.y)*ratio};
            canvasZoom=next;canvasZoomMode=false;applySourceCanvasZoom=false;changedView();
        }
    }
    const float fit=baseFit*canvasZoom;
    const ImVec2 top={viewportCenter.x-document.x*fit*.5f+canvasPan.x,viewportCenter.y-document.y*fit*.5f+canvasPan.y};
    const ImVec2 documentEnd={top.x+document.x*fit,top.y+document.y*fit};
    auto& draw=*ImGui::GetWindowDrawList();
    draw.PushClipRect(p,end,true);
    draw.AddRectFilled(p,end,pasteboard);
    const CanvasViewTransform upright({},0);
    const bool showDocument=thumbnail && (standaloneTable || tableHasPlacement());
    const auto page=backgroundMode==0 && showDocument?tableBackgroundBounds(top,documentEnd,fit):ImRect(top,documentEnd);
    drawCanvasBackground(draw,upright.quad(page.Min,page.Max),backgroundMode,showDocument);
    const bool interactive=available && !canvasPanning && !zZoom && !canvasZoomDragging;
    if(tableWrap){
        if(tableWrapCommitPending && tableNativeCurrent() && tableNativePresented && !pending){
            auto args=tableArguments();
            args["layout_id"]=tableNativeLayoutId;
            tableNativeLayoutId.clear();tableNativePresented=false;tableWrapCommitPending=false;
            submit("text.table",std::move(args));
        }else if(interactive && tableWrapAutoDue(ImGui::GetTime())){
            requestTableNativeLayout();
        }
        if(tableNativeCurrent() && !tableEditing && !tableGrip && !tableMoving && tableColumnDrag<0){
            drawNativeTable(draw,top,document,fit,scale,interactive,over);
            if(canvasZoomDragging){
                draw.AddRectFilled(canvasZoomStart,zoomEnd,ImGui::GetColorU32(ImGuiCol_NavCursor,.16f));
                draw.AddRect(canvasZoomStart,zoomEnd,ImGui::GetColorU32(ImGuiCol_NavCursor),0,0,menuControlBorder*scale);
            }
            draw.PopClipRect();return;
        }
    }
    draw.PopClipRect();
    drawTableControl(scale,interactive,p,end,top,document,fit,upright);
    if(canvasZoomDragging){
        draw.PushClipRect(p,end,true);
        draw.AddRectFilled(canvasZoomStart,zoomEnd,ImGui::GetColorU32(ImGuiCol_NavCursor,.16f));
        draw.AddRect(canvasZoomStart,zoomEnd,ImGui::GetColorU32(ImGuiCol_NavCursor),0,0,menuControlBorder*scale);
        draw.PopClipRect();
    }
}

inline ImRect MenuToolsPanel::tableControlBounds(ImVec2 top,ImVec2 document,float fit,float header)const{
    const ImVec2 size=tableSize();
    const ImVec2 pos={top.x+(document.x-size.x)*fit*tablePosition.x,top.y+(document.y-size.y)*fit*tablePosition.y};
    return {{pos.x-header,pos.y-header},{pos.x+size.x*fit,pos.y+size.y*fit}};
}

inline std::array<float,4> MenuToolsPanel::fittedTableSides(const std::array<int,4>& sides,float width,float height,float fraction){
    const int horizontal=sides[1]+sides[3],vertical=sides[0]+sides[2];
    const float x=horizontal?std::min(1.f,width*fraction/horizontal):1.f;
    const float y=vertical?std::min(1.f,height*fraction/vertical):1.f;
    return {sides[0]*y,sides[1]*x,sides[2]*y,sides[3]*x};
}

inline ImRect MenuToolsPanel::resizedTable(ImRect start,int grip,ImVec2 delta,ImVec2 limit,bool lockRatio,bool bounded){
    const bool left=grip&1,right=grip&2,up=grip&4,down=grip&8;
    float maxW=bounded?(left?start.Max.x:limit.x-start.Min.x):limit.x;
    float maxH=bounded?(up?start.Max.y:limit.y-start.Min.y):limit.y;
    maxW=std::max(1.f,maxW);maxH=std::max(1.f,maxH);
    float w=std::clamp(start.GetWidth()+(right?delta.x:left?-delta.x:0),1.f,maxW);
    float h=std::clamp(start.GetHeight()+(down?delta.y:up?-delta.y:0),1.f,maxH);
    if(lockRatio){
        const float ratio=start.GetWidth()/start.GetHeight();
        if(!(left || right) || ((up || down) && std::abs(h-start.GetHeight())*ratio>std::abs(w-start.GetWidth())))w=h*ratio;
        w=std::clamp(w,std::min(1.f,maxH*ratio),std::min(maxW,maxH*ratio));h=w/ratio;
    }
    w=std::max(1.f,std::round(w));h=std::max(1.f,std::round(h));
    if(left)start.Min.x=start.Max.x-w;else start.Max.x=start.Min.x+w;
    if(up)start.Min.y=start.Max.y-h;else start.Max.y=start.Min.y+h;
    return start;
}

inline void MenuToolsPanel::drawTableControl(float scale,bool available,ImVec2 p,ImVec2 end,ImVec2 top,ImVec2 document,float fit,const CanvasViewTransform& view){
    if(cells.empty() || cells.front().empty() || fit<=0 || document.x<=0 || document.y<=0)return;
    const auto& io=ImGui::GetIO();
    const auto mouse=view.unapply(io.MousePos);
    if(tableGrip && (!available || !io.MouseDown[0])){
        if(tableSnapshot && (tableSnapshot->width!=tableWidth || tableSnapshot->height!=tableHeight ||
           tableSnapshot->position.x!=tablePosition.x || tableSnapshot->position.y!=tablePosition.y))tableChanged();
        tableGrip=0;
    }
    if(tableGrip){
        const auto next=resizedTable(tableResizeStart,tableGrip,{(mouse.x-tableGripMouse.x)/tableGripFit,
            (mouse.y-tableGripMouse.y)/tableGripFit},tableObject?ImVec2{30000,30000}:document,io.KeyShift,!tableObject);
        setTableSize(next.GetWidth(),next.GetHeight());
        const auto size=tableSize();
        tablePosition=tableDropPosition(next.Min,{},ImVec2{document.x-size.x,document.y-size.y},1);
    }
    const auto size=tableSize();
    const float header=menuControlHeight*scale;
    const bool over=ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(p,end);
    const ImVec2 documentEnd={top.x+document.x*fit,top.y+document.y*fit};
    const ImVec2 travel={document.x-size.x,document.y-size.y};
    if(tableMoving && (!available || !ImGui::IsMouseDown(ImGuiMouseButton_Left))){
        tableMoving=false;
        if(tableSnapshot && (tableSnapshot->position.x!=tablePosition.x || tableSnapshot->position.y!=tablePosition.y))tableChanged();
    }
    const ImVec2 tableTop={top.x+tablePosition.x*travel.x*fit,top.y+tablePosition.y*travel.y*fit};
    const ImRect moveGrip({tableTop.x-header,tableTop.y-header},tableTop);
    const float gripRadius=menuCompactGap*scale;
    if(tablePlaced && !tableObject && available && over && moveGrip.Contains(mouse) &&
       (mouse.x<tableTop.x-gripRadius || mouse.y<tableTop.y-gripRadius) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
        tableMoving=true;tableEditing=false;tableGrab={mouse.x-tableTop.x,mouse.y-tableTop.y};
    }
    if(tableMoving){
        tablePosition=tableDropPosition({mouse.x-tableGrab.x,mouse.y-tableGrab.y},top,travel,fit);
    }
    auto previewPosition=tablePosition;
    bool draggingTable=false;
    if(!tableObject && available && ImRect(top,documentEnd).Contains(mouse) && ImGui::BeginDragDropTargetCustom(ImRect(p,end),ImGui::GetID("##place-table"))){
        if(const auto* payload=ImGui::AcceptDragDropPayload("TYPESET_TABLE",ImGuiDragDropFlags_AcceptPeekOnly)){
            previewPosition=tableDropPosition(mouse,top,travel,fit);
            draggingTable=!payload->IsDelivery();
            if(payload->IsDelivery()){
                tablePosition=previewPosition;tablePlaced=true;tableChanged();selectTableCell(0,true);
            }
        }
        ImGui::EndDragDropTarget();
    }
    auto& draw=*ImGui::GetWindowDrawList();
    draw.PushClipRect(p,end,true);
    const int firstVertex=draw.VtxBuffer.Size;
    if(!tablePlaced && !draggingTable){tableHeaderDrag={};tableCellDrag={};draw.PopClipRect();return;}
    const ImVec2 origin={top.x+previewPosition.x*travel.x*fit,top.y+previewPosition.y*travel.y*fit};
    const int columns=int(cells.front().size()),rows=int(cells.size());
    auto edges=tableEdges(size.x);
    const float rowHeight=size.y/rows;
    const float density=tableCanvas[2]>0?tableCanvas[2]/72.f:1.f;
    const auto ink=tableBorderColorEnabled?ImGui::ColorConvertFloat4ToU32({tableBorderColor[0],tableBorderColor[1],tableBorderColor[2],1}):
        ImGui::ColorConvertFloat4ToU32({.125f,.125f,.125f,1});
    const auto rowFill=[&](int row)->const float*{
        if(row==0 && tableHeader && tableHeaderFillEnabled)return tableHeaderFill.data();
        return row%2 && tableAlternateEnabled?tableAlternate:tableFillEnabled?tableFill:nullptr;
    };
    const auto cellFillColor=[&](int row,int col,std::array<float,3>& storage)->const float*{
        const auto it=tableCellFills.find({row,col});
        if(it!=tableCellFills.end()){
            storage={it->second[0]/255.f,it->second[1]/255.f,it->second[2]/255.f};
            return storage.data();
        }
        return rowFill(row);
    };
    const auto textColorFor=[&](int row,int col){
        if(row==0 && tableHeader && tableHeaderTextEnabled)return tableHeaderText;
        if(tableTextColorEnabled)return tableTextColor;
        std::array<float,3> custom{};
        const auto* fill=cellFillColor(row,col,custom);
        const float tone=fill && .299f*fill[0]+.587f*fill[1]+.114f*fill[2]<.42f?1.f:.125f;
        return std::array<float,3>{tone,tone,tone};
    };
    const auto highlight=ImGui::GetColorU32(ImGuiCol_NavCursor);
    const ImVec2 tableEnd={origin.x+size.x*fit,origin.y+size.y*fit};
    const auto screen=[&](float x,float y){return ImVec2{origin.x+x*fit,origin.y+y*fit};};
    const int primaryButtonKey=GetSystemMetrics(SM_SWAPBUTTON)?VK_RBUTTON:VK_LBUTTON;
    const bool columnButtonDown=ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        (selfTest || (GetAsyncKeyState(primaryButtonKey)&0x8000)!=0);
    if(!columnButtonDown || !available)finishTableColumnDrag();
    const bool acrossHeader=over && mouse.y>=origin.y-header && mouse.y<origin.y;
    int divider=-1;
    const float mx=(origin.x+tableEnd.x)*.5f,my=(origin.y+tableEnd.y)*.5f;
    const std::array<std::pair<int,ImVec2>,8> handles={{{5,origin},{4,{mx,origin.y}},{6,{tableEnd.x,origin.y}},
        {1,{origin.x,my}},{2,{tableEnd.x,my}},{9,{origin.x,tableEnd.y}},{8,{mx,tableEnd.y}},{10,tableEnd}}};
    int gripHover=0;
    if(!draggingTable && !tableMoving && !tableEditing && over && available){
        for(const auto& [grip,point]:handles)if(std::abs(mouse.x-point.x)<=gripRadius && std::abs(mouse.y-point.y)<=gripRadius){gripHover=grip;break;}
    }
    if(tablePlaced && !tableObject){
        const ImVec2 a{origin.x-header,origin.y-header};
        draw.AddRectFilled(a,origin,ImGui::GetColorU32(ImGuiCol_FrameBg),ImGui::GetStyle().FrameRounding);
        const float icon=MenuControls::controlIconSize(header,header,scale);
        drawStyledMenuIcon(&draw,22,{a.x+(header-icon)*.5f,a.y+(header-icon)*.5f},icon,
            ImGui::GetColorU32(ImGuiCol_Text),ImGui::GetColorU32(ImGuiCol_FrameBg));
        if((over && moveGrip.Contains(mouse) && !gripHover) || tableMoving){ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);MenuControls::tip("拖动表格",scale);}
    }
    if(gripHover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
        tableGrip=gripHover;tableGripMouse=mouse;tableGripFit=fit;tableResizeDocument=document;
        tableResizeStart={{(origin.x-top.x)/fit,(origin.y-top.y)/fit},{(tableEnd.x-top.x)/fit,(tableEnd.y-top.y)/fit}};
    }
    if(gripHover || tableGrip){
        const int grip=tableGrip?tableGrip:gripHover;
        const int dir=(grip&3)?((grip&12)?((grip==5 || grip==10)?3:6):1):2;
        ImGui::SetMouseCursor(view.resizeCursor(dir));
    }
    if(!draggingTable && available && over && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
        if(acrossHeader && mouse.x>=origin.x && mouse.x<tableEnd.x){
            const int col=std::clamp(int(std::upper_bound(edges.begin(),edges.begin()+columns+1,(mouse.x-origin.x)/fit)-edges.begin())-1,0,columns-1);
            selectTableCell(TableGrid::index(std::max(0,TableGrid::row(tableCell)),col),false);ImGui::OpenPopup("##table-column-actions");
        }else if(mouse.x>=origin.x-header && mouse.x<origin.x && mouse.y>=origin.y && mouse.y<tableEnd.y){
            const int row=std::clamp(int((mouse.y-origin.y)/(rowHeight*fit)),0,rows-1);
            selectTableCell(TableGrid::index(row,std::max(0,TableGrid::column(tableCell))),false);ImGui::OpenPopup("##table-row-actions");
        }else if(ImRect(origin,tableEnd).Contains(mouse) && !tableEditing){
            const int col=std::clamp(int(std::upper_bound(edges.begin(),edges.begin()+columns+1,(mouse.x-origin.x)/fit)-edges.begin())-1,0,columns-1);
            const int row=std::clamp(int((mouse.y-origin.y)/(rowHeight*fit)),0,rows-1);
            const auto cur=selectedTableRange();
            if(!cur.valid(rows,columns) || !cur.containsRow(row) || !cur.containsColumn(col))
                selectTableCell(TableGrid::index(row,col),false);
            ImGui::OpenPopup("##table-cell-actions");
        }
    }
    for(bool rowAxis:{true,false})if(ImGui::BeginPopup(rowAxis?"##table-row-actions":"##table-column-actions")){
        const bool changed=available && drawTableStructure(rowAxis,TableGrid::row(tableCell),TableGrid::column(tableCell),scale);
        if(changed)ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if(changed){draw.PopClipRect();return;}
    }
    if(drawTableCellContextMenu(available,scale)){draw.PopClipRect();return;}
    if(!draggingTable && !tableGrip && !gripHover && !tableMoving && available && acrossHeader){
        for(int col=1;col<columns;++col){
            if(std::abs(mouse.x-screen(edges[col],0).x)<=menuCompactGap*scale){
                divider=col;break;
            }
        }
    }
    std::array<float,TableGrid::maxRows+1> rowEdges{};
    for(int i=1;i<=rows;++i)rowEdges[i]=rowHeight*i;
    const ImRect tableBounds(origin,tableEnd);
    if(trackTableHeaderDrag(tableBounds,fit,scale,rowEdges.data(),edges.data(),
        available && !draggingTable && !tableMoving && !tableGrip && view.sine==0 && view.cosine==1,over,
        divider>=0 || tableColumnDrag>=0 || gripHover))edges=tableEdges(size.x);
    if(!tableHeaderDrag.moving && (divider>=0 || tableColumnDrag>=0)){
        canvasCursor=view.resizeCursor(1);
        ImGui::SetMouseCursor(canvasCursor);
        if(divider>=0 && columnButtonDown && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            tableColumnDrag=divider;tableColumnPointer=mouse.x;tableDragWeights=tableWeights;
            selectTableCell(TableGrid::index(tableCell<0?0:TableGrid::row(tableCell),divider-1),false);
        }
        if(tableColumnDrag>0 && tableColumnDrag<columns){
            const int index=tableColumnDrag;
            const int total=std::accumulate(tableDragWeights.begin(),tableDragWeights.begin()+columns,0);
            const int left=tableDragWeights[index-1],right=tableDragWeights[index];
            const double span=std::max(1e-6,double(fit)*size.x);
            const int offset=tableDividerOffset(mouse.x-tableColumnPointer,span,total,left,right);
            if(tableWeights[index-1]!=left+offset){
                tableWeights[index-1]=left+offset;tableWeights[index]=right-offset;
                edges=tableEdges(size.x);tableColumnChanged=true;tableLayoutDirty=true;
            }
        }
    }
    const bool cellInput=available && !draggingTable && !tableMoving && !tableGrip && !gripHover &&
        !tableHeaderDrag.snapshot && divider<0 && tableColumnDrag<0;
    const bool cellGesture=trackTableCellDrag(tableBounds,fit,rowEdges.data(),edges.data(),mouse,cellInput,over,false);
    const bool onHeader=(acrossHeader && mouse.x>=origin.x && mouse.x<tableEnd.x) ||
        (mouse.x>=origin.x-header && mouse.x<origin.x && mouse.y>=origin.y && mouse.y<tableEnd.y);
    if(cellInput && !cellGesture && over && !onHeader && !tableBounds.Contains(mouse) && !composingText() &&
       !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        selectTableCell(-1,false);
    handleTableSelectionKeys(available && !draggingTable,true);
    float smallest=size.x;
    for(int i=0;i<columns;++i)smallest=std::min(smallest,edges[i+1]-edges[i]);
    const auto strokeLimit=[&](float width,float height){
        return tableBorderWidth>0?std::min(width,height)*.49f:std::min(width/12,height/12);
    };
    const float rule=std::min(tableBorderWidth>0?float(tableBorderWidth):density,strokeLimit(smallest,rowHeight));
    const bool explicitMargin=tableMarginPerSide || tableMargin>=0;
    const bool separated=tableMode || (tableMarginPerSide?
        std::any_of(tableMarginSides.begin(),tableMarginSides.end(),[](int value){return value>0;}):tableMargin>0);
    const int borderStyle=tableMode?GridBorder:tableBorderStyle;
    const bool headerRule=tableHeader && tableHeaderRule && !tableMode && rows>1;
    const bool cellOutline=borderStyle==GridBorder && (!tableMode || tableTagBorder);
    const float radius=std::min({float(tableRadius),smallest*.5f,rowHeight*.5f});
    const auto cellBox=[&](int row,int col,bool insetTag){
        const float width=edges[col+1]-edges[col];
        if(explicitMargin){
            const auto sides=tableMarginPerSide?tableMarginSides:std::array<int,4>{tableMargin,tableMargin,tableMargin,tableMargin};
            const auto margin=fittedTableSides(sides,width,rowHeight,.8f);
            return ImRect({edges[col]+margin[3],row*rowHeight+margin[0]},
                {edges[col+1]-margin[1],(row+1)*rowHeight-margin[2]});
        }
        const float gap=tableMode && insetTag?std::min({3*density,width/8,rowHeight/8}):0.f;
        return ImRect({edges[col]+gap,row*rowHeight+gap},{edges[col+1]-gap,(row+1)*rowHeight-gap});
    };
    const auto cellRule=[&](float width,float height){
        return explicitMargin?std::min(rule,strokeLimit(width,height)):rule;
    };
    const auto fillInk=[](const float* rgb){
        return ImGui::ColorConvertFloat4ToU32({rgb[0],rgb[1],rgb[2],1});
    };
    const auto shape=[&](ImRect bounds,float radius,const float* fill,bool outlined){
        const auto start=screen(bounds.Min.x,bounds.Min.y),finish=screen(bounds.Max.x,bounds.Max.y);
        const float corner=std::min({radius,bounds.GetWidth()*.5f,bounds.GetHeight()*.5f});
        if(fill)draw.AddRectFilled(start,finish,fillInk(fill),corner*fit);
        if(!outlined)return;
        const float stroke=cellRule(bounds.GetWidth(),bounds.GetHeight())*fit;
        const float half=stroke*.5f;
        draw.AddRect({start.x+half,start.y+half},{finish.x-half,finish.y-half},ink,
            std::max(0.f,corner*fit-half),0,stroke);
    };
    if(separated){
        for(int row=0;row<rows;++row)for(int col=0;col<columns;++col)
            if(!tableMode || tableCellHasInk(cells[row][col]) || (tableEditing && tableCell==TableGrid::index(row,col))){
                std::array<float,3> custom{};
                shape(cellBox(row,col,true),float(tableRadius),cellFillColor(row,col,custom),cellOutline);
            }else{
                const auto box=cellBox(row,col,true);
                const auto a=screen(box.Min.x,box.Min.y),b=screen(box.Max.x,box.Max.y);
                if(b.x>=p.x && a.x<=end.x && b.y>=p.y && a.y<=end.y){
                    const auto color=ImGui::GetColorU32(ImGuiCol_Border);
                    const float dash=std::max(1.f,menuCompactGap*scale),step=2*dash;
                    const float x0=std::max(a.x,a.x+std::floor(std::max(0.f,p.x-a.x)/step)*step);
                    const float x1=std::min(b.x,end.x);
                    for(float x=x0;x<x1;x+=step)for(const float y:{a.y,b.y})
                        if(y>=p.y && y<=end.y)draw.AddLine({x,y},{std::min(x+dash,b.x),y},color,menuControlBorder*scale);
                    const float y0=std::max(a.y,a.y+std::floor(std::max(0.f,p.y-a.y)/step)*step);
                    const float y1=std::min(b.y,end.y);
                    for(float y=y0;y<y1;y+=step)for(const float x:{a.x,b.x})
                        if(x>=p.x && x<=end.x)draw.AddLine({x,y},{x,std::min(y+dash,b.y)},color,menuControlBorder*scale);
                }
            }
    }else{
        if(tableFillEnabled)draw.AddRectFilled(origin,tableEnd,fillInk(tableFill),radius*fit);
        if(tableHeader && tableHeaderFillEnabled)
            draw.AddRectFilled(origin,screen(size.x,rowHeight),fillInk(tableHeaderFill.data()),radius*fit,
                rows==1?ImDrawFlags_RoundCornersAll:ImDrawFlags_RoundCornersTop);
        if(tableAlternateEnabled)for(int row=1;row<rows;row+=2){
            const bool last=row==rows-1;
            draw.AddRectFilled(screen(0,row*rowHeight),screen(size.x,(row+1)*rowHeight),fillInk(tableAlternate),
                last?radius*fit:0.f,last?ImDrawFlags_RoundCornersBottom:ImDrawFlags_None);
        }
        if(!tableCellFills.empty()){
            for(const auto& [coord,rgb]:tableCellFills){
                const int r=coord.first,c=coord.second;
                if(r<0 || r>=rows || c<0 || c>=columns)continue;
                const float custom[3]={rgb[0]/255.f,rgb[1]/255.f,rgb[2]/255.f};
                ImDrawFlags corners=ImDrawFlags_None;
                if(r==0 && c==0)corners|=ImDrawFlags_RoundCornersTopLeft;
                if(r==0 && c==columns-1)corners|=ImDrawFlags_RoundCornersTopRight;
                if(r==rows-1 && c==0)corners|=ImDrawFlags_RoundCornersBottomLeft;
                if(r==rows-1 && c==columns-1)corners|=ImDrawFlags_RoundCornersBottomRight;
                draw.AddRectFilled(screen(edges[c],r*rowHeight),screen(edges[c+1],(r+1)*rowHeight),
                    fillInk(custom),corners?radius*fit:0.f,corners);
            }
        }
    }
    const auto horizontal=[&](int row){
        if(row==0 || row==rows){
            const float y=row==0?0.f:size.y-rule;
            draw.AddRectFilled(screen(radius,y),screen(size.x-radius,y+rule),ink);
        }else{
            const float center=row*rowHeight;
            draw.AddRectFilled(screen(0,center-rule*.5f),screen(size.x,center+rule*.5f),ink);
        }
    };
    if(borderStyle==OuterBorder || (borderStyle==GridBorder && !separated))
        shape(ImRect({0,0},size),radius,nullptr,true);
    if(borderStyle==GridBorder && !separated){
        for(int i=1;i<columns;++i)
            draw.AddRectFilled(screen(edges[i]-rule*.5f,0),screen(edges[i]+rule*.5f,size.y),ink);
        for(int i=1;i<rows;++i)horizontal(i);
    }else if(borderStyle==HorizontalBorder){
        for(int i=0;i<=rows;++i)horizontal(i);
    }else if(borderStyle==ThreeLineBorder){
        horizontal(0);
        if(rows>1)horizontal(1);
        horizontal(rows);
    }else if(headerRule)horizontal(1);
    if(draggingTable){
        draw.AddRect(origin,tableEnd,highlight,0,0,menuControlBorder*scale);
    }else{
        const auto selection=visibleTableRange();
        for(int col=0;col<columns;++col){
            const char name[]={char('A'+col),0};
            drawTableHeaderLabel(draw,{{screen(edges[col],0).x,origin.y-header},screen(edges[col+1],0)},name,
                selection.containsColumn(col),scale);
        }
        for(int row=0;row<rows;++row){
            const auto name=std::to_string(row+1);
            drawTableHeaderLabel(draw,{{origin.x-header,screen(0,row*rowHeight).y},screen(0,(row+1)*rowHeight)},
                name.c_str(),selection.containsRow(row),scale);
        }
        drawTableReorderGuide(draw,tableBounds,scale);
        if(selection.valid(rows,columns)){
            const auto first=cellBox(selection.top,selection.left,false),last=cellBox(selection.bottom-1,selection.right-1,false);
            const auto a=screen(first.Min.x,first.Min.y),b=screen(last.Max.x,last.Max.y);
            if(selection.multiple())draw.AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_NavCursor,.14f));
            draw.AddRect(a,b,highlight,0,0,menuControlBorder*scale);
        }
        for(bool addRow:{true,false}){
            if((addRow?rows:columns)>=(addRow?TableGrid::maxRows:TableGrid::maxColumns))continue;
            const ImVec2 next=addRow?ImVec2{origin.x-header,tableEnd.y}:ImVec2{tableEnd.x,origin.y-header};
            const ImRect button(next,{next.x+header,next.y+header});
            const bool inside=over && button.Contains(mouse);
            if(inside || ImRect({origin.x-header,origin.y-header},{tableEnd.x+header,tableEnd.y+header}).Contains(mouse)){
                draw.AddRectFilled(button.Min,button.Max,ImGui::GetColorU32(inside?ImGuiCol_ButtonHovered:ImGuiCol_FrameBg));
                const auto mid=button.GetCenter();const float arm=header*.21f;
                const auto tint=ImGui::GetColorU32(ImGuiCol_Text);
                draw.AddLine({mid.x-arm,mid.y},{mid.x+arm,mid.y},tint,menuControlBorder*scale);
                draw.AddLine({mid.x,mid.y-arm},{mid.x,mid.y+arm},tint,menuControlBorder*scale);
            }
            if(inside && available && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                changeTableStructure(addRow,addRow?rows-1:std::max(0,TableGrid::row(tableCell)),addRow?std::max(0,TableGrid::column(tableCell)):columns-1,1,true);
                draw.PopClipRect();return;
            }
        }
        if(!tableEditing)for(const auto& [grip,point]:handles){
            const float side=std::max(1.f,gripRadius*.65f);
            draw.AddRectFilled({point.x-side,point.y-side},{point.x+side,point.y+side},
                ImGui::GetColorU32((tableGrip==grip || gripHover==grip)?ImGuiCol_NavCursor:ImGuiCol_Border));
        }
        if(!tableHeaderDrag.moving && (divider>=0 || tableColumnDrag>=0)){
            const int col=tableColumnDrag>=0?tableColumnDrag:divider;
            const float x=screen(edges[col],0).x;
            draw.AddLine({x,origin.y-header},{x,tableEnd.y},highlight,menuControlBorder*scale);
        }
    }
    if(view.sine!=0 || view.cosine!=1){
        for(int v=firstVertex;v<draw.VtxBuffer.Size;++v)draw.VtxBuffer[v].pos=view.apply(draw.VtxBuffer[v].pos);
    }
    const ImRect edited=tableCell>=0?cellBox(TableGrid::row(tableCell),TableGrid::column(tableCell),true):ImRect();
    const bool inlineEdit=!draggingTable && tableEditing && tableCell>=0 && edited.GetWidth()*fit>8 && edited.GetHeight()*fit>5;
    if(!draggingTable && tableEditing && tableCell>=0 && !inlineEdit){tableEditing=tableFocus=false;lastTableEdit=-1;}
    const int vertical=tableVerticalAlign();
    const auto cellPadding=[&](float w,float h){
        const float border=cellOutline || (!tableMode && borderStyle!=NoBorder) || headerRule?cellRule(w,h):0.f;
        if(tablePaddingPerSide){
            auto sides=fittedTableSides(tablePaddingSides,w,h,2.f/3);
            for(auto& side:sides)side=std::max(border,side);
            return sides;
        }
        const float padding=std::max(border,tablePadding<0?std::min({4*density,w/8,h/8}):std::min({float(tablePadding),w/3,h/3}));
        return std::array<float,4>{padding,padding,padding,padding};
    };
    if(auto* painter=canvasGlyphTarget.prepare(device)){
        if(tableGlyphDevice!=canvasGlyphTarget.generation()){
            tableGlyphDevice=canvasGlyphTarget.generation();
            tableCellLayouts={};tableLayoutDirty=true;
        }
        if(tableLayoutDirty){
            tableLayoutDirty=false;tableGlyphs.clear();tableGlyphCells.clear();
            for(int r=0;r<TableGrid::maxRows;++r)for(int c=0;c<TableGrid::maxColumns;++c)
                if(r>=rows || c>=columns)tableCellLayouts[TableGrid::index(r,c)]={};
            for(int row=0;row<rows;++row)for(int col=0;col<columns;++col){
                const auto& text=cells[row][col];
                const int index=TableGrid::index(row,col);
                auto& cached=tableCellLayouts[index];
                const auto box=cellBox(row,col,true);
                const float w=box.GetWidth(),h=box.GetHeight();
                const auto padding=cellPadding(w,h);
                const float contentWidth=w-padding[1]-padding[3],contentHeight=h-padding[0]-padding[2];
                if(text.empty() || contentWidth<=0 || contentHeight<=0){cached={};continue;}
                const float em=tableFontSize?tableFontSize*density:std::min(12*density,h*.55f);
                const auto color=textColorFor(row,col);
                const bool bold=row==0 && tableHeader && tableHeaderBold;
                const int linesInCell=TableCellText::lines(text);
                const int align=tableColumnAlign[col]?tableColumnAlign[col]-1:tableAlign;
                const int multilineAlign=(tableWrap || linesInCell>1)?align:-1;
                if(cached.text!=text || std::abs(cached.width-w)>.0001f || cached.height!=h ||
                   cached.padding!=padding || cached.em!=em || cached.color!=color || cached.font!=tableFontFamily ||
                   cached.bold!=bold || cached.wrapped!=tableWrap || cached.multilineAlign!=multilineAlign){
                    cached={text,w,h,em,padding,color,tableFontFamily,bold,tableWrap,{},{},multilineAlign};
                    FontSampleRaster::DraftParagraph para;para.text=wideText(text);
                    para.runs.push_back({{0,UINT32(para.text.size())},tablePostScriptFaces[tableFontFamily],em,0,color,bold,false,false,false,{}});
                    std::vector<FontSampleRaster::DraftLayout> lines;
                    const auto layout=[&](float fontEm){
                        if(multilineAlign>=0){
                            para.align=align==1?DWRITE_TEXT_ALIGNMENT_CENTER:align==2?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING;
                            para.leading=fontEm*TableCellText::lineHeight;
                            cached.blockHeight=tableWrap?contentHeight:TableCellText::blockHeight(linesInCell,fontEm);
                        }
                        const bool block=multilineAlign>=0;
                        return fontRaster.layoutDraft({para},block?contentWidth:w,block?cached.blockHeight:h,fontEm,tableWrap,*painter,lines) &&
                            SUCCEEDED(lines.front().text->GetMetrics(&cached.metrics));
                    };
                    if(!layout(em)){cached={};continue;}
                    if(tableWrap){
                        cached.blockHeight=std::min(contentHeight,cached.metrics.height);
                    }else{
                        const float measuredWidth=multilineAlign>=0?cached.metrics.widthIncludingTrailingWhitespace:cached.metrics.width;
                        const float measuredHeight=multilineAlign>=0?cached.blockHeight:cached.metrics.height;
                        const float shrink=std::min({1.f,contentWidth/std::max(1.f,measuredWidth),contentHeight/std::max(1.f,measuredHeight)});
                        if(shrink<1){
                            para.runs.front().em*=shrink*.98f;
                            if(!layout(multilineAlign>=0?para.runs.front().em:em)){cached={};continue;}
                        }
                    }
                    cached.glyph=std::move(lines.front());
                    cached.glyph.clipToLayout=multilineAlign>=0;
                }
                if(!cached.glyph.text)continue;
                auto line=cached.glyph;
                if(multilineAlign>=0){
                    const float freeHeight=std::max(0.f,contentHeight-cached.blockHeight);
                    line.x=box.Min.x+padding[3];
                    line.y=box.Min.y+padding[0]+(vertical==0?0.f:vertical==2?freeHeight:freeHeight*.5f);
                    tableGlyphCells.push_back(index);tableGlyphs.push_back(std::move(line));
                    continue;
                }
                const float spare=contentWidth-cached.metrics.width;
                line.x=box.Min.x+padding[3]+(align==1?spare*.5f:align==2?spare:0.f);
                float top=(contentHeight-cached.metrics.height)*.5f;
                DWRITE_OVERHANG_METRICS overhang{};
                if(vertical!=1 && SUCCEEDED(line.text->GetOverhangMetrics(&overhang)))
                    top=vertical==0?overhang.top:contentHeight-cached.metrics.layoutHeight-overhang.bottom;
                line.y=box.Min.y+padding[0]+top;
                tableGlyphCells.push_back(index);tableGlyphs.push_back(std::move(line));
            }
        }
        if(!tableGlyphs.empty()){
            const auto found=std::find(tableGlyphCells.begin(),tableGlyphCells.end(),tableCell);
            drawGlyphs(draw,view,origin,{fit,fit},size.x,size.y,tableGlyphs,
                inlineEdit && found!=tableGlyphCells.end()?int(found-tableGlyphCells.begin()):-1);
        }
    }
    draw.PopClipRect();
    if(inlineEdit){
        const auto padding=cellPadding(edited.GetWidth(),edited.GetHeight());
        const bool multipleLines=TableCellText::lines(cells[TableGrid::row(tableCell)][TableGrid::column(tableCell)])>1;
        const bool useContentBox=multipleLines || tablePaddingPerSide || vertical!=1;
        auto textBox=useContentBox?ImRect({edited.Min.x+padding[3],edited.Min.y+padding[0]},
            {edited.Max.x-padding[1],edited.Max.y-padding[2]}):edited;
        const float em=std::max(1.f,std::min({(tableFontSize?tableFontSize:12)*density*fit,textBox.GetHeight()*fit*.75f,192.f}));
        if(!multipleLines && vertical==0)textBox.Max.y=textBox.Min.y+em/fit;
        if(!multipleLines && vertical==2)textBox.Min.y=textBox.Max.y-em/fit;
        const ImVec2 bounds={textBox.GetWidth()*fit,textBox.GetHeight()*fit};
        const ImVec2 center=view.apply(screen(textBox.GetCenter().x,textBox.GetCenter().y));
        const ImVec2 start={center.x-bounds.x*.5f,center.y-bounds.y*.5f},finish={start.x+bounds.x,start.y+bounds.y};
        const float inset=useContentBox?0.f:padding[3]*fit;
        ImGui::PushClipRect(p,end,true);ImGui::PushClipRect(start,finish,true);
        ImGui::SetCursorScreenPos(start);ImGui::PushID(tableCell);
        ImGui::BeginDisabled(!available);
        if(tableFocus){ImGui::SetKeyboardFocusHere();tableFocus=false;}
        const auto color=textColorFor(TableGrid::row(tableCell),TableGrid::column(tableCell));
        const bool enter=editTableCell(TableGrid::row(tableCell),TableGrid::column(tableCell),bounds,inset,em,fillInk(color.data()));
        if(!composingText() && (enter || (ImGui::IsItemActive() &&
            ImGui::IsKeyPressed(ImGuiKey_Tab,ImGuiInputFlags_None,ImGuiKeyOwner_Any)))){
            const int step=io.KeyShift?-1:1;
            const int curRow=TableGrid::row(tableCell),curCol=TableGrid::column(tableCell);
            if(enter){
                selectTableCell(TableGrid::index(std::clamp(curRow+step,0,rows-1),curCol),true);
            }else{
                const int next=std::clamp(curRow*columns+curCol+step,0,rows*columns-1);
                selectTableCell(TableGrid::index(next/columns,next%columns),true);
            }
        }else if(ImGui::IsItemDeactivated())tableEditing=false;
        ImGui::EndDisabled();ImGui::PopID();ImGui::PopClipRect();ImGui::PopClipRect();
    }
}

#include "TableWrapPreview.h"

inline bool MenuToolsPanel::canWriteTable(bool available)const{
    if(!available || tableHeaderDrag.snapshot || tableCellDrag.snapshot ||
       (tableWrap && (!tableNativeTrial() || tableRowDrag.edge>0 || !tableWrapError.empty() || tableEditing)) ||
       canvasState==CanvasState::stale || !tablePlaced || cells.empty() || cells.front().empty() ||
       tableCanvas[0]<=0 || tableCanvas[1]<=0)return false;
    if(tableMode && std::none_of(cells.begin(),cells.end(),[](const auto& row){
        return std::any_of(row.begin(),row.end(),[](const auto& value){return tableCellHasInk(value);});
    }))return false;
    const int width=tableDimension(tableWidth),height=tableDimension(tableHeight);
    const auto size=tableSize();
    if(tableWrap && (width<=0 || height<=0))return false;
    return width>=0 && height>=0 && (!width || width<=size.x) && (!height || height<=size.y) &&
        size.x<=30000.f && size.y<=30000.f && size.x*size.y<=64000000.f;
}

inline void MenuToolsPanel::drawStandaloneTable(float scale,float gap,float h,ImU32 pasteboardColor,bool available,bool hostForeground,
                                                bool toolbarInTitle,ImVec2 titleStart,float windowButtonsX,float titleHeight) {
    if(revision.empty()){
        if(!error.empty()){
            ImGui::TextWrapped("%s",error.c_str());
            ImGui::BeginDisabled(pending || !available);
            if(MenuControls::button("重新读取表格画布",scale)){
                error.clear();canvasMessage.clear();canvasState=CanvasState::idle;
                submit("text.read",Json::object());
            }
            ImGui::EndDisabled();
        }else ImGui::TextUnformatted("正在读取表格画布…");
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
        ImGui::PushID("##table-toolbar");
        const char* zoomLabels[]={"缩小","放大","适合窗口"};const int zoomIcons[]={75,76,77};int zoom=-1;
        if(MenuControls::iconSegments("##table-zoom",zoomLabels,zoomIcons,zoom,scale,true)){
            applySourceCanvasZoom=false;
            if(zoom==2){canvasZoom=1;canvasPan={};}
            else canvasZoom=std::clamp(canvasZoom*(zoom==0?1.f/1.2f:1.2f),minCanvasZoom(lastBaseFit),maxCanvasZoom(lastBaseFit));
            changedView();
        }
        {
            const float shownZoom=lastBaseFit>0.f?(lastBaseFit*canvasZoom):
                (applySourceCanvasZoom && sourceCanvasScale>0.f?sourceCanvasScale:canvasZoom);
            char zoomText[16];std::snprintf(zoomText,sizeof(zoomText),"%.0f%%",shownZoom*100.f);
            const float zoomPillW=ImGui::CalcTextSize("1600%").x+2*ImGui::GetStyle().FramePadding.x;
            joinToolbar(zoomPillW,false);
            if(MenuControls::button(zoomText,scale,false,toolbarHeight)){applySourceCanvasZoom=false;canvasZoom=1;canvasPan={};changedView();}
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("当前画布倍率 · 点击适合窗口（Ctrl+0）",scale);
        }
        {
            const char* focusLabel[]={"聚焦表格"};
            joinToolbar(toolbarWidth(focusLabel));
            MenuControls::textSegments("##table-focus",focusLabel,scale,[](size_t){return false;},
                [&](size_t){tableFocusRequested=true;},true);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("居中放大当前表格（F）",scale);
        }
        {
            joinToolbar(3*iconWidth);
            const char* backgrounds[]={"文档背景","透明背景","纯色背景"};const int icons[]={78,79,13};
            if(MenuControls::iconSegments("##table-background",backgrounds,icons,backgroundMode,scale,true))changedView();
            if(backgroundMode==2){
                joinToolbar(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.x+editorColors.hexWidth(),false);
                if(editorColor("##table-canvas-color",backgroundRgb))changedView();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("背景颜色",scale);
            }
        }
        {
            const char* historyActions[]={"撤销","重做"};
            joinToolbar(iconWidth+toolbarWidth(historyActions)+2*ImGui::GetStyle().ItemSpacing.x);
            ImGui::BeginGroup();
            if(MenuControls::iconButton("恢复默认视图",88,scale,false,toolbarHeight)){
                loadViewSettings(Json::object());saveViewSettings(true);
            }
            for(const bool redo:{false,true}){
                ImGui::SameLine();ImGui::BeginDisabled((redo?redoDrafts:undoDrafts).empty());
                if(MenuControls::button(redo?"重做":"撤销",scale,false,toolbarHeight))restoreDraft(redo);
                ImGui::EndDisabled();
            }
            ImGui::EndGroup();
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
    const float typography=std::floor(std::min(body.x*.25f,215*scale));
    const float inspector=std::floor(std::min(body.x*.34f,240*scale));
    const float centerWidth=std::max(1.f,body.x-inspector-typography-2*gap);
    ImGui::BeginChild("##standalone-table-text-style",{typography,body.y},ImGuiChildFlags_Borders,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    drawTableTypography(scale);
    ImGui::EndChild();ImGui::SameLine();
    ImGui::BeginChild("##standalone-table-canvas",{centerWidth,body.y},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    if(canvasState==CanvasState::limited || canvasState==CanvasState::failed){
        ImGui::BeginDisabled(pending || !hostForeground);
        if(MenuControls::button("重试背景",scale))requestCanvas();
        ImGui::EndDisabled();
        if(!canvasMessage.empty()){
            ImGui::SameLine();
            MenuTextStyle status(MenuTextRole::Secondary);
            ImGui::TextWrapped("%s",canvasMessage.c_str());
        }
    }else if(canvasState==CanvasState::stale){
        ImGui::BeginDisabled(pending || !hostForeground);
        if(MenuControls::button("重新读取画布",scale)){
            source.clear();revision.clear();canvasState=CanvasState::idle;canvasMessage.clear();
            clearPreview();clearProof();submit("text.read",Json::object());
        }
        ImGui::EndDisabled();
        if(!canvasMessage.empty()){
            ImGui::SameLine();
            MenuTextStyle status(MenuTextRole::Secondary);
            ImGui::TextWrapped("%s",canvasMessage.c_str());
        }
    }else if(canvasState==CanvasState::waiting || !canvasMessage.empty()){
        MenuTextStyle status(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",canvasState==CanvasState::waiting?"正在读取画布背景…":canvasMessage.c_str());
    }
    drawTableCanvas(scale,pasteboardColor,available && hostForeground && (!pending || tableReadPending()));
    ImGui::EndChild();ImGui::SameLine();
    const auto edge=ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine({edge.x-gap*.5f,edge.y},{edge.x-gap*.5f,edge.y+body.y},
        ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    const float footerGap=ImGui::GetStyle().ItemSpacing.y;
    const float tipLineH=menuFont(MenuTextRole::Secondary)->LegacySize;
    const float tipsBoxH=std::ceil(tipLineH+tipLineH+menuDenseGap*scale+6.f*scale);
    const float footerButtonH=std::max(h,ImGui::GetFrameHeight());
    const float footerHeight=tipsBoxH+footerButtonH+2.f*footerGap+menuDenseGap*scale+4.f*scale;
    ImGui::BeginGroup();
    ImGui::BeginChild("##standalone-table-inspector",{inspector,std::max(h,body.y-footerHeight)},ImGuiChildFlags_None,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    drawTable(scale);ImGui::EndChild();
    const auto sepAt=ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(sepAt,{sepAt.x+inspector,sepAt.y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    ImGui::Dummy({0.f,menuDenseGap*scale});
    drawTableFooterStatus(scale,tipsBoxH);
    drawTypesetAction(scale,available && hostForeground,true);
    ImGui::EndGroup();
}

inline void MenuToolsPanel::drawTableInspector(ImVec2 panelSize,float scale) {
    ImGui::BeginChild("##table-properties",panelSize,ImGuiChildFlags_Borders,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    MenuControls::sectionHeading("表格",scale,false);
    drawTableInsertion(scale);
    ImGui::BeginChild("##table-options",{},ImGuiChildFlags_None,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    drawTable(scale);
    ImGui::EndChild();
    ImGui::EndChild();
}
