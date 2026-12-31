#pragma once

// Standalone 2D / 3D-XYZ (Perspective Box, Perspective Cylinder, Axonometric) multi-rig
// dimension annotation canvas and inspector.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline void MenuToolsPanel::resetDimensionForDocument(double docW,double docH,double docRes){
    dimensionDocSize={float(std::max(1.0,docW)),float(std::max(1.0,docH))};
    dimensionDocRes=float(std::max(1.0,docRes));
    dimensionModel=DimensionMath::DocumentModel{};
    dimensionModel.style.canvasSize={dimensionDocSize.x,dimensionDocSize.y};
    dimensionModel.style.textWidths=std::make_shared<DimensionMath::Style::TextWidths>();
    // V2.2: Fresh session starts cleanly in Direct 2D Mode (0 rigs, zero wireframe clutter!).
    dimensionModel.rigs.clear();
    dimensionModel.activeRigId=0;
    dimensionModel.nextRigId=1;
    dimensionModel.setDirectScale(DimensionMath::Unit::mm,1,
        DimensionMath::DocumentModel::defaultPxPerUnit(DimensionMath::Unit::mm,docRes));
    dimensionModel.groupUid=DimensionMath::generateUid();
    dimensionModel.existingGroupNames=dimensionAllGroupNames;
    dimensionModel.groupNameUserEdited=false;
    dimensionModel.refreshAutoGroupName();
    // Crisp CAD drafting proportions scaled cleanly for document size (hairline strokes + slender 3:1 darts).
    const double base=std::clamp(std::min(docW,docH)/800.0,0.6,4.0);
    dimensionModel.style.strokeWidth=std::round(std::clamp(1.25*base,1.0,6.0)*2.0)/2.0;
    dimensionModel.style.fontSize=std::round(std::clamp(18.0*base,12.0,88.0));
    dimensionModel.style.arrowSize=std::round(std::clamp(15.0*base,10.0,56.0));
    dimensionModel.style.extGap=std::round(std::clamp(5.0*base,3.0,24.0));
    dimensionModel.style.extOvershoot=std::round(std::clamp(7.0*base,4.0,28.0));
    dimensionLastFrame.reset();dimensionEditGesture=0;
    dimensionPerspectiveMode=false;dimensionCorner=-1;dimensionCornerChanged=false;
    dimensionUndo.clear();
    dimensionRedo.clear();
    dimensionSelected=-1;dimensionInspector=0;dimensionEllipse={};
    requireText("拖动此按钮只移动本条标注本块和关联基准体按住锁定方向松开完成快速轮廓优先独立文字数字转矢量可在标注工具中改特殊字体保留文字层每条尺寸保留文字层写入较慢椭圆测量调节圆心直径半径正圆旋转重画交换长短轴拖动蓝点端点青色方向取消辅助轮廓不写入仅尺寸整组本条外翻端外居中引线跟随实心空心");
    dimensionPlaceStage=0;
    dimensionDragKind=0;dimensionDragPending=false;
    dimensionToolMode=1;
    dimensionAxisLock=0;
    dimensionShowRig=true;
    dimensionCustomLabelBuf[0]=0;
    dimensionCustomLabelId=-1;
    dimensionEditNumberId=0;
    dimensionEditNumberFocus=false;
    dimensionInlineKind=0;
    dimensionInlineIndex=-1;
    dimensionInlineOpen=false;
    dimensionInlineFocus=false;
    dimensionContextKind=0;
    dimensionContextTarget=-1;
    dimensionContextOpen=false;
    dimensionPopupWasOpen=false;
    dimensionTextClickPending=false;
    dimensionTextClickItem=-1;
    cancelDimensionNavigation();
    dimensionAutoSaveDirty=false;
    dimensionDraftRestored=false;
    dimensionAutoSaveChangedAt=0.0;
    dimensionAutoSaveStatus.clear();
    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
    requireText("标注图层属性双击数值编辑整条铅笔字体搜索字形跟随自定边框底色恢复默认透视畸变近远端压缩倾斜颜色实线选中拖动选择目录加载刷新不可用已删除");
    requireText("引出角度主线微调吸附菱形°Ø＋·透视盒圆柱体轴测多物体基准体底面直径高度椭圆扁率比组标识原位更新自动去重长度半径一键三轴调拉标注重置当前显示线框自定义字反转外拉方向切换引出轴按轴自动分色平行参考立侧斜贴合所属独立自由角度文字水平直接编辑目标只该新建已隐藏旧线本地预设存为跨文档复用可选无需建比例尺按文档部件缩放移动双击整体等比输入数值画布倍率确定取消缩小放大删除仅保留快捷右键菜单隐藏实时保存恢复草稿丢弃原稿正在修改实际尺寸距离放置后立即设为纯数字自动补单位工程电商极简建筑醒目胶囊参考虚线实点划无白黑底色菱形空圆加粗出头放入生成后锁组写入至误防父子单独加没有时");
    requireText(dimensionModel.groupName);
    dimensionDirty=false;
    dimensionEditingGroupId=0;
}

inline bool MenuToolsPanel::dimensionCalibrateFromItem(int itemIdx,double actualLength){
    if(itemIdx<0 || itemIdx>=int(dimensionModel.items.size()) || !std::isfinite(actualLength) || actualLength<=0.001)return false;
    auto& it=dimensionModel.items[itemIdx];
    const double pxLen=(it.p2-it.p1).length();
    if(pxLen<1.0)return false;
    dimensionCheckpoint();
    if(it.rigId==0){
        if(dimensionModel.directRig.unit==DimensionMath::Unit::px)dimensionModel.directRig.unit=DimensionMath::Unit::mm;
        dimensionModel.setDirectScale(dimensionModel.directRig.unit,dimensionModel.directRig.decimals,pxLen/actualLength);
    }else if(auto* r=dimensionModel.findRig(it.rigId)){
        const double curVal=r->measure(it.p1,it.p2,it.axis,it.extAxis);
        if(curVal>1e-6){
            const double factor=actualLength/curVal;
            if(r->projection==DimensionMath::Projection::Cylinder){
                if(it.axis==2)r->refLength[2]=std::clamp(r->refLength[2]*factor,0.01,1000000.0);
                else{r->refLength[0]=std::clamp(r->refLength[0]*factor,0.01,1000000.0);r->refLength[1]=r->refLength[0];}
            }else if(r->projection==DimensionMath::Projection::OrthoAxes && r->uniformScale){
                for(int k=0;k<3;++k)r->refLength[k]=std::clamp(r->refLength[k]*factor,0.01,1000000.0);
            }else if(it.axis>=0 && it.axis<=2){
                r->refLength[it.axis]=std::clamp(r->refLength[it.axis]*factor,0.01,1000000.0);
            }
        }
    }
    it.customLabel.clear();
    dimensionCustomLabelId=-1;
    dimensionMarkChanged();
    return true;
}

inline std::string MenuToolsPanel::dimensionCurrentGroupKey()const{
    if(dimensionEditingGroupId<=0)return "new";
    if(!dimensionModel.groupUid.empty())return dimensionModel.groupUid;
    return "gid:"+std::to_string(dimensionEditingGroupId);
}

inline void MenuToolsPanel::dimensionMarkChanged(){
    dimensionDirty=true;
    dimensionAutoSaveDirty=true;
    dimensionAutoSaveChangedAt=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;
}

inline void MenuToolsPanel::dimensionFlushAutoSave(bool force){
    if(!standaloneDimension || revision.empty() || !dimensionAutoSaveDirty)return;
    const double now=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;
    if(!force && (dimensionCorner>=0 || dimensionDragKind>0 || dimensionPlaceStage>0 || (now-dimensionAutoSaveChangedAt)<0.35))return;
    const std::string gk=dimensionCurrentGroupKey();
    const Json src=dimensionModel.toJson();
    dimensionSavedDrafts[gk]=Json{{"source",src},{"tool_mode",dimensionToolMode},{"show_rig",dimensionShowRig},{"saved_at",""}};
    sendMenuTool("menu.tools.preferences",Json{{"dimension_draft",{
        {"op","save"},{"group_key",gk},{"source",src},
        {"tool_mode",dimensionToolMode},{"show_rig",dimensionShowRig}
    }}});
    dimensionAutoSaveDirty=false;
}

inline void MenuToolsPanel::dimensionDiscardDraft(){
    const std::string gk=dimensionCurrentGroupKey();
    const int keepGroupId=dimensionEditingGroupId;
    dimensionSavedDrafts.erase(gk);
    dimensionAutoSaveDirty=false;
    dimensionDraftRestored=false;
    dimensionAutoSaveStatus.clear();
    if(!revision.empty()){
        sendMenuTool("menu.tools.preferences",Json{{"dimension_draft",{{"op","clear"},{"group_key",gk}}}});
    }
    resetDimensionForDocument(dimensionDocSize.x,dimensionDocSize.y,dimensionDocRes);
    if(keepGroupId>0){
        for(const auto& g:dimensionExistingGroups){
            if(g.id==keepGroupId){
                if(dimensionModel.fromJson(g.source)){
                    dimensionModel.existingGroupNames=dimensionAllGroupNames;
                    if(!g.name.empty())dimensionModel.groupName=g.name;
                    dimensionEditingGroupId=g.id;
                    dimensionToolMode=(!dimensionModel.hasRigs() || !dimensionModel.items.empty())?1:0;
                    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                    requireText(dimensionModel.groupName);
                }
                break;
            }
        }
    }
}

inline void MenuToolsPanel::dimensionDeleteRig(int rigId,bool keepItems){
    if(rigId<=0)return;
    const auto* rPtr=dimensionModel.findRig(rigId);
    if(!rPtr)return;
    dimensionCheckpoint();
    if(keepItems){
        const auto rigCopy=*rPtr;
        for(auto& it:dimensionModel.items){
            if(it.rigId==rigId){
                const auto g=DimensionMath::computeGeometry(rigCopy,it,dimensionModel.style);
                if(it.customLabel.empty())it.customLabel=g.displayText;
                it.rigId=0;
                it.axis=3;
                it.extAxis=3;
                it.customExt=true;
                it.customExtDir=g.extDirUsed;
            }
        }
        auto& rs=dimensionModel.rigs;
        rs.erase(std::remove_if(rs.begin(),rs.end(),[&](const DimensionMath::Rig& r){return r.id==rigId;}),rs.end());
        if(rs.empty())dimensionModel.activeRigId=0;
        else if(dimensionModel.activeRigId==rigId)dimensionModel.activeRigId=rs.front().id;
    }else{
        dimensionModel.removeRig(rigId);
    }
    if(!dimensionModel.hasRigs())dimensionToolMode=1;
    if(dimensionSelected>=int(dimensionModel.items.size()))dimensionSelected=int(dimensionModel.items.size())-1;
    dimensionCustomLabelId=-1;
    dimensionDragKind=0;dimensionDragPending=false;
    dimensionPlaceStage=0;
    dimensionModel.refreshAutoGroupName();
    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
    requireText(dimensionModel.groupName);
}

inline bool MenuToolsPanel::dimensionNumber(const char* id,double& value,float width,float step,double low,double high,const char* format,float scale,int editDecimals){
    return MenuControls::clickNumber(id,value,width,step,low,high,format,scale,editDecimals,
        dimensionEditNumberId,dimensionEditNumberFocus,dimensionEditNumberBuf,sizeof(dimensionEditNumberBuf));
}

// Immediate-mode controls report changes after mutation. Save the previous model
// once per active gesture, including keyboard edits and continuous number drags.
inline void MenuToolsPanel::dimensionPanelChanged(){
    const ImGuiID activeId=ImGui::GetActiveID();
    if(dimensionLastFrame && (!activeId || dimensionEditGesture!=activeId)){
        dimensionUndo.push_back(std::move(*dimensionLastFrame));
        if(dimensionUndo.size()>64)dimensionUndo.erase(dimensionUndo.begin());
        dimensionRedo.clear();
    }
    dimensionLastFrame.reset();dimensionEditGesture=activeId;
    dimensionMarkChanged();
}

inline void MenuToolsPanel::dimensionCheckpoint(){
    dimensionLastFrame.reset();dimensionEditGesture=0;
    dimensionUndo.push_back(dimensionModel);
    if(dimensionUndo.size()>64)dimensionUndo.erase(dimensionUndo.begin());
    dimensionRedo.clear();
    dimensionMarkChanged();
}

inline void MenuToolsPanel::dimensionUndoRedo(bool redo){
    dimensionEllipse={};
    auto& src=redo?dimensionRedo:dimensionUndo;
    auto& dst=redo?dimensionUndo:dimensionRedo;
    if(src.empty())return;
    dimensionLastFrame.reset();dimensionEditGesture=0;
    dimensionTextClickPending=false;dimensionCorner=-1;dimensionCornerChanged=false;
    dst.push_back(dimensionModel);
    dimensionModel=std::move(src.back());
    src.pop_back();
    dimensionPlaceStage=0;
    dimensionDragKind=0;dimensionDragPending=false;
    if(!dimensionModel.hasRigs())dimensionToolMode=1;
    if(dimensionSelected>=int(dimensionModel.items.size()))dimensionSelected=int(dimensionModel.items.size())-1;
    dimensionCustomLabelId=-1;
    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
    requireText(dimensionModel.groupName);
    dimensionMarkChanged();
}

inline void MenuToolsPanel::dimensionLoadSavedRigs(const Json& list){
    dimensionSavedRigs.clear();
    if(!list.is_array())return;
    for(const auto& row:list){
        if(!row.is_object())continue;
        DimensionSavedRig sr;
        sr.id=row.value("id",std::string());
        sr.name=row.value("name",std::string());
        if(sr.id.empty() || sr.name.empty() || !row.contains("rig") || !row["rig"].is_object())continue;
        sr.rig=row["rig"];
        requireText(sr.name);
        dimensionSavedRigs.push_back(std::move(sr));
    }
}

inline void MenuToolsPanel::dimensionSwitchTargetGroup(int groupId){
    dimensionEllipse={};
    if(groupId==dimensionEditingGroupId && (groupId==0 || !dimensionModel.items.empty()))return;
    dimensionFlushAutoSave(true);
    if(groupId<=0){
        resetDimensionForDocument(dimensionDocSize.x,dimensionDocSize.y,dimensionDocRes);
    }else{
        const DimensionExistingGroup* target=nullptr;
        for(const auto& g:dimensionExistingGroups){
            if(g.id==groupId){target=&g;break;}
        }
        if(!target)return;
        resetDimensionForDocument(dimensionDocSize.x,dimensionDocSize.y,dimensionDocRes);
        if(dimensionModel.fromJson(target->source)){
            dimensionModel.existingGroupNames=dimensionAllGroupNames;
            if(!target->name.empty())dimensionModel.groupName=target->name;
            dimensionEditingGroupId=target->id;
            dimensionToolMode=(!dimensionModel.hasRigs() || !dimensionModel.items.empty())?1:0;
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            for(const auto& r:dimensionModel.rigs)requireText(r.name);
            for(const auto& it:dimensionModel.items)requireText(it.customLabel);
        }
    }
    const std::string gk=dimensionCurrentGroupKey();
    auto dit=dimensionSavedDrafts.find(gk);
    if(dit!=dimensionSavedDrafts.end() && dit->second.is_object() && dit->second.contains("source") && dit->second["source"].is_object()){
        const std::string keepName=dimensionEditingGroupId>0?dimensionModel.groupName:std::string();
        if(dimensionModel.fromJson(dit->second["source"])){
            dimensionModel.existingGroupNames=dimensionAllGroupNames;
            if(!keepName.empty() && dimensionModel.groupName.empty())dimensionModel.groupName=keepName;
            dimensionToolMode=dit->second.value("tool_mode",dimensionModel.hasRigs()?0:1);
            if(!dimensionModel.hasRigs())dimensionToolMode=1;
            dimensionShowRig=dit->second.value("show_rig",true);
            dimensionDraftRestored=true;
            const auto sat=dit->second.value("saved_at",std::string());
            dimensionAutoSaveStatus=sat.empty()?"已实时恢复草稿":"已恢复草稿 "+sat;
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            requireText(dimensionAutoSaveStatus);
            for(const auto& r:dimensionModel.rigs)requireText(r.name);
            for(const auto& it:dimensionModel.items)requireText(it.customLabel);
        }
    }
    if(canvasAvailable || canvasReference)requestCanvas();
}

inline void MenuToolsPanel::dimensionReceiveRead(const Json& result){
    revision=result.value("revision",std::string());
    const auto doc=result.value("document",Json::array({1000,800,72}));
    const double dw=doc.size()>=2?doc[0].get<double>():1000.0;
    const double dh=doc.size()>=2?doc[1].get<double>():800.0;
    const double dres=doc.size()>=3?doc[2].get<double>():72.0;
    dimensionAllGroupNames.clear();
    if(result.contains("existing_group_names") && result["existing_group_names"].is_array()){
        for(const auto& nm:result["existing_group_names"]){
            if(nm.is_string())dimensionAllGroupNames.push_back(nm.get<std::string>());
        }
    }
    dimensionExistingGroups.clear();
    if(result.contains("existing_groups") && result["existing_groups"].is_array()){
        for(const auto& g:result["existing_groups"]){
            if(!g.is_object())continue;
            DimensionExistingGroup eg;
            eg.id=g.value("id",0);
            eg.name=g.value("name",std::string());
            if(eg.id<=0 || !g.contains("source") || !g["source"].is_object())continue;
            if(eg.name.empty())eg.name="尺寸标注";
            eg.source=g["source"];
            requireText(eg.name);
            dimensionExistingGroups.push_back(std::move(eg));
        }
    }
    dimensionLoadSavedRigs(result.value("saved_rigs",Json::array()));
    dimensionSavedDrafts.clear();
    if(result.contains("saved_drafts") && result["saved_drafts"].is_object()){
        for(const auto& entry:result["saved_drafts"].items()){
            if(entry.value().is_object())dimensionSavedDrafts[entry.key()]=entry.value();
        }
    }
    dimensionPresetsPath=result.value("presets_path",std::string());
    dimensionPresetNotice.clear();
    dimensionPresetNameBuf[0]=0;

    resetDimensionForDocument(dw,dh,dres);
    dimensionEditingGroupId=result.value("existing_group_id",0);
    if(result.contains("source") && result["source"].is_object()){
        if(dimensionModel.fromJson(result["source"])){
            dimensionModel.existingGroupNames=dimensionAllGroupNames;
            if(result.contains("existing_group_name") && result["existing_group_name"].is_string()){
                const auto liveName=result["existing_group_name"].get<std::string>();
                if(!liveName.empty())dimensionModel.groupName=liveName;
            }
            dimensionToolMode=(!dimensionModel.hasRigs() || !dimensionModel.items.empty())?1:0;
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            for(const auto& r:dimensionModel.rigs)requireText(r.name);
            for(const auto& it:dimensionModel.items)requireText(it.customLabel);
        }else{
            dimensionEditingGroupId=0;
        }
    }else{
        dimensionEditingGroupId=0;
        dimensionModel.groupNameUserEdited=false;
        dimensionModel.refreshAutoGroupName();
        std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
        requireText(dimensionModel.groupName);
    }
    // Automatically restore real-time auto-saved part/rig modifications for this document + group
    const std::string gk=dimensionCurrentGroupKey();
    auto dit=dimensionSavedDrafts.find(gk);
    if(dit!=dimensionSavedDrafts.end() && dit->second.is_object() && dit->second.contains("source") && dit->second["source"].is_object()){
        if(dimensionModel.fromJson(dit->second["source"])){
            dimensionModel.existingGroupNames=dimensionAllGroupNames;
            dimensionToolMode=dit->second.value("tool_mode",dimensionModel.hasRigs()?0:1);
            if(!dimensionModel.hasRigs())dimensionToolMode=1;
            dimensionShowRig=dit->second.value("show_rig",true);
            dimensionDraftRestored=true;
            const auto sat=dit->second.value("saved_at",std::string());
            dimensionAutoSaveStatus=sat.empty()?"已实时恢复草稿":"已恢复草稿 "+sat;
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            requireText(dimensionAutoSaveStatus);
            for(const auto& r:dimensionModel.rigs)requireText(r.name);
            for(const auto& it:dimensionModel.items)requireText(it.customLabel);
        }
    }
    canvasAvailable=result.value("canvas_available",false);
    canvasReference=result.value("canvas_reference_available",false);
    if(result.contains("document_view"))loadDocumentView(result["document_view"]);
    canvasZoom=1.f;canvasPan={};
    canvasState=CanvasState::idle;
    canvasMessage.clear();
    if(canvasAvailable || canvasReference)requestCanvas();
}

inline void MenuToolsPanel::dimensionStartEllipse(int index){
    if(dimensionDragKind || dimensionCorner>=0 || (index<0 && !dimensionModel.canAdd()))return;
    if(index>=int(dimensionModel.items.size()))return;
    dimensionEllipse={};
    dimensionEllipse.active=true;
    dimensionEllipse.index=index;
    auto& g=dimensionEllipse.guide;
    if(index>=0)g=DimensionMath::EllipseGuide::fromItem(dimensionModel.items[index]);
    else{
        const double fit=std::max(.01f,lastBaseFit*canvasZoom);
        const DimensionMath::Vec2 center{dimensionDocSize.x*.5-canvasPan.x/fit,dimensionDocSize.y*.5-canvasPan.y/fit};
        if(!dimensionModel.perspective.inverse(center,g.center))g.center=center;
        const double r=std::max(2.,std::min(135./fit,.22*std::min(dimensionDocSize.x,dimensionDocSize.y)));
        g.radius={r,0};g.depth=r*.65;
    }
    dimensionToolMode=1;dimensionPlaceStage=0;dimensionPerspectiveMode=false;
    dimensionTextClickPending=false;dimensionContextOpen=false;
}

inline void MenuToolsPanel::dimensionPlaceEllipse(int kind){
    const auto& e=dimensionEllipse;
    if(!e.active || e.drag>=0 || (kind!=1 && kind!=2) || e.guide.radius.length()<1. || e.guide.depth<1.)return;
    if(e.index>=int(dimensionModel.items.size()) || (e.index<0 && !dimensionModel.canAdd()))return;
    dimensionCheckpoint();
    if(e.index<0){
        dimensionSelected=int(dimensionModel.items.size());
        auto& item=dimensionModel.items.emplace_back();
        item.id=dimensionModel.nextId++;
        item.offset=0.;
    }else dimensionSelected=e.index;
    e.guide.measure(dimensionModel.items[dimensionSelected],kind);
    dimensionCustomLabelId=-1;
    dimensionEllipse={};
}

