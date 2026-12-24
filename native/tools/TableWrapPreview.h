#pragma once

// Wrapped table preview data, automatic layout sync, row-height controls, and canvas drawing.
// Included at the preview section of TablePanel.h.

inline bool MenuToolsPanel::tableNativeTrial()const{
    static const bool enabled=[]{
        wchar_t value[2]{};
        const DWORD length=GetEnvironmentVariableW(L"PX_MENU_NATIVE_TABLE_WRAP_TRIAL",value,2);
        return !(length==1 && value[0]==L'0');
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

inline bool MenuToolsPanel::tableWrapNeedsLayout()const{
    if(!tableWrap || !tableNativeTrial() || !tablePlaced || revision.empty() || cells.empty() || cells.front().empty() ||
       canvasState==CanvasState::stale || !tableWrapError.empty())return false;
    const auto size=tableSize();
    if(tableDimension(tableWidth)<=0 || tableDimension(tableHeight)<=0 ||
       size.x!=tableDimension(tableWidth) || size.y!=tableDimension(tableHeight))return false;
    return !tableNativeCurrent();
}

inline bool MenuToolsPanel::tableWrapAutoDue(double now)const{
    return tableWrapNeedsLayout() && !pending && !tableEditing && !tableGrip && !tableMoving &&
        tableColumnDrag<0 && tableRowDrag.edge==0 && !tableHeaderDrag.snapshot && !tableCellDrag.snapshot &&
        !composingText() && now-tableWrapDirtyAt>=.18;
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
        tableWrapError.clear();
    }catch(const std::exception&){
        tableNativeLayoutId.clear();tableWrapCommitPending=false;
        tableWrapError="无法核对当前表格的矢量预览";
        requireText(tableWrapError);
    }
}

inline void MenuToolsPanel::drawWrappedTableControls(float scale){
    const auto size=tableSize();
    const bool eligible=tablePlaced && !pending && !tableEditing && tableRowDrag.edge==0 && canvasState!=CanvasState::stale &&
        tableDimension(tableWidth)>0 && tableDimension(tableHeight)>0 &&
        size.x==tableDimension(tableWidth) && size.y==tableDimension(tableHeight);
    if(pending && pendingAction=="text.table.layout"){
        MenuControls::detailLine("正在同步自动换行预览…",scale);
    }else if(!tableWrapError.empty()){
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",tableWrapError.c_str());
        ImGui::BeginDisabled(pending || tableEditing || canvasState==CanvasState::stale);
        if(MenuControls::button("自动适配高度",scale)){
            fitTableContent();
        }
        ImGui::SameLine();
        if(MenuControls::button("重试预览",scale)){
            tableWrapError.clear();
            if(eligible)requestTableNativeLayout();
        }
        ImGui::EndDisabled();
    }else if(tableNativeCurrent() && tableNativePresented){
        MenuControls::detailLine(tableNativeRowExtra>=1.?"换行已同步 · 可拖行标线调行高":"换行已同步 · 已贴合内容高度",scale);
    }else{
        MenuControls::detailLine("编辑结束后自动更新换行预览",scale);
    }
    if(!tableRowWeights.empty()){
        ImGui::BeginDisabled(!eligible);
        if(MenuControls::button("恢复自动行高",scale)){
            tableRowWeights.clear();tableChanged();requestTableNativeLayout();
        }
        ImGui::EndDisabled();
    }
}

inline void MenuToolsPanel::requestTableNativeLayout(){
    tableNativeLayoutId.clear();tableNativePresented=false;tableWrapError.clear();tableNativeArgs=tableArguments();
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

    const auto& io=ImGui::GetIO();
    const auto mouse=io.MousePos;
    const int rows=int(cells.size()),columns=int(cells.front().size());
    const float rail=menuControlHeight*scale;
    const float gripRadius=menuCompactGap*scale;
    const ImVec2 origin=bounds.Min,tableEnd=bounds.Max;
    const float mx=(origin.x+tableEnd.x)*.5f,my=(origin.y+tableEnd.y)*.5f;
    const std::array<std::pair<int,ImVec2>,8> handles={{{5,origin},{4,{mx,origin.y}},{6,{tableEnd.x,origin.y}},
        {1,{origin.x,my}},{2,{tableEnd.x,my}},{9,{origin.x,tableEnd.y}},{8,{mx,tableEnd.y}},{10,tableEnd}}};
    const ImRect moveGrip({origin.x-rail,origin.y-rail},origin);
    int gripHover=0;
    if(available && over && tableNativePresented && !tableRowDrag.edge && !tableHeaderDrag.snapshot && !tableCellDrag.snapshot){
        for(const auto& [grip,point]:handles)
            if(std::abs(mouse.x-point.x)<=gripRadius && std::abs(mouse.y-point.y)<=gripRadius){gripHover=grip;break;}
    }
    if(tablePlaced && !tableObject){
        const ImVec2 a{origin.x-rail,origin.y-rail};
        draw.AddRectFilled(a,origin,ImGui::GetColorU32(ImGuiCol_FrameBg),ImGui::GetStyle().FrameRounding);
        const float icon=MenuControls::controlIconSize(rail,rail,scale);
        drawStyledMenuIcon(&draw,22,{a.x+(rail-icon)*.5f,a.y+(rail-icon)*.5f},icon,
            ImGui::GetColorU32(ImGuiCol_Text),ImGui::GetColorU32(ImGuiCol_FrameBg));
        const bool overMove=over && moveGrip.Contains(mouse) && !gripHover;
        if(overMove){
            canvasCursor=ImGuiMouseCursor_ResizeAll;
            ImGui::SetMouseCursor(canvasCursor);
            MenuControls::tip("拖动表格",scale);
            if(available && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                tableMoving=true;tableEditing=false;tableGrab={mouse.x-origin.x,mouse.y-origin.y};
                return;
            }
        }
    }
    if(gripHover){
        const int dir=(gripHover&3)?((gripHover&12)?((gripHover==5 || gripHover==10)?3:6):1):2;
        canvasCursor=CanvasViewTransform({},0).resizeCursor(dir);
        ImGui::SetMouseCursor(canvasCursor);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            tableGrip=gripHover;tableGripMouse=mouse;tableGripFit=fit;tableResizeDocument=document;
            tableResizeStart={{(origin.x-top.x)/fit,(origin.y-top.y)/fit},{(tableEnd.x-top.x)/fit,(tableEnd.y-top.y)/fit}};
            return;
        }
    }

    const bool acrossHeader=over && mouse.y>=origin.y-rail && mouse.y<origin.y;
    int colDivider=-1;
    if(available && !gripHover && acrossHeader && tableNativePresented && !tableRowDrag.edge && !tableHeaderDrag.snapshot){
        for(int col=1;col<columns;++col){
            if(std::abs(mouse.x-screen(tableNativeColumns[col],0).x)<=menuCompactGap*scale){
                colDivider=col;break;
            }
        }
    }
    if(colDivider>0){
        canvasCursor=ImGuiMouseCursor_ResizeEW;
        ImGui::SetMouseCursor(canvasCursor);
        const float x=screen(tableNativeColumns[colDivider],0).x;
        draw.AddLine({x,origin.y-rail},{x,tableEnd.y},ImGui::GetColorU32(ImGuiCol_NavCursor),menuControlBorder*scale);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            tableColumnDrag=colDivider;tableColumnPointer=mouse.x;tableDragWeights=tableWeights;
            selectTableCell(TableGrid::index(tableCell<0?0:TableGrid::row(tableCell),colDivider-1),false);
            return;
        }
    }

    if(available && over && tableNativePresented && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
        if(acrossHeader && mouse.x>=origin.x && mouse.x<tableEnd.x){
            const int col=TableGrid::railItem(tableNativeColumns.data(),columns,(mouse.x-origin.x)/fit);
            if(col>=0){selectTableCell(TableGrid::index(std::max(0,TableGrid::row(tableCell)),col),false);ImGui::OpenPopup("##table-column-actions");}
        }else if(mouse.x>=origin.x-rail && mouse.x<origin.x && mouse.y>=origin.y && mouse.y<tableEnd.y){
            const int row=TableGrid::railItem(tableNativeRows.data(),rows,(mouse.y-origin.y)/fit);
            if(row>=0){selectTableCell(TableGrid::index(row,std::max(0,TableGrid::column(tableCell))),false);ImGui::OpenPopup("##table-row-actions");}
        }else if(bounds.Contains(mouse)){
            const int row=TableGrid::railItem(tableNativeRows.data(),rows,(mouse.y-origin.y)/fit);
            const int col=TableGrid::railItem(tableNativeColumns.data(),columns,(mouse.x-origin.x)/fit);
            if(row>=0 && col>=0){
                const auto cur=selectedTableRange();
                if(!cur.valid(rows,columns) || !cur.containsRow(row) || !cur.containsColumn(col))
                    selectTableCell(TableGrid::index(row,col),false);
                ImGui::OpenPopup("##table-cell-actions");
            }
        }
    }
    for(bool rowAxis:{true,false})if(ImGui::BeginPopup(rowAxis?"##table-row-actions":"##table-column-actions")){
        const bool changed=available && drawTableStructure(rowAxis,TableGrid::row(tableCell),TableGrid::column(tableCell),scale);
        if(changed)ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if(changed)return;
    }
    if(drawTableCellContextMenu(available,scale))return;

    bool divider=false;
    const bool rowGesture=drawWrappedRowHandles(draw,bounds,fit,scale,available && over && !gripHover && colDivider<0,divider);
    if(tableNativeLayoutId.empty()){tableHeaderDrag={};tableCellDrag={};return;}
    const bool selectable=available && tableNativePresented && !rowGesture && !gripHover && colDivider<0;
    if(trackTableHeaderDrag(bounds,fit,scale,tableNativeRows.data(),tableNativeColumns.data(),
                            selectable,over,divider || colDivider>0,true)){
        requestTableNativeLayout();return;
    }
    const bool cellGesture=trackTableCellDrag(bounds,fit,tableNativeRows.data(),tableNativeColumns.data(),mouse,
        selectable && !tableHeaderDrag.snapshot,over,false);
    const bool onHeader=(acrossHeader && mouse.x>=origin.x && mouse.x<tableEnd.x) ||
        (mouse.x>=origin.x-rail && mouse.x<origin.x && mouse.y>=origin.y && mouse.y<tableEnd.y);
    if(selectable && !cellGesture && over && !onHeader && !bounds.Contains(mouse) && !composingText() &&
       !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        selectTableCell(-1,false);
    handleTableSelectionKeys(selectable,true);

    const auto selection=visibleTableRange();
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
        if(selection.multiple())draw.AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_NavCursor,.14f));
        draw.AddRect(a,b,ImGui::GetColorU32(ImGuiCol_NavCursor),0,0,menuControlBorder*scale);
    }
    for(bool addRow:{true,false}){
        if((addRow?rows:columns)>=(addRow?TableGrid::maxRows:TableGrid::maxColumns))continue;
        const ImVec2 next=addRow?ImVec2{origin.x-rail,tableEnd.y}:ImVec2{tableEnd.x,origin.y-rail};
        const ImRect button(next,{next.x+rail,next.y+rail});
        const bool inside=over && button.Contains(mouse);
        if(inside || ImRect({origin.x-rail,origin.y-rail},{tableEnd.x+rail,tableEnd.y+rail}).Contains(mouse)){
            draw.AddRectFilled(button.Min,button.Max,ImGui::GetColorU32(inside?ImGuiCol_ButtonHovered:ImGuiCol_FrameBg));
            const auto mid=button.GetCenter();const float arm=rail*.21f;
            const auto tint=ImGui::GetColorU32(ImGuiCol_Text);
            draw.AddLine({mid.x-arm,mid.y},{mid.x+arm,mid.y},tint,menuControlBorder*scale);
            draw.AddLine({mid.x,mid.y-arm},{mid.x,mid.y+arm},tint,menuControlBorder*scale);
        }
        if(inside && available && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            changeTableStructure(addRow,addRow?rows-1:std::max(0,TableGrid::row(tableCell)),
                addRow?std::max(0,TableGrid::column(tableCell)):columns-1,1,true);
            return;
        }
    }
    for(const auto& [grip,point]:handles){
        const float side=std::max(1.f,gripRadius*.65f);
        draw.AddRectFilled({point.x-side,point.y-side},{point.x+side,point.y+side},
            ImGui::GetColorU32(gripHover==grip?ImGuiCol_NavCursor:ImGuiCol_Border));
    }
}
