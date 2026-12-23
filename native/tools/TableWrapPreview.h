#pragma once

// Wrapped table preview data, row-height controls, and canvas drawing.
// Included at the preview section of TablePanel.h.

inline bool MenuToolsPanel::tableNativeTrial()const{
    static const bool enabled=[]{
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"PX_MENU_NATIVE_TABLE_WRAP_TRIAL",value,2)==1 && value[0]==L'1';
    }();
    return enabled && tableNativeColor && (standaloneTable || tableObject);
}

inline Json MenuToolsPanel::tableArguments()const{
    Json layout={{"align",tableAlignKeys[tableAlign]}};
    if(const int width=tableDimension(tableWidth);width>0)layout["width"]=width;
    if(const int height=tableDimension(tableHeight);height>0)layout["height"]=height;
    Json args={{"revision",revision},{"cells",cells},{"layout",layout},{"style",tableStyle()}};
    if(!tableObject)args["position"]={tablePosition.x,tablePosition.y};
    return args;
}

inline bool MenuToolsPanel::tableNativeCurrent()const{
    return tableNativeTrial() && tableWrap && tablePlaced && !tableNativeLayoutId.empty() &&
        !cells.empty() && !cells.front().empty() && canvasState!=CanvasState::stale &&
        tableNativeDrawing.current(canvasGlyphTarget.generation()) && tableNativeArgs==tableArguments();
}

inline void MenuToolsPanel::acceptTableDrawing(const Json& result){
    tableNativePresented=false;
    if(!tableNativeTrial() || !tableWrap || tableNativeArgs!=tableArguments())return;
    try {
        const auto& layout=result.at("layout");
        const auto id=result.at("layout_id").get<std::string>();
        const auto size=layout.at("size").get<std::array<float,2>>();
        const double extra=layout.at("row_extra").get<double>();
        if(!std::isfinite(extra) || extra<0 || extra>size[1] ||
           result.at("revision")!=revision || layout.at("schema")!=1 || id.size()!=32 ||
           id.find_first_not_of("0123456789abcdef")!=std::string::npos ||
           size[0]!=tableDimension(tableWidth) || size[1]!=tableDimension(tableHeight))
            throw std::invalid_argument("Invalid table preview identity");
        const auto readEdges=[&](const char* field,size_t length,float limit){
            auto edges=layout.at(field).get<std::vector<float>>();
            if(edges.size()!=length || edges.empty() || edges.front()!=0 || std::abs(edges.back()-limit)>.001f)
                throw std::invalid_argument("Invalid table preview bounds");
            for(size_t i=1;i<edges.size();++i)if(!std::isfinite(edges[i]) || edges[i]<=edges[i-1])
                throw std::invalid_argument("Invalid table preview intervals");
            return edges;
        };
        auto rows=readEdges("row_edges",cells.size()+1,size[1]);
        auto columns=readEdges("column_edges",cells.front().size()+1,size[0]);
        auto* painter=canvasGlyphTarget.prepare(device);
        if(!painter)throw std::invalid_argument("Direct2D unavailable");
        tableNativeDrawing.load(*painter,layout.at("drawing"),canvasGlyphTarget.generation());
        tableNativeRows=std::move(rows);tableNativeColumns=std::move(columns);
        tableNativeRowExtra=extra;tableNativeLayoutId=id;++tableNativeSerial;
    }catch(const std::exception&){
        tableNativeLayoutId.clear();error="无法核对当前表格的矢量预览";
        requireText(error);
    }
}