inline void MenuToolsPanel::drawDimensionCanvas(float scale,ImU32 pasteboard,bool available){
    const auto& io=ImGui::GetIO();
    const auto p=ImGui::GetCursorScreenPos();
    const auto viewportSize=ImGui::GetContentRegionAvail();
    const ImVec2 end{p.x+viewportSize.x,p.y+viewportSize.y};
    if(viewportSize.x<8 || viewportSize.y<8)return;
    ImGui::InvisibleButton("##dimension-canvas",viewportSize,
        ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle|ImGuiButtonFlags_MouseButtonRight);
    const bool canvasOver=ImGui::IsItemHovered() || ImGui::IsMouseHoveringRect(p,end);
    const ImVec2 document{std::max(1.f,dimensionDocSize.x),std::max(1.f,dimensionDocSize.y)};
    const float margin=28.f*scale;
    const float baseFit=std::min((viewportSize.x-2*margin)/document.x,(viewportSize.y-2*margin)/document.y);
    lastBaseFit=std::max(0.01f,baseFit);
    const float minZoom=minCanvasZoom(lastBaseFit),maxZoom=maxCanvasZoom(lastBaseFit);
    const ImVec2 viewportCenter{p.x+viewportSize.x*.5f,p.y+viewportSize.y*.5f};

    // A press can start on the opening menu, or be interrupted by Photoshop
    // taking focus during the first background read. Never reuse that gesture
    // or convert ImGui's missing-pointer sentinel into document coordinates.
    const bool validPointer=ImGui::IsMousePosValid(&io.MousePos);
    const bool popup=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    const bool typing=io.WantTextInput || composingText();
    if(!available || !validPointer || popup || typing){
        if(canvasPanning || dimensionZoomScrub)cancelDimensionNavigation();
        if(!available || !validPointer)dimensionWaitRelease=true;
    }else if(dimensionWaitRelease && !ImGui::IsAnyMouseDown())dimensionWaitRelease=false;
    const bool pointerReady=available && validPointer && !popup && !dimensionWaitRelease;
    const bool navigate=pointerReady && !typing && !dimensionDragKind && dimensionCorner<0 && dimensionEllipse.drag<0;
    const bool spacePan=navigate && ImGui::IsKeyDown(ImGuiKey_Space);
    const bool zZoom=navigate && !spacePan && ImGui::IsKeyDown(ImGuiKey_Z) && !io.KeyCtrl;
    const auto zoomAt=[&](ImVec2 anchor,float next,float start,ImVec2 initialPan){
        const float ratio=next/start;
        canvasPan={anchor.x-viewportCenter.x+(viewportCenter.x+initialPan.x-anchor.x)*ratio,
                   anchor.y-viewportCenter.y+(viewportCenter.y+initialPan.y-anchor.y)*ratio};
        canvasZoom=next;applySourceCanvasZoom=false;
    };
    if(navigate && canvasOver && !canvasPanning && !dimensionZoomScrub){
        if(io.MouseWheel!=0)
            zoomAt(io.MousePos,std::clamp(canvasZoom*std::pow(1.18f,io.MouseWheel),minZoom,maxZoom),canvasZoom,canvasPan);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || (spacePan && ImGui::IsMouseClicked(0))){
            dimensionPanButton=ImGui::IsMouseClicked(ImGuiMouseButton_Middle)?ImGuiMouseButton_Middle:ImGuiMouseButton_Left;
            canvasPanning=true;panGestureStart=io.MousePos;panBefore=canvasPan;
        }else if(zZoom && ImGui::IsMouseClicked(0)){
            dimensionZoomScrub=true;panBefore=canvasPan;
            dimensionZoomScrubStart=canvasZoom;dimensionZoomScrubPos=io.MousePos;
        }
    }
    const bool navigationGesture=canvasPanning || dimensionZoomScrub;
    if(canvasPanning){
        if(ImGui::IsMouseDown(dimensionPanButton) || ImGui::IsMouseReleased(dimensionPanButton))
            canvasPan={panBefore.x+io.MousePos.x-panGestureStart.x,panBefore.y+io.MousePos.y-panGestureStart.y};
        if(!ImGui::IsMouseDown(dimensionPanButton)){canvasPanning=false;dimensionPanButton=-1;}
        navigationPointer=CanvasPointer::grabbing;canvasCursor=ImGuiMouseCursor_Hand;
    }else if(canvasOver && spacePan){
        navigationPointer=CanvasPointer::hand;canvasCursor=ImGuiMouseCursor_Hand;
    }
    if(dimensionZoomScrub){
        const float dx=io.MousePos.x-dimensionZoomScrubPos.x;
        const bool released=ImGui::IsMouseReleased(0);
        const bool scrub=std::abs(dx)>4.f*scale;
        if((scrub && (ImGui::IsMouseDown(0) || released)) || released){
            const float factor=scrub?std::pow(1.008f,dx/std::max(0.5f,scale)):(io.KeyAlt?1.f/1.25f:1.25f);
            zoomAt(dimensionZoomScrubPos,std::clamp(dimensionZoomScrubStart*factor,minZoom,maxZoom),dimensionZoomScrubStart,panBefore);
        }
        if(!ImGui::IsMouseDown(0))dimensionZoomScrub=false;
    }
    if((zZoom && canvasOver) || dimensionZoomScrub){navigationPointer=CanvasPointer::zoom;canvasCursor=ImGuiMouseCursor_ResizeAll;}

    const float fit=lastBaseFit*canvasZoom;
    const ImVec2 top{viewportCenter.x-document.x*fit*.5f+canvasPan.x,viewportCenter.y-document.y*fit*.5f+canvasPan.y};
    const ImVec2 docEnd{top.x+document.x*fit,top.y+document.y*fit};

    auto rawScreen=[&](DimensionMath::Vec2 d)->ImVec2{return {top.x+float(d.x)*fit,top.y+float(d.y)*fit};};
    auto& perspective=dimensionModel.perspective;
    auto toScreen=[&](DimensionMath::Vec2 d){return rawScreen(perspective.map(d));};
    const DimensionMath::Vec2 rawMouse{double(io.MousePos.x-top.x)/fit,double(io.MousePos.y-top.y)/fit};
    DimensionMath::Vec2 mouseDoc{};
    const bool mapped=perspective.inverse(rawMouse,mouseDoc);
    const bool canInteract=pointerReady && !navigationGesture && !spacePan && !zZoom;
    if(dimensionModel.items.empty())dimensionPerspectiveMode=false;
    // A direct manipulation handle, separate from the pan tool and rig controls.
    const auto block=dimensionDragKind==9?dimensionMovingBlock:
        dimensionModel.moveBlock(dimensionSelected,dimensionToolMode==0);
    const bool hasMoveRig=block.rigId>0 && dimensionModel.findRig(block.rigId);
    const bool showMove=(hasMoveRig || (block.rigId==0 && block.itemIndex>=0)) &&
        !dimensionPerspectiveMode && !dimensionEllipse.active && !dimensionPlaceStage &&
        (dimensionDragKind==0 || dimensionDragKind==9) && viewportSize.x>64*scale && viewportSize.y>64*scale;
    const float side=15.f*scale;
    const auto moveCenter=[&](){
        ImVec2 first{FLT_MAX,FLT_MAX};
        const auto include=[&](DimensionMath::Vec2 v){
            const auto q=toScreen(v);
            first.x=std::min(first.x,q.x);first.y=std::min(first.y,q.y);
        };
        for(int i=0;i<int(dimensionModel.items.size());++i){
            const auto& it=dimensionModel.items[i];
            if(block.contains(it,i)){include(it.p1);include(it.p2);}
        }
        if(const auto* moveRig=hasMoveRig?dimensionModel.findRig(block.rigId):nullptr;
           moveRig && (dimensionShowRig || first.x==FLT_MAX)){
            include(moveRig->origin);
            for(const auto v:moveRig->axisEnd)include(v);
            for(const auto v:moveRig->corner)include(v);
        }
        const float margin=side+6*scale;
        return ImVec2{std::clamp(first.x-26*scale,p.x+margin,end.x-margin),
                      std::clamp(first.y-26*scale,p.y+margin,end.y-margin)};
    };
    const ImVec2 grip=showMove?moveCenter():ImVec2{};
    const bool overMove=showMove && canInteract && canvasOver && !spacePan && !typing &&
        std::abs(io.MousePos.x-grip.x)<=side && std::abs(io.MousePos.y-grip.y)<=side;
    const bool groupMode=overMove || dimensionDragKind==9;
    const bool interactive=canInteract && mapped && !dimensionPerspectiveMode && !dimensionEllipse.active && !groupMode;
    const bool over=canvasOver && !dimensionPerspectiveMode && mapped && !dimensionEllipse.active && !groupMode;
    auto resizePointer=[](ImVec2 a,ImVec2 b){
        const auto dx=b.x-a.x,dy=b.y-a.y;
        if(std::abs(dy)<=.4142f*std::abs(dx))return ImGuiMouseCursor_ResizeEW;
        if(std::abs(dx)<=.4142f*std::abs(dy))return ImGuiMouseCursor_ResizeNS;
        return dx*dy>0?ImGuiMouseCursor_ResizeNWSE:ImGuiMouseCursor_ResizeNESW;
    };
    if(groupMode){
        const bool ready=canInteract && mapped && !spacePan && !typing;
        if(ready && canvasOver && ImGui::IsMouseClicked(0) && !dimensionDragKind){
            dimensionDragKind=9;dimensionDragPending=true;
            dimensionMovingBlock=block;
            dimensionDragOriginDoc=rawMouse;dimensionGroupDelta={};
            dimensionDragPivotDoc=mouseDoc;
        }
        if(ready && (canvasOver || dimensionDragKind==9))canvasCursor=ImGuiMouseCursor_ResizeAll;
        if(dimensionDragKind==9){
            if(ready && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0))){
                auto delta=rawMouse-dimensionDragOriginDoc;
                if(io.KeyShift){
                    if(std::abs(delta.x)>=std::abs(delta.y))delta.y=0;else delta.x=0;
                }
                DimensionMath::Vec2 cursor{};
                if((!dimensionDragPending || delta.length()*fit>=2.*scale) &&
                   perspective.inverse(dimensionDragOriginDoc+delta,cursor)){
                    const auto shift=cursor-dimensionDragPivotDoc;
                    const auto step=shift-dimensionGroupDelta;
                    if(dimensionDragPending && !dimensionLastFrame)dimensionLastFrame=dimensionModel;
                    if(step.lengthSq()>0. && dimensionModel.translateBlock(block,step)){
                        dimensionDragPending=false;dimensionGroupDelta=shift;
                    }
                }
            }
            if(!ready || !ImGui::IsMouseDown(0))
                finishDimensionMove(ready && ImGui::IsMouseReleased(0));
        }
    }
    DimensionMath::GroupPerspective frame;
    int cornerHot=-1;
    bool rejectedCorner=false;
    if(dimensionPerspectiveMode){
        frame=dimensionCorner>=0?dimensionCornerFrame:dimensionModel.perspectiveFrame();
        if(canvasOver && canInteract){
            for(int i=0;i<4;++i){
                const auto v=rawScreen(frame.corners[i]);
                if(std::hypot(io.MousePos.x-v.x,io.MousePos.y-v.y)<11.f*scale)cornerHot=i;
            }
            if(cornerHot>=0 && ImGui::IsMouseClicked(0)){
                dimensionCorner=cornerHot;dimensionCornerFrame=frame;dimensionCornerChanged=false;
                dimensionDragOriginDoc=rawMouse;
            }
        }
        if(dimensionCorner>=0){
            if(canInteract && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0))){
                const auto delta=rawMouse-dimensionDragOriginDoc;
                auto next=dimensionCornerFrame;
                next.corners[dimensionCorner]=next.corners[dimensionCorner]+delta;
                if(next.solve() && dimensionModel.acceptsPerspective(next)){
                    if(dimensionCornerChanged || delta.length()*fit>=1){
                        if(!dimensionCornerChanged)dimensionCheckpoint();
                        dimensionCornerChanged=true;perspective=next;frame=next;
                    }
                }else{rejectedCorner=true;frame=dimensionCornerChanged?perspective:dimensionCornerFrame;}
            }
            if(!canInteract || !ImGui::IsMouseDown(0)){
                if(dimensionCornerChanged)dimensionMarkChanged();
                dimensionCorner=-1;dimensionCornerChanged=false;
            }
        }
    }else dimensionCorner=-1;
    const auto glyphFrame=ImGui::GetFrameCount();
    for(auto it=dimensionGlyphs.begin();it!=dimensionGlyphs.end();){
        // Publish finished advances only between frames so hit testing and drawing agree.
        const auto& widths=dimensionModel.style.textWidths;
        if(it->second.frame+1<glyphFrame){
            if(widths)widths->erase(it->first);
            it=dimensionGlyphs.erase(it);
        }else{
            if(widths && it->second.image && it->second.widthEm>0)
                widths->try_emplace(it->first,it->second.widthEm);
            ++it;
        }
    }
    if(fontSampleScope)fontSampleWork().nextFrame(fontSampleScope,glyphFrame);
    const float fontPx=std::clamp(float(dimensionModel.style.fontSize)*fit,9.f*scale,96.f*scale);
    auto* bodyFont=menuFont(MenuTextRole::Body);
    // Reuse the font picker workers. A label and its hit test use the same
    // texture for the entire frame, even if a new font finishes mid-draw.
    const auto labelGlyph=[&](const std::string& text)->DimensionGlyph*{
        const auto& face=dimensionModel.style.fontPS;
        if(face.empty())return nullptr;
        const auto key=face+"\n"+text;
        auto& glyph=dimensionGlyphs[key];
        if(!glyph.image && glyph.frame!=glyphFrame && glyph.widthEm>=0){
            if(!fontSampleScope)fontSampleScope=fontSampleWork().begin(GetWindow(window,GW_OWNER),window);
            auto result=fontSampleWork().request(fontSampleScope,glyphFrame,key,wideText,wideText(text),1024,64,32.f,face);
            if(result){
                if(result->status==FontSampleRaster::Result::pixels &&
                   loadPixels(1024,64,result->pixels.data(),glyph.image.GetAddressOf()))glyph.widthEm=result->measuredWidth/32.f;
                else glyph.widthEm=-1;
            }
        }
        glyph.frame=glyphFrame;
        return glyph.image?&glyph:nullptr;
    };
    auto labelSize=[&](const std::string& text){
        if(auto* glyph=labelGlyph(text))return ImVec2{glyph->widthEm*fontPx,fontPx};
        return bodyFont->CalcTextSizeA(fontPx,FLT_MAX,0.f,text.c_str());
    };
    auto editRect=[&](const DimensionMath::ComputedDimension& g){
        const auto pos=toScreen(g.textPos),sz=labelSize(g.displayText);
        const auto m=perspective.textMatrix(g);
        const float radius=10.f*scale;
        const float offset=float((std::abs(m[0])*sz.x+std::abs(m[2])*sz.y)*.5)+radius+7.f*scale;
        const float x=pos.x+offset+radius>end.x?pos.x-offset:pos.x+offset;
        const float y=std::clamp(pos.y,p.y+radius,std::max(p.y+radius,end.y-radius));
        return ImRect({x-radius,y-radius},{x+radius,y+radius});
    };
    auto labelContains=[&](const DimensionMath::ComputedDimension& g){
        const auto m=perspective.textMatrix(g);
        const auto tp=toScreen(g.textPos),sz=labelSize(g.displayText);
        const double dx=io.MousePos.x-tp.x,dy=io.MousePos.y-tp.y,det=m[0]*m[3]-m[1]*m[2];
        return std::abs(det)>.001 && std::abs((dx*m[3]-dy*m[2])/det)<=sz.x*.5+5*scale &&
            std::abs((dy*m[0]-dx*m[1])/det)<=sz.y*.5+4*scale;
    };
    auto rgba=[](int r,int g,int b,float a=1.f){return ImGui::ColorConvertFloat4ToU32({r/255.f,g/255.f,b/255.f,a});};

    auto& draw=*ImGui::GetWindowDrawList();
    draw.PushClipRect(p,end,true);
    draw.AddRectFilled(p,end,pasteboard);
    const CanvasViewTransform upright({},0);
    drawCanvasBackground(draw,upright.quad(top,docEnd),backgroundMode,thumbnail!=nullptr);
    draw.AddRect(top,docEnd,ImGui::GetColorU32(ImGuiCol_Border),0,0,menuControlBorder*scale);
    if(canInteract && !dimensionDragKind){
        auto target=[&](ImVec2 at)->RECT{
            if(at.x<p.x+5 || at.y<p.y+5 || at.x>end.x-5 || at.y>end.y-5)return {};
            return {LONG(at.x)-4,LONG(at.y)-4,LONG(at.x)+4,LONG(at.y)+4};
        };
        if(!dimensionModel.items.empty()){
            dimensionQA[12]=target(toScreen(dimensionModel.items.front().p1));
            dimensionQA[13]=target(toScreen(dimensionModel.items.back().p1));
            if(dimensionSelected>=0 && dimensionSelected<int(dimensionModel.items.size())){
                const auto& selected=dimensionModel.items[dimensionSelected];
                dimensionQA[17]=target(toScreen(selected.p1));
                dimensionQA[18]=target(toScreen(selected.p2));
            }
            if(dimensionModel.hasRigs()){
                dimensionQA[22]=target(toScreen(dimensionModel.activeRig().origin));
                const auto& items=dimensionModel.items;
                if(items.size()>=3 && items[items.size()-3].rigId==dimensionModel.activeRigId)
                    dimensionQA[23]=target(toScreen(items[items.size()-3].p2));
            }
        }
        dimensionQA[14]=target({viewportCenter.x+canvasPan.x,viewportCenter.y+canvasPan.y});
    }

    const float hitR=9.f*scale;
    const bool hasRigs=dimensionModel.hasRigs();
    if(!hasRigs)dimensionToolMode=1;

    // Keyboard shortcuts when canvas is active & not typing (Ctrl+0/+/- handled by ToolsPanelHost)
    if(interactive && !typing){
        if(!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F,false)){canvasZoom=1.f;canvasPan={};}
        if(hasRigs && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_1,false)){dimensionToolMode=0;dimensionPlaceStage=0;}
        if(!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_2,false)){dimensionToolMode=1;}
        if(hasRigs && !io.KeyCtrl && dimensionToolMode==1){
            if(ImGui::IsKeyPressed(ImGuiKey_A,false))dimensionAxisLock=0;
            if(ImGui::IsKeyPressed(ImGuiKey_X,false))dimensionAxisLock=1;
            if(ImGui::IsKeyPressed(ImGuiKey_Y,false))dimensionAxisLock=2;
            if(ImGui::IsKeyPressed(ImGuiKey_Z,false))dimensionAxisLock=3;
            if(ImGui::IsKeyPressed(ImGuiKey_D,false))dimensionAxisLock=4;
        }
        const bool delPressed=ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false);
        if(delPressed){
            if(dimensionToolMode==0 && hasRigs){
                dimensionDeleteRig(dimensionModel.activeRig().id,false);
            }else if(dimensionSelected>=0 && dimensionSelected<int(dimensionModel.items.size())){
                dimensionCheckpoint();
                dimensionModel.items.erase(dimensionModel.items.begin()+dimensionSelected);
                if(dimensionSelected>=int(dimensionModel.items.size()))dimensionSelected=int(dimensionModel.items.size())-1;
                dimensionCustomLabelId=-1;
            }else if(hasRigs){
                dimensionDeleteRig(dimensionModel.activeRig().id,false);
            }
        }
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && over){
            if(dimensionPlaceStage>0)dimensionPlaceStage=0;
            else if(dimensionDragKind>0){dimensionDragKind=0;dimensionDragPending=false;}
        }
    }

    auto rigHandleCountOf=[](const DimensionMath::Rig& r)->int{
        if(r.projection==DimensionMath::Projection::PerspectiveBox)return 7;
        if(r.projection==DimensionMath::Projection::Cylinder)return 5;
        return 4;
    };
    auto rigHandlePosOf=[](const DimensionMath::Rig& r,int idx)->DimensionMath::Vec2{
        if(idx==0)return r.origin;
        if(idx<=3)return r.axisEnd[idx-1];
        return r.corner[idx-4];
    };

    // Collect snappable vertices across ALL visible rigs + existing dimension anchors
    std::vector<DimensionMath::Vec2> snapPts;
    snapPts.reserve(2*dimensionModel.items.size()+10*dimensionModel.rigs.size());
    if(dimensionShowRig){
        for(const auto& r:dimensionModel.rigs){
            if(!r.visible)continue;
            if(r.projection==DimensionMath::Projection::Cylinder){
                for(double t:{0.0,0.5,1.0}){
                    const auto lr=r.cylLeftRight(t);
                    snapPts.push_back(r.cylCenter(t));
                    snapPts.push_back(lr[0]);
                    snapPts.push_back(lr[1]);
                }
                snapPts.push_back(r.axisEnd[1]);
            }else{
                snapPts.push_back(r.origin);
                for(int k=0;k<3;++k)snapPts.push_back(r.axisEnd[k]);
                for(int k=0;k<3;++k)snapPts.push_back(r.corner[k]);
                snapPts.push_back(r.farCornerXYZ());
            }
        }
    }
    for(int i=0;i<int(dimensionModel.items.size());++i){
        const auto& it=dimensionModel.items[i];
        // A moving endpoint must not chase its own previous frame.
        if(i!=dimensionDragIndex || dimensionDragKind!=2)snapPts.push_back(it.p1);
        if(i!=dimensionDragIndex || dimensionDragKind!=3)snapPts.push_back(it.p2);
    }
    auto snapDocPoint=[&](DimensionMath::Vec2 raw,bool& snapped)->DimensionMath::Vec2{
        snapped=false;
        if(io.KeyAlt)return raw;
        const ImVec2 rawS=toScreen(raw);
        double bestDist=11.0*scale;
        DimensionMath::Vec2 best=raw;
        for(const auto& cand:snapPts){
            const ImVec2 cs=toScreen(cand);
            const double dx=cs.x-rawS.x,dy=cs.y-rawS.y;
            if(dx*dx+dy*dy<bestDist*bestDist){bestDist=std::sqrt(dx*dx+dy*dy);best=cand;snapped=true;}
        }
        return best;
    };

    const bool hasRigsNow=dimensionModel.hasRigs();
    auto& rig=dimensionModel.activeRig();
    const bool activeRigVisible=hasRigsNow && dimensionShowRig && rig.visible;
    const int rigHandleCount=hasRigsNow?rigHandleCountOf(rig):0;

    // Compute active rig center move handle, corner uniform-scale handle, top-right delete handle, and clickable axis badge rects
    ImVec2 rigCenterS{},rigScaleS{},rigDeleteS{},rigMinS{},rigMaxS{};
    std::array<ImRect,3> activeBadgeRects{};
    std::array<bool,3> activeBadgeValid{false,false,false};
    if(activeRigVisible){
        DimensionMath::Vec2 bmn{},bmx{};
        rig.bounds(bmn,bmx);
        rigMinS=toScreen(bmn);rigMaxS=toScreen(bmx);
        rigCenterS=toScreen(rig.center());
        rigScaleS={rigMaxS.x+14.f*scale,rigMaxS.y+14.f*scale};
        rigDeleteS={rigMaxS.x+14.f*scale,rigMinS.y-14.f*scale};
        MenuTextStyle sec(MenuTextRole::Secondary);
        auto calcBadge=[&](ImVec2 mid,const std::string& text)->ImRect{
            const auto ts=ImGui::CalcTextSize(text.c_str());
            return ImRect({mid.x-ts.x*.5f-4.f*scale,mid.y-ts.y*.5f-2.f*scale},
                          {mid.x+ts.x*.5f+4.f*scale,mid.y+ts.y*.5f+2.f*scale});
        };
        if(rig.projection==DimensionMath::Projection::Cylinder){
            const auto botLR=rig.cylLeftRight(0.0),topLR=rig.cylLeftRight(1.0);
            const ImVec2 sB0=toScreen(botLR[0]),sB1=toScreen(botLR[1]),sT1=toScreen(topLR[1]),sC0=toScreen(rig.origin);
            activeBadgeRects[0]=calcBadge({(sB0.x+sB1.x)*.5f,sC0.y+float(rig.cylBottomRadiusPx()*rig.cylFlatness())*fit+10.f*scale},
                rig.formatLength(rig.refLength[0],int(DimensionMath::MeasureKind::Diameter)));
            activeBadgeValid[0]=true;
            activeBadgeRects[2]=calcBadge({(sB1.x+sT1.x)*.5f+26.f*scale,(sB1.y+sT1.y)*.5f},
                "H "+rig.formatLength(rig.refLength[2]));
            activeBadgeValid[2]=true;
        }else{
            const ImVec2 sO=toScreen(rig.origin);
            const ImVec2 ends[3]={toScreen(rig.axisEnd[0]),toScreen(rig.axisEnd[1]),toScreen(rig.axisEnd[2])};
            const char* tags[3]={"X","Y","Z"};
            for(int k=0;k<3;++k){
                const ImVec2 mid{(sO.x+ends[k].x)*.5f,(sO.y+ends[k].y)*.5f};
                activeBadgeRects[k]=calcBadge(mid,std::string(tags[k])+" "+rig.formatLength(rig.effectiveRefLength(k)));
                activeBadgeValid[k]=true;
            }
        }
    }

    // Hit testing priority:
    // 1) Active rig vertex handles  2) Active rig top-right delete handle  3) Active rig clickable numeric badges
    // 4) Active rig scale handle  5) Active rig center move pill / interior body  6) Inactive rig handles/body
    // 7) Dimension handles & double-clickable dimension text labels
    int hoveredRig=-1;
    bool hoveredRigDelete=false;
    int hoveredRigBadge=-1;
    bool hoveredRigScale=false;
    bool hoveredRigMove=false;
    int hoveredOtherRigId=0;
    if(over && activeRigVisible && dimensionDragKind==0 && dimensionPlaceStage==0){
        if(dimensionToolMode==0){
            double best=hitR+2.f*scale;
            for(int i=0;i<rigHandleCount;++i){
                const ImVec2 hs=toScreen(rigHandlePosOf(rig,i));
                const double d=std::hypot(hs.x-io.MousePos.x,hs.y-io.MousePos.y);
                if(d<best){best=d;hoveredRig=i;}
            }
        }
        if(hoveredRig<0 && dimensionToolMode==0 && std::hypot(rigDeleteS.x-io.MousePos.x,rigDeleteS.y-io.MousePos.y)<=hitR+3.f*scale){
            hoveredRigDelete=true;
        }
        if(hoveredRig<0 && !hoveredRigDelete){
            for(int k=0;k<3;++k){
                if(activeBadgeValid[k] && activeBadgeRects[k].Contains(io.MousePos)){hoveredRigBadge=k;break;}
            }
        }
        if(hoveredRig<0 && !hoveredRigDelete && hoveredRigBadge<0 && std::hypot(rigScaleS.x-io.MousePos.x,rigScaleS.y-io.MousePos.y)<=hitR+3.f*scale){
            hoveredRigScale=true;
        }
        if(hoveredRig<0 && !hoveredRigDelete && hoveredRigBadge<0 && !hoveredRigScale){
            const bool onCenterPill=(std::hypot(rigCenterS.x-io.MousePos.x,rigCenterS.y-io.MousePos.y)<=hitR+3.f*scale);
            if(onCenterPill || (dimensionToolMode==0 && rig.hitBody(mouseDoc))){
                hoveredRigMove=true;
            }
        }
    }
    if(over && hasRigsNow && dimensionShowRig && dimensionToolMode==0 && dimensionDragKind==0 &&
       hoveredRig<0 && !hoveredRigDelete && hoveredRigBadge<0 && !hoveredRigScale && !hoveredRigMove){
        double best=hitR+6.f*scale;
        for(const auto& r:dimensionModel.rigs){
            if(r.id==rig.id || !r.visible)continue;
            const int hc=rigHandleCountOf(r);
            for(int i=0;i<hc;++i){
                const ImVec2 hs=toScreen(rigHandlePosOf(r,i));
                const double d=std::hypot(hs.x-io.MousePos.x,hs.y-io.MousePos.y);
                if(d<best){best=d;hoveredOtherRigId=r.id;}
            }
            if(hoveredOtherRigId==0 && r.hitBody(mouseDoc))hoveredOtherRigId=r.id;
        }
    }

    // A hover pass usually visits every label. Keep its geometry until draw, never across edits.
    std::vector<DimensionMath::ComputedDimension> hitGeometry;
    int hoveredItem=-1,hoveredPart=0; // part: 1=p1, 2=p2, 3=mainline(offset/shift=move), 4=angleHandle, 5=textLabel
    if(over && dimensionDragKind==0 && dimensionPlaceStage==0 && hoveredRig<0 && !hoveredRigDelete && hoveredRigBadge<0 && !hoveredRigScale && hoveredOtherRigId==0){
        double best=hitR+2.f*scale;
        // Resolve visible controls before scanning labels or lines underneath.
        if(dimensionSelected>=0 && dimensionSelected<int(dimensionModel.items.size())){
            const auto& sit=dimensionModel.items[dimensionSelected];
            const auto& srig=dimensionModel.rigForItem(sit);
            const auto sg=DimensionMath::computeGeometry(srig,sit,dimensionModel.style);
            hoveredPart=DimensionMath::selectedHitPart(io.MousePos,toScreen(sit.p1),toScreen(sit.p2),
                toScreen(sg.angleHandlePos),scale,editRect(sg).Contains(io.MousePos),labelContains(sg));
            if(hoveredPart)hoveredItem=dimensionSelected;
        }
        if(!hoveredPart){
            hitGeometry.reserve(dimensionModel.items.size());
            for(int i=0;i<int(dimensionModel.items.size());++i){
                const auto& it=dimensionModel.items[i];
                const auto& itemRig=dimensionModel.rigForItem(it);
                const auto& g=hitGeometry.emplace_back(DimensionMath::computeGeometry(itemRig,it,dimensionModel.style));
                if(labelContains(g)){
                    hoveredItem=i;hoveredPart=5;best=0.0;break;
                }
                const ImVec2 s1=toScreen(it.p1),s2=toScreen(it.p2);
                const double d1=std::hypot(s1.x-io.MousePos.x,s1.y-io.MousePos.y);
                const double d2=std::hypot(s2.x-io.MousePos.x,s2.y-io.MousePos.y);
                if(d1<best){best=d1;hoveredItem=i;hoveredPart=1;}
                if(d2<best){best=d2;hoveredItem=i;hoveredPart=2;}
                auto hitLine=[&](DimensionMath::Vec2 a,DimensionMath::Vec2 b){
                    const ImVec2 q1=toScreen(a),q2=toScreen(b);
                    const float dx=q2.x-q1.x,dy=q2.y-q1.y,l2=dx*dx+dy*dy;
                    if(l2<=1.f)return;
                    const float t=std::clamp(((io.MousePos.x-q1.x)*dx+(io.MousePos.y-q1.y)*dy)/l2,0.f,1.f);
                    const double dm=std::hypot(io.MousePos.x-(q1.x+dx*t),io.MousePos.y-(q1.y+dy*t));
                    if(dm<best){best=dm;hoveredItem=i;hoveredPart=3;}
                };
                hitLine(g.q1,g.q2);
                for(size_t j=g.extraLineStart;j<g.arrowStart;++j)
                    hitLine(g.strokeSegments[j][0],g.strokeSegments[j][1]);
            }
        }
        // If user is directly hovering a dimension handle/text, let dimension take precedence over rig interior body
        if(hoveredItem>=0 && dimensionToolMode==1)hoveredRigMove=false;
    }

    // Right-click on canvas rig or dimension opens a clean context menu (delete / keep annotations / reset)
    if(interactive && over && dimensionPlaceStage==0 && dimensionDragKind==0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
        if(hoveredItem>=0){
            dimensionSelected=hoveredItem;
            dimensionContextKind=2;
            dimensionContextTarget=hoveredItem;
            dimensionContextPos=io.MousePos;
            dimensionContextOpen=true;
        }else if(hoveredOtherRigId>0){
            dimensionModel.activeRigId=hoveredOtherRigId;dimensionSelected=-1;
            dimensionContextKind=1;
            dimensionContextTarget=hoveredOtherRigId;
            dimensionContextPos=io.MousePos;
            dimensionContextOpen=true;
        }else if(activeRigVisible && (hoveredRig>=0 || hoveredRigMove || hoveredRigScale || hoveredRigDelete || hoveredRigBadge>=0 || rig.hitBody(mouseDoc))){
            dimensionContextKind=1;
            dimensionContextTarget=rig.id;
            dimensionContextPos=io.MousePos;
            dimensionContextOpen=true;
        }
    }

    if(interactive && over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
        if(hoveredRigDelete && hasRigsNow){
            dimensionDeleteRig(rig.id,false);
        }else if(hoveredRigBadge>=0 && hasRigsNow){
            // Direct click-to-input on rig X/Y/Z or Ø/H badge!
            dimensionInlineKind=1;
            dimensionInlineIndex=hoveredRigBadge;
            dimensionInlinePos={activeBadgeRects[hoveredRigBadge].Min.x,activeBadgeRects[hoveredRigBadge].Max.y+4.f*scale};
            char dfmt[16];std::snprintf(dfmt,sizeof(dfmt),"%%.%df",std::clamp(rig.decimals,0,4));
            std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),dfmt,rig.effectiveRefLength(hoveredRigBadge));
            dimensionInlineOpen=true;dimensionInlineFocus=true;
        }else if(hoveredRigScale && hasRigs){
            dimensionDragPending=true;
            dimensionDragKind=7;
            dimensionDragPivotDoc=rig.center();
            dimensionDragRigSnapshot=rig;
            dimensionDragItemsSnapshot=dimensionModel.items;
            dimensionDragStartDist=std::max(12.0,(mouseDoc-dimensionDragPivotDoc).length());
        }else if(hoveredItem>=0 && (hoveredPart==5 || hoveredPart==6)){
            const bool edit=hoveredPart==6 || (dimensionSelected==hoveredItem && ImGui::IsMouseDoubleClicked(0));
            dimensionSelected=hoveredItem;
            if(dimensionModel.items[hoveredItem].rigId>0 && dimensionModel.findRig(dimensionModel.items[hoveredItem].rigId))
                dimensionModel.activeRigId=dimensionModel.items[hoveredItem].rigId;
            dimensionTextClickPending=!edit;
            if(edit){
                const auto& it=dimensionModel.items[hoveredItem];
                const auto& ir=dimensionModel.rigForItem(it);
                const auto g=DimensionMath::computeGeometry(ir,it,dimensionModel.style);
                dimensionInlineKind=2;
                dimensionInlineIndex=hoveredItem;
                dimensionInlinePos=toScreen(g.textPos);
                if(!it.customLabel.empty())std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),"%s",it.customLabel.c_str());
                else std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),"%.*f",std::clamp(ir.decimals,0,2),g.measuredValue);
                dimensionInlineOpen=true;dimensionInlineFocus=true;
            }
            dimensionTextClickItem=hoveredItem;
            dimensionTextClickPos=io.MousePos;
            dimensionDragOriginDoc=mouseDoc;
            dimensionDragItemP1=dimensionModel.items[hoveredItem].p1;
            dimensionDragItemP2=dimensionModel.items[hoveredItem].p2;
        }else if(dimensionToolMode==0 && hasRigs){
            if(hoveredRig>=0){
                dimensionDragPending=true;
                dimensionDragKind=1;
                dimensionDragIndex=hoveredRig;
            }else if(hoveredRigMove){
                dimensionDragPending=true;
                dimensionDragKind=6;
                dimensionDragOriginDoc=mouseDoc;
                dimensionDragRigSnapshot=rig;
                dimensionDragItemsSnapshot=dimensionModel.items;
            }else if(hoveredOtherRigId>0){
                dimensionModel.activeRigId=hoveredOtherRigId;dimensionSelected=-1;
            }else if(hoveredItem>=0){
                dimensionSelected=hoveredItem;
                if(dimensionModel.items[hoveredItem].rigId>0 && dimensionModel.findRig(dimensionModel.items[hoveredItem].rigId))
                    dimensionModel.activeRigId=dimensionModel.items[hoveredItem].rigId;
                dimensionDragPending=true;
                if(hoveredPart==3 && io.KeyShift){
                    dimensionDragKind=8;
                    dimensionDragIndex=hoveredItem;
                    dimensionDragOriginDoc=mouseDoc;
                    dimensionDragItemP1=dimensionModel.items[hoveredItem].p1;
                    dimensionDragItemP2=dimensionModel.items[hoveredItem].p2;
                }else{
                    dimensionDragKind=1+hoveredPart; // 2=p1, 3=p2, 4=offset, 5=face angle
                    dimensionDragIndex=hoveredItem;
                }
            }
        }else{
            // Mode 1: Direct Dimensioning (0 rigs) or Fast Dimensioning bound to activeRig
            if(dimensionPlaceStage==0){
                if(hoveredRigMove && hasRigs){
                    dimensionDragPending=true;
                    dimensionDragKind=6;
                    dimensionDragOriginDoc=mouseDoc;
                    dimensionDragRigSnapshot=rig;
                    dimensionDragItemsSnapshot=dimensionModel.items;
                }else if(hoveredItem>=0 && hoveredPart>0){
                    dimensionSelected=hoveredItem;
                    if(dimensionModel.items[hoveredItem].rigId>0 && dimensionModel.findRig(dimensionModel.items[hoveredItem].rigId))
                        dimensionModel.activeRigId=dimensionModel.items[hoveredItem].rigId;
                    dimensionDragPending=true;
                    if(hoveredPart==3 && io.KeyShift){
                        dimensionDragKind=8;
                        dimensionDragIndex=hoveredItem;
                        dimensionDragOriginDoc=mouseDoc;
                        dimensionDragItemP1=dimensionModel.items[hoveredItem].p1;
                        dimensionDragItemP2=dimensionModel.items[hoveredItem].p2;
                    }else{
                        dimensionDragKind=1+hoveredPart;
                        dimensionDragIndex=hoveredItem;
                    }
                }else if(dimensionModel.canAdd()){
                    bool snapped=false;
                    dimensionDraftItem=DimensionMath::Item{};
                    dimensionDraftItem.id=dimensionModel.nextId;
                    dimensionDraftItem.rigId=hasRigs?rig.id:0;
                    dimensionDraftItem.p1=snapDocPoint(mouseDoc,snapped);
                    dimensionDraftItem.p2=dimensionDraftItem.p1;
                    dimensionDraftItem.axis=hasRigs?(dimensionAxisLock>0?dimensionAxisLock-1:0):3;
                    dimensionDraftItem.extAxis=hasRigs?rig.defaultExtAxis(dimensionDraftItem.axis):3;
                    dimensionDraftItem.measureKind=(hasRigs && rig.projection==DimensionMath::Projection::Cylinder && dimensionDraftItem.axis==0)
                        ?int(DimensionMath::MeasureKind::Diameter):0;
                    dimensionDraftItem.offset=44.0/std::max(0.25,double(fit));
                    dimensionPlaceStage=1;
                }
            }else if(dimensionPlaceStage==1){
                if((dimensionDraftItem.p2-dimensionDraftItem.p1).length()>3.0/std::max(0.25,double(fit))){
                    dimensionPlaceStage=2;
                }else{
                    dimensionPlaceStage=0;
                }
            }else if(!dimensionModel.canAdd()){
                dimensionPlaceStage=0;
            }else if(dimensionPlaceStage==2){
                dimensionCheckpoint();
                dimensionDraftItem.id=dimensionModel.nextId++;
                dimensionDraftItem.rigId=hasRigs?rig.id:0;
                dimensionModel.items.push_back(dimensionDraftItem);
                dimensionSelected=int(dimensionModel.items.size())-1;
                dimensionCustomLabelId=-1;
                dimensionPlaceStage=0;
                if(dimensionPromptOnPlace){
                    const auto& placed=dimensionModel.items[dimensionSelected];
                    const auto& prig=dimensionModel.rigForItem(placed);
                    const auto pg=DimensionMath::computeGeometry(prig,placed,dimensionModel.style);
                    dimensionInlineKind=2;
                    dimensionInlineIndex=dimensionSelected;
                    dimensionInlinePos=toScreen(pg.textPos);
                    char numBuf[32];
                    std::snprintf(numBuf,sizeof(numBuf),"%.*f",std::clamp(prig.decimals,0,2),pg.measuredValue);
                    std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),"%s",numBuf);
                    dimensionInlineOpen=true;dimensionInlineFocus=true;
                }
            }
        }
    }

    if(dimensionDragKind==5 && ImGui::IsMouseClicked(0) && dimensionDragIndex>=0 &&
       dimensionDragIndex<int(dimensionModel.items.size())){
        dimensionDragOriginDoc=mouseDoc;
        dimensionDragFaceStart=dimensionModel.items[dimensionDragIndex];
        const auto& item=dimensionDragFaceStart;
        const auto geom=DimensionMath::computeGeometry(dimensionModel.rigForItem(item),item,dimensionModel.style);
        dimensionDragPivotDoc=geom.extDirUsed*(geom.angleHandlePos-(item.p1+item.p2)*0.5).length();
    }

    // Selection alone never opens an editor or pushes history. Capture short
    // drags even when the final movement and mouse-up arrive in one frame.
    if(dimensionTextClickPending){
        if(!interactive || dimensionTextClickItem!=dimensionSelected || dimensionTextClickItem<0 ||
           dimensionTextClickItem>=int(dimensionModel.items.size()))dimensionTextClickPending=false;
        else if(std::hypot(io.MousePos.x-dimensionTextClickPos.x,io.MousePos.y-dimensionTextClickPos.y)>=2.f*scale){
            dimensionCheckpoint();dimensionDragKind=8;dimensionDragIndex=dimensionTextClickItem;
            dimensionTextClickPending=false;
        }else if(!ImGui::IsMouseDown(0))dimensionTextClickPending=false;
    }

    // A click only changes selection. Preserve redo until the gesture actually moves.
    if(dimensionDragKind>0 && dimensionDragKind!=9 && dimensionDragPending){
        const auto origin=io.MouseClickedPos[0];
        if(interactive && std::hypot(io.MousePos.x-origin.x,io.MousePos.y-origin.y)>=2.f*scale){
            dimensionCheckpoint();
            dimensionDragPending=false;
        }else if(!interactive || !ImGui::IsMouseDown(0)){
            dimensionDragKind=0;dimensionDragPending=false;
        }
    }
    // Active drag updates
    double activeScalePct=0.0;
    if(dimensionDragKind>0 && dimensionDragKind!=9 && !dimensionDragPending){
        if(interactive && dimensionDragKind==5 && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0)) &&
           dimensionDragIndex>=0 && dimensionDragIndex<int(dimensionModel.items.size())){
            auto& item=dimensionModel.items[dimensionDragIndex];
            const auto delta=mouseDoc-dimensionDragOriginDoc;
            item=dimensionDragFaceStart;
            if(delta.lengthSq()>1e-12)
                DimensionMath::dragFaceHandle(dimensionModel.rigForItem(item),item,dimensionDragPivotDoc,delta,io.KeyShift,io.KeyAlt);
        }
        if(!interactive || (!ImGui::IsMouseDown(0) && !ImGui::IsMouseReleased(0))){
            dimensionDragKind=0;
            dimensionMarkChanged();
        }else if(dimensionDragKind==1 && hasRigs){
            auto& dragRig=dimensionModel.activeRig();
            auto target=mouseDoc;
            if(dragRig.projection==DimensionMath::Projection::OrthoAxes && dimensionDragIndex>=1 && dimensionDragIndex<=3 && io.KeyShift){
                const auto d=target-dragRig.origin;
                const double len=d.length();
                if(len>1.0){
                    const double ang=std::round(std::atan2(d.y,d.x)/(3.14159265358979323846/12.0))*(3.14159265358979323846/12.0);
                    target=dragRig.origin+DimensionMath::Vec2{std::cos(ang)*len,std::sin(ang)*len};
                }
            }
            if(dimensionDragIndex==0)dragRig.moveOrigin(target);
            else if(dimensionDragIndex<=3)dragRig.moveAxisEnd(dimensionDragIndex-1,target);
            else dragRig.moveCorner(dimensionDragIndex-4,target);
        }else if(dimensionDragKind==6 && hasRigs){
            // Move entire active rig cleanly across canvas (+ bound items if Shift held)
            const auto delta=mouseDoc-dimensionDragOriginDoc;
            auto& dragRig=dimensionModel.activeRig();
            dragRig=dimensionDragRigSnapshot;
            dragRig.translate(delta);
            if(io.KeyShift && dimensionDragItemsSnapshot.size()==dimensionModel.items.size()){
                for(size_t i=0;i<dimensionModel.items.size();++i){
                    if(dimensionModel.items[i].rigId==dragRig.id){
                        dimensionModel.items[i].p1=dimensionDragItemsSnapshot[i].p1+delta;
                        dimensionModel.items[i].p2=dimensionDragItemsSnapshot[i].p2+delta;
                    }
                }
            }
        }else if(dimensionDragKind==7 && hasRigs){
            // Uniformly scale entire active rig around its center (+ bound items if Shift held)
            const double dist=std::max(10.0,(mouseDoc-dimensionDragPivotDoc).length());
            const double factor=std::clamp(dist/std::max(10.0,dimensionDragStartDist),0.15,8.0);
            activeScalePct=factor*100.0;
            auto& dragRig=dimensionModel.activeRig();
            dragRig=dimensionDragRigSnapshot;
            dragRig.scaleAround(dimensionDragPivotDoc,factor);
            if(io.KeyShift && dimensionDragItemsSnapshot.size()==dimensionModel.items.size()){
                for(size_t i=0;i<dimensionModel.items.size();++i){
                    if(dimensionModel.items[i].rigId==dragRig.id){
                        dimensionModel.items[i].p1=dimensionDragPivotDoc+(dimensionDragItemsSnapshot[i].p1-dimensionDragPivotDoc)*factor;
                        dimensionModel.items[i].p2=dimensionDragPivotDoc+(dimensionDragItemsSnapshot[i].p2-dimensionDragPivotDoc)*factor;
                        dimensionModel.items[i].offset=dimensionDragItemsSnapshot[i].offset*factor;
                    }
                }
            }
        }else if(dimensionDragKind==8 && dimensionDragIndex>=0 && dimensionDragIndex<int(dimensionModel.items.size())){
            // Move entire dimension (p1 + p2 together)
            const auto delta=mouseDoc-dimensionDragOriginDoc;
            auto& it=dimensionModel.items[dimensionDragIndex];
            it.p1=dimensionDragItemP1+delta;
            it.p2=dimensionDragItemP2+delta;
        }else if(dimensionDragIndex>=0 && dimensionDragIndex<int(dimensionModel.items.size())){
            auto& it=dimensionModel.items[dimensionDragIndex];
            const auto& itemRig=dimensionModel.rigForItem(it);
            if(dimensionDragKind==2){
                bool snapped=false;
                auto p=snapDocPoint(mouseDoc,snapped);
                it.p1=(it.rigId!=0 && it.axis<3 && !io.KeyAlt)?itemRig.constrainToAxis(it.p2,p,it.axis):p;
            }else if(dimensionDragKind==3){
                bool snapped=false;
                auto p=snapDocPoint(mouseDoc,snapped);
                it.p2=(it.rigId!=0 && it.axis<3 && !io.KeyAlt)?itemRig.constrainToAxis(it.p1,p,it.axis):p;
            }else if(dimensionDragKind==4){
                it.offset=DimensionMath::computeOffset(itemRig,it.p1,it.p2,it.axis,it.extAxis,mouseDoc,it.customExt,it.customExtDir);
            }
        }
        if(dimensionDragKind && ImGui::IsMouseReleased(0)){
            dimensionDragKind=0;
            dimensionMarkChanged();
        }
    }

    // Live placement preview updates
    bool snapActive=false;
    DimensionMath::Vec2 snapRingDoc{};
    if(dimensionToolMode==1 && over && dimensionDragKind==0){
        if(dimensionPlaceStage==0){
            snapRingDoc=snapDocPoint(mouseDoc,snapActive);
        }else if(dimensionPlaceStage==1){
            bool snapped=false;
            auto target=snapDocPoint(mouseDoc,snapped);
            if(snapped){snapActive=true;snapRingDoc=target;}
            if(!hasRigs){
                // Direct 2D mode: Shift snaps cleanly to 0° / 45° / 90° / 135°
                if(io.KeyShift && !io.KeyAlt && !snapped){
                    const auto d=target-dimensionDraftItem.p1;
                    const double len=d.length();
                    if(len>1.0){
                        const double step=3.14159265358979323846/4.0;
                        const double ang=std::round(std::atan2(d.y,d.x)/step)*step;
                        target=dimensionDraftItem.p1+DimensionMath::Vec2{std::cos(ang)*len,std::sin(ang)*len};
                    }
                }
                dimensionDraftItem.rigId=0;
                dimensionDraftItem.axis=3;
                dimensionDraftItem.extAxis=3;
                dimensionDraftItem.p2=target;
                dimensionDraftItem.customExt=false;
                dimensionDraftItem.measureKind=0;
            }else{
                int axis=io.KeyAlt?3:dimensionAxisLock==0?rig.nearestAxis(dimensionDraftItem.p1,target):dimensionAxisLock-1;
                if(rig.projection==DimensionMath::Projection::Cylinder && axis==1)axis=0;
                dimensionDraftItem.axis=axis;
                dimensionDraftItem.p2=(axis<3 && !snapped)?rig.constrainToAxis(dimensionDraftItem.p1,target,axis):target;
                dimensionDraftItem.extAxis=rig.defaultExtAxis(axis);
                dimensionDraftItem.customExt=false;
                if(rig.projection==DimensionMath::Projection::Cylinder && axis==0){
                    const double tMid=rig.cylHeightParam((dimensionDraftItem.p1+dimensionDraftItem.p2)*0.5);
                    const auto cAt=rig.cylCenter(tMid);
                    const double rLocal=std::max(4.0,rig.cylMajorVec(tMid).length());
                    const bool touchesCenter=(dimensionDraftItem.p1-cAt).length()<rLocal*0.25 ||
                                             (dimensionDraftItem.p2-cAt).length()<rLocal*0.25;
                    dimensionDraftItem.measureKind=touchesCenter?int(DimensionMath::MeasureKind::Radius):int(DimensionMath::MeasureKind::Diameter);
                }else{
                    dimensionDraftItem.measureKind=0;
                }
            }
        }else if(dimensionPlaceStage==2){
            const auto& draftRig=dimensionModel.rigForItem(dimensionDraftItem);
            DimensionMath::adjustItemFaceFromPointer(draftRig,dimensionDraftItem,mouseDoc,io.KeyAlt || (!io.KeyShift && !dimensionDraftItem.rigId),false);
        }
    }

    // Draw all visible rigs (inactive rigs first & gently faded; active rig crisp on top)
    auto drawSingleRig=[&](const DimensionMath::Rig& r,bool isActive){
        const float alpha=isActive?1.f:0.34f;
        const auto cX=rgba(235,78,72,.92f*alpha),cY=rgba(62,196,108,.92f*alpha),cZ=rgba(72,148,252,.92f*alpha);
        const auto cCyl=rgba(242,138,48,.92f*alpha);
        const auto wireCol=rgba(76,102,138,(isActive?.58f:.35f));

        if(r.projection==DimensionMath::Projection::Cylinder){
            // Draw top & bottom perspective ellipses + silhouette edges + center axis
            auto drawEllipse=[&](double t,ImU32 col,float thickness){
                const auto pts=r.cylEllipsePoints(t,48);
                std::vector<ImVec2> spts;spts.reserve(pts.size());
                for(const auto& pt:pts)spts.push_back(toScreen(pt));
                draw.AddPolyline(spts.data(),int(spts.size()),col,ImDrawFlags_Closed,thickness);
            };
            const auto botLR=r.cylLeftRight(0.0),topLR=r.cylLeftRight(1.0);
            const ImVec2 sB0=toScreen(botLR[0]),sB1=toScreen(botLR[1]);
            const ImVec2 sT0=toScreen(topLR[0]),sT1=toScreen(topLR[1]);
            const ImVec2 sC0=toScreen(r.origin),sC1=toScreen(r.axisEnd[2]);
            // Subtle dashed central axis
            const int dashes=10;
            for(int d=0;d<dashes;d+=2){
                const float f0=float(d)/dashes,f1=float(d+1)/dashes;
                draw.AddLine({sC0.x+(sC1.x-sC0.x)*f0,sC0.y+(sC1.y-sC0.y)*f0},
                             {sC0.x+(sC1.x-sC0.x)*f1,sC0.y+(sC1.y-sC0.y)*f1},wireCol,1.2f*scale);
            }
            // Ellipses & silhouette lines
            drawEllipse(0.0,rgba(0,0,0,.35f*alpha),3.2f*scale);
            drawEllipse(0.0,cCyl,1.8f*scale);
            drawEllipse(1.0,rgba(0,0,0,.35f*alpha),3.2f*scale);
            drawEllipse(1.0,cCyl,1.8f*scale);
            draw.AddLine(sB0,sT0,rgba(0,0,0,.35f*alpha),3.0f*scale);
            draw.AddLine(sB0,sT0,cZ,1.8f*scale);
            draw.AddLine(sB1,sT1,rgba(0,0,0,.35f*alpha),3.0f*scale);
            draw.AddLine(sB1,sT1,cZ,1.8f*scale);
            // Diameter & Height axis cues
            draw.AddLine(sC0,sB1,cCyl,2.0f*scale);
            draw.AddLine(sC0,toScreen(r.axisEnd[1]),cY,1.6f*scale);
            if(isActive){
                // Badges for calibrated Ø and H
                auto drawBadge=[&](ImVec2 mid,ImU32 col,const std::string& text){
                    MenuTextStyle sec(MenuTextRole::Secondary);
                    const auto ts=ImGui::CalcTextSize(text.c_str());
                    const ImVec2 ba{mid.x-ts.x*.5f-3.f*scale,mid.y-ts.y*.5f-2.f*scale};
                    const ImVec2 bb{mid.x+ts.x*.5f+3.f*scale,mid.y+ts.y*.5f+2.f*scale};
                    draw.AddRectFilled(ba,bb,rgba(20,22,26,.78f),3.f*scale);
                    draw.AddText({ba.x+3.f*scale,ba.y+2.f*scale},col,text.c_str());
                };
                drawBadge({(sB0.x+sB1.x)*.5f,sC0.y+float(r.cylBottomRadiusPx()*r.cylFlatness())*fit+10.f*scale},
                          cCyl,r.formatLength(r.refLength[0],int(DimensionMath::MeasureKind::Diameter)));
                drawBadge({(sB1.x+sT1.x)*.5f+26.f*scale,(sB1.y+sT1.y)*.5f},
                          cZ,"H "+r.formatLength(r.refLength[2]));
                const float hr=(dimensionToolMode==0?6.f:4.f)*scale;
                const char* hLabels[5]={"C0","R0","E","C1","R1"};
                const ImU32 hCols[5]={rgba(255,255,255,1.f),cCyl,cY,cZ,rgba(240,210,90,.95f)};
                for(int i=0;i<5;++i){
                    const ImVec2 hp=toScreen(rigHandlePosOf(r,i));
                    const bool hot=(hoveredRig==i) || (dimensionDragKind==1 && dimensionDragIndex==i);
                    draw.AddCircleFilled(hp,hr+(hot?2.f*scale:0.f),rgba(0,0,0,.7f),20);
                    draw.AddCircleFilled(hp,hr-(hot?0.f:1.2f*scale),hCols[i],20);
                    if(dimensionToolMode==0){
                        MenuTextStyle sec(MenuTextRole::Secondary);
                        draw.AddText({hp.x+hr+3.f*scale,hp.y-ImGui::GetTextLineHeight()*.5f},rgba(0,0,0,.8f),hLabels[i]);
                        draw.AddText({hp.x+hr+2.f*scale,hp.y-ImGui::GetTextLineHeight()*.5f-scale},hCols[i],hLabels[i]);
                    }
                }
            }else{
                MenuTextStyle sec(MenuTextRole::Secondary);
                const std::string tag=r.name+" · 圆柱";
                requireText(tag);
                const auto ts=ImGui::CalcTextSize(tag.c_str());
                draw.AddRectFilled({sC0.x-ts.x*.5f-4*scale,sC0.y-ts.y*.5f-2*scale},
                                   {sC0.x+ts.x*.5f+4*scale,sC0.y+ts.y*.5f+2*scale},rgba(20,22,26,.65f),3*scale);
                draw.AddText({sC0.x-ts.x*.5f,sC0.y-ts.y*.5f},rgba(240,240,240,.85f),tag.c_str());
            }
            return;
        }

        // Box / Ortho wireframe
        const ImU32 axisCols[3]={cX,cY,cZ};
        const auto sO=toScreen(r.origin),sX=toScreen(r.axisEnd[0]),sY=toScreen(r.axisEnd[1]),sZ=toScreen(r.axisEnd[2]);
        const auto sXY=toScreen(r.corner[0]),sXZ=toScreen(r.corner[1]),sYZ=toScreen(r.corner[2]);
        const auto sXYZ=toScreen(r.farCornerXYZ());
        draw.AddLine(sX,sXY,wireCol,1.2f*scale);draw.AddLine(sY,sXY,wireCol,1.2f*scale);
        draw.AddLine(sX,sXZ,wireCol,1.2f*scale);draw.AddLine(sZ,sXZ,wireCol,1.2f*scale);
        draw.AddLine(sY,sYZ,wireCol,1.2f*scale);draw.AddLine(sZ,sYZ,wireCol,1.2f*scale);
        draw.AddLine(sXY,sXYZ,wireCol,1.f*scale);draw.AddLine(sXZ,sXYZ,wireCol,1.f*scale);draw.AddLine(sYZ,sXYZ,wireCol,1.f*scale);

        // Subtle perspective convergence rays in PerspectiveBox mode
        if(isActive && r.projection==DimensionMath::Projection::PerspectiveBox && dimensionToolMode==0){
            for(int k=0;k<3;++k){
                const auto vp=r.vanishingPoint(k);
                if(vp.finite){
                    const ImVec2 svp=toScreen(vp.pt);
                    const ImVec2 ek=toScreen(r.axisEnd[k]);
                    const ImVec2 dv{svp.x-ek.x,svp.y-ek.y};
                    const float dl=std::hypot(dv.x,dv.y);
                    if(dl>12.f*scale){
                        const float rayLen=std::min(dl,56.f*scale);
                        draw.AddLine(ek,{ek.x+dv.x/dl*rayLen,ek.y+dv.y/dl*rayLen},rgba(120,150,195,.32f),1.f*scale);
                    }
                }
            }
        }

        const ImVec2 ends[3]={sX,sY,sZ};
        const char* tags[3]={"X","Y","Z"};
        for(int k=0;k<3;++k){
            draw.AddLine(sO,ends[k],rgba(0,0,0,.45f*alpha),4.2f*scale);
            draw.AddLine(sO,ends[k],axisCols[k],2.2f*scale);
            if(isActive){
                const ImVec2 mid{(sO.x+ends[k].x)*.5f,(sO.y+ends[k].y)*.5f};
                const std::string badge=std::string(tags[k])+" "+r.formatLength(r.effectiveRefLength(k));
                MenuTextStyle sec(MenuTextRole::Secondary);
                const auto ts=ImGui::CalcTextSize(badge.c_str());
                const ImVec2 ba{mid.x-ts.x*.5f-3.f*scale,mid.y-ts.y*.5f-2.f*scale};
                const ImVec2 bb{mid.x+ts.x*.5f+3.f*scale,mid.y+ts.y*.5f+2.f*scale};
                draw.AddRectFilled(ba,bb,rgba(20,22,26,.78f),3.f*scale);
                draw.AddText({ba.x+3.f*scale,ba.y+2.f*scale},axisCols[k],badge.c_str());
            }
        }
        if(isActive){
            const float hr=(dimensionToolMode==0?6.f:4.f)*scale;
            const char* hLabels[7]={"O","X","Y","Z","XY","XZ","YZ"};
            const ImU32 hCols[7]={rgba(255,255,255,1.f),cX,cY,cZ,rgba(240,210,90,.95f),rgba(200,140,255,.95f),rgba(110,220,235,.95f)};
            const int hc=rigHandleCountOf(r);
            for(int i=0;i<hc;++i){
                const ImVec2 hp=toScreen(rigHandlePosOf(r,i));
                const bool hot=(hoveredRig==i) || (dimensionDragKind==1 && dimensionDragIndex==i);
                draw.AddCircleFilled(hp,hr+(hot?2.f*scale:0.f),rgba(0,0,0,.7f),20);
                draw.AddCircleFilled(hp,hr-(hot?0.f:1.2f*scale),hCols[i],20);
                if(dimensionToolMode==0){
                    MenuTextStyle sec(MenuTextRole::Secondary);
                    draw.AddText({hp.x+hr+3.f*scale,hp.y-ImGui::GetTextLineHeight()*.5f},rgba(0,0,0,.8f),hLabels[i]);
                    draw.AddText({hp.x+hr+2.f*scale,hp.y-ImGui::GetTextLineHeight()*.5f-scale},hCols[i],hLabels[i]);
                }
            }
        }else{
            MenuTextStyle sec(MenuTextRole::Secondary);
            const std::string tag=r.name+" · "+DimensionMath::projectionLabel(r.projection);
            requireText(tag);
            const auto ts=ImGui::CalcTextSize(tag.c_str());
            draw.AddRectFilled({sO.x-ts.x*.5f-4*scale,sO.y-ts.y*.5f-2*scale},
                               {sO.x+ts.x*.5f+4*scale,sO.y+ts.y*.5f+2*scale},rgba(20,22,26,.65f),3*scale);
            draw.AddText({sO.x-ts.x*.5f,sO.y-ts.y*.5f},rgba(240,240,240,.85f),tag.c_str());
        }
    };

    if(hasRigs && dimensionShowRig && !dimensionPerspectiveMode){
        for(const auto& r:dimensionModel.rigs){
            if(!r.visible || r.id==rig.id)continue;
            drawSingleRig(r,false);
        }
        if(rig.visible)drawSingleRig(rig,true);
    }

    // Dashed guide line helper for 3D face plane alignment cues
    auto drawDashed=[&](ImVec2 a,ImVec2 b,ImU32 col,float thickness,float dashPx=6.f,float gapPx=4.f){
        const float dx=b.x-a.x,dy=b.y-a.y;
        const float len=std::hypot(dx,dy);
        if(len<1.f)return;
        const float ux=dx/len,uy=dy/len;
        const float step=(dashPx+gapPx)*scale,dLen=dashPx*scale;
        for(float t=0.f;t<len;t+=step){
            const float t1=std::min(len,t+dLen);
            draw.AddLine({a.x+ux*t,a.y+uy*t},{a.x+ux*t1,a.y+uy*t1},col,thickness);
        }
    };
    auto drawFacePlaneGuides=[&](const DimensionMath::Rig& itemRig,const DimensionMath::Item& it,const DimensionMath::ComputedDimension& g,bool activeDrag){
        const auto midDoc=(it.p1+it.p2)*0.5;
        const ImVec2 sMid=toScreen(midDoc),sQMid=toScreen((g.q1+g.q2)*0.5),sHandle=toScreen(g.angleHandlePos);
        // Show candidate 3D rig face directions as faint colored dashed guides during angle adjustment
        if(activeDrag && it.rigId!=0){
            const ImU32 axisCols[3]={rgba(235,78,72,.55f),rgba(62,196,108,.55f),rgba(72,148,252,.55f)};
            const double rayDoc=std::max(72.0,std::abs(it.offset)*1.35);
            for(int k=0;k<3;++k){
                if(k==it.axis)continue;
                if(itemRig.projection==DimensionMath::Projection::Cylinder && k==1)continue;
                const auto dir=itemRig.axisDirectionAt(k,midDoc);
                const bool matched=(!it.customExt && it.extAxis==k);
                const ImU32 c=matched?axisCols[k]:rgba(140,165,205,.38f);
                drawDashed(toScreen(midDoc-dir*rayDoc),toScreen(midDoc+dir*rayDoc),c,(matched?1.8f:1.1f)*scale,6.f,4.f);
            }
        }
        // Dashed spine from measurement midpoint out to the draggable face-angle diamond handle
        drawDashed(sMid,sHandle,activeDrag?rgba(255,215,64,.95f):rgba(110,175,255,.75f),(activeDrag?1.8f:1.3f)*scale,5.f,3.f);
        if(activeDrag){
            // Show dashed face parallelogram hints along extension lines
            drawDashed(toScreen(it.p1),toScreen(g.q1),rgba(255,215,64,.55f),1.2f*scale,4.f,3.f);
            drawDashed(toScreen(it.p2),toScreen(g.q2),rgba(255,215,64,.55f),1.2f*scale,4.f,3.f);
            // Floating plane alignment badge next to diamond handle
            const std::string badge=g.planeLabel+" · "+g.displayText;
            requireText(badge);
            MenuTextStyle sec(MenuTextRole::Secondary);
            const auto ts=ImGui::CalcTextSize(badge.c_str());
            const ImVec2 bp{sHandle.x+10.f*scale,sHandle.y-ts.y*.5f};
            draw.AddRectFilled({bp.x-4*scale,bp.y-2*scale},{bp.x+ts.x+4*scale,bp.y+ts.y+2*scale},rgba(18,22,28,.88f),3.f*scale);
            draw.AddText(bp,rgba(255,222,95,1.f),badge.c_str());
        }
        // Draggable diamond handle for face-angle dashed adjustment
        const float r=(activeDrag || (hoveredItem>=0 && hoveredPart==4)?6.5f:5.5f)*scale;
        const ImVec2 diamond[4]={{sHandle.x,sHandle.y-r},{sHandle.x+r,sHandle.y},{sHandle.x,sHandle.y+r},{sHandle.x-r,sHandle.y}};
        draw.AddConvexPolyFilled(diamond,4,activeDrag?rgba(255,215,64,1.f):rgba(72,162,255,1.f));
        draw.AddPolyline(diamond,4,rgba(15,18,24,.9f),ImDrawFlags_Closed,1.5f*scale);
        (void)sQMid;
    };

    // Draw computed dimensions (each using its own bound rig + line style + text badge + 3D face-aligned text!)
    auto drawStyledSeg=[&](ImVec2 a,ImVec2 b,ImU32 col,float thickness){
        const auto ls=dimensionModel.style.lineStyle;
        if(ls==DimensionMath::LineStyle::Solid){
            draw.AddLine(a,b,col,thickness);
            return;
        }
        const float dx=b.x-a.x,dy=b.y-a.y;
        const float len=std::hypot(dx,dy);
        if(len<1.f)return;
        const float ux=dx/len,uy=dy/len;
        const float unit=std::max(1.5f,thickness);
        if(ls==DimensionMath::LineStyle::Dashed){
            const float dLen=4.0f*unit,gLen=2.5f*unit,step=dLen+gLen;
            for(float t=0.f;t<len;t+=step){
                const float t1=std::min(len,t+dLen);
                draw.AddLine({a.x+ux*t,a.y+uy*t},{a.x+ux*t1,a.y+uy*t1},col,thickness);
            }
        }else{ // DashDot
            const float d1=6.0f*unit,g1=2.2f*unit,d2=1.4f*unit,g2=2.2f*unit,step=d1+g1+d2+g2;
            for(float t=0.f;t<len;t+=step){
                const float t1=std::min(len,t+d1);
                draw.AddLine({a.x+ux*t,a.y+uy*t},{a.x+ux*t1,a.y+uy*t1},col,thickness);
                const float t2=t+d1+g1;
                if(t2<len){
                    const float t3=std::min(len,t2+d2);
                    draw.AddLine({a.x+ux*t2,a.y+uy*t2},{a.x+ux*t3,a.y+uy*t3},col,thickness);
                }
            }
        }
    };
    auto drawOneDimension=[&](const DimensionMath::Item& it,bool selected,bool preview,const DimensionMath::ComputedDimension& g){
        const auto& itemRig=dimensionModel.rigForItem(it);
        const float alpha=preview?0.85f:1.f;
        const ImU32 col=rgba(g.effectiveColor[0],g.effectiveColor[1],g.effectiveColor[2],alpha);
        const ImU32 textCol=rgba(g.textColor[0],g.textColor[1],g.textColor[2],alpha);
        const ImU32 halo=selected?ImGui::GetColorU32(ImGuiCol_CheckMark,.45f):rgba(0,0,0,.35f);
        const float sw=std::max(1.f,float(dimensionModel.style.strokeWidth)*fit);
        const auto arrow=dimensionModel.style.arrowInk.value_or(g.effectiveColor);
        const auto arrowCol=rgba(arrow[0],arrow[1],arrow[2],alpha);
        for(size_t segIdx=0;segIdx<g.strokeSegments.size();++segIdx){
            const auto& seg=g.strokeSegments[segIdx];
            const ImVec2 a=toScreen(seg[0]),b=toScreen(seg[1]);
            if(selected)draw.AddLine(a,b,halo,sw+3.0f*scale);
            drawStyledSeg(a,b,segIdx>=g.arrowStart?arrowCol:col,sw);
        }
        for(const auto& poly:g.fillPolygons){
            if(poly.size()<3)continue;
            std::vector<ImVec2> pts;pts.reserve(poly.size());
            for(const auto& v:poly)pts.push_back(toScreen(v));
            draw.AddConvexPolyFilled(pts.data(),int(pts.size()),arrowCol);
        }
        if(g.hasBadge && g.badgePolygon.size()>=3){
            std::vector<ImVec2> bpts;bpts.reserve(g.badgePolygon.size());
            for(const auto& v:g.badgePolygon)bpts.push_back(toScreen(v));
            draw.AddConvexPolyFilled(bpts.data(),int(bpts.size()),
                rgba(g.badgeFillColor[0],g.badgeFillColor[1],g.badgeFillColor[2],alpha));
            if(g.hasBadgeStroke){
                draw.AddPolyline(bpts.data(),int(bpts.size()),
                    rgba(g.badgeStrokeColor[0],g.badgeStrokeColor[1],g.badgeStrokeColor[2],alpha),
                    ImDrawFlags_Closed,std::max(1.f,sw*0.85f));
            }
        }
        const ImVec2 tp=toScreen(g.textPos);
        const ImVec2 ts=labelSize(g.displayText);
        const ImVec2 textMin{tp.x-ts.x*.5f,tp.y-ts.y*.5f};
        const int vtxStart=draw.VtxBuffer.Size;
        auto* glyph=labelGlyph(g.displayText);
        auto textAt=[&](float dx,float dy,ImU32 color){
            if(glyph){
                draw.AddImage((ImTextureID)(intptr_t)glyph->image.Get(),{textMin.x+dx,tp.y-fontPx+dy},
                    {textMin.x+ts.x+dx,tp.y+fontPx+dy},{0,0},{glyph->widthEm/32.f,1},color);
            }else draw.AddText(bodyFont,fontPx,{textMin.x+dx,textMin.y+dy},color,g.displayText.c_str());
        };
        if(!g.hasBadge)textAt(scale,scale,rgba(0,0,0,.35f));
        textAt(0,0,textCol);
        if(dimensionModel.style.textBold)textAt(.7f*scale,0,textCol);
        const auto linear=perspective.textMatrix(g);
        const float xx=float(linear[0]),xy=float(linear[1]);
        const float yx=float(linear[2]),yy=float(linear[3]);
        if(std::abs(xx-1.f)>1e-3f || std::abs(xy)>1e-3f || std::abs(yx)>1e-3f || std::abs(yy-1.f)>1e-3f){
            for(int vi=vtxStart;vi<draw.VtxBuffer.Size;++vi){
                auto& pos=draw.VtxBuffer[vi].pos;
                const float dx=pos.x-tp.x,dy=pos.y-tp.y;
                pos={tp.x+dx*xx+dy*yx,tp.y+dx*xy+dy*yy};
            }
        }
        if(selected && !preview && !dimensionPerspectiveMode){
            for(const auto& ep:{it.p1,it.p2}){
                const ImVec2 sp=toScreen(ep);
                draw.AddCircleFilled(sp,5.f*scale,rgba(255,255,255,1.f),16);
                draw.AddCircle(sp,5.f*scale,ImGui::GetColorU32(ImGuiCol_CheckMark),16,1.8f*scale);
            }
            const bool draggingAngle=(dimensionDragKind==5 && dimensionDragIndex==dimensionSelected);
            if(canInteract && !dimensionDragKind && !dimensionPlaceStage && !dimensionEllipse.active){
                const auto at=toScreen(g.angleHandlePos);
                if(at.x>=p.x+5 && at.y>=p.y+5 && at.x<end.x-5 && at.y<end.y-5)
                    dimensionQA[16]={LONG(at.x)-4,LONG(at.y)-4,LONG(at.x)+4,LONG(at.y)+4};
                if(hoveredPart==4 && labelContains(g))dimensionQA[24]=dimensionQA[16];
            }
            drawFacePlaneGuides(itemRig,it,g,draggingAngle);
        }else if(preview){
            drawFacePlaneGuides(itemRig,it,g,true);
        }
    };

    if(dimensionDragKind || ImGui::IsMouseClicked(0) || ImGui::IsMouseDown(0))hitGeometry.clear();
    for(int i=0;i<int(dimensionModel.items.size());++i){
        const auto& it=dimensionModel.items[i];
        if(dimensionEllipse.active && i==dimensionEllipse.index)continue;
        if(size_t(i)<hitGeometry.size())drawOneDimension(it,i==dimensionSelected,false,hitGeometry[i]);
        else drawOneDimension(it,i==dimensionSelected,false,
            DimensionMath::computeGeometry(dimensionModel.rigForItem(it),it,dimensionModel.style));
    }

    // Draw in-progress placement preview
    if(!dimensionPerspectiveMode && dimensionToolMode==1 && dimensionPlaceStage==1){
        const ImVec2 s1=toScreen(dimensionDraftItem.p1),s2=toScreen(dimensionDraftItem.p2);
        const auto c=dimensionModel.style.lineInk(dimensionDraftItem.axis,dimensionDraftItem.measureKind);
        const ImU32 col=rgba(c[0],c[1],c[2],1.f);
        draw.AddLine(s1,s2,rgba(0,0,0,.5f),3.5f*scale);
        draw.AddLine(s1,s2,col,2.f*scale);
        draw.AddCircleFilled(s1,4.f*scale,col,14);
        draw.AddCircleFilled(s2,4.f*scale,col,14);
        const auto& draftRig=dimensionModel.rigForItem(dimensionDraftItem);
        const double v=dimensionDraftItem.rigId!=0
            ?draftRig.measure(dimensionDraftItem.p1,dimensionDraftItem.p2,dimensionDraftItem.axis,dimensionDraftItem.extAxis)
            :(draftRig.unit==DimensionMath::Unit::px?(dimensionDraftItem.p2-dimensionDraftItem.p1).length()
              :(dimensionDraftItem.p2-dimensionDraftItem.p1).length()/std::max(1e-6,draftRig.pxPerUnit(0)));
        const char* axisTag[]={"X","Y","Z","2D"};
        const std::string tag=dimensionDraftItem.measureKind==1?"Ø":dimensionDraftItem.measureKind==2?"R":axisTag[std::clamp(dimensionDraftItem.axis,0,3)];
        const std::string tip=tag+" · "+draftRig.formatLength(v,dimensionDraftItem.measureKind);
        MenuTextStyle sec(MenuTextRole::Secondary);
        const auto ts=ImGui::CalcTextSize(tip.c_str());
        const ImVec2 bp{s2.x+10.f*scale,s2.y-ts.y-6.f*scale};
        draw.AddRectFilled({bp.x-4*scale,bp.y-2*scale},{bp.x+ts.x+4*scale,bp.y+ts.y+2*scale},rgba(20,22,26,.85f),3.f*scale);
        draw.AddText(bp,col,tip.c_str());
    }else if(dimensionToolMode==1 && dimensionPlaceStage==2){
        drawOneDimension(dimensionDraftItem,true,true,DimensionMath::computeGeometry(
            dimensionModel.rigForItem(dimensionDraftItem),dimensionDraftItem,dimensionModel.style));
    }

    if(snapActive){
        const ImVec2 sp=toScreen(snapRingDoc);
        draw.AddCircle(sp,8.f*scale,rgba(255,230,90,1.f),20,2.f*scale);
    }

    // Draw interactive whole-rig Move, Uniform-Scale, and Top-Right Delete handles + badge hover highlights
    if(!dimensionPerspectiveMode && dimensionModel.hasRigs() && dimensionShowRig && dimensionModel.activeRig().visible){
        const auto& liveRig=dimensionModel.activeRig();
        DimensionMath::Vec2 bmn{},bmx{};
        liveRig.bounds(bmn,bmx);
        const ImVec2 curMinS=toScreen(bmn),curMaxS=toScreen(bmx),curCenterS=toScreen(liveRig.center());
        const ImVec2 curScaleS{curMaxS.x+14.f*scale,curMaxS.y+14.f*scale};
        const ImVec2 curDeleteS{curMaxS.x+14.f*scale,curMinS.y-14.f*scale};
        // Highlight hovered clickable badge so users immediately see click-to-edit affordance
        if(hoveredRigBadge>=0 && activeBadgeValid[hoveredRigBadge]){
            draw.AddRect(activeBadgeRects[hoveredRigBadge].Min,activeBadgeRects[hoveredRigBadge].Max,rgba(82,175,255,1.f),3.f*scale,0,1.6f*scale);
        }
        const bool moveHot=(hoveredRigMove || dimensionDragKind==6);
        const bool scaleHot=(hoveredRigScale || dimensionDragKind==7);
        const bool delHot=hoveredRigDelete;
        if(dimensionToolMode==0 || moveHot || scaleHot || delHot){
            // Center 4-way move handle
            const float mr=(moveHot?10.5f:8.5f)*scale;
            draw.AddCircleFilled(curCenterS,mr,moveHot?rgba(46,125,245,.92f):rgba(24,28,36,.78f),20);
            draw.AddCircle(curCenterS,mr,rgba(255,255,255,.9f),20,1.3f*scale);
            const float arm=mr*0.52f;
            draw.AddLine({curCenterS.x-arm,curCenterS.y},{curCenterS.x+arm,curCenterS.y},rgba(255,255,255,.95f),1.4f*scale);
            draw.AddLine({curCenterS.x,curCenterS.y-arm},{curCenterS.x,curCenterS.y+arm},rgba(255,255,255,.95f),1.4f*scale);
            // Top-right red delete handle (×)
            if(dimensionToolMode==0){
                const float dr=(delHot?9.5f:7.5f)*scale;
                draw.AddLine({curMaxS.x,curMinS.y},curDeleteS,delHot?rgba(235,78,72,.95f):rgba(140,165,205,.45f),1.2f*scale);
                draw.AddCircleFilled(curDeleteS,dr,delHot?rgba(225,62,56,.96f):rgba(24,28,36,.82f),20);
                draw.AddCircle(curDeleteS,dr,delHot?rgba(255,255,255,.96f):rgba(235,100,96,.85f),20,1.3f*scale);
                const float xa=dr*0.44f;
                draw.AddLine({curDeleteS.x-xa,curDeleteS.y-xa},{curDeleteS.x+xa,curDeleteS.y+xa},rgba(255,255,255,.95f),1.5f*scale);
                draw.AddLine({curDeleteS.x+xa,curDeleteS.y-xa},{curDeleteS.x-xa,curDeleteS.y+xa},rgba(255,255,255,.95f),1.5f*scale);
            }
            // Bottom-right corner uniform scale handle
            const float sr=(scaleHot?8.5f:6.5f)*scale;
            draw.AddLine({curMaxS.x,curMaxS.y},curScaleS,scaleHot?rgba(82,175,255,.95f):rgba(140,165,205,.55f),1.2f*scale);
            draw.AddRectFilled({curScaleS.x-sr,curScaleS.y-sr},{curScaleS.x+sr,curScaleS.y+sr},scaleHot?rgba(46,125,245,.95f):rgba(24,28,36,.82f),2.5f*scale);
            draw.AddRect({curScaleS.x-sr,curScaleS.y-sr},{curScaleS.x+sr,curScaleS.y+sr},rgba(255,255,255,.92f),2.5f*scale,0,1.3f*scale);
            const float sa=sr*0.52f;
            draw.AddLine({curScaleS.x-sa,curScaleS.y-sa},{curScaleS.x+sa,curScaleS.y+sa},rgba(255,255,255,.95f),1.4f*scale);
            if(dimensionDragKind==7 && activeScalePct>0.0){
                char spBuf[32];std::snprintf(spBuf,sizeof(spBuf),"%.0f%%",activeScalePct);
                MenuTextStyle sec(MenuTextRole::Secondary);
                const auto ts=ImGui::CalcTextSize(spBuf);
                const ImVec2 bp{curScaleS.x+12.f*scale,curScaleS.y-ts.y*.5f};
                draw.AddRectFilled({bp.x-4*scale,bp.y-2*scale},{bp.x+ts.x+4*scale,bp.y+ts.y+2*scale},rgba(18,22,28,.88f),3.f*scale);
                draw.AddText(bp,rgba(255,222,95,1.f),spBuf);
            }
        }
    }

    if(dimensionPerspectiveMode && frame.enabled){
        const auto edge=rejectedCorner?rgba(241,80,67):rgba(45,133,240);
        for(int i=0;i<4;++i)draw.AddLine(rawScreen(frame.corners[i]),rawScreen(frame.corners[(i+1)%4]),edge,1.5f*scale);
        for(int i=0;i<4;++i){
            const auto v=rawScreen(frame.corners[i]);
            const float r=(dimensionCorner==i || cornerHot==i?7.f:5.f)*scale;
            draw.AddRectFilled({v.x-r,v.y-r},{v.x+r,v.y+r},rgba(255,255,255),2.f*scale);
            draw.AddRect({v.x-r,v.y-r},{v.x+r,v.y+r},edge,2.f*scale,0,2.f*scale);
        }
        const int cursorCorner=dimensionCorner>=0?dimensionCorner:cornerHot;
        if(cursorCorner>=0)canvasCursor=resizePointer(rawScreen(frame.corners[cursorCorner]),rawScreen(frame.corners[(cursorCorner+2)%4]));
        if(rejectedCorner)MenuControls::tip("请保持四角不交叉，避免压缩过度",scale);
    }else if(dimensionEllipse.active){
        auto& edit=dimensionEllipse;
        auto& g=edit.guide;
        const auto handles=[&]{
            const auto v=g.crossRadius();
            return std::array<DimensionMath::Vec2,5>{g.center,g.center+g.radius,g.center-g.radius,g.center+v,g.center-v};
        };
        int hot=-1;
        if(canInteract && canvasOver && mapped){
            const auto pts=handles();
            float best=10.f*scale;
            for(int k=0;k<5;k++){
                const auto p=toScreen(pts[k]);
                const float d=std::hypot(p.x-io.MousePos.x,p.y-io.MousePos.y);
                if(d<best){hot=k;best=d;}
            }
            if(hot<0 && g.contains(mouseDoc))hot=0;
            if(ImGui::IsMouseClicked(0)){
                edit.drag=hot<0?5:hot;
                edit.origin=hot==0?mouseDoc-g.center:mouseDoc;
            }
            const int part=edit.drag>=0?edit.drag:hot;
            if(part==0)canvasCursor=ImGuiMouseCursor_ResizeAll;
            else if(part==1 || part==2)navigationPointer=CanvasPointer::rotate;
            else if(part==3 || part==4)canvasCursor=resizePointer(toScreen(pts[0]),toScreen(pts[part]));
            else navigationPointer=CanvasPointer::focus;
        }
        if(edit.drag>=0){
            if(canInteract && mapped && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0))){
                const auto v=mouseDoc-g.center;
                if(edit.drag==0)g.center=mouseDoc-edit.origin;
                else if(edit.drag==5){
                    if((mouseDoc-edit.origin).length()*fit>3.*scale)g.fitBox(edit.origin,mouseDoc,io.KeyShift);
                }else if(edit.drag<=2 && v.length()>=1.){
                    g.radius=v*(edit.drag==1?1.:-1.);
                    if(io.KeyShift)g.depth=v.length();
                }else if(edit.drag>=3)g.depth=std::max(1.,std::abs(v.dot(g.radius.normalized().perp())));
            }
            if(!canInteract || !ImGui::IsMouseDown(0))edit.drag=-1;
        }
        const auto pts=handles();
        const ImU32 blue=rgba(46,147,255),mint=rgba(51,212,193),edge=rgba(12,20,34,.84f);
        std::array<ImVec2,96> ring;
        for(size_t k=0;k<ring.size();++k)ring[k]=toScreen(g.point(double(k)*6.283185307179586/ring.size()));
        draw.AddPolyline(ring.data(),int(ring.size()),edge,ImDrawFlags_Closed,3.5f*scale);
        draw.AddPolyline(ring.data(),int(ring.size()),mint,ImDrawFlags_Closed,1.5f*scale);
        for(int i:{1,3}){
            draw.AddLine(toScreen(pts[i]),toScreen(pts[i+1]),edge,3.f*scale);
            draw.AddLine(toScreen(pts[i]),toScreen(pts[i+1]),i==1?blue:mint,1.5f*scale);
        }
        for(int k=0;k<5;k++){
            const auto p=toScreen(pts[k]);
            if(canInteract && edit.drag<0)
                dimensionQA[k+1]={LONG(p.x)-4,LONG(p.y)-4,LONG(p.x)+4,LONG(p.y)+4};
            const float r=(k==hot || k==edit.drag?7.f:5.f)*scale;
            draw.AddCircleFilled(p,r+2.f*scale,edge);
            draw.AddCircleFilled(p,r,k==0?rgba(255,255,255):k<3?blue:mint);
        }
        if(canInteract && canvasOver && ImGui::IsMouseClicked(1))edit={};
    }else if(dimensionSelected>=0 && dimensionSelected<int(dimensionModel.items.size()) &&
             !dimensionDragKind && !dimensionPlaceStage && !dimensionPerspectiveMode){
        const auto& item=dimensionModel.items[dimensionSelected];
        const auto box=editRect(DimensionMath::computeGeometry(dimensionModel.rigForItem(item),item,dimensionModel.style));
        const auto mid=box.GetCenter();
        const auto white=rgba(255,255,255);
        draw.AddCircleFilled(mid,10*scale,hoveredPart==6?rgba(30,120,238):rgba(32,41,54,.93f),20);
        draw.AddCircle(mid,10*scale,rgba(255,255,255,.86f),20,scale);
        auto pen=[&](float x,float y){return ImVec2{mid.x+x*scale,mid.y+y*scale};};
        draw.AddLine(pen(-3,3),pen(3,-3),white,3.2f*scale);
        draw.AddLine(pen(3.8f,-3.8f),pen(5,-5),white,3.2f*scale);
        draw.AddTriangleFilled(pen(-4.6f,2.5f),pen(-2.5f,4.6f),pen(-5.3f,5.3f),white);
    }
    if(!canvasPanning && !zZoom && over){
        const int part=dimensionDragKind>=2 && dimensionDragKind<=5?dimensionDragKind-1:hoveredPart;
        const int index=dimensionDragKind?dimensionDragIndex:hoveredItem;
        if(spacePan)navigationPointer=CanvasPointer::hand;
        else if(part==4)navigationPointer=CanvasPointer::rotate;
        else if(hoveredRigDelete)canvasCursor=ImGuiMouseCursor_Hand;
        else if(hoveredRigBadge>=0 || part==6)canvasCursor=ImGuiMouseCursor_TextInput;
        else if(part>=1 && part<=3 && index>=0 && index<int(dimensionModel.items.size())){
            const auto& it=dimensionModel.items[index];
            if(part==3){
                const auto g=DimensionMath::computeGeometry(dimensionModel.rigForItem(it),it,dimensionModel.style);
                canvasCursor=resizePointer(toScreen(it.p1),toScreen(it.p1+g.extDirUsed));
            }else canvasCursor=resizePointer(toScreen(it.p1),toScreen(it.p2));
        }
        else if(hoveredRigScale || dimensionDragKind==7)canvasCursor=ImGuiMouseCursor_ResizeNWSE;
        else if(hoveredRigMove || dimensionDragKind==6 || dimensionDragKind==8)canvasCursor=ImGuiMouseCursor_ResizeAll;
        else if(hoveredRig>=0 || hoveredOtherRigId>0 || dimensionDragKind==1)canvasCursor=ImGuiMouseCursor_Hand;
        else if(hoveredItem>=0 || dimensionDragKind>1)canvasCursor=ImGuiMouseCursor_ResizeAll;
        else if(dimensionToolMode==1)navigationPointer=CanvasPointer::focus;

        if(dimensionDragKind==0 && dimensionPlaceStage==0 && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup)){
            if(hoveredRigDelete)MenuControls::tip("点击删除此部件（快捷键 Delete / 右键菜单 · Ctrl+Z 可撤销）",scale);
            else if(hoveredRigBadge>=0)MenuControls::tip("点击直接输入基准数值",scale);
            else if(hoveredRigScale)MenuControls::tip("拖动等比放大/缩小整个基准体（按 Shift 同步缩放标注）",scale);
            else if(hoveredRigMove)MenuControls::tip("拖动整体移动基准体（按 Shift 同步移动关联标注 · Delete 删除）",scale);
            else if(hoveredPart==6)MenuControls::tip("编辑实际尺寸",scale);
            else if(hoveredItem>=0 && hoveredPart==5)MenuControls::tip("拖动移动整条标注 · 双击或点铅笔编辑",scale);
        }
    }
    if(showMove){
        const auto pos=groupMode?moveCenter():grip;
        const auto point=[&](float x,float y){return ImVec2{pos.x+x*scale,pos.y+y*scale};};
        const auto lo=point(-15,-15),hi=point(15,15);
        if(canInteract && !dimensionDragKind)
            dimensionQA[11]={LONG(lo.x),LONG(lo.y),LONG(hi.x),LONG(hi.y)};
        draw.AddRectFilled(point(-16,-14),point(16,17),rgba(0,0,0,.32f),9*scale);
        draw.AddRectFilled(lo,hi,groupMode?rgba(26,125,245):rgba(31,43,61,.94f),8*scale);
        draw.AddRect(lo,hi,rgba(255,255,255,.78f),8*scale,0,scale);
        for(int i:{-1,1}){
            const auto white=rgba(255,255,255);
            draw.AddLine(pos,point(i*7,0),white,1.8f*scale);
            draw.AddLine(pos,point(0,i*7),white,1.8f*scale);
            draw.AddTriangleFilled(point(i*10,0),point(i*5,-3.5f),point(i*5,3.5f),white);
            draw.AddTriangleFilled(point(0,i*10),point(-3.5f,i*5),point(3.5f,i*5),white);
        }
        if(overMove && !dimensionDragKind)
            MenuControls::tip(hasMoveRig?"移动本块 · 只移动此基准体和关联标注 · Shift 锁定方向":
                "移动本条 · 只移动此标注 · Shift 锁定方向",scale);
    }
    draw.PopClipRect();

    // On-canvas right-click context menu for rig or dimension item
    if(dimensionContextOpen){
        ImGui::OpenPopup("##dim-canvas-context");
        dimensionContextOpen=false;
    }
    ImGui::SetNextWindowPos(dimensionContextPos,ImGuiCond_Appearing);
    if(ImGui::BeginPopup("##dim-canvas-context")){
        const float mw=156.f*scale;
        if(dimensionContextKind==1 && dimensionModel.findRig(dimensionContextTarget)){
            auto* tr=dimensionModel.findRig(dimensionContextTarget);
            const std::string hdr=tr->name+" · "+DimensionMath::projectionLabel(tr->projection);
            requireText(hdr);
            MenuControls::detailLine(hdr.c_str(),scale);
            bool hasBound=false;
            for(const auto& it:dimensionModel.items)if(it.rigId==dimensionContextTarget){hasBound=true;break;}
            if(MenuControls::button("删除此部件",scale,true,0.f,mw)){
                dimensionDeleteRig(dimensionContextTarget,false);
                ImGui::CloseCurrentPopup();
            }
            if(hasBound && MenuControls::button("仅删基准体（保留标注）",scale,true,0.f,mw)){
                dimensionDeleteRig(dimensionContextTarget,true);
                ImGui::CloseCurrentPopup();
            }
            if(MenuControls::button("重置此部件",scale,true,0.f,mw)){
                dimensionCheckpoint();
                tr->resetForDocument(dimensionDocSize.x,dimensionDocSize.y,tr->projection);
                ImGui::CloseCurrentPopup();
            }
            if(MenuControls::button(tr->visible?"隐藏此部件":"显示此部件",scale,true,0.f,mw)){
                tr->visible=!tr->visible;
                dimensionMarkChanged();
                ImGui::CloseCurrentPopup();
            }
        }else if(dimensionContextKind==2 && dimensionContextTarget>=0 && dimensionContextTarget<int(dimensionModel.items.size())){
            MenuControls::detailLine("尺寸标注",scale);
            if(MenuControls::button("删除此标注",scale,true,0.f,mw)){
                dimensionCheckpoint();
                dimensionModel.items.erase(dimensionModel.items.begin()+dimensionContextTarget);
                if(dimensionSelected>=int(dimensionModel.items.size()))dimensionSelected=int(dimensionModel.items.size())-1;
                dimensionCustomLabelId=-1;
                ImGui::CloseCurrentPopup();
            }
            if(MenuControls::button("编辑标注文字…",scale,true,0.f,mw)){
                const auto& it=dimensionModel.items[dimensionContextTarget];
                const auto& ir=dimensionModel.rigForItem(it);
                const auto g=DimensionMath::computeGeometry(ir,it,dimensionModel.style);
                dimensionInlineKind=2;
                dimensionInlineIndex=dimensionContextTarget;
                dimensionInlinePos=dimensionContextPos;
                std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),"%s",it.customLabel.empty()?g.displayText.c_str():it.customLabel.c_str());
                dimensionInlineOpen=true;dimensionInlineFocus=true;
                ImGui::CloseCurrentPopup();
            }
            if(MenuControls::button("反转外拉方向",scale,true,0.f,mw)){
                dimensionCheckpoint();
                dimensionModel.items[dimensionContextTarget].offset=-dimensionModel.items[dimensionContextTarget].offset;
                ImGui::CloseCurrentPopup();
            }
        }else{
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // On-canvas click-to-input floating popup (rig reference length OR dimension label)
    if(dimensionInlineOpen){
        ImGui::OpenPopup("##dim-inline-edit");
        dimensionInlineOpen=false;
    }
    ImGui::SetNextWindowPos(dimensionInlinePos,ImGuiCond_Appearing);
    if(ImGui::BeginPopup("##dim-inline-edit")){
        const bool isRigLen=(dimensionInlineKind==1 && dimensionModel.hasRigs() && dimensionInlineIndex>=0 && dimensionInlineIndex<=2);
        const bool isItemLbl=(dimensionInlineKind==2 && dimensionInlineIndex>=0 && dimensionInlineIndex<int(dimensionModel.items.size()));
        if(!isRigLen && !isItemLbl){
            ImGui::CloseCurrentPopup();
        }else{
            const char* title=isRigLen
                ?(dimensionModel.activeRig().projection==DimensionMath::Projection::Cylinder
                    ?(dimensionInlineIndex==0?"底面直径 Ø":"圆柱高度 H")
                    :(dimensionInlineIndex==0?"X 基准长":dimensionInlineIndex==1?"Y 基准宽":"Z 基准高"))
                :"输入实际距离（纯数字自动补单位，如 185 或 18.5 cm）";
            MenuControls::detailLine(title,scale);
            const bool focusInline=dimensionInlineFocus;
            dimensionInlineFocus=false;
            const bool enter=MenuControls::selectAllInput("##dim-inline-in",dimensionInlineBuf,sizeof(dimensionInlineBuf),176.f*scale,focusInline);
            const bool ok=enter || MenuControls::button("确定",scale,true);
            double parsedActual=0.0;
            const bool canCalib=isItemLbl && DimensionMath::parseBarePositiveNumber(dimensionInlineBuf,parsedActual);
            bool doCalib=false;
            if(canCalib){
                ImGui::SameLine(0,menuDenseGap*scale);
                doCalib=MenuControls::button("设为比例尺",scale,true);
            }
            ImGui::SameLine(0,menuDenseGap*scale);
            const bool cancel=MenuControls::button("取消",scale,true) || ImGui::IsKeyPressed(ImGuiKey_Escape,false);
            if(doCalib){
                dimensionCalibrateFromItem(dimensionInlineIndex,parsedActual);
                ImGui::CloseCurrentPopup();
            }else if(ok){
                if(isRigLen){
                    char* endPtr=nullptr;
                    const double v=std::strtod(dimensionInlineBuf,&endPtr);
                    if(endPtr && endPtr!=dimensionInlineBuf && std::isfinite(v) && v>=0.01){
                        dimensionCheckpoint();
                        auto& r=dimensionModel.activeRig();
                        r.refLength[dimensionInlineIndex]=std::clamp(v,0.01,1000000.0);
                        if(r.projection==DimensionMath::Projection::Cylinder && dimensionInlineIndex==0)
                            r.refLength[1]=r.refLength[0];
                    }
                }else if(isItemLbl){
                    dimensionCheckpoint();
                    auto& it=dimensionModel.items[dimensionInlineIndex];
                    it.customLabel=dimensionInlineBuf;
                    dimensionCustomLabelId=-1;
                }
                ImGui::CloseCurrentPopup();
            }else if(cancel){
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
}

inline void MenuToolsPanel::drawDimensionLeftPanel(float scale,float width,bool canEdit){
    const float lw=ImGui::CalcTextSize("底面直径 Ø").x+menuControlPadding*scale;
    const float fw=std::max(56.f*scale,width-lw-menuPanelGap*scale);
    ImGui::BeginDisabled(!canEdit);

    // 0. Editing Target Switcher (True "Edit Only That Group" + Auto-Hide Old Lines on Canvas)
    if(!dimensionExistingGroups.empty()){
        MenuControls::sectionHeading("编辑目标（只编辑该组）",scale,false);
        const bool isNew=(dimensionEditingGroupId==0);
        if(isNew)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
        if(MenuControls::button("＋ 新建标注组",scale,true,0.f,width)){
            dimensionSwitchTargetGroup(0);
        }
        if(isNew)ImGui::PopStyleColor();
        const bool scrollGroups=dimensionExistingGroups.size()>4;
        if(scrollGroups)ImGui::BeginChild("##dimension-groups",{width,4*(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.y)});
        for(const auto& g:dimensionExistingGroups){
            ImGui::PushID(4000+g.id);
            const bool activeGrp=(dimensionEditingGroupId==g.id);
            if(activeGrp)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
            if(MenuControls::button(g.name.c_str(),scale,true,0.f,ImGui::GetContentRegionAvail().x)){
                dimensionSwitchTargetGroup(g.id);
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip(g.name.c_str(),scale);
            if(activeGrp)ImGui::PopStyleColor();
            ImGui::PopID();
        }
        if(scrollGroups)ImGui::EndChild();
        MenuControls::detailLine(dimensionEditingGroupId>0
            ?"已隐藏该组旧线，提交时仅原位更新当前标注组"
            :"点上方已有组名可只编辑该组（自动隐藏旧线）",scale);
    }

    const bool hasRigs=dimensionModel.hasRigs();
    MenuControls::sectionHeading("标注图层",scale,!dimensionExistingGroups.empty());
    if(dimensionModel.items.empty()){
        MenuControls::detailLine(!dimensionModel.hasRigs()
            ?"直接在画布点起点 → 终点 → 拖动放置即可标注（按 Shift 水平/垂直）"
            :dimensionModel.activeRig().projection==DimensionMath::Projection::Cylinder
            ?"点顶部「一键 Ø+H」或切到「2. 拉标注」在画布拉线"
            :"点顶部「一键 L/W/H」或切到「2. 拉标注」在画布拉线",scale);
    }else{
        const auto& style=dimensionModel.style;
        const bool scroll=dimensionModel.items.size()>7;
        if(scroll)ImGui::BeginChild("##dimension-layers",{width,7*(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.y)});
        const char* axisShort[]={"X","Y","Z","2D"};
        const bool multiRig=dimensionModel.rigs.size()>1;
        int removeIdx=-1;
        ImGuiListClipper rows;
        rows.Begin(int(dimensionModel.items.size()));
        while(rows.Step())for(int i=rows.DisplayStart;i<rows.DisplayEnd;++i){
            const auto& it=dimensionModel.items[i];
            const auto& itemRig=dimensionModel.rigForItem(it);
            const auto g=DimensionMath::computeGeometry(itemRig,it,style);
            ImGui::PushID(it.id);
            const bool sel=(i==dimensionSelected);
            const std::string tag=it.measureKind==1?"":it.measureKind==2?"":std::string(axisShort[std::clamp(it.axis,0,3)])+"  ";
            const std::string rowLabel=(multiRig && it.rigId>0?(itemRig.name+" · "):std::string())+tag+g.displayText;
            requireText(rowLabel);
            const float delW=menuShortcutHeight*scale;
            const float rowW=std::max(40.f*scale,ImGui::GetContentRegionAvail().x-delW-menuDenseGap*scale);
            if(sel)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
            if(MenuControls::button(rowLabel.c_str(),scale,true,0.f,rowW)){
                dimensionSelected=i;dimensionInspector=0;
                if(it.rigId>0 && dimensionModel.findRig(it.rigId))dimensionModel.activeRigId=it.rigId;
                dimensionCustomLabelId=-1;
            }
            if(i==0 || i==1)dimensionButtonBounds(i==0?19:25);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip(rowLabel.c_str(),scale);
            if(sel)ImGui::PopStyleColor();
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::iconButton("##del-item",126,scale,true,0,false,"删除此条标注"))removeIdx=i;
            ImGui::PopID();
        }
        if(scroll)ImGui::EndChild();
        if(removeIdx>=0){
            dimensionCheckpoint();
            dimensionModel.items.erase(dimensionModel.items.begin()+removeIdx);
            if(dimensionSelected>removeIdx)--dimensionSelected;
            if(dimensionSelected>=int(dimensionModel.items.size()))dimensionSelected=int(dimensionModel.items.size())-1;
            dimensionCustomLabelId=-1;
        }
    }

    // 1. Optional 3D Perspective Rigs + Local Saved Presets
    MenuControls::sectionHeading("3D 透视基准体（可选）",scale);
    if(!hasRigs){
        MenuControls::detailLine("当前为直接标注模式（无需建基准体）",scale);
        const float addGap=menuDenseGap*scale;
        const float addW=std::max(40.f*scale,(width-2*addGap)/3.f);
        if(MenuControls::button("＋透视盒",scale,true,0.f,addW)){
            dimensionCheckpoint();
            dimensionModel.addRig(DimensionMath::Projection::PerspectiveBox,dimensionDocSize.x,dimensionDocSize.y);
            dimensionModel.refreshAutoGroupName();
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            dimensionToolMode=0;dimensionPlaceStage=0;
        }
        ImGui::SameLine(0,addGap);
        if(MenuControls::button("＋圆柱体",scale,true,0.f,addW)){
            dimensionCheckpoint();
            dimensionModel.addRig(DimensionMath::Projection::Cylinder,dimensionDocSize.x,dimensionDocSize.y);
            dimensionModel.refreshAutoGroupName();
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            dimensionToolMode=0;dimensionPlaceStage=0;
        }
        ImGui::SameLine(0,addGap);
        if(MenuControls::button("＋轴测",scale,true,0.f,addW)){
            dimensionCheckpoint();
            dimensionModel.addRig(DimensionMath::Projection::OrthoAxes,dimensionDocSize.x,dimensionDocSize.y);
            dimensionModel.refreshAutoGroupName();
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            dimensionToolMode=0;dimensionPlaceStage=0;
        }
    }else{
        int removeRigId=0;
        for(int i=0;i<int(dimensionModel.rigs.size());++i){
            auto& r=dimensionModel.rigs[i];
            ImGui::PushID(1000+r.id);
            const bool isActive=(r.id==dimensionModel.activeRigId);
            const float btnW=menuShortcutHeight*scale;
            const float rowW=std::max(40.f*scale,width-2*btnW-2*menuDenseGap*scale);
            if(MenuControls::iconButton("##rig-vis",r.visible?123:124,scale,true,0,false,r.visible?"隐藏此基准体":"显示此基准体")){
                r.visible=!r.visible;
                dimensionPanelChanged();
            }
            ImGui::SameLine(0,menuDenseGap*scale);
            const std::string label=r.name+" · "+DimensionMath::projectionLabel(r.projection);
            requireText(label);
            if(isActive)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
            if(MenuControls::button(label.c_str(),scale,true,0.f,rowW)){
                dimensionModel.activeRigId=r.id;dimensionSelected=-1;
            }
            if(isActive)ImGui::PopStyleColor();
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::iconButton("##rig-del",126,scale,true,0,false,"删除此基准体（清空后回到直接标注）"))removeRigId=r.id;
            ImGui::PopID();
        }
        if(removeRigId>0){
            dimensionDeleteRig(removeRigId,false);
        }
        // Quick add & manage buttons for additional objects with independent perspectives
        const float addGap=menuDenseGap*scale;
        const float halfW=std::max(40.f*scale,(width-addGap)*0.5f);
        if(MenuControls::button("＋透视盒",scale,true,0.f,halfW)){
            dimensionCheckpoint();
            dimensionModel.addRig(DimensionMath::Projection::PerspectiveBox,dimensionDocSize.x,dimensionDocSize.y);
            dimensionModel.refreshAutoGroupName();
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            dimensionToolMode=0;dimensionPlaceStage=0;
        }
        ImGui::SameLine(0,addGap);
        if(MenuControls::button("＋圆柱体",scale,true,0.f,halfW)){
            dimensionCheckpoint();
            dimensionModel.addRig(DimensionMath::Projection::Cylinder,dimensionDocSize.x,dimensionDocSize.y);
            dimensionModel.refreshAutoGroupName();
            std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
            requireText(dimensionModel.groupName);
            dimensionToolMode=0;dimensionPlaceStage=0;
        }
        if(MenuControls::button("重置当前",scale,true,0.f,halfW)){
            if(dimensionModel.hasRigs()){
                dimensionCheckpoint();
                auto& cur=dimensionModel.activeRig();
                cur.resetForDocument(dimensionDocSize.x,dimensionDocSize.y,cur.projection);
            }
        }
        ImGui::SameLine(0,addGap);
        if(MenuControls::button("删除当前",scale,true,0.f,halfW)){
            if(dimensionModel.hasRigs())dimensionDeleteRig(dimensionModel.activeRig().id,false);
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("删除当前选中的 3D 基准体（快捷键 Delete / 画布右上角 × / 右键菜单）",scale);
    }

    // Local Rig Presets (stored in dimension-rigs.json for cross-document reuse)
    if(dimensionModel.hasRigs()){
        const float saveBtnW=ImGui::CalcTextSize("存为本地基准").x+2*ImGui::GetStyle().FramePadding.x+4*scale;
        const float nameInW=std::max(56.f*scale,width-saveBtnW-menuDenseGap*scale);
        MenuControls::input("##dim-preset-name","预设名（可选）",dimensionPresetNameBuf,sizeof(dimensionPresetNameBuf),MenuControls::Emphasis::Neutral,nameInW);
        ImGui::SameLine(0,menuDenseGap*scale);
        if(MenuControls::button("存为本地基准",scale,true,0.f,saveBtnW)){
            const auto& cur=dimensionModel.activeRig();
            const std::string pname=dimensionPresetNameBuf[0]
                ?std::string(dimensionPresetNameBuf)
                :(cur.name+" · "+DimensionMath::projectionLabel(cur.projection));
            submit("dimension.preset.save",Json{{"name",pname},{"rig",cur.toJson()}});
        }
    }
    if(!dimensionSavedRigs.empty()){
        MenuControls::detailLine("本地基准预设（点击载入到当前画布）",scale);
        std::string deletePresetId;
        for(size_t pi=0;pi<dimensionSavedRigs.size();++pi){
            const auto& sr=dimensionSavedRigs[pi];
            ImGui::PushID(5000+int(pi));
            const float delW=menuShortcutHeight*scale;
            const float rowW=std::max(40.f*scale,width-delW-menuDenseGap*scale);
            const std::string lbl="＋ "+sr.name;
            requireText(lbl);
            if(MenuControls::button(lbl.c_str(),scale,true,0.f,rowW)){
                dimensionCheckpoint();
                if(dimensionModel.addRigFromPreset(sr.rig,sr.name)){
                    dimensionModel.refreshAutoGroupName();
                    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                    requireText(dimensionModel.groupName);
                    dimensionToolMode=0;dimensionPlaceStage=0;
                }
            }
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::iconButton("##preset-del",126,scale,true,0,false,"删除此本地基准预设"))deletePresetId=sr.id;
            ImGui::PopID();
        }
        if(!deletePresetId.empty()){
            submit("dimension.preset.delete",Json{{"id",deletePresetId}});
        }
    }
    if(!dimensionPresetNotice.empty()){
        MenuControls::detailLine(dimensionPresetNotice.c_str(),scale);
    }else{
        MenuControls::detailLine("组内基准随 PSD 保存 · 本地预设跨文档复用",scale);
    }

    // 2. Calibration (Direct 2D Scale OR Active 3D Rig Calibration)
    if(!dimensionModel.hasRigs()){
        MenuControls::sectionHeading("直接标尺（2D 无基准体）",scale);
        const char* unitNames[]={"mm","cm","m","px","in"};
        int uIdx=int(dimensionModel.directRig.unit);
        if(MenuControls::segments("##dim-direct-unit",unitNames,uIdx,scale)){
            dimensionCheckpoint();
            const auto nextUnit=DimensionMath::Unit(uIdx);
            dimensionModel.setDirectScale(nextUnit,dimensionModel.directRig.decimals,
                DimensionMath::DocumentModel::defaultPxPerUnit(nextUnit,dimensionDocRes));
        }
        const char* decNames[]={"整数","1位","2位"};
        if(MenuControls::segments("##dim-direct-dec",decNames,dimensionModel.directRig.decimals,scale)){dimensionPanelChanged();}
        if(dimensionModel.directRig.unit!=DimensionMath::Unit::px){
            double ppu=dimensionModel.directPxPerUnit();
            MenuControls::fieldLabel("像素比例尺",lw);
            if(dimensionNumber("##dim-direct-ppu",ppu,fw,0.05f,0.001,100000.0,"%.3f px/u",scale,3)){
                dimensionModel.setDirectScale(dimensionModel.directRig.unit,dimensionModel.directRig.decimals,ppu);
                dimensionPanelChanged();
            }
            char dpiBuf[64];
            std::snprintf(dpiBuf,sizeof(dpiBuf),"按文档 %.0f DPI 重置",dimensionDocRes);
            requireText(dpiBuf);
            if(MenuControls::button(dpiBuf,scale,true,0.f,width)){
                dimensionCheckpoint();
                dimensionModel.setDirectScale(dimensionModel.directRig.unit,dimensionModel.directRig.decimals,
                    DimensionMath::DocumentModel::defaultPxPerUnit(dimensionModel.directRig.unit,dimensionDocRes));
            }
        }
    }else{
        auto& rig=dimensionModel.activeRig();
        MenuControls::sectionHeading("当前基准体标定",scale);
        const char* unitNames[]={"mm","cm","m","px","in"};
        int uIdx=int(rig.unit);
        if(MenuControls::segments("##dim-unit",unitNames,uIdx,scale)){
            dimensionCheckpoint();
            rig.unit=DimensionMath::Unit(uIdx);
        }
        const char* decNames[]={"整数","1位","2位"};
        if(MenuControls::segments("##dim-dec",decNames,rig.decimals,scale)){dimensionPanelChanged();}

        std::string fmt=std::string("%.")+std::to_string(rig.decimals)+"f "+DimensionMath::unitLabel(rig.unit);

        if(rig.projection==DimensionMath::Projection::Cylinder){
            MenuControls::fieldLabel("底面直径 Ø",lw);
            if(dimensionNumber("##cyl-diam",rig.refLength[0],fw,1.f,0.01,1000000.0,fmt.c_str(),scale,rig.decimals)){
                rig.refLength[1]=rig.refLength[0];dimensionPanelChanged();
            }
            MenuControls::fieldLabel("圆柱高度 H",lw);
            if(dimensionNumber("##cyl-height",rig.refLength[2],fw,1.f,0.01,1000000.0,fmt.c_str(),scale,rig.decimals)){
                dimensionPanelChanged();
            }
            char cylInfo[96];
            std::snprintf(cylInfo,sizeof(cylInfo),"顶/底透视比 %.0f%% · 椭圆扁率 %.0f%%",
                rig.cylTopTaper()*100.0,rig.cylFlatness()*100.0);
            MenuControls::detailLine(cylInfo,scale);
        }else{
            if(rig.projection==DimensionMath::Projection::OrthoAxes){
                if(MenuControls::check("三轴统一比例尺",rig.uniformScale)){dimensionPanelChanged();}
            }
            const char* axisTitles[]={"X 基准长","Y 基准宽","Z 基准高"};
            for(int k=0;k<3;++k){
                const bool lockedAuto=(rig.projection==DimensionMath::Projection::OrthoAxes && rig.uniformScale && k>0);
                ImGui::PushID(k);
                MenuControls::fieldLabel(axisTitles[k],lw);
                ImGui::BeginDisabled(lockedAuto);
                double val=rig.effectiveRefLength(k);
                if(dimensionNumber("##ref-len",val,fw,1.f,0.01,1000000.0,fmt.c_str(),scale,rig.decimals)){
                    rig.refLength[k]=val;dimensionPanelChanged();
                }
                    ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        if(MenuControls::check("显示基准线框",dimensionShowRig)){dimensionPanelChanged();}
        MenuControls::fieldLabel("部件缩放",lw);
        const float halfScaleW=std::max(36.f*scale,(fw-menuDenseGap*scale)*0.5f);
        if(MenuControls::button("－ 缩小",scale,true,0.f,halfScaleW)){
            dimensionCheckpoint();
            rig.scaleAround(rig.center(),0.9);
        }
        ImGui::SameLine(0,menuDenseGap*scale);
        if(MenuControls::button("＋ 放大",scale,true,0.f,halfScaleW)){
            dimensionCheckpoint();
            rig.scaleAround(rig.center(),1.1);
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("等比缩放整个基准体；画布内也可拖中心移动、拖右下角手柄缩放、单击数值输入",scale);
    }

    if(dimensionDraftRestored || !dimensionAutoSaveStatus.empty() || dimensionAutoSaveDirty){
        ImGui::Dummy({0.f,menuDenseGap*scale});
        const char* st=dimensionAutoSaveDirty?"正在实时保存部件修改…":dimensionAutoSaveStatus.c_str();
        MenuControls::detailLine(st,scale);
        if(MenuControls::button(dimensionEditingGroupId>0?"丢弃草稿并还原原稿":"清空暂存草稿",scale,true,0.f,width)){
            dimensionDiscardDraft();
        }
    }

    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawDimensionFont(float width,float scale){
    auto& id=dimensionModel.style.fontPS;
    const auto found=fontById.find(id);
    const bool known=found!=fontById.end();
    const auto label=known?fonts[found->second].family:(id.empty()?std::string("默认字体"):id);
    requireText(label);
    MenuControls::fieldLabel("字体",ImGui::CalcTextSize("自定义字").x+menuControlPadding*scale);
    bool opened=false;
    const int pick=MenuControls::listChoice("##dim-face",label.c_str(),families,&fontFilter,&opened,nullptr,{},scale,
        pending?"正在读取字体…":"点此重新读取字体","搜索字体");
    if(opened && !pending && fonts.empty() && !fontsRequested){
        if(!restoreCachedFonts()){fontsRequested=true;submit("text.fonts",Json{{"revision",revision}});}
    }
    if(!opened && !pending && fonts.empty())fontsRequested=false;
    if(pick>=0 && families[pick].second!=id){
        dimensionCheckpoint();
        id=families[pick].second;
        const auto& faces=familyFaces.at(families[pick].first);
        for(const auto& f:faces)if(f.first=="Regular" || f.first=="常规"){id=f.second;break;}
    }
    const auto current=fontById.find(id);
    if(current!=fontById.end()){
        const auto& face=fonts[current->second];
        const auto& variant=familyFaces.at(face.family);
        requireText(face.style);
        MenuControls::fieldLabel("字形",ImGui::CalcTextSize("自定义字").x+menuControlPadding*scale);
        int row=MenuControls::listChoice("##dim-variant",face.style.empty()?id.c_str():face.style.c_str(),
            variant,&faceFilter,nullptr,nullptr,{},scale,"无其他字形","搜索字形",id.c_str());
        if(row>=0 && id!=variant[row].second){dimensionCheckpoint();id=variant[row].second;}
    }
    if(!id.empty()){
        if(!known && !fonts.empty())MenuControls::detailLine("字体目录中未找到该字体",scale,0,true);
        if(MenuControls::button("恢复默认字体",scale,true,0,width)){dimensionCheckpoint();id.clear();}
    }
}

inline void MenuToolsPanel::drawDimensionRightPanel(float scale,float width,bool canEdit){
    auto& style=dimensionModel.style;
    const float lw=ImGui::CalcTextSize("自定义字").x+menuControlPadding*scale;
    const float fw=std::max(56.f*scale,width-lw-menuPanelGap*scale);
    ImGui::BeginDisabled(!canEdit);

    if(dimensionEllipse.active){
        auto& guide=dimensionEllipse.guide;
        MenuControls::sectionHeading("椭圆测量",scale,false);
        const float gap=menuDenseGap*scale, half=(width-gap)*.5f;
        ImGui::BeginDisabled(dimensionEllipse.drag>=0);
        if(MenuControls::button("正圆",scale,true,0,half))guide.depth=guide.radius.length();
        ImGui::SameLine(0,gap);
        if(MenuControls::button("交换轴",scale,true,0,half)){
            const auto other=guide.crossRadius();
            guide.depth=guide.radius.length();guide.radius=other;
        }
        double diameter=guide.radius.length()*2., height=guide.depth*2.;
        MenuControls::fieldLabel("测量轴",lw);
        if(dimensionNumber("##ellipse-width",diameter,fw,1.,2.,200000.,"%.1f px",scale,1))
            guide.radius=guide.radius.normalized()*(diameter*.5);
        MenuControls::fieldLabel("垂直轴",lw);
        if(dimensionNumber("##ellipse-depth",height,fw,1.,2.,200000.,"%.1f px",scale,1))guide.depth=height*.5;
        double angle=DimensionMath::directionDegrees(guide.radius);
        MenuControls::fieldLabel("旋转",lw);
        if(dimensionNumber("##ellipse-angle",angle,fw,.1,-180.,180.,"%.1f°",scale,1))
            guide.radius=DimensionMath::directionFromDegrees(angle)*guide.radius.length();
        const bool diameterChosen=MenuControls::button("Ø 直径",scale,true,0,half);
        dimensionButtonBounds(6);
        ImGui::SameLine(0,gap);
        const bool radiusChosen=MenuControls::button("R 半径",scale,true,0,half);
        dimensionButtonBounds(7);
        ImGui::EndDisabled();
        if(diameterChosen || radiusChosen)dimensionPlaceEllipse(diameterChosen?1:2);
        if(MenuControls::button("取消椭圆",scale,false,0,width))dimensionEllipse={};
        ImGui::TextWrapped("拖动圆心移动，蓝点调整测量轴和方向，青色点调节垂直轴。在轮廓外拖动重画，按住 Shift 画正圆。");
        ImGui::TextWrapped("只写入尺寸标注，辅助椭圆可重新调整。");
        ImGui::EndDisabled();
        return;
    }
    // Compact, always visible choices. Keep fonts and user-defined rigs searchable.
    auto choices=[&](const char* id,const char* const* labels,int count,int columns,int current){
        ImGui::PushID(id);
        int chosen=-1;
        const float gap=menuDenseGap*scale;
        for(int i=0;i<count;i++){
            const int col=i%columns, cells=std::min(columns,count-i+col);
            if(col)ImGui::SameLine(0,gap);
            const bool selected=i==current;
            if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            if(MenuControls::button(labels[i],scale,false,0,(width-(cells-1)*gap)/cells))chosen=i;
            if(selected)ImGui::PopStyleColor();
        }
        ImGui::PopID();
        return chosen;
    };
    if(dimensionModel.items.size()>128){
        const char* modes[]={"独立文字","快速轮廓"};
        const int pick=choices("##dimension-output",modes,2,2,dimensionModel.compactLabels?1:0);
        if(pick>=0 && (pick==1)!=dimensionModel.compactLabels){
            dimensionCheckpoint();
            dimensionModel.compactLabels=pick==1;
        }
        ImGui::TextWrapped(dimensionModel.compactLabels?
            "数字转矢量，可在标注工具中改。特殊字体保留文字层。":"每条尺寸保留文字层，写入较慢。");
    }
    auto layoutControls=[&](DimensionMath::Item* item){
        using Layout=DimensionMath::LabelLayout;
        using Side=DimensionMath::LabelSide;
        const char* labels[]={"自动","外翻","端外","引线","居中","跟随整组"};
        const bool inherit=item && !item->labelFit;
        auto fit=item?item->labelFit.value_or(style.labelFit):style.labelFit;
        const int current=inherit?5:int(fit.layout);
        ImGui::PushID(item?"dim-item-layout":"dim-group-layout");
        MenuControls::detailLine(item?"本条排布":"整组排布",scale);
        const int pick=choices("##placement",labels,item?6:5,item||width<220*scale?3:5,current);
        if(pick>=0 && pick!=current){
            dimensionCheckpoint();
            if(item && pick==5)item->labelFit.reset();
            else{
                fit.layout=Layout(pick);
                if(item)item->labelFit=fit;
                else style.labelFit=fit;
            }
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("自动按文字、箭头和主线长度选排法。手动选择后固定使用。端线、斜线和圆点保持原样。",scale);
        if((!item || item->labelFit) && (fit.layout==Layout::End || fit.layout==Layout::Leader)){
            const char* sides[]={"自动","左端","右端"};
            int side=int(fit.side);
            MenuControls::fieldLabel("文字位置",lw);
            if(MenuControls::segments("##side",sides,side,scale)){
                dimensionCheckpoint();
                if(item)item->labelFit->side=Side(side);
                else style.labelFit.side=Side(side);
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("自动优先放在画布内。竖线的左端对应上端，右端对应下端。",scale);
        }
        ImGui::PopID();
    };

    {
        MenuControls::sectionHeading("当前标注",scale,false);
        if(dimensionSelected>=0 && dimensionSelected<int(dimensionModel.items.size())){
            auto& it=dimensionModel.items[dimensionSelected];
            if(dimensionCustomLabelId!=it.id){
                std::snprintf(dimensionCustomLabelBuf,sizeof(dimensionCustomLabelBuf),"%s",it.customLabel.c_str());
                dimensionCustomLabelId=it.id;
            }
            MenuControls::fieldLabel("实际尺寸",lw);
            const bool enterActual=MenuControls::input("##dim-custom-lbl","185 或 18.5 cm",dimensionCustomLabelBuf,sizeof(dimensionCustomLabelBuf),MenuControls::Emphasis::Neutral,fw);
            if(ImGui::IsItemEdited()){
                it.customLabel=dimensionCustomLabelBuf;
                dimensionPanelChanged();
            }
            if((enterActual || ImGui::IsItemDeactivatedAfterEdit()) && it.customLabel!=dimensionCustomLabelBuf){
                it.customLabel=dimensionCustomLabelBuf;
                dimensionPanelChanged();
            }
            double typedActual=0.0;
            if(DimensionMath::parseBarePositiveNumber(dimensionCustomLabelBuf,typedActual)){
                if(MenuControls::button("按此实际尺寸标定比例尺",scale,true,0.f,width)){
                    dimensionCalibrateFromItem(dimensionSelected,typedActual);
                }
            }
            const char* kindNames[]={"长度","Ø 直径","R 半径"};
            int kind=it.measureKind;
            if(MenuControls::segments("##dim-mkind",kindNames,kind,scale)){
                if(it.ellipseRatio>0 && kind)DimensionMath::EllipseGuide::fromItem(it).measure(it,kind);
                else{it.measureKind=kind;it.ellipseRatio=0;}
                dimensionPanelChanged();
            }
            if(it.ellipseRatio>0 && MenuControls::button("调整椭圆",scale,true,0,width))
                dimensionStartEllipse(dimensionSelected);
            layoutControls(&it);
            MenuControls::sectionHeading("角度与方向",scale);
            ImGui::PushID(it.id);
            if(!it.rigId){
                double angle=DimensionMath::directionDegrees(it.p2-it.p1);
                MenuControls::fieldLabel("主线角度",lw);
                if(dimensionNumber("##dim-main-angle",angle,fw,.05f,-180.,180.,"%.2f°",scale,2)){
                    DimensionMath::rotateDirectDimension(it,angle);
                    dimensionPanelChanged();
                }
            }
            const auto& faceRig=dimensionModel.rigForItem(it);
            double faceAngle=DimensionMath::directionDegrees(DimensionMath::computeGeometry(faceRig,it,dimensionModel.style).extDirUsed);
            MenuControls::fieldLabel("引出角度",lw);
            if(dimensionNumber("##dim-face-angle",faceAngle,fw,.05f,-180.,180.,"%.2f°",scale,2)){
                const auto ray=DimensionMath::directionFromDegrees(faceAngle);
                if(std::abs(ray.cross((it.p2-it.p1).normalized()))>=1e-6){
                    DimensionMath::adjustItemFaceFromPointer(faceRig,it,(it.p1+it.p2)*.5+ray*100.,true,true);
                    dimensionPanelChanged();
                }
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("拖动菱形自由调角度，Shift 吸附，Alt 微调。引出线不能与主线重合",scale);
            ImGui::PopID();
            // Per-item perspective rig selector (shown whenever at least 1 3D rig exists!)
            if(dimensionModel.hasRigs()){
                MenuControls::fieldLabel("所属基准",lw);
                std::vector<std::pair<std::string,std::string>> rigs;
                int current=int(dimensionModel.rigs.size());
                for(const auto& rig:dimensionModel.rigs){
                    if(it.rigId==rig.id)current=int(rigs.size());
                    rigs.emplace_back(rig.name,std::to_string(rig.id));
                }
                rigs.emplace_back("独立 2D","0");
                const int pick=MenuControls::listChoice("##dim-item-rig",rigs[current].first.c_str(),rigs,nullptr,nullptr,nullptr,{},scale,
                                                        "","",nullptr,{},fw);
                if(pick>=0 && pick!=current){
                    dimensionCheckpoint();
                    it.rigId=pick<int(dimensionModel.rigs.size())?dimensionModel.rigs[pick].id:0;
                    if(it.rigId)it.ellipseRatio=0;
                    if(!it.rigId){it.axis=3;it.extAxis=3;it.customExt=false;}
                    else{
                        dimensionModel.activeRigId=it.rigId;
                        const auto& nextR=dimensionModel.rigForItem(it);
                        it.axis=nextR.nearestAxis(it.p1,it.p2,0.75);
                        it.extAxis=nextR.defaultExtAxis(it.axis);
                        it.customExt=false;
                    }
                }
            }
            // Parallel reference face selector (XY / XZ / YZ / Free angle)
            if(it.rigId!=0){
                const auto& ir=dimensionModel.rigForItem(it);
                if(ir.projection!=DimensionMath::Projection::Cylinder){
                    const char* planeNames[]={"XY面","XZ面","YZ面","斜面"};
                    int pIdx=it.customExt?3:
                        ((it.axis==0 && it.extAxis==1)||(it.axis==1 && it.extAxis==0))?0:
                        ((it.axis==0 && it.extAxis==2)||(it.axis==2 && it.extAxis==0))?1:
                        ((it.axis==1 && it.extAxis==2)||(it.axis==2 && it.extAxis==1))?2:3;
                    if(MenuControls::segments("##dim-item-plane",planeNames,pIdx,scale)){
                        dimensionCheckpoint();
                        if(pIdx==3){
                            it.customExt=true;
                            it.customExtDir=ir.axisDirectionAt(it.extAxis<3?it.extAxis:2,(it.p1+it.p2)*0.5);
                        }else{
                            it.customExt=false;
                            if(pIdx==0){it.extAxis=(it.axis==0)?1:0;if(it.axis==2)it.axis=0;}
                            else if(pIdx==1){it.extAxis=(it.axis==0)?2:0;if(it.axis==1)it.axis=0;}
                            else{it.extAxis=(it.axis==1)?2:1;if(it.axis==0)it.axis=1;}
                        }
                    }
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                        MenuControls::tip("一键切换平行面，拖菱形自由调角度，Shift 吸附，Alt 微调",scale);
                }
            }
            if(MenuControls::button("反转外拉方向",scale,true)){dimensionCheckpoint();it.offset=-it.offset;}
            if(it.rigId!=0){
                ImGui::SameLine();
                if(MenuControls::button("切换引出轴",scale,true)){
                    dimensionCheckpoint();
                    it.customExt=false;
                    if(it.axis<3){
                        const int c1=(it.axis+1)%3,c2=(it.axis+2)%3;
                        it.extAxis=(it.extAxis==c1)?c2:c1;
                    }
                }
            }
        }else{
            MenuControls::detailLine("在画布拉线或选中一条标注",scale);
        }
    }
    auto editInk=[&](const char* name,const char* id,DimensionMath::Ink& ink,bool reset=false){
        MenuControls::fieldLabel(name,lw);
        float col[3]={ink[0]/255.f,ink[1]/255.f,ink[2]/255.f};
        const float reserve=ImGui::GetFrameHeight()*(reset?2:1)+ImGui::GetStyle().ItemSpacing.x*(reset?2:1);
        const float hexW=std::max(40.f*scale,std::min(editorColors.hexWidth(),ImGui::GetContentRegionAvail().x-reserve));
        if(!editorColor(id,col,false,nullptr,hexW))return false;
        for(int c=0;c<3;++c)ink[c]=std::clamp(int(std::lround(col[c]*255.f)),0,255);
        return true;
    };
    auto overrideInk=[&](const char* label,const char* key,std::optional<DimensionMath::Ink>& ink,DimensionMath::Ink automatic){
        auto color=ink.value_or(automatic);
        ImGui::PushID(key);
        if(editInk(label,"##ink",color,true)){dimensionCheckpoint();ink=color;}
        ImGui::SameLine();
        ImGui::BeginDisabled(!ink);
        if(MenuControls::iconButton("恢复自动颜色",88,scale)){dimensionCheckpoint();ink.reset();}
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    const DimensionMath::Item sample=dimensionModel.items.empty()?DimensionMath::Item{}:
        dimensionModel.items[std::clamp(dimensionSelected,0,int(dimensionModel.items.size())-1)];
    const auto colors=DimensionMath::computeGeometry(dimensionModel.rigForItem(sample),sample,style);
    {
        MenuControls::sectionHeading("整组预设",scale);
        // One-click cohesive drafting style presets (CAD / E-commerce / Architectural / Capsule / Reference Dashed)
        {
            const double base=std::clamp(std::min(double(dimensionDocSize.x),double(dimensionDocSize.y))/800.0,0.6,4.0);
            const char* presetLabels[]={"工程","极简","建筑","醒目胶囊","参考虚线"};
            const float pGap=menuDenseGap*scale;
            const float pRow1W=std::max(44.f*scale,(width-2*pGap)/3.f);
            const float pRow2W=std::max(54.f*scale,(width-pGap)/2.f);
            for(int pi=0;pi<5;++pi){
                if(pi==1 || pi==2 || pi==4)ImGui::SameLine(0,pGap);
                const float bw=(pi<3)?pRow1W:pRow2W;
                if(MenuControls::button(presetLabels[pi],scale,true,0.f,bw)){
                    dimensionCheckpoint();
                    if(pi==0){ // CAD 工程
                        style.arrow=DimensionMath::ArrowStyle::SolidArrow;
                        style.lineStyle=DimensionMath::LineStyle::Solid;
                        style.textBadge=DimensionMath::TextBadge::None;
                        style.textBold=false;
                        style.textBreakLine=true;
                        style.textOrientation=DimensionMath::TextOrientation::FaceAligned;
                        style.textHorizontal=false;
                        style.strokeWidth=std::round(std::clamp(1.25*base,1.0,6.0)*2.0)/2.0;
                        style.arrowSize=std::round(std::clamp(15.0*base,10.0,56.0));
                        style.extGap=std::round(std::clamp(5.0*base,3.0,24.0));
                        style.extOvershoot=std::round(std::clamp(7.0*base,4.0,28.0));
                    }else if(pi==1){ // 电商极简
                        style.arrow=DimensionMath::ArrowStyle::Dot;
                        style.lineStyle=DimensionMath::LineStyle::Solid;
                        style.textBadge=DimensionMath::TextBadge::Light;
                        style.textBold=true;
                        style.textBreakLine=true;
                        style.textOrientation=DimensionMath::TextOrientation::Horizontal;
                        style.textHorizontal=true;
                        style.axisColorCoding=false;
                        style.color={30,34,41};
                        style.strokeWidth=std::round(std::clamp(1.5*base,1.0,6.0)*2.0)/2.0;
                        style.arrowSize=std::round(std::clamp(13.0*base,9.0,48.0));
                        style.extGap=std::round(std::clamp(6.0*base,3.0,24.0));
                        style.extOvershoot=std::round(std::clamp(6.0*base,3.0,24.0));
                    }else if(pi==2){ // 建筑斜线
                        style.arrow=DimensionMath::ArrowStyle::Slash;
                        style.lineStyle=DimensionMath::LineStyle::Solid;
                        style.textBadge=DimensionMath::TextBadge::None;
                        style.textBold=false;
                        style.textBreakLine=false;
                        style.textOrientation=DimensionMath::TextOrientation::FaceAligned;
                        style.textHorizontal=false;
                        style.strokeWidth=std::round(std::clamp(1.5*base,1.0,6.0)*2.0)/2.0;
                        style.arrowSize=std::round(std::clamp(14.0*base,10.0,52.0));
                        style.extGap=std::round(std::clamp(5.0*base,3.0,24.0));
                        style.extOvershoot=std::round(std::clamp(11.0*base,6.0,36.0));
                    }else if(pi==3){ // 醒目胶囊
                        style.arrow=DimensionMath::ArrowStyle::SolidArrow;
                        style.lineStyle=DimensionMath::LineStyle::Solid;
                        style.textBadge=DimensionMath::TextBadge::Accent;
                        style.textBold=true;
                        style.textBreakLine=true;
                        style.textOrientation=DimensionMath::TextOrientation::Horizontal;
                        style.textHorizontal=true;
                        style.axisColorCoding=false;
                        style.color={232,69,60};
                        style.strokeWidth=std::round(std::clamp(2.0*base,1.5,8.0)*2.0)/2.0;
                        style.arrowSize=std::round(std::clamp(16.0*base,11.0,58.0));
                        style.extGap=std::round(std::clamp(5.0*base,3.0,24.0));
                        style.extOvershoot=std::round(std::clamp(8.0*base,4.0,28.0));
                    }else{ // 参考虚线
                        style.arrow=DimensionMath::ArrowStyle::OpenArrow;
                        style.lineStyle=DimensionMath::LineStyle::Dashed;
                        style.textBadge=DimensionMath::TextBadge::None;
                        style.textBold=false;
                        style.textBreakLine=true;
                        style.textOrientation=DimensionMath::TextOrientation::FaceAligned;
                        style.textHorizontal=false;
                        style.strokeWidth=std::round(std::clamp(1.25*base,1.0,6.0)*2.0)/2.0;
                        style.arrowSize=std::round(std::clamp(14.0*base,10.0,52.0));
                        style.extGap=std::round(std::clamp(5.0*base,3.0,24.0));
                        style.extOvershoot=std::round(std::clamp(7.0*base,4.0,28.0));
                    }
                }
            }
        }
        MenuControls::sectionHeading("线条与箭头",scale);
        const char* lineNames[]={"实线","虚线","点划线"};
        int lineIdx=int(style.lineStyle);
        MenuControls::fieldLabel("线型",lw);
        if(MenuControls::segments("##dim-line-style",lineNames,lineIdx,scale)){
            style.lineStyle=DimensionMath::LineStyle(lineIdx);dimensionPanelChanged();
        }
        const char* arrows[]={"实心","空心","端线","斜线","圆点","菱形","空圆"};
        const int arrowIdx=int(style.arrow);
        const int pick=choices("##dim-arrow",arrows,7,width<205*scale?3:4,arrowIdx);
        if(pick>=0 && pick!=arrowIdx){
            dimensionCheckpoint();style.arrow=DimensionMath::ArrowStyle(pick);
        }
        MenuControls::fieldLabel("线宽",lw);
        if(dimensionNumber("##dim-sw",style.strokeWidth,fw,0.25f,0.5,30.0,"%.1f px",scale,1))dimensionPanelChanged();
        MenuControls::fieldLabel("箭头大小",lw);
        if(dimensionNumber("##dim-as",style.arrowSize,fw,0.5f,4.0,64.0,"%.0f px",scale,0))dimensionPanelChanged();
        MenuControls::fieldLabel("延长出头",lw);
        if(dimensionNumber("##dim-ov",style.extOvershoot,fw,0.5f,0.0,60.0,"%.0f px",scale,0))dimensionPanelChanged();
        MenuControls::sectionHeading("线条颜色",scale);
        if(MenuControls::check("按轴自动分色",style.axisColorCoding))dimensionPanelChanged();
        if(style.axisColorCoding){
            const char* axes[]={"X 轴","Y 轴","Z 轴","2D","直径半径"};
            for(int k=0;k<5;++k)if(editInk(axes[k],axes[k],style.axisInks[k]))dimensionPanelChanged();
        }else{
            if(editInk("标注线","##dim-color",style.color))dimensionPanelChanged();
            // Quick 6-color swatch strip (Red, Ink Black, White, Drafting Blue, Orange, Green)
            static constexpr std::array<std::array<int,3>,6> swatches{{
                {232,69,60},{30,34,41},{250,250,250},{43,127,255},{242,138,48},{47,184,102}
            }};
            const float swGap=menuDenseGap*scale;
            const float swH=16.f*scale;
            const float swW=std::max(16.f*scale,(width-5*swGap)/6.f);
            auto& dl=*ImGui::GetWindowDrawList();
            for(int si=0;si<6;++si){
                if(si>0)ImGui::SameLine(0,swGap);
                ImGui::PushID(6100+si);
                const ImVec2 p0=ImGui::GetCursorScreenPos();
                if(ImGui::InvisibleButton("##sw",{swW,swH})){
                    dimensionCheckpoint();
                    style.color=swatches[si];
                }
                const bool activeSw=(style.color==swatches[si]);
                const ImU32 fill=ImGui::ColorConvertFloat4ToU32({swatches[si][0]/255.f,swatches[si][1]/255.f,swatches[si][2]/255.f,1.f});
                dl.AddRectFilled(p0,{p0.x+swW,p0.y+swH},fill,3.f*scale);
                dl.AddRect(p0,{p0.x+swW,p0.y+swH},
                    activeSw?ImGui::GetColorU32(ImGuiCol_CheckMark):ImGui::GetColorU32(ImGuiCol_Border),
                    3.f*scale,0,(activeSw?2.f:1.f)*scale);
                ImGui::PopID();
            }
        }
        overrideInk("箭头","arrow",style.arrowInk,colors.effectiveColor);
    }
    {
        MenuControls::sectionHeading("字体与颜色",scale);
        drawDimensionFont(width,scale);
        MenuControls::fieldLabel("字号",lw);
        if(dimensionNumber("##dim-fs",style.fontSize,fw,1.f,8.0,200.0,"%.0f px",scale,0))dimensionPanelChanged();
        overrideInk("文字","text",style.textInk,colors.textColor);
        MenuControls::sectionHeading("排布",scale);
        const char* textOriNames[]={"水平","平行线","贴合面"};
        int oriIdx=int(style.textOrientation);
        layoutControls(nullptr);
        MenuControls::fieldLabel("文字方向",lw);
        if(MenuControls::segments("##dim-text-ori",textOriNames,oriIdx,scale)){
            style.textOrientation=DimensionMath::TextOrientation(oriIdx);
            style.textHorizontal=(style.textOrientation==DimensionMath::TextOrientation::Horizontal);
            dimensionPanelChanged();
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("贴合面：文字自动随标注线与所在 3D 平行面旋转斜切（PS 原生可编辑文字）",scale);
        if(MenuControls::check("断开主线",style.textBreakLine))dimensionPanelChanged();
        ImGui::SameLine(0,menuPanelGap*scale);
        if(MenuControls::check("加粗文字",style.textBold))dimensionPanelChanged();
        MenuControls::sectionHeading("文字底色",scale);
        const char* badgeNames[]={"无底","白底","黑底","胶囊"};
        int badgeIdx=int(style.textBadge);
        if(MenuControls::segments("##dim-text-badge",badgeNames,badgeIdx,scale)){
            style.textBadge=DimensionMath::TextBadge(badgeIdx);dimensionPanelChanged();
        }
        if(style.textBadge!=DimensionMath::TextBadge::None){
            overrideInk("底色","badge",style.badgeInk,colors.badgeFillColor);
            overrideInk("底框","border",style.borderInk,colors.hasBadgeStroke?colors.badgeStrokeColor:colors.effectiveColor);
        }
    }

    {
        MenuControls::sectionHeading("绘制",scale);
        MenuControls::check("放置后输入实际尺寸",dimensionPromptOnPlace);
        const float half=(width-menuDenseGap*scale)*.5f;
        ImGui::BeginDisabled(dimensionModel.items.empty() || dimensionDragKind!=0 || dimensionPlaceStage!=0);
        if(MenuControls::button(dimensionPerspectiveMode?"完成透视":"调整透视",scale,true,0,half)){
            dimensionPerspectiveMode=!dimensionPerspectiveMode;
            dimensionTextClickPending=false;dimensionCorner=-1;
        }
        ImGui::SameLine(0,menuDenseGap*scale);
        ImGui::BeginDisabled(!dimensionModel.perspective.enabled);
        if(MenuControls::button("重置透视",scale,true,0,half)){
            dimensionCheckpoint();dimensionModel.perspective={};
            dimensionPerspectiveMode=false;dimensionCorner=-1;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if(dimensionModel.hasRigs()){
            const auto& rig=dimensionModel.activeRig();
            if(rig.projection==DimensionMath::Projection::Cylinder){
                const char* cylLocks[]={"自动","Ø 直径","H 高度","2D"};
                int cLock=dimensionAxisLock==0?0:dimensionAxisLock==1?1:dimensionAxisLock==3?2:3;
                if(MenuControls::segments("##dim-cyl-lock",cylLocks,cLock,scale)){
                    dimensionAxisLock=cLock==0?0:cLock==1?1:cLock==2?3:4;
                }
            }else{
                const char* lockNames[]={"自动","X","Y","Z","2D"};
                if(MenuControls::segments("##dim-lock",lockNames,dimensionAxisLock,scale)){}
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("拉尺寸时的轴向吸附：A 自动 · X/Y/Z 锁轴 · D 自由 2D",scale);
        }

        MenuControls::sectionHeading("图层组",scale);
        if(!dimensionModel.groupUid.empty()){
            const std::string shortUid=dimensionModel.groupUid.size()>8
                ?dimensionModel.groupUid.substr(dimensionModel.groupUid.size()-8)
                :dimensionModel.groupUid;
            const std::string uidHint="自动唯一组名 #"+shortUid
                +(dimensionEditingGroupId>0?" · 原位更新":(style.placeInSizeGroup?" · 写入至 SIZE 组":" · 顶层新建"));
            requireText(uidHint);
            MenuControls::detailLine(uidHint.c_str(),scale);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip(dimensionModel.groupName.c_str(),scale);
        }
        ImGui::BeginDisabled(dimensionEditingGroupId>0);
        if(MenuControls::check("放入 SIZE 组",style.placeInSizeGroup)){dimensionPanelChanged();}
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip(dimensionEditingGroupId>0
                ?"原位更新保持该组当前所在位置"
                :"新建标注默认放入顶层 SIZE 组，与 151500px 导出工具直接衔接",scale);
        ImGui::SameLine(0,menuPanelGap*scale);
        if(MenuControls::check("只锁父组",style.autoLockGroup)){dimensionPanelChanged();}
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("写入后只锁定 SIZE 父组，标注子组不单独加锁；没有 SIZE 父组时不加锁",scale);
    }
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawStandaloneDimension(float scale,float gap,float h,ImU32 pasteboardColor,bool available,bool hostForeground,
                                                    bool toolbarInTitle,ImVec2 titleStart,float windowButtonsX,float titleHeight){
    dimensionQA={};
    if(revision.empty()){
        if(!error.empty()){
            ImGui::TextWrapped("%s",error.c_str());
            ImGui::BeginDisabled(pending || !available);
            if(MenuControls::button("重新读取画布",scale)){
                error.clear();canvasMessage.clear();canvasState=CanvasState::idle;
                submit("dimension.read",Json::object());
            }
            ImGui::EndDisabled();
        }else ImGui::TextUnformatted("正在读取 Photoshop 画布与标注状态…");
        return;
    }
    if(dimensionEditGesture!=ImGui::GetActiveID())dimensionEditGesture=0;
    if(!dimensionLastFrame && !dimensionDragKind && dimensionCorner<0)dimensionLastFrame=dimensionModel;
    const float iconWidth=figmaDisplayIconWidth*scale;
    const float toolbarHeight=figmaDisplayWidgetHeight*scale;
    const bool hasRigs=dimensionModel.hasRigs();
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
        const auto joinToolbar=[&](float w,bool divider=true){
            recordFirstRow();
            const auto prev=ImGui::GetItemRectMax();
            const bool first=ImGui::GetItemRectMin().y<toolbarStart.y+toolbarHeight;
            const float toolbarEnd=toolbarInTitle && first?windowButtonsX-titleHeight-gap:fullEnd;
            if(prev.x+gap+w>toolbarEnd)return;
            ImGui::SameLine(0,gap);
            if(divider){
                const auto at=ImGui::GetCursorScreenPos();
                const float x=at.x-gap*.5f;
                ImGui::GetWindowDrawList()->AddLine({x,at.y+menuCompactGap*scale},{x,at.y+toolbarHeight-menuCompactGap*scale},
                    ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
            }
        };
        ImGui::PushID("##dimension-toolbar");
        ImGui::BeginDisabled(dimensionEllipse.active);
        if(!hasRigs){
            ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
            MenuControls::button("直接标注",scale,false,toolbarHeight);
            ImGui::PopStyleColor();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("无需建 3D 基准体，直接在画布拉线标注；需要透视时点右侧「＋透视盒 / ＋圆柱 / ＋轴测」",scale);
            const float add3W=ImGui::CalcTextSize("＋透视盒＋圆柱＋轴测").x+6*ImGui::GetStyle().FramePadding.x+2*menuDenseGap*scale;
            joinToolbar(add3W);
            ImGui::BeginGroup();
            if(MenuControls::button("＋透视盒",scale,false,toolbarHeight)){
                dimensionCheckpoint();
                dimensionModel.addRig(DimensionMath::Projection::PerspectiveBox,dimensionDocSize.x,dimensionDocSize.y);
                dimensionModel.refreshAutoGroupName();
                std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                requireText(dimensionModel.groupName);
                dimensionToolMode=0;dimensionPlaceStage=0;
            }
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::button("＋圆柱",scale,false,toolbarHeight)){
                dimensionCheckpoint();
                dimensionModel.addRig(DimensionMath::Projection::Cylinder,dimensionDocSize.x,dimensionDocSize.y);
                dimensionModel.refreshAutoGroupName();
                std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                requireText(dimensionModel.groupName);
                dimensionToolMode=0;dimensionPlaceStage=0;
            }
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::button("＋轴测",scale,false,toolbarHeight)){
                dimensionCheckpoint();
                dimensionModel.addRig(DimensionMath::Projection::OrthoAxes,dimensionDocSize.x,dimensionDocSize.y);
                dimensionModel.refreshAutoGroupName();
                std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                requireText(dimensionModel.groupName);
                dimensionToolMode=0;dimensionPlaceStage=0;
            }
            dimensionButtonBounds(20);
            ImGui::EndGroup();
        }else{
            auto& activeRig=dimensionModel.activeRig();
            // Mode switcher directly visible in the top bar: Perspective Box | Cylinder | Ortho
            const char* projNames[]={"透视盒","圆柱","轴测"};
            int projUi=activeRig.projection==DimensionMath::Projection::PerspectiveBox?0:
                       activeRig.projection==DimensionMath::Projection::Cylinder?1:2;
            if(MenuControls::segments("##dim-top-proj",projNames,projUi,scale,true)){
                dimensionCheckpoint();
                const auto nextProj=projUi==0?DimensionMath::Projection::PerspectiveBox:
                                    projUi==1?DimensionMath::Projection::Cylinder:DimensionMath::Projection::OrthoAxes;
                if(nextProj!=activeRig.projection){
                    activeRig.resetForDocument(dimensionDocSize.x,dimensionDocSize.y,nextProj);
                    dimensionModel.refreshAutoGroupName();
                    std::snprintf(dimensionGroupNameBuf,sizeof(dimensionGroupNameBuf),"%s",dimensionModel.groupName.c_str());
                    requireText(dimensionModel.groupName);
                    dimensionToolMode=0;dimensionPlaceStage=0;
                }
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("切换当前基准体类型：透视盒（7点消失点）· 圆柱（底/顶透视椭圆）· 轴测三轴",scale);

            const float stepW=ImGui::CalcTextSize("1. 调基准2. 拉标注").x+4*ImGui::GetStyle().FramePadding.x+4*scale;
            joinToolbar(stepW);
            const char* stepLabels[]={"1. 调基准","2. 拉标注"};
            if(MenuControls::segments("##dim-step",stepLabels,dimensionToolMode,scale,true)){dimensionPlaceStage=0;}

            const bool isCyl=activeRig.projection==DimensionMath::Projection::Cylinder;
            const char* quickLabel=isCyl?"一键 Ø+H":"一键 L/W/H";
            const float triadW=ImGui::CalcTextSize(quickLabel).x+2*ImGui::GetStyle().FramePadding.x;
            joinToolbar(triadW);
            const bool fits=dimensionModel.canAdd(isCyl?2:3);
            ImGui::BeginDisabled(!fits);
            if(MenuControls::button(quickLabel,scale,false,toolbarHeight)){
                dimensionCheckpoint();
                const double off=std::max(32.0,std::min(double(dimensionDocSize.x),double(dimensionDocSize.y))*0.055);
                auto generated=DimensionMath::generateTriadDimensions(activeRig,dimensionModel.nextId,off);
                for(auto& item:generated)dimensionModel.items.push_back(std::move(item));
                dimensionSelected=int(dimensionModel.items.size())-1;
                dimensionToolMode=1;
            }
            dimensionButtonBounds(21);
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
                MenuControls::tip(!fits?"本组剩余条数不足，请新建标注组":isCyl?"根据当前圆柱一键生成底面直径 Ø 与高度 H 标注":"根据当前基准体一键生成长、宽、高三条标注",scale);
        }

        ImGui::EndDisabled();
        joinToolbar(ImGui::CalcTextSize("椭圆测量").x+2*ImGui::GetStyle().FramePadding.x);
        ImGui::BeginDisabled(!available || !hostForeground || pending || dimensionDragKind ||
                             (!dimensionEllipse.active && !dimensionModel.canAdd()));
        if(MenuControls::button(dimensionEllipse.active?"取消椭圆":"椭圆测量",scale,false,toolbarHeight)){
            if(dimensionEllipse.active)dimensionEllipse={};
            else dimensionStartEllipse(-1);
        }
        dimensionButtonBounds(0);
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("先贴合轮廓，再选直径或半径。辅助椭圆不写入图层",scale);
        joinToolbar(3*iconWidth);
        const char* zoomLabels[]={"缩小","放大","适合窗口"};const int zoomIcons[]={75,76,77};int zoom=-1;
        if(MenuControls::iconSegments("##dim-zoom",zoomLabels,zoomIcons,zoom,scale,true)){
            applySourceCanvasZoom=false;
            if(zoom==2){canvasZoom=1.f;canvasPan={};}
            else canvasZoom=std::clamp(canvasZoom*(zoom==0?1.f/1.25f:1.25f),minCanvasZoom(lastBaseFit),maxCanvasZoom(lastBaseFit));
        }
        {
            const float shownZoom=(lastBaseFit>0.f?lastBaseFit*canvasZoom:canvasZoom)*100.f;
            char zoomText[16];std::snprintf(zoomText,sizeof(zoomText),"%.0f%%",shownZoom);
            const float zoomPillW=ImGui::CalcTextSize("1600%").x+2*ImGui::GetStyle().FramePadding.x;
            joinToolbar(zoomPillW,false);
            if(MenuControls::button(zoomText,scale,false,toolbarHeight)){
                std::snprintf(dimensionInlineBuf,sizeof(dimensionInlineBuf),"%.0f",shownZoom);
                dimensionInlineFocus=true;
                ImGui::OpenPopup("##dim-zoom-popup");
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("当前画布倍率 · 点击输入或快选倍率（滚轮 / Ctrl+± / Z 拖动缩放）",scale);
            if(ImGui::BeginPopup("##dim-zoom-popup")){
                MenuControls::detailLine("画布倍率 (%)",scale);
                const bool focusZoom=dimensionInlineFocus;
                dimensionInlineFocus=false;
                const bool enter=MenuControls::selectAllInput("##dim-zoom-in",dimensionInlineBuf,sizeof(dimensionInlineBuf),96.f*scale,focusZoom);
                if(enter){
                    char* endPtr=nullptr;
                    const double pct=std::strtod(dimensionInlineBuf,&endPtr);
                    if(endPtr && endPtr!=dimensionInlineBuf && std::isfinite(pct) && pct>0.0){
                        const float targetScale=float(pct/100.0);
                        canvasZoom=std::clamp(targetScale/std::max(0.01f,lastBaseFit),minCanvasZoom(lastBaseFit),maxCanvasZoom(lastBaseFit));
                        applySourceCanvasZoom=false;
                    }
                    ImGui::CloseCurrentPopup();
                }
                for(const int pVal:{50,100,200}){
                    char lbl[16];std::snprintf(lbl,sizeof(lbl),"%d%%",pVal);
                    if(MenuControls::button(lbl,scale,true)){
                        canvasZoom=std::clamp(float(pVal)/100.f/std::max(0.01f,lastBaseFit),minCanvasZoom(lastBaseFit),maxCanvasZoom(lastBaseFit));
                        applySourceCanvasZoom=false;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine(0,menuDenseGap*scale);
                }
                if(MenuControls::button("适合窗口",scale,true)){
                    canvasZoom=1.f;canvasPan={};applySourceCanvasZoom=false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        joinToolbar(3*iconWidth);
        const char* bgLabels[]={"文档背景","透明背景","纯色背景"};const int bgIcons[]={78,79,13};
        if(MenuControls::iconSegments("##dim-bg",bgLabels,bgIcons,backgroundMode,scale,true)){}
        joinToolbar(ImGui::CalcTextSize("撤销重做").x+4*ImGui::GetStyle().FramePadding.x+gap);
        ImGui::BeginGroup();
        ImGui::BeginDisabled(dimensionUndo.empty() || dimensionDragKind || dimensionCorner>=0);
        if(MenuControls::button("撤销",scale,false,toolbarHeight))dimensionUndoRedo(false);
        dimensionButtonBounds(8);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("撤销 · Ctrl+Z",scale);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(dimensionRedo.empty() || dimensionDragKind || dimensionCorner>=0);
        if(MenuControls::button("重做",scale,false,toolbarHeight))dimensionUndoRedo(true);
        dimensionButtonBounds(9);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("重做 · Ctrl+Shift+Z / Ctrl+Y",scale);
        ImGui::EndDisabled();
        ImGui::EndGroup();
        if(toolbarInTitle){
            recordFirstRow();
            const auto bodyStart=ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({firstRowEnd+gap,titleStart.y});
            const float dragWidth=windowButtonsX-firstRowEnd-2*gap;
            if(dragWidth>0){
                bool dbl=false;
                if(MenuControls::windowDragBar("",titleHeight,dragWidth,scale,dbl) && !maximized){
                    dragging=true;GetCursorPos(&dragPointer);
                }
                if(dbl)toggleMaximized();
            }
            ImGui::SetCursorScreenPos(bodyStart);
        }
        ImGui::PopID();
    }

    const auto body=ImGui::GetContentRegionAvail();
    const bool splitPanels=(body.x>=760.f*scale);
    const float leftW=splitPanels?std::floor(std::min(body.x*.25f,248.f*scale)):0.f;
    const float rightW=splitPanels
        ?std::floor(std::min(body.x*.30f,296.f*scale))
        :std::floor(std::min(body.x*.40f,276.f*scale));
    const float canvasW=std::max(1.f,body.x-rightW-gap-(splitPanels?leftW+gap:0.f));
    const bool canEditPanels=available && hostForeground && (!pending || pendingAction=="text.canvas" || pendingAction=="text.fonts");

    if(splitPanels){
        ImGui::BeginChild("##dimension-left-panel",{leftW,body.y},ImGuiChildFlags_None);
        drawDimensionLeftPanel(scale,std::max(120.f*scale,ImGui::GetContentRegionAvail().x-menuCompactGap*scale),canEditPanels && !dimensionEllipse.active);
        ImGui::EndChild();
        ImGui::SameLine();
        const auto leftEdge=ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine({leftEdge.x-gap*.5f,leftEdge.y},{leftEdge.x-gap*.5f,leftEdge.y+body.y},
            ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
    }

    const auto settingsColumn=[&](){
        const float footerGap=ImGui::GetStyle().ItemSpacing.y;
        const float tipH=menuFont(MenuTextRole::Secondary)->LegacySize+4.f*scale;
        const float btnH=std::max(h,ImGui::GetFrameHeight());
        const float footerH=tipH+btnH+2.f*footerGap+menuDenseGap*scale+6.f*scale;
        ImGui::BeginGroup();
        ImGui::BeginChild("##dimension-right-panel",{rightW,std::max(h,body.y-footerH)},ImGuiChildFlags_None);
        const float rightInnerW=std::max(120.f*scale,ImGui::GetContentRegionAvail().x-menuCompactGap*scale);
        if(dimensionEllipse.active)ImGui::SetScrollY(0.f);
        drawDimensionRightPanel(scale,rightInnerW,canEditPanels);
        if(!splitPanels && !dimensionEllipse.active){
            ImGui::Separator();
            ImGui::PushID("dim-layers");
            drawDimensionLeftPanel(scale,rightInnerW,canEditPanels);
            ImGui::PopID();
        }
        ImGui::EndChild();
        const auto sepAt=ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(sepAt,{sepAt.x+rightW,sepAt.y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
        ImGui::Dummy({0.f,menuDenseGap*scale});
        if(!error.empty()){
            MenuControls::detailLine(error.c_str(),scale,0,true);
        }else if(dimensionAutoSaveDirty){
            MenuControls::detailLine("正在实时保存部件修改…",scale);
        }else if(!dimensionAutoSaveStatus.empty()){
            char summary[160];
            std::snprintf(summary,sizeof(summary),"%s · 共 %zu 条",
                dimensionAutoSaveStatus.c_str(),dimensionModel.items.size());
            requireText(summary);
            MenuControls::detailLine(summary,scale);
        }else{
            char summary[120];
            if(dimensionModel.items.size()>128 && dimensionModel.compactLabels){
                std::snprintf(summary,sizeof(summary),"共 %zu 条 · 快速轮廓优先",dimensionModel.items.size());
            }else if(dimensionModel.rigs.empty()){
                std::snprintf(summary,sizeof(summary),"直接标注 · 共 %zu 条 · 原生矢量+文字组",
                    dimensionModel.items.size());
            }else if(dimensionModel.rigs.size()>1){
                std::snprintf(summary,sizeof(summary),"%zu 个基准体 · 共 %zu 条标注 · 原生矢量+文字组",
                    dimensionModel.rigs.size(),dimensionModel.items.size());
            }else{
                std::snprintf(summary,sizeof(summary),"共 %zu 条标注 · 原生矢量线 + 可编辑文字组",
                    dimensionModel.items.size());
            }
            MenuControls::detailLine(summary,scale);
        }
        const bool validWarp=dimensionModel.acceptsPerspective(dimensionModel.perspective);
        const bool canCommit=available && hostForeground && !pending && !revision.empty() &&
            !dimensionModel.items.empty() && validWarp && !dimensionDragKind && !dimensionEllipse.active && dimensionCorner<0;
        const char* commitLabel=pending && pendingAction=="dimension.apply"?"正在写入标注…":
            dimensionEditingGroupId>0?"更新标注图层组":"写入标注图层组";
        const float cancelW=ImGui::CalcTextSize("取消").x+2*ImGui::GetStyle().FramePadding.x;
        const float commitW=std::max(80.f*scale,rightW-cancelW-menuDenseGap*scale);
        if(MenuControls::primaryButton(commitLabel,commitW,canCommit,
            !validWarp?"透视超出范围，请调整四角或重置透视":
            dimensionModel.items.empty()?"请先添加至少一条尺寸标注（可点顶部一键生成）":nullptr)){
            Json payload=dimensionModel.toCommitPayload(dimensionDocRes,dimensionEditingGroupId>0);
            payload["revision"]=revision;
            if(dimensionEditingGroupId>0)payload["existing_group_id"]=dimensionEditingGroupId;
            submit("dimension.apply",std::move(payload));
        }
        dimensionButtonBounds(10);
        ImGui::SameLine(0,menuDenseGap*scale);
        if(MenuControls::button("取消",scale,false,btnH,cancelW)){
            dimensionFlushAutoSave(true);
            send("hide");reset();
        }
        ImGui::EndGroup();
    };
    if(!splitPanels){
        settingsColumn();
        if(!active)return;
        ImGui::SameLine();
    }
    // A narrow window keeps both lists on the left in a single scrolling column.
    ImGui::BeginChild("##dimension-canvas-host",{canvasW,body.y},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    if(canvasState==CanvasState::limited || canvasState==CanvasState::failed){
        ImGui::BeginDisabled(pending || !hostForeground);
        if(MenuControls::button("重试背景",scale))requestCanvas();
        ImGui::EndDisabled();
        if(!canvasMessage.empty()){ImGui::SameLine();MenuControls::detailLine(canvasMessage.c_str(),scale);}
    }else if(canvasState==CanvasState::waiting){
        MenuControls::detailLine("正在静默读取 Photoshop 画布背景…",scale);
    }else{
        const bool isCyl=hasRigs && dimensionModel.activeRig().projection==DimensionMath::Projection::Cylinder;
        const char* statusHint=dimensionDragKind==9?"移动本块 · Shift 锁定方向 · 松开完成 · Esc 取消":
            dimensionEllipse.active?"拖动圆心和轴端点贴合轮廓 · 在右侧选择 Ø 直径或 R 半径 · Esc 取消":
            dimensionPerspectiveMode?"拖动四角调整整组透视 · 实际尺寸不变 · Esc 退出调整":
            !hasRigs?
            (dimensionPlaceStage==0?"单击起点 · 拖文字移动 · 双击或点铅笔编辑 · 拖菱形调角度，Shift 吸附，Alt 微调":
             dimensionPlaceStage==1?"单击终点确定长度（按 Shift 水平/垂直/45° · 右键或 Esc 取消）":
             "移动虚线调角度（Shift 吸附）· 单击放置 · 文字自动随角度调整"):
            dimensionToolMode==0?
            (isCyl
                ?"拖动 C0 底心 / R0 底半径 / E 扁率 / C1 顶心 / R1 顶透视贴合圆柱 · 左侧可「＋」新增多物体"
                :"拖动 O/X/Y/Z 及透视角点贴合产品边缘 · 点击其他基准体可切换 · 完成后切到「2. 拉标注」"):
            dimensionPlaceStage==0?"单击起点（自动吸附所有基准体角点/圆心） · A 自动 / X·Y·Z 锁轴 / D 自由2D · 空格平移":
            dimensionPlaceStage==1?"单击终点确定长度 · 右键或 Esc 取消":
            "移动虚线调节平行面角度（靠近面轴自动吸附，Alt 自由斜面）· 单击放置 · 文字自动贴合面";
        MenuControls::detailLine(!dimensionEllipse.active && !dimensionModel.canAdd() && !dimensionPlaceStage && dimensionToolMode==1
            ?"本组已满 512 条，仍可编辑或删除。继续添加请新建标注组。":statusHint,scale);
    }
    drawDimensionCanvas(scale,pasteboardColor,canEditPanels);
    ImGui::EndChild();
    if(splitPanels){
        ImGui::SameLine();
        const auto edge=ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine({edge.x-gap*.5f,edge.y},{edge.x-gap*.5f,edge.y+body.y},
            ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);

        settingsColumn();
    }
    if(!active)return;
    dimensionPopupWasOpen=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
    dimensionFlushAutoSave(false);
}