inline void MenuToolsPanel::drawWrappedTableControls(float scale){
    if(tableCell<0)selectTableCell(0,false);
    const int row=TableGrid::row(tableCell),col=TableGrid::column(tableCell);
    if(row>=0 && row<int(cells.size()) && col>=0 && col<int(cells[row].size())){
        ImGui::PushID(tableCell);
        const float width=ImGui::GetContentRegionAvail().x;
        if(tableFocus){ImGui::SetKeyboardFocusHere();tableFocus=false;}
        const auto original=cells[row][col];
        const bool enter=editTableCell(row,col,{width,3*menuControlHeight*scale},menuControlPadding*scale,
            menuFont(MenuTextRole::Control)->LegacySize,ImGui::GetColorU32(ImGuiCol_Text));
        if(ImGui::IsItemActivated()){tableRange={};tableEditing=true;tableEditOriginal=original;}
        if(ImGui::IsItemDeactivated()){tableEditing=false;lastTableEdit=-1;}
        if(enter && !composingText()){
            const int next=std::min(row+1,int(cells.size())-1);
            selectTableCell(TableGrid::index(next,col),true);
        }
        ImGui::PopID();
    }
    const auto size=tableSize();
    const bool eligible=tablePlaced && !pending && !tableEditing && tableRowDrag.edge==0 && canvasState!=CanvasState::stale &&
        tableDimension(tableWidth)>0 && tableDimension(tableHeight)>0 &&
        size.x==tableDimension(tableWidth) && size.y==tableDimension(tableHeight);
    if(MenuControls::primaryButton("生成换行预览",0,eligible,"请先结束单元格编辑并确认表格宽高"))
        requestTableNativeLayout();
    if(!tableRowWeights.empty()){
        ImGui::BeginDisabled(!eligible);
        if(MenuControls::button("恢复自动行高",scale)){
            tableRowWeights.clear();tableChanged();requestTableNativeLayout();
        }
        ImGui::EndDisabled();
    }
}

inline void MenuToolsPanel::requestTableNativeLayout(){
    tableNativeLayoutId.clear();tableNativePresented=false;tableNativeArgs=tableArguments();
    auto args=tableNativeArgs;args["preview_renderer"]="direct2d";
    submit("text.table.layout",std::move(args));
}

inline bool MenuToolsPanel::drawWrappedRowHandles(ImDrawList& draw,const ImRect& bounds,float fit,float scale,bool available,bool& dividerHit){
    const int rows=int(cells.size());
    const float railLeft=bounds.Min.x-menuControlHeight*scale;
    const auto y=[&](int edge){return bounds.Min.y+tableNativeRows[edge]*fit;};
    const double spare=tableNativeRowExtra*fit;
    const auto mouse=ImGui::GetIO().MousePos;
    const bool canDrag=available && tableNativePresented && !tableHeaderDrag.snapshot && !tableCellDrag.snapshot &&
        !pending && !tableEditing && !composingText() &&
        spare>=1 && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    if(!canDrag || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
       (tableRowDrag.edge>0 && (tableRowDrag.fit!=fit || tableRowDrag.origin.x!=bounds.Min.x ||
        tableRowDrag.origin.y!=bounds.Min.y))){
        tableRowDrag={};return false;
    }
    int hovered=0;
    if(mouse.x>=railLeft && mouse.x<bounds.Min.x && mouse.y>=bounds.Min.y && mouse.y<bounds.Max.y){
        float nearest=menuCompactGap*scale;
        for(int edge=1;edge<rows;++edge){
            const float distance=std::abs(mouse.y-y(edge));
            if(distance<nearest){hovered=edge;nearest=distance;}
        }
    }
    dividerHit=hovered>0;
    if(hovered>0 && tableRowDrag.edge==0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        tableRowDrag={hovered,mouse.y,fit,bounds.Min};
    const int edge=tableRowDrag.edge>0?tableRowDrag.edge:hovered;
    if(edge<1 || edge>=rows){tableRowDrag={};return false;}
    canvasCursor=ImGuiMouseCursor_ResizeNS;
    ImGui::SetMouseCursor(canvasCursor);
    const auto tint=ImGui::GetColorU32(ImGuiCol_NavCursor);
    if(tableRowDrag.edge==0){
        draw.AddLine({railLeft,y(edge)},{bounds.Max.x,y(edge)},tint,menuControlBorder*scale);
        return false;
    }
    const auto weights=tableRowWeights.empty()?std::vector<int>(rows,1024):tableRowWeights;
    const auto total=std::accumulate(weights.begin(),weights.end(),0);
    const int upper=weights[edge-1],lower=weights[edge];
    // Only move spare space between the two neighbors. Each row keeps the full text block.
    const int offset=tableDividerOffset(mouse.y-tableRowDrag.pointer,spare,total,upper,lower);
    const float guide=y(edge)+float(spare*offset/total);
    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)){
        tableRowDrag={};
        if(offset){
            tableRowWeights=weights;
            tableRowWeights[edge-1]+=offset;tableRowWeights[edge]-=offset;
            tableChanged();requestTableNativeLayout();
        }
    }else if(!ImGui::IsMouseDown(ImGuiMouseButton_Left))tableRowDrag={};
    else draw.AddLine({railLeft,guide},{bounds.Max.x,guide},tint,menuControlBorder*scale);
    return true;
}

inline void MenuToolsPanel::drawNativeTable(ImDrawList& draw,ImVec2 top,ImVec2 document,float fit,float scale,bool available,bool over){
    if(!tableNativeCurrent()){tableHeaderDrag={};tableCellDrag={};tableRowDrag={};return;}
    const auto bounds=tableControlBounds(top,document,fit,0.f);
    const auto screen=[&](float x,float y){return ImVec2{bounds.Min.x+x*fit,bounds.Min.y+y*fit};};
    struct Job {MenuToolsPanel* panel;LPARAM epoch;uint64_t serial;ImVec2 origin;float fit;};
    Job job{this,menuEpoch,tableNativeSerial,bounds.Min,fit};
    draw.AddCallback([](const ImDrawList*,const ImDrawCmd* command){
        const auto& job=*static_cast<const Job*>(command->UserCallbackData);
        auto& panel=*job.panel;
        if(job.epoch!=menuEpoch || job.serial!=panel.tableNativeSerial)return;
        const bool alreadyPresented=panel.tableNativePresented;
        panel.tableNativePresented=false;
        if(!panel.tableNativeCurrent())return;
        const auto& data=*ImGui::GetDrawData();
        const auto* state=static_cast<ImGui_ImplDX11_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
        auto* gpu=state->DeviceContext;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
        gpu->OMGetRenderTargets(1,view.GetAddressOf(),nullptr);
        gpu->OMSetRenderTargets(0,nullptr,nullptr);
        if(auto* painter=canvasGlyphTarget.prepare(state->Device);painter &&
           panel.tableNativeDrawing.current(canvasGlyphTarget.generation()) && canvasGlyphTarget.bind(view.Get())){
            const auto scale=data.FramebufferScale;
            const auto rect=D2D1::RectF((command->ClipRect.x-data.DisplayPos.x)*scale.x,
                (command->ClipRect.y-data.DisplayPos.y)*scale.y,(command->ClipRect.z-data.DisplayPos.x)*scale.x,
                (command->ClipRect.w-data.DisplayPos.y)*scale.y);
            const auto transform=D2D1::Matrix3x2F::Scale(job.fit*scale.x,job.fit*scale.y)*
                D2D1::Matrix3x2F::Translation((job.origin.x-data.DisplayPos.x)*scale.x,(job.origin.y-data.DisplayPos.y)*scale.y);
            if(rect.left<rect.right && rect.top<rect.bottom){
                panel.tableNativePresented=panel.tableNativeDrawing.render(*painter,transform,rect);
                if(!panel.tableNativePresented)canvasGlyphTarget.detach();
            }
        }
        if(panel.tableNativePresented!=alreadyPresented)frameDirty=true;
        gpu->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);
    },&job,sizeof(job));
    draw.AddCallback(ImDrawCallback_ResetRenderState,nullptr);
    bool divider=false;
    const bool rowGesture=drawWrappedRowHandles(draw,bounds,fit,scale,available && over,divider);
    if(tableNativeLayoutId.empty()){tableHeaderDrag={};tableCellDrag={};return;}
    const bool selectable=available && tableNativePresented && !rowGesture;
    if(trackTableHeaderDrag(bounds,fit,scale,tableNativeRows.data(),tableNativeColumns.data(),
                            selectable,over,divider,false)){
        requestTableNativeLayout();return;
    }
    trackTableCellDrag(bounds,fit,tableNativeRows.data(),tableNativeColumns.data(),ImGui::GetIO().MousePos,
        selectable && !tableHeaderDrag.snapshot,over,true);
    if(tableSelectionKeyboard(selectable)){
        const auto& io=ImGui::GetIO();
        if(io.KeyCtrl && !io.KeyShift && !io.KeyAlt &&
           ImGui::IsKeyPressed(ImGuiKey_V,ImGuiInputFlags_None,ImGuiKeyOwner_Any)){
            const char* data=ImGui::GetClipboardText();
            if(data && (!tableEditing || std::strpbrk(data,"\t\r\n"))){
                ImGui::ClearActiveID();pasteTableBlock(data);
            }
        }
        copySelectedTableCells();
        if(!tableEditing && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper){
            const int rowsCount=int(cells.size()),colsCount=int(cells.front().size());
            int r=TableGrid::row(tableCell),c=TableGrid::column(tableCell);
            int dr=0,dc=0;
            if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))--dc;
            if(ImGui::IsKeyPressed(ImGuiKey_RightArrow))++dc;
            if(ImGui::IsKeyPressed(ImGuiKey_UpArrow))--dr;
            if(ImGui::IsKeyPressed(ImGuiKey_DownArrow))++dr;
            if(ImGui::IsKeyPressed(ImGuiKey_Tab,ImGuiInputFlags_None,ImGuiKeyOwner_Any)){
                const int flat=std::clamp(r*colsCount+c+(io.KeyShift?-1:1),0,rowsCount*colsCount-1);
                selectTableCell(TableGrid::index(flat/colsCount,flat%colsCount),false);
            }else if(dr || dc){
                if(io.KeyShift){
                    const auto cur=selectedTableRange();
                    const int focusRow=std::clamp((cur.bottom-1==r && cur.top<r?cur.top:cur.bottom-1)+dr,0,rowsCount-1);
                    const int focusCol=std::clamp((cur.right-1==c && cur.left<c?cur.left:cur.right-1)+dc,0,colsCount-1);
                    tableRange=TableGrid::between(tableCell,TableGrid::index(focusRow,focusCol));
                }else{
                    const int next=TableGrid::index(std::clamp(r+dr,0,rowsCount-1),std::clamp(c+dc,0,colsCount-1));
                    if(next!=tableCell)selectTableCell(next,false);
                }
            }
            if(ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false))
                clearTableSelection();
            else if(ImGui::IsKeyPressed(ImGuiKey_F2,false) || ImGui::IsKeyPressed(ImGuiKey_Enter,false))
                selectTableCell(tableCell,true);
        }
    }
    const auto selection=visibleTableRange();
    const int rows=int(cells.size()),columns=int(cells.front().size());
    const float rail=menuControlHeight*scale;
    for(int row=0;row<rows;++row){
        const auto name=std::to_string(row+1);
        const auto first=screen(0,tableNativeRows[row]),last=screen(0,tableNativeRows[row+1]);
        drawTableHeaderLabel(draw,{{first.x-rail,first.y},last},name.c_str(),selection.containsRow(row),scale);
    }
    for(int column=0;column<columns;++column){
        const char name[]={char('A'+column),0};
        const auto first=screen(tableNativeColumns[column],0),last=screen(tableNativeColumns[column+1],0);
        drawTableHeaderLabel(draw,{{first.x,first.y-rail},last},name,selection.containsColumn(column),scale);
    }
    drawTableReorderGuide(draw,bounds,scale);
    if(selection.valid(rows,columns)){
        const auto a=screen(tableNativeColumns[selection.left],tableNativeRows[selection.top]);
        const auto b=screen(tableNativeColumns[selection.right],tableNativeRows[selection.bottom]);
        draw.AddRect(a,b,ImGui::GetColorU32(ImGuiCol_NavCursor));
    }
}
