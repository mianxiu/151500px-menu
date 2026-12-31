#pragma once

// Text split, find, cleanup, list controls and their draft parameters.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline bool MenuToolsPanel::listParagraphsManaged()const{return draftListChanged?draftList.is_object():managedList;}

inline void MenuToolsPanel::syncListControls(const Json& value) {
    if(!value.is_object())return;
    const auto kind=value.value("kind",std::string()),marker=value.value("marker",std::string()),numbering=value.value("numbering",std::string());
    const auto k=std::find(std::begin(listKinds),std::end(listKinds),kind),m=std::find(std::begin(listMarkers),std::end(listMarkers),marker),n=std::find(std::begin(listStyles),std::end(listStyles),numbering);
    if(k==std::end(listKinds) || k-std::begin(listKinds)>1 || m==std::end(listMarkers) || n==std::end(listStyles) || !value.contains("start") || !value.at("start").is_number_integer())return;
    const auto start=value.at("start").get<int64_t>();const auto custom=value.value("custom_marker",std::string());
    if(start<1 || start>9999 || custom.size()>=sizeof(listCustom))return;
    listMode=int(k-std::begin(listKinds));listMarker=int(m-std::begin(listMarkers));listNumbering=int(n-std::begin(listStyles));
    std::snprintf(listStart,sizeof(listStart),"%d",int(start));std::snprintf(listCustom,sizeof(listCustom),"%s",custom.c_str());
}

inline void MenuToolsPanel::restoreList(const Json& value) {
    if(!value.is_object())return;
    const auto kind=value.value("kind",std::string()),marker=value.value("marker",std::string()),numbering=value.value("numbering",std::string());
    const auto k=std::find(std::begin(listKinds),std::end(listKinds),kind),m=std::find(std::begin(listMarkers),std::end(listMarkers),marker),n=std::find(std::begin(listStyles),std::end(listStyles),numbering);
    if(k==std::end(listKinds) || k-std::begin(listKinds)>1 || m==std::end(listMarkers) || n==std::end(listStyles) || !value.contains("start") || !value.at("start").is_number_integer())return;
    const auto start=value.at("start").get<int64_t>();const auto custom=value.value("custom_marker",std::string());
    if(start<1 || start>9999 || custom.size()>=sizeof(listCustom))return;
    syncListControls(value);
    textTab=4;
}

inline void MenuToolsPanel::applyScheduledList(){
    // Only fold renumbering into the exact edit that requested it.
    const bool reflow=listReflowGeneration==draftGeneration;
    listAutoApplyPending=false;
    applyToTextFrame(4);
    listReflowGeneration=reflow?draftGeneration:-1;
}

inline void MenuToolsPanel::scheduleLiveList(bool preserveFocus,double delay,bool afterEdit) {
    if(scopedListSaved || !draft[0])return;
    if(listMode==0 && listMarker==6 && !listCustom[0])return;
    if(listMode==1){
        char* end=nullptr;const long n=std::strtol(listStart,&end,10);
        if(end==listStart || *end!='\0' || n<1 || n>9999)return;
    }
    listPreserveFocus=preserveFocus;
    listReflowGeneration=afterEdit?draftGeneration:-1;
    if(delay<=0.0 && !pending && !composingText() && kerningEdits.empty()){
        applyScheduledList();
    }else{
        listAutoApplyPending=true;
        listAutoApplyAt=ImGui::GetTime()+delay;
    }
}

inline bool MenuToolsPanel::lineHasListMarker(std::string_view line) {
    size_t i=0;
    while(i<line.size() && (line[i]==' ' || line[i]=='\t'))++i;
    if(i>=line.size())return true; // Blank / whitespace-only lines are allowed and skipped by list_edits.
    const size_t tab=line.find('\t',i);
    if(tab==std::string_view::npos || tab==i || tab-i>16)return false;
    for(size_t k=i;k<tab;++k)if(line[k]==' ')return false;
    return true;
}

inline bool MenuToolsPanel::draftNeedsListSync(std::string_view before,std::string_view after) {
    auto countChar=[](std::string_view s,char ch){
        size_t n=0;for(char c:s)if(c==ch)++n;return n;
    };
    if(countChar(before,'\n')!=countChar(after,'\n') || countChar(before,'\t')!=countChar(after,'\t'))return true;
    size_t pos=0;
    while(pos<=after.size()){
        const size_t nl=after.find('\n',pos);
        const auto line=nl==std::string_view::npos?after.substr(pos):after.substr(pos,nl-pos);
        if(!lineHasListMarker(line))return true;
        if(nl==std::string_view::npos)break;
        pos=nl+1;
    }
    return false;
}

inline bool MenuToolsPanel::handleListMarkerBackspace(std::string_view oldText,std::string_view newText,int first,int last) {
    // When pressing Backspace immediately after "<indent><marker>\t", outdent if nested
    // or join smoothly onto the previous line instead of fighting the literal marker.
    if(first!=last || first<=0 || size_t(first)>oldText.size() || newText.size()+1!=oldText.size())return false;
    const size_t deleted=size_t(first-1);
    if(oldText[deleted]!='\t')return false;
    if(oldText.substr(0,deleted)!=newText.substr(0,deleted) || oldText.substr(deleted+1)!=newText.substr(deleted))return false;
    const size_t prevNl=oldText.rfind('\n',deleted);
    const size_t lineStart=prevNl==std::string_view::npos?0:prevNl+1;
    size_t spaces=lineStart;
    while(spaces<deleted && oldText[spaces]==' ')++spaces;
    if(spaces==deleted || deleted-spaces>16)return false;
    for(size_t k=spaces;k<deleted;++k)if(oldText[k]==' ' || oldText[k]=='\t')return false;
    std::string updated;
    int nextCaret=0;
    if(spaces-lineStart>=4){
        // Nested list item: decrease indent by 1 level (4 spaces) and restore '\t'.
        updated.reserve(oldText.size()-4);
        updated.append(oldText.substr(0,lineStart));
        updated.append(oldText.substr(lineStart+4));
        nextCaret=int(deleted+1-4);
    }else if(prevNl!=std::string_view::npos){
        // Top-level item (line > 0): join its body onto the previous line.
        updated.reserve(oldText.size()-(deleted+1-prevNl));
        updated.append(oldText.substr(0,prevNl));
        updated.append(oldText.substr(deleted+1));
        nextCaret=int(prevNl);
    }else{
        return false;
    }
    if(updated.size()>=sizeof(draft))return false;
    std::memcpy(draft,updated.c_str(),updated.size()+1);
    ++draftBufferId;
    cursorPos=selectionStart=selectionEnd=lastSelectionStart=lastSelectionEnd=nextCaret;
    restoreDraftFocus=true;
    changedText();
    return true;
}

inline bool MenuToolsPanel::offersOriginalTextWrite()const{
    return mode=="typeset" && !newText && !vectorObject && !tablePlaced && textTab!=3 && textTab!=6 &&
        !draftListChanged && (localListRange[0]>=0 || scopedListSaved || !listParagraphsManaged());
}
inline bool MenuToolsPanel::offersPlainTextCreate()const{
    return mode=="typeset" && newText && plainTextCreate && !tablePlaced && textTab!=3 && textTab!=6 && !draftListChanged;
}
inline bool MenuToolsPanel::textKindChanged()const{return !sourceTextKind.empty() && draftTextKind!=sourceTextKind;}
inline const char* MenuToolsPanel::splitDraftBlockReason()const{
    if(!fontCandidate.empty() || !fontPreview.empty())return "请先确认或移开字体试用";
    if(!kerningEdits.empty())return "请先应用手动字偶间距，再拆分";
    if(scopedListSaved)return "局部列表需要保留在同一文字层";
    if(draftListChanged)return "请先应用列表改动，再拆分";
    if(textKindChanged())return "请先应用文字形态，再拆分";
    if(sourceBoxSize!=draftBoxSize || draftBoxOffset!=0)return "请先应用文字框尺寸或位置，再拆分";
    if(!splitTypographySupported && hasStyles())return "当前执行插件不支持带样式拆分，请更新插件";
    return nullptr;
}
inline void MenuToolsPanel::syncActiveMultiLayerToSlot(){
    if(!multiText || multiLayerFocus<0 || multiLayerFocus>=int(multiLayers.size()))return;
    auto& layer=multiLayers[multiLayerFocus];
    layer.draftText=draft;
    layer.styleAnchor=styleAnchor;
    layer.styles=styleDraft;
    refreshMultiAggregatedStyles();
}

inline void MenuToolsPanel::loadMultiLayerSlot(int index){
    if(!multiText)return;
    syncActiveMultiLayerToSlot();
    mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();
    if(index<0 || index>=int(multiLayers.size())){
        multiLayerFocus=-1;
        draft[0]='\0';styleDraft={};styleAnchor.clear();
        selectionStart=selectionEnd=lastSelectionStart=lastSelectionEnd=cursorPos=0;
        refreshMultiAggregatedStyles();
        editorStyleRange={-1,-1,-1,-1};
        ++draftBufferId;
        return;
    }
    multiLayerFocus=index;
    const auto& layer=multiLayers[index];
    std::snprintf(draft,sizeof(draft),"%s",layer.draftText.c_str());
    styleAnchor=layer.draftText;
    styleDraft=layer.styles;
    sourceStyles=layer.sourceStyles;
    paragraphAlignmentSupported=layer.paragraphAlignmentSupported;
    paragraphIndentsSupported=layer.paragraphIndentsSupported;
    selectionStart=selectionEnd=lastSelectionStart=lastSelectionEnd=cursorPos=0;
    editorStyleRange={-1,-1,-1,-1};
    ++draftBufferId;
}

inline void MenuToolsPanel::refreshMultiAggregatedStyles(){
    if(!multiText || multiLayerFocus>=0)return;
    bool alignOk=false,indentOk=false;
    for(const auto& layer:multiLayers){
        if(!layer.included)continue;
        alignOk|=layer.paragraphAlignmentSupported;
        indentOk|=layer.paragraphIndentsSupported;
    }
    paragraphAlignmentSupported=alignOk;
    paragraphIndentsSupported=indentOk;
    Json agg=Json::object();
    const char* keys[]={"fontPostScriptName","size","leading","tracking","baselineShift","horizontalScale","verticalScale",
        "spaceBefore","spaceAfter","startIndent","endIndent","firstLineIndent","align","color"};
    for(const char* key:keys)agg[key]=currentStyle(key);
    sourceStyles=std::move(agg);
}

inline int MenuToolsPanel::multiModifiedCount()const{
    int count=0;
    for(const auto& layer:multiLayers)if(layer.dirty())++count;
    return count;
}

inline int MenuToolsPanel::multiIncludedCount()const{
    int count=0;
    for(const auto& layer:multiLayers)if(layer.included)++count;
    return count;
}

inline void MenuToolsPanel::submitMultiTextApply(){
    if(!multiText || pending || revision.empty())return;
    syncActiveMultiLayerToSlot();
    Json edits=Json::array();
    for(const auto& layer:multiLayers){
        if(!layer.dirty())continue;
        const auto units=[&](int bytes){
            return bytes>0?MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,layer.draftText.data(),
                std::min(bytes,int(layer.draftText.size())),nullptr,0):0;
        };
        Json item{{"layer_id",layer.layerId},{"draft",layer.draftText}};
        auto runs=layer.styles.serialize(int(layer.draftText.size()),units);
        if(!runs.empty())item["typography_runs"]=std::move(runs);
        edits.push_back(std::move(item));
    }
    if(edits.empty())return;
    submit("text.multi.apply",Json{{"revision",revision},{"edits",std::move(edits)}});
}

inline void MenuToolsPanel::drawMultiTextBody(float scale,bool available){
    if(revision.empty()){
        MenuTextStyle note(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",error.empty()?"正在读取选中的文字图层…":error.c_str());
        return;
    }
    const float rowH=menuControlHeight*scale;
    const float gap=menuCompactGap*scale;
    MenuControls::sectionHeading("已选文字图层",scale,false);
    const std::string allLabel="全部图层（"+std::to_string(multiIncludedCount())+"/"+std::to_string(multiLayers.size())+"）";
    requireText(allLabel);
    const float fullW=ImGui::GetContentRegionAvail().x;
    const bool allHit=multiLayerFocus<0
        ? MenuControls::primaryButton(allLabel.c_str(),fullW,true)
        : MenuControls::button(allLabel.c_str(),scale,false,rowH,fullW);
    if(allHit && multiLayerFocus>=0)loadMultiLayerSlot(-1);

    ImGui::BeginDisabled(!available);
    const float halfW=std::max(1.f,(fullW-gap)*.5f);
    if(MenuControls::button("全选",scale,false,rowH,halfW)){
        for(auto& layer:multiLayers)layer.included=true;
        mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();
        refreshMultiAggregatedStyles();editorStyleRange={-1,-1,-1,-1};
    }
    ImGui::SameLine(0,gap);
    if(MenuControls::button("反选",scale,false,rowH,halfW)){
        for(auto& layer:multiLayers)layer.included=!layer.included;
        mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();
        refreshMultiAggregatedStyles();editorStyleRange={-1,-1,-1,-1};
    }
    ImGui::EndDisabled();

    ImGui::Separator();
    for(int i=0;i<int(multiLayers.size());++i){
        auto& layer=multiLayers[i];
        ImGui::PushID(i);
        bool checked=layer.included;
        if(MenuControls::check("##inc",checked)){
            layer.included=checked;
            if(multiLayerFocus<0){
                mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();
                refreshMultiAggregatedStyles();editorStyleRange={-1,-1,-1,-1};
            }
        }
        ImGui::SameLine(0,gap);
        const std::string colorShown=layer.styles.current("color",{0,int(layer.draftText.size())+1},displayStyle);
        const auto parsedRgb=colorShown.size()==7 && colorShown[0]=='#'?EditorColorPicker::parse(colorShown.c_str()):std::nullopt;
        const bool selected=(multiLayerFocus==i);
        std::string title=layer.name.empty()?("图层 "+std::to_string(i+1)):layer.name;
        if(layer.dirty())title+=" · 已改";
        requireText(title);
        const float swatchReserve=parsedRgb?(rowH+gap):0.f;
        const float btnW=std::max(1.f,ImGui::GetContentRegionAvail().x-swatchReserve);
        const bool hit=selected
            ? MenuControls::primaryButton(title.c_str(),btnW,true)
            : MenuControls::button(title.c_str(),scale,false,rowH,btnW);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
            std::string tip=layer.name+"\n"+compactSampleText(layer.draftText,0,int(layer.draftText.size()),24);
            tip+="\n颜色："+colorShown;
            if(layer.dirty())tip+="\n包含未应用修改";
            MenuControls::tip(tip.c_str(),scale);
        }
        if(parsedRgb){
            ImGui::SameLine(0,gap);
            if(MenuControls::colorButton("##lcol",EditorColorPicker::ink(*parsedRgb),{rowH,rowH}))loadMultiLayerSlot(i);
        }
        if(hit)loadMultiLayerSlot(selected?-1:i);
        ImGui::PopID();
    }
}

inline void MenuToolsPanel::drawMultiTextCanvas(float scale,bool available,ImVec2 extent,ImU32 pasteboardColor){
    const float gap=menuPanelGap*scale;
    const float rowH=menuControlHeight*scale;
    const float previewH=thumbnail?std::floor(std::min(extent.y*.42f,std::max(120.f*scale,extent.y*.36f))):0.f;
    if(thumbnail && previewH>16.f){
        const auto p=ImGui::GetCursorScreenPos();
        const ImVec2 end={p.x+extent.x,p.y+previewH};
        auto* draw=ImGui::GetWindowDrawList();
        draw->AddRectFilled(p,end,pasteboardColor,ImGui::GetStyle().FrameRounding);
        const float fit=std::min((extent.x-8.f*scale)/std::max(1.f,thumbnailSize.x),
                                 (previewH-8.f*scale)/std::max(1.f,thumbnailSize.y));
        const ImVec2 imgSize={thumbnailSize.x*fit,thumbnailSize.y*fit};
        const ImVec2 imgMin={p.x+(extent.x-imgSize.x)*.5f,p.y+(previewH-imgSize.y)*.5f};
        draw->AddImage((ImTextureID)(intptr_t)thumbnail,imgMin,{imgMin.x+imgSize.x,imgMin.y+imgSize.y});
        ImGui::Dummy({extent.x,previewH});
    }
    const float workH=std::max(rowH*2,extent.y-(previewH>0.f?previewH+gap:0.f));
    ImGui::BeginChild("##multi-text-workspace",{extent.x,workH},ImGuiChildFlags_Borders,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    if(multiLayerFocus>=0 && multiLayerFocus<int(multiLayers.size())){
        const auto& layer=multiLayers[multiLayerFocus];
        if(MenuControls::button("← 返回全部图层",scale))loadMultiLayerSlot(-1);
        ImGui::SameLine(0,gap);
        MenuControls::detailLine(("当前编辑图层："+layer.name).c_str(),scale);
        ImGui::Separator();
        const float editorH=std::max(120.f*scale,ImGui::GetContentRegionAvail().y-gap);
        fallbackDraftActive=drawDraft(editorH,scale);
        markEditable(available);
    }else{
        MenuControls::detailLine("可在左侧直接修改混合颜色（各色独立或统一），或点击下方任意图层单独编辑正文与局部样式。",scale);
        ImGui::Separator();
        for(int i=0;i<int(multiLayers.size());++i){
            const auto& layer=multiLayers[i];
            ImGui::PushID(i);
            const std::string colorShown=layer.styles.current("color",{0,int(layer.draftText.size())+1},displayStyle);
            const std::string header=(layer.included?"[参与] ":"[跳过] ")+layer.name+(layer.dirty()?" · 已修改":"");
            requireText(header);
            const float availW=ImGui::GetContentRegionAvail().x;
            const float editW=ImGui::CalcTextSize("编辑此层").x+2*ImGui::GetStyle().FramePadding.x+8.f*scale;
            if(MenuControls::button("编辑此层",scale,false,rowH,editW))loadMultiLayerSlot(i);
            ImGui::SameLine(0,menuCompactGap*scale);
            MenuControls::detailLine((header+" · 颜色："+colorShown).c_str(),scale);
            const std::string preview=compactSampleText(layer.draftText,0,int(layer.draftText.size()),64);
            requireText(preview);
            {
                MenuTextStyle bodyRole(MenuTextRole::Body);
                ImGui::TextWrapped("%s",preview.empty()?"（空文本）":preview.c_str());
            }
            if(i+1<int(multiLayers.size()))ImGui::Separator();
            ImGui::PopID();
        }
        markEditable(available);
    }
    ImGui::EndChild();
}

inline void MenuToolsPanel::drawTypesetAction(float scale,bool available,bool alignRight){
    if(revision.empty())return;
    if(multiText){
        const float actionWidth=alignRight?ImGui::GetContentRegionAvail().x:0.f;
        const int modified=multiModifiedCount();
        const bool eligible=available && !pending && modified>0 && canvasState!=CanvasState::stale && !composingText();
        const std::string label=modified>0?("应用到 "+std::to_string(modified)+" 个文字图层"):"应用批量修改";
        const char* reason=!available?"当前 Photoshop 目标不可用":pending?"正在写回文字…":
            modified==0?"暂无未应用改动":"请检查输入状态";
        const auto& io=ImGui::GetIO();
        const bool keyboard=eligible && !io.KeyAlt && !io.KeySuper && io.KeyCtrl && !io.KeyShift &&
            !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
            (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false));
        if(MenuControls::primaryButton(label.c_str(),actionWidth,eligible,reason) || keyboard)submitMultiTextApply();
        return;
    }
    const bool table=textTab==6 || (mode=="typeset" && tablePlaced),split=textTab==3 && !table;
    const bool splitWithTable=table && textTab==3 && !tableObject;
    const bool combined=table && !tableObject && (draft!=sourceDisplay || hasStyles() || draftListChanged || (resultKind=="replace" && resultValue!=sourceDisplay));
    const bool original=offersOriginalTextWrite();
    const char* splitBlock=split?splitDraftBlockReason():nullptr;
    const bool scoped=localListRange[0]>=0;
    const char* label=scoped&&!table?(listMode==2?"移除选区列表":"应用选区列表"):
        table?(combined?"应用文字和表格":tableObject?"更新表格":"创建独立表格"):
        split?(vectorObject?"拆成多个智能对象":"拆成多个文字层"):original?"写回原文字层":vectorObject?"更新矢量智能对象":"生成矢量智能对象";
    const bool previewBusy=pending && pendingAction=="text.preview";
    const bool wrapLayoutBusy=pending && pendingAction=="text.table.layout";
    const bool previewReady=!pending && !textDirty && !planId.empty();
    const bool canQueuePreview=!table && (!pending || previewBusy) && directTextTool<0 && !splitWithTable &&
        fontCandidate.empty() && fontPreview.empty() && !revision.empty() && canvasState!=CanvasState::stale &&
        !kerningFieldInvalid && invalidComposition.empty() && draft[0] &&
        (split?(!vectorObject || objectSplitSupported) && !splitBlock && (splitMode==0 || separator[0]):
            (kerningEdits.empty() || textTab==0) && (!textKindChanged() || textTab==0));
    const bool toolPreviewReady=!table || !usesCanvasResult() || (!textDirty && !planId.empty());
    const bool canQueueWrapTable=table && tableWrap && tableNativeTrial() && !tableEditing && tableRowDrag.edge==0 &&
        !tableGrip && !tableMoving && tableColumnDrag<0 && tableWrapError.empty() &&
        (tableWrapNeedsLayout() || wrapLayoutBusy || (tableNativeCurrent() && !tableNativePresented)) &&
        canWriteTable(available);
    const bool eligible=available && directTextTool<0 && toolPreviewReady && !splitWithTable && (table?
        ((!pending && canWriteTable(available) && (!combined || (!vectorObject && !planId.empty() && resultKind=="replace"))) || canQueueWrapTable):
        (canQueuePreview && ((previewReady && resultKind==(split?"split":"replace")) || textDirty || previewBusy)));
    const auto commitOrQueue=[&](const char* commitAction,Json extraArgs=Json()){
        if(!pending && !textDirty && !planId.empty() && resultKind==(split?"split":"replace")){
            Json args={{"revision",revision},{"plan_id",planId}};
            if(extraArgs.is_object())args.update(extraArgs);
            submit(commitAction,std::move(args));
        }else{
            pendingCommitAction=commitAction;
            pendingCommitArgs=std::move(extraArgs);
            if(!pending){textDirty=false;submit("text.preview",textParams());}
        }
    };
    const char* reason=!available?"当前 Photoshop 目标不可用":pending && !previewBusy && !wrapLayoutBusy?"正在处理上一项请求":
        splitWithTable?"请退出拆分模式，或撤下待创建的表格":!fontCandidate.empty() || !fontPreview.empty()?"请先确认或移开字体试用":
        !table && !draft[0]?"正文不能为空":table && !tablePlaced?"请先将表格放入画布":
        table && tableMode && std::none_of(cells.begin(),cells.end(),[](const auto& row){
            return std::any_of(row.begin(),row.end(),tableCellHasInk);})?"请先输入至少一个标签":
        table && tableWrap && !tableNativeTrial()?"当前画布无法核对自动换行表格的预览":
        table && tableWrap && !tableWrapError.empty()?tableWrapError.c_str():
        table && tableWrap && tableEditing?"请先结束当前单元格编辑":
        table && !canWriteTable(available)?"请检查表格尺寸并输入有效内容":
        split && vectorObject && !objectSplitSupported?"此文字对象需要核对可拆分的文字源":splitBlock?splitBlock:
        split && !pending && !textDirty && planId.empty() && !error.empty()?error.c_str():planId.empty()?"等待预览结果计算完成":
        "请检查当前草稿和预览结果";
    const float actionWidth=alignRight?ImGui::GetContentRegionAvail().x:0.f;
    const bool reserveSecondarySlot=alignRight && (!vectorObject || plainConversion.is_object()) && !tablePlaced && (!newText || plainTextCreate);
    if(vectorObject && plainConversion.is_object() && !tablePlaced && !split && !table){
        const bool readyToConvert=eligible && previewReady && resultKind=="replace" && !composingText();
        ImGui::BeginDisabled(!readyToConvert);
        if(MenuControls::button("转为普通文字层",scale,false,0.f,actionWidth)){
            conversionPlan=planId;
            ImGui::OpenPopup("转为普通文字层##plain-confirm");
        }
        ImGui::EndDisabled();
        bool confirmOpen=true;
        if(ImGui::BeginPopupModal("转为普通文字层##plain-confirm",&confirmOpen,ImGuiWindowFlags_AlwaysAutoResize)){
            if(ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
            ImGui::TextUnformatted("用当前草稿替换原文字智能对象？");
            ImGui::TextUnformatted("转换后失去矢量对象和关联副本关系，可一次撤销。");
            if(!plainConversion.at("losses").empty()){
                ImGui::TextUnformatted("以下效果会丢失");
                for(const auto& loss:plainConversion.at("losses"))
                    ImGui::BulletText("%s",loss.get_ref<const std::string&>().c_str());
            }
            ImGui::BeginDisabled(!readyToConvert || conversionPlan!=planId);
            if(MenuControls::button("确认转换",scale)){
                submit("text.vector",Json{{"revision",revision},{"plan_id",planId},{"plain_conversion",plainConversion}});
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if(MenuControls::button("取消",scale))ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    bool drewSecondaryAction=vectorObject && plainConversion.is_object() && !tablePlaced && !split && !table;
    if(original&&!scoped&&!scopedListSaved){
        ImGui::BeginDisabled(!eligible);
        if(MenuControls::button("生成矢量智能对象",scale,false,0.f,actionWidth))commitOrQueue("text.vector");
        ImGui::EndDisabled();
        drewSecondaryAction=true;
    }
    if(offersPlainTextCreate()){
        ImGui::BeginDisabled(!eligible || composingText());
        if(MenuControls::button("新建普通文字层",scale,false,0.f,actionWidth))commitOrQueue("text.apply",Json{{"position",{textOrigin.x,textOrigin.y}}});
        ImGui::EndDisabled();
        drewSecondaryAction=true;
    }
    if(reserveSecondarySlot && !drewSecondaryAction)ImGui::Dummy({actionWidth,std::max(menuControlHeight*scale,ImGui::GetFrameHeight())});
    const auto& io=ImGui::GetIO();
    const bool keyboard=mode=="typeset" && eligible && !composingText() && !io.KeyAlt && !io.KeySuper &&
        io.KeyCtrl && !io.KeyShift && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false));
    if(MenuControls::primaryButton(label,actionWidth,eligible,reason) || keyboard){
        if(table){
            if(tableWrap && (!tableNativeCurrent() || !tableNativePresented)){
                tableWrapCommitPending=true;
                if(!pending && tableWrapNeedsLayout())requestTableNativeLayout();
            }else{
                auto args=tableArguments();
                if(tableWrap){
                    args["layout_id"]=tableNativeLayoutId;
                    tableNativeLayoutId.clear();tableNativePresented=false;tableWrapCommitPending=false;
                }else if(combined)args["plan_id"]=planId;
                submit("text.table",std::move(args));
            }
        }
        else{
            Json extra=newText?Json{{"position",{textOrigin.x,textOrigin.y}}}:Json();
            commitOrQueue(split || original?"text.apply":"text.vector",std::move(extra));
        }
    }
}

inline std::string MenuToolsPanel::textStatus()const {
    if(!error.empty())return textTab==3 && mode!="typeset"?error+"；仍可写回当前文字":error;
    if(multiText){
        if(pending && pendingAction=="text.multi.apply")return "正在批量写回文字…";
        const int modified=multiModifiedCount();
        return "多选 "+std::to_string(multiLayers.size())+" 个文字图层 · 已改 "+std::to_string(modified)+" 层（一次撤销）";
    }
    if(!fontCandidate.empty() || !fontPreview.empty())return "字体预览 · 点击候选可选定";
    if(pending && pendingAction=="text.preview")return "正在自动预览 · 可继续编辑，尚未写入PS";
    if(pending && (pendingAction=="text.write" || pendingAction=="text.apply" || pendingAction=="text.vector"))return pendingAction=="text.apply" && resultKind=="split"?"正在拆成多个图层…":pendingAction=="text.vector" || vectorObject?"正在生成矢量文字对象…":"正在写回文字…";
    if(planId.empty()) {
        if(textTab==1 && !find[0])return "请输入查找内容后自动预览";
        if(textTab==3 && splitMode!=0 && !separator[0])return "请输入分隔符或正则；仍可写回当前文字";
        return "等待自动预览 · 尚未写入PS";
    }
    return resultKind=="split"?"拆分预览 · "+std::to_string(resultCount)+(vectorObject?" 个智能对象":" 个文字层"):"处理结果 · 确认后写入PS";
}

inline void MenuToolsPanel::drawTypesetTips(float scale,float height)const{
    if(revision.empty() || height<=0.f)return;
    const auto start=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    std::string message;
    if(!error.empty())message=error;
    else if(textTab==3 && vectorObject && !objectSplitSupported)message="此对象缺少可核验的文字源或拆分能力";
    else if(textTab==3 && splitDraftBlockReason())message=splitDraftBlockReason();
    else if(!unitStatus.empty())message=unitStatus;
    else if(!formatPainterStatus.empty())message=formatPainterStatus;
    else if(textTab==3 && hasSplitFields()){
        if(!planId.empty() && resultKind=="split"){
            if(int(groupFields.size())!=resultCount)
                message="拆分预览 · "+std::to_string(resultCount)+(vectorObject?" 个智能对象":" 个文字层")+"（退出当前框后更新画框）";
            else
                message="已拆为 "+std::to_string(resultCount)+(vectorObject?" 个智能对象":" 个文字层")+"，可直接编辑";
        }else{
            message="已拆为 "+std::to_string(int(groupFields.size()))+" 个独立画框，可直接编辑";
        }
    }else message=textStatus();
    ImGui::PushClipRect(start,{start.x+width,start.y+height},true);
    {
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",message.c_str());
    }
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(start);
    ImGui::InvisibleButton("##typeset-tips-hit",{std::max(1.f,width),height});
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
        std::string tipText=message;
        if(textTab==3)tipText+="\n留空按行拆分（最多 64 组，分组示例：1-2,3）。再点已选拆分方式可关闭拆分并返回单框。";
        MenuControls::tip(tipText.c_str(),scale);
    }
}

inline Json MenuToolsPanel::textParams()const {
    Json args={{"revision",revision},{"draft",draft},{"operation","edit"}};
    if(!findSourceOrigins.empty() && localListRange[0]<0)args["source_origins"]=findSourceOrigins;
    if(textTab==1 && !editingCanvasResult){args["operation"]="replace";args["find"]=find;args["replacement"]=replacement;args["regex"]=replaceMode==1;args["ignore_case"]=caseMode==1;}
    if(textTab==2 && !editingCanvasResult){
        static constexpr const char* operations[]={"trim","remove-empty","space","join","upper","lower","cjk-space","punct-half","dedupe-lines","unit-upper"};
        args["operation"]=operations[tidyMode];
        if(tidyMode==3)args["separator"]=joiner;
    }
    if(textTab==3){const char* modes[]={"lines","literal","regex"};args["operation"]="split";args["mode"]=modes[splitMode];args["groups"]=grouping[0]?std::string(grouping):menuDefaultGroups(draft);args["separator"]=separator;args["layout"]=splitLayout==0?"original":"lines";}
    if(textTab==4){args["operation"]="list";args["kind"]=listKinds[listMode];args["marker"]=listMarkers[listMarker];args["custom_marker"]=listMarker==6?listCustom:"";args["numbering"]=listStyles[listNumbering];args["start"]=listMode==1?listStart:"1";}
    else if(textTab!=3 && draftListChanged)args["list_options"]=draftList;
    if(textTab==4 && localListRange[0]>=0)args["list_range"]=localListRange;
    if(textTab!=3 || splitTypographySupported){
        if(scopedStyles){
            auto styles=styleDraft.serialize(int(std::strlen(draft)),[&](int at){return draftUnits(at);});
            if(!styles.empty())args["typography_runs"]=std::move(styles);
        }else{
            const auto styles=styleChanges();
            if(!styles.empty())args["typography"]=styles;
            if(!fontPreview.empty())args["font_preview"]=true;
        }
    }
    if(textTab==0 && textKindChanged()){
        args["text_kind"]=draftTextKind;
        if(draftTextKind=="box")args["box_size"]=draftBoxSize;
    }else if(!textKindChanged() && textTab!=3 && (sourceBoxSize!=draftBoxSize || draftBoxOffset!=0)){
        args["box_size"]=draftBoxSize;
        if(draftBoxOffset!=0)args["box_shift_x"]=draftBoxOffset;
    }
    if(textTab==0 && !kerningEdits.empty()){
        auto pairs=Json::array();
        for(const auto& [at,value]:kerningEdits)pairs.push_back({draftUnits(at),value});
        args["kerning"]=std::move(pairs);
    }
    return args;
}

inline void MenuToolsPanel::regroup(){split=menuSplitPreview(source,grouping[0]?std::string(grouping):menuDefaultGroups(source));}

inline void MenuToolsPanel::continueTextResult(bool keepTool,bool focusDraft){
    if(localListRange[0]>=0)return;
    const bool fromList=textTab==4;
    const auto value=resultValue;
    if(fromList){
        const auto params=textParams();
        Json nextList=nullptr;
        if(listMode!=2){
            nextList=Json::object();
            for(const char* key:{"kind","marker","custom_marker","numbering"})nextList[key]=params.at(key);
            // The preview accepts text input. History and saved list controls use integers.
            nextList["start"]=listMode==1?int(std::strtol(listStart,nullptr,10)):1;
        }
        const bool nextChanged=nextList.is_object() || managedList;
        if(listReflowGeneration!=draftGeneration && (value!=draft || draftList!=nextList || draftListChanged!=nextChanged)){
            checkpointDraft();
            if(mode=="typeset" || scopedStyles)undoDrafts.back().textSelection=std::array<int,3>{selectionStart,selectionEnd,cursorPos};
        }
        listReflowGeneration=-1;
        draftList=std::move(nextList);
        draftListChanged=nextChanged;
    }else if(value!=draft)checkpointDraft();
    if(value==draft){
        if(!keepTool)textTab=0;
        editingCanvasResult=keepTool;
        return;
    }
    int caret=0,first=0,last=0;
    if(!resultDraftOrigins.empty()){
        const auto before=textUnitPositions(draft),after=textUnitPositions(value);
        const auto remap=[&](int byte,bool){return mapResultByte(byte,before,after,false);};
        const auto remapCaret=[&](int byte){return mapResultByte(byte,before,after,fromList);};
        caret=remapCaret(cursorPos);first=remapCaret(selectionStart);last=remapCaret(selectionEnd);
        if(scopedStyles){
            styleDraft.remap(remap);nextCharacterStyles.clear();nextCharacterAt=-1;
            editorStyleRange={-1,-1,-1,-1};
        }else if(styleBytes[0]>=0){styleBytes={remap(styleBytes[0],false),remap(styleBytes[1],true)};}
        styleAnchor=value;
        if(!findSourceOrigins.empty()){
            std::vector<int> next;next.reserve(resultDraftOrigins.size());
            for(const int origin:resultDraftOrigins)next.push_back(findSourceOrigins[origin]);
            findSourceOrigins=std::move(next);findOriginAnchor=value;
        }
    }
    setDraft(value);if(!keepTool)textTab=0;
    editingCanvasResult=keepTool;
    cursorPos=caret;selectionStart=first;selectionEnd=last;
    if(focusDraft)restoreDraftFocus=true;
}

inline void MenuToolsPanel::applyToTextFrame(int tool){
    // A tool acts once on the current draft. Its parameters stay in the inspector.
    directTextTool=-1;textTab=tool;
    showCanvasSource=true;editingCanvasResult=false;
    changedText();directTextTool=tool;
    if(!pending){textDirty=false;submit("text.preview",textParams());}
}

inline void MenuToolsPanel::setFindRanges(std::vector<MenuControls::TextRange> ranges){
    const auto positions=textUnitPositions(draft);
    const auto at=[&](int byte){return UINT32(std::lower_bound(positions.begin(),positions.end(),byte)-positions.begin());};
    findUnits.clear();findUnits.reserve(ranges.size());
    for(const auto& range:ranges)findUnits.emplace_back(at(range.first),at(range.second));
    findRanges=std::move(ranges);findCount=int(findRanges.size());++findMatchesSerial;
}
inline void MenuToolsPanel::localFind(){
    std::vector<MenuControls::TextRange> ranges;
    const std::string_view value=draft,query=find;
    if(textUnitPositions(query).size()>202){findDirty=false;findError="查找内容超出上限";return;}
    if(!query.empty()){
        if(caseMode==0){
            for(size_t next=value.find(query);next!=std::string_view::npos;next=value.find(query,next+query.size()))
                ranges.emplace_back(int(next),int(next+query.size()));
        }else{
            const auto positions=textUnitPositions(value);
            const auto wideValue=wideText(value);
            const auto wideQuery=wideText(query);
            if(!wideQuery.empty() && wideValue.size()>=wideQuery.size()){
                std::wstring lowValue=wideValue,lowQuery=wideQuery;
                if(!lowValue.empty())CharLowerBuffW(lowValue.data(),DWORD(lowValue.size()));
                if(!lowQuery.empty())CharLowerBuffW(lowQuery.data(),DWORD(lowQuery.size()));
                for(size_t next=lowValue.find(lowQuery);next!=std::wstring::npos;next=lowValue.find(lowQuery,next+lowQuery.size())){
                    if(next<positions.size() && next+lowQuery.size()<positions.size())
                        ranges.emplace_back(positions[next],positions[next+lowQuery.size()]);
                }
            }
        }
    }
    setFindRanges(std::move(ranges));findDirty=false;
}
inline void MenuToolsPanel::jumpFind(int step,bool focusCanvas){
    if(findRanges.empty())return;
    const auto at=[&](int byte){return int(std::lower_bound(findRanges.begin(),findRanges.end(),byte,
        [](const auto& range,int offset){return range.first<offset;})-findRanges.begin());};
    const int count=int(findRanges.size());
    if(findResume>=0){findIndex=at(findResume)%count;findResume=-1;}
    else if(findIndex<0)findIndex=(at(cursorPos)+(step<0?count-1:0))%count;
    else findIndex=(findIndex+count+step)%count;
    selectionStart=findRanges[findIndex].first;selectionEnd=cursorPos=findRanges[findIndex].second;
    showCanvasSource=true;
    if(focusCanvas)restoreDraftFocus=true;
    revealFindMatch=true;
}
inline Json MenuToolsPanel::findParams()const{
    return {{"revision",revision},{"draft",draft},{"find",find},{"regex",replaceMode==1},{"ignore_case",caseMode==1}};
}
inline void MenuToolsPanel::replaceFind(bool current,std::optional<std::array<int,2>> scope){
    if(!ready || pending || composingText() || scopedListSaved || localListRange[0]>=0 || findRanges.empty())return;
    auto args=findParams();
    args["replacement"]=replacement;args["replace_in"]=scope?Json(*scope):Json(nullptr);args["only_current"]=current;
    if(!findSourceOrigins.empty())args["source_origins"]=findSourceOrigins;
    findReplacing=true;findOnlyCurrent=current;findReplaceSelection=current?std::nullopt:scope;
    findReplacement=replacement;requestedFindEpoch=findEpoch;findError.clear();
    submit("text.find",std::move(args));
}
inline void MenuToolsPanel::applyFindReplacement(const Json& result){
    const int count=result.value("count",-1);
    if(count==0){if(findOnlyCurrent)findStep=1;return;}
    const auto value=result.value("value",std::string());
    const auto next=result.value("source_origins",std::vector<int>()),relative=result.value("draft_origins",std::vector<int>());
    const int resume=result.value("resume_byte",-1),length=int(std::strlen(draft));
    const auto before=textUnitPositions(draft),after=textUnitPositions(value);
    if(count<0 || value.size()>=sizeof(draft) || value.find('\0')!=std::string::npos || !textBoundary(value,resume) ||
       next.empty() || relative.size()!=next.size() || next.size()+1!=after.size() || relative.front()<0 ||
       relative.back()!=int(before.size())-2 || !std::is_sorted(relative.begin(),relative.end()) ||
       next.front()<0 || next.back()>20000 || !std::is_sorted(next.begin(),next.end())){
        findError="替换结果的位置无效";return;
    }
    checkpointDraft();
    undoDrafts.back().textSelection=std::array<int,3>{selectionStart,selectionEnd,cursorPos};
    const auto remap=[&](int byte,bool){
        const auto unit=std::lower_bound(before.begin(),before.end(),byte)-before.begin();
        const auto mapped=std::lower_bound(relative.begin(),relative.end(),unit)-relative.begin();
        return after[mapped];
    };
    if(scopedStyles){styleDraft.remap(remap);editorStyleRange={-1,-1,-1,-1};}
    else if(styleBytes[0]>=0){styleBytes={remap(styleBytes[0],false),remap(styleBytes[1],true)};}
    std::map<int,Json> keptKerning;
    for(const auto& [at,style]:kerningEdits){
        const auto [first,last]=pairSpan(draft,at);
        const int mapped=remap(at,false);
        const auto [a,b]=pairSpan(value,mapped);
        if(first>=0 && a>=0 && remap(first,false)==a && remap(last,true)==b &&
           std::string_view(draft,length).substr(first,last-first)==std::string_view(value).substr(a,b-a))
            keptKerning.emplace(mapped,style);
    }
    kerningEdits=std::move(keptKerning);kerningAnchor=styleAnchor=findOriginAnchor=value;findSourceOrigins=next;
    kerningFieldAt=-1;kerningFieldInvalid=false;nextCharacterStyles.clear();nextCharacterAt=-1;
    std::snprintf(draft,sizeof(draft),"%s",value.c_str());++draftBufferId;
    textTab=0;editingCanvasResult=false;showCanvasSource=true;
    if(findReplaceSelection){selectionStart=remap((*findReplaceSelection)[0],false);selectionEnd=cursorPos=remap((*findReplaceSelection)[1],true);}
    else selectionStart=selectionEnd=cursorPos=resume;
    lastSelectionStart=selectionStart;lastSelectionEnd=selectionEnd;
    if(!findInputActive)restoreDraftFocus=true;
    if(findOnlyCurrent){findResume=resume;findStep=1;}
    changedText();
}

inline void MenuToolsPanel::drawFindBar(float scale,bool wide){
    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const float padX=2*ImGui::GetStyle().FramePadding.x;
    const float width=ImGui::GetContentRegionAvail().x;
    const float countWidth=std::min(width*.22f,ImGui::CalcTextSize("999 / 999").x+2*gap);
    bool edited=false;
    const char* labels[]={"正则","大小写"};
    const float optWidth=ImGui::CalcTextSize("正则").x+ImGui::CalcTextSize("大小写").x+2*padX;
    const float prevW=ImGui::CalcTextSize("上一个").x+padX,nextW=ImGui::CalcTextSize("下一个").x+padX;
    const float repW=ImGui::CalcTextSize("替换").x+padX,allW=ImGui::CalcTextSize("全部替换").x+padX,selW=ImGui::CalcTextSize("选区替换").x+padX;
    if(focusFind){ImGui::SetKeyboardFocusHere();focusFind=false;}
    const float row1Right=wide?(countWidth+prevW+nextW+optWidth+4*gap):(countWidth+gap);
    const bool jump=MenuControls::input("##find","查找内容（Ctrl+F）",find,sizeof(find),MenuControls::Emphasis::Neutral,
        std::max(80.f*scale,width-row1Right));
    findInputActive=ImGui::IsItemActive();
    edited|=ImGui::IsItemEdited();
    ImGui::SameLine();
    const auto count=findCount<0?std::string(find[0]?"查找中…":"0 / 0"):
        std::to_string(findIndex>=0?findIndex+1:0)+" / "+std::to_string(findCount);
    MenuControls::countLabel(findError.empty()?count.c_str():"查找失败",countWidth,scale);
    if(!findError.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip(findError.c_str(),scale);
    if(wide){
        ImGui::SameLine();
        ImGui::BeginDisabled(findRanges.empty() || composingText() || findReplacing);
        if(MenuControls::button("上一个",scale))findStep=-1;
        ImGui::SameLine();
        if(MenuControls::button("下一个",scale))findStep=1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        MenuControls::textSegments("##find-options",labels,scale,[&](size_t i){return i?caseMode==0:replaceMode==1;},
            [&](size_t i){if(i)caseMode=1-caseMode;else replaceMode=1-replaceMode;edited=true;},true);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("正则支持捕获组；大小写控制是否区分大小写",scale);
    }
    const float row2Right=wide?(repW+allW+selW+3*gap):(optWidth+gap);
    const bool enter=MenuControls::input("##replacement","替换为（可留空）",replacement,sizeof(replacement),MenuControls::Emphasis::Neutral,
        std::max(80.f*scale,width-row2Right));
    findInputActive|=ImGui::IsItemActive();
    edited|=ImGui::IsItemEdited();
    if(!wide){
        ImGui::SameLine();
        MenuControls::textSegments("##find-options",labels,scale,[&](size_t i){return i?caseMode==0:replaceMode==1;},
            [&](size_t i){if(i)caseMode=1-caseMode;else replaceMode=1-replaceMode;edited=true;},true);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("正则支持捕获组；大小写控制是否区分大小写",scale);
    }
    if(edited && directTextTool>=0){directTextTool=-1;textTab=0;changedText();}
    const int flags=replaceMode|caseMode<<1;
    if(findTracked!=find || findDraft!=draftGeneration || findFlags!=flags){
        if(findTracked!=find || findFlags!=flags){findStep=0;findResume=-1;revealFindMatch=false;if(find[0])showCanvasSource=true;}
        findTracked=find;findDraft=draftGeneration;findFlags=flags;++findEpoch;
        setFindRanges({});findError.clear();findCount=findIndex=-1;
        findDirty=bool(find[0]);findChanged=ImGui::GetTime();
    }
    if(jump && find[0] && !composingText())findStep=ImGui::GetIO().KeyShift?-1:1;
    if(findDirty && replaceMode==0 && !composingText())localFind();
    if(findDirty && !pending && !composingText() && !(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled) &&
       (findStep || ImGui::GetTime()-findChanged>=(replaceMode==1?.18:.05))){
        findDirty=false;requestedFindEpoch=findEpoch;
        submit("text.find",findParams());
    }
    if(!wide){
        ImGui::BeginDisabled(findRanges.empty() || composingText() || findReplacing);
        if(MenuControls::button("上一个",scale))findStep=-1;
        ImGui::SameLine();
        if(MenuControls::button("下一个",scale))findStep=1;
        ImGui::EndDisabled();
        ImGui::SameLine();
    }else ImGui::SameLine();
    if(findStep && findCount>=0){jumpFind(findStep,!findInputActive);findStep=0;}
    ImGui::BeginDisabled(pending || composingText() || scopedListSaved || localListRange[0]>=0 || findRanges.empty());
    if((MenuControls::button("替换",scale) || enter) && !pending && !composingText() && !findRanges.empty()){
        if(findIndex<0)jumpFind(1,!findInputActive);
        if(findIndex>=0)replaceFind(true,std::array<int,2>{findRanges[findIndex].first,findRanges[findIndex].second});
    }
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("替换当前匹配项（Enter）",scale);
    ImGui::SameLine();
    if(MenuControls::button("全部替换",scale))replaceFind(false,std::nullopt);
    ImGui::SameLine();
    ImGui::BeginDisabled(selectionStart==selectionEnd);
    if(MenuControls::button("选区替换",scale))replaceFind(false,
        std::array<int,2>{std::min(selectionStart,selectionEnd),std::max(selectionStart,selectionEnd)});
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("仅在当前选中文字范围内替换",scale);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawListStyle(float scale,bool unified){
    if(unified)MenuControls::sectionHeading("列表",scale);
    if(unified){
        if(listAutoApplyPending && !pending && !composingText() && kerningEdits.empty() && ImGui::GetTime()>=listAutoApplyAt){
            applyScheduledList();
        }
        const bool listActive=listParagraphsManaged() || (directTextTool==4 && listMode!=2);
        const bool canEditList=!newText && !scopedListSaved && draft[0] && !(pending && !tableReadPending()) && !composingText() && kerningEdits.empty();
        ImGui::BeginDisabled(!canEditList);
        const char* toggleNames[]={"项目列表","编号列表"};
        const int toggleGlyphs[]={83,84};
        MenuControls::iconGroup<2>("##list-mode",scale,false,
            [&](int i){return MenuControls::IconGroupItem{toggleNames[i],toggleGlyphs[i],listActive && listMode==i,true,false,
                newText?"请先置入新文字后再应用列表":(listActive && listMode==i)?"点击关闭":"点击开启",false};},
            [&](int i){
                if(localListRange[0]>=0){changedText();textTab=0;}
                if(listActive && listMode==i)listMode=2;
                else listMode=i;
                scheduleLiveList(false);
            },false,true);
        ImGui::EndDisabled();
        if(listActive){
            ImGui::BeginDisabled(!canEditList);
            if(listMode==0){
                const char* markers[]={"随层级 • ◦ ▪","•","◦","▪","–","✓","自定义"};
                if(MenuControls::segments("##list-markers",markers,listMarker,scale))scheduleLiveList(false);
                if(listMarker==6){
                    MenuControls::input("##list-custom","项目符号（一个字符）",listCustom,sizeof(listCustom));
                    if(ImGui::IsItemEdited())scheduleLiveList(true,.18);
                }
            }else if(listMode==1){
                const char* styles[]={"1.","1)","(1)","a)","A)","i)","I)","1.1","1.a.i"};
                if(MenuControls::segments("##list-numbering",styles,listNumbering,scale))scheduleLiveList(false);
                MenuControls::input("##list-start","起始编号 1—9999",listStart,sizeof(listStart));
                if(ImGui::IsItemEdited())scheduleLiveList(true,.18);
            }
            int indent=-1;const char* actions[]={"减少缩进","增加缩进"};const int indentGlyphs[]={99,100};
            if(MenuControls::iconSegments("##list-indent",actions,indentGlyphs,indent,scale,false,false,true)){
                const int delta=indent==0?-1:1;
                const auto changed=menuIndentLines(draft,selectionStart,selectionEnd,cursorPos,delta);
                if(!changed.error.empty()){error=changed.error;requireText(error);}
                else if(changed.text!=draft && changed.text.size()<sizeof(draft)){
                    checkpointDraft();++draftBufferId;
                    undoDrafts.back().textSelection=std::array<int,3>{selectionStart,selectionEnd,cursorPos};
                    std::snprintf(draft,sizeof(draft),"%s",changed.text.c_str());
                    selectionStart=changed.start;selectionEnd=changed.end;cursorPos=changed.cursor;
                    changedText();
                    scheduleLiveList(false,0.0,true);
                }
            }
            ImGui::EndDisabled();
            MenuControls::detailLine("Tab / Shift+Tab 调级，最多 6 级",scale);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("调整选中行或当前行。每级写入 4 个空格，保留空行，写回 Photoshop 后不自动续号。",scale);
        }
        if(scopedListSupported){
            const int first=std::min(selectionStart,selectionEnd),last=std::max(selectionStart,selectionEnd);
            const int length=int(std::strlen(draft));
            const auto boundary=[&](int at){
                return at>=0&&at<=length&&(static_cast<unsigned char>(draft[at])&0xc0)!=0x80;
            };
            const bool eligible=!pending&&!composingText()&&!newText&&!vectorObject&&!tablePlaced&&
                first<last&&boundary(first)&&boundary(last)&&draft==sourceDisplay&&!hasStyles()&&!draftListChanged&&
                fontCandidate.empty()&&fontPreview.empty();
            if(eligible || localListRange[0]>=0){
                ImGui::BeginDisabled(!eligible);
                if(MenuControls::button("预览选区列表",scale)){
                    const std::array<int,2> span{draftUnits(first),draftUnits(last)};
                    if(listMode==2)listMode=0;
                    changedText();localListRange=span;textTab=4;showCanvasSource=true;editingCanvasResult=false;
                    textDirty=false;submit("text.preview",textParams());
                }
                ImGui::EndDisabled();
            }
        }
        if(localListRange[0]>=0 && !resultPreview.empty())
            MenuControls::textPreview("##scoped-list-preview",resultPreview.c_str(),80*scale,{});
        return;
    }
    const auto updateTool=[&]{textTab=4;editingCanvasResult=false;changedText();};
    const char* lists[]={"项目列表","编号列表","移除列表"};const int listGlyphs[]={83,84,85};
    if(MenuControls::iconSegments("##list-mode",lists,listGlyphs,listMode,scale,false,false,false))updateTool();
    if(listMode==0) {
        const char* markers[]={"随层级 • ◦ ▪","•","◦","▪","–","✓","自定义"};if(MenuControls::segments("##list-markers",markers,listMarker,scale))updateTool();
        if(listMarker==6){MenuControls::input("##list-custom","项目符号（一个字符）",listCustom,sizeof(listCustom));if(ImGui::IsItemEdited())updateTool();}
    } else if(listMode==1) {
        const char* styles[]={"1.","1)","(1)","a)","A)","i)","I)","1.1","1.a.i"};if(MenuControls::segments("##list-numbering",styles,listNumbering,scale))updateTool();
        MenuControls::input("##list-start","起始编号 1—9999",listStart,sizeof(listStart));if(ImGui::IsItemEdited())updateTool();
    }
    int indent=-1;const char* actions[]={"减少缩进","增加缩进"};const int indentGlyphs[]={99,100};
    if(MenuControls::iconSegments("##list-indent",actions,indentGlyphs,indent,scale,false,false,false)){
        const int delta=indent==0?-1:1;
        if(showsCanvasResult()){
            const auto changed=menuIndentLines(draft,selectionStart,selectionEnd,cursorPos,delta);
            if(!changed.error.empty()){error=changed.error;requireText(error);}
            else if(changed.text!=draft && changed.text.size()<sizeof(draft)){
                checkpointDraft();++draftBufferId;
                std::snprintf(draft,sizeof(draft),"%s",changed.text.c_str());
                selectionStart=changed.start;selectionEnd=changed.end;cursorPos=changed.cursor;
                changedText();
            }
        }else{indentCommand=delta;restoreDraftFocus=true;}
    }
    MenuControls::detailLine("Tab / Shift+Tab 调级，最多 6 级",scale);
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("调整选中行或当前行。每级写入 4 个空格，保留空行，写回 Photoshop 后不自动续号。",scale);
}

inline void MenuToolsPanel::drawTextKind(float scale,bool available){
    if(sourceTextKind.empty() || textShapeDocument[0]<=0 || textShapeDocument[1]<=0)return;
    const char* kinds[]={"点文字","段落框"};
    int kind=draftTextKind=="box"?1:0;
    const bool lockedByMode=textTab!=0 || listParagraphsManaged() || draftListChanged;
    ImGui::BeginDisabled(!available || pending || composingText() || lockedByMode);
    if(MenuControls::segments("##native-text-kind",kinds,kind,scale)){
        checkpointDraft();
        draftTextKind=kind?"box":"paint";
        draftBoxSize=kind?(sourceTextKind=="box"?sourceBoxSize:measuredTextBox):std::array<float,2>{};
        draftBoxOffset=0;canvasWrap=paragraphIndentsSupported=kind!=0;
        if(!kind && scopedStyles){
            for(auto it=styleDraft.edits.begin();it!=styleDraft.edits.end();){
                const auto& key=it->first;
                if(key=="align"){
                    auto& runs=it->second;
                    runs.erase(std::remove_if(runs.begin(),runs.end(),[](const auto& run){
                        return run.value.is_string() && run.value!="left" && run.value!="center" && run.value!="right";
                    }),runs.end());
                    if(runs.empty())it=styleDraft.edits.erase(it);
                    else ++it;
                }else if(paragraphProperty(key) && key!="spaceBefore" && key!="spaceAfter"){
                    it=styleDraft.edits.erase(it);
                }else ++it;
            }
        }
        resizeHandle=0;showCanvasSource=true;
        editorStyleRange={-1,-1,-1,-1};changedText();
    }
    ImGui::EndDisabled();
    if(lockedByMode && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
        MenuControls::tip("拆分或列表模式下暂不可切换文字形态",scale);
}

inline void MenuToolsPanel::drawText(float scale,bool available,bool pinnedAction) {
    if(!revision.empty()){
        MenuControls::detailLine(layerName.c_str(),scale,ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.x);
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(pending || !available);
    const bool reload=revision.empty()?MenuControls::button("重新读取文字",scale):
        MenuControls::iconButton("重新读取 Photoshop 文字（将覆盖当前草稿）",88,scale);
    if(reload){
        source.clear();revision.clear();canvasState=CanvasState::idle;canvasMessage.clear();
        clearPreview();clearProof();changedText();submit("text.read",Json::object());
    }
    ImGui::EndDisabled();
    if(!revision.empty()){
        if(cachedStatsGeneration!=draftGeneration){
            cachedStatsGeneration=draftGeneration;
            int chars=0,lines=1;
            for(const unsigned char* p=reinterpret_cast<const unsigned char*>(draft);*p;++p){
                if((*p&0xc0)!=0x80)++chars;
                if(*p=='\n')++lines;
            }
            cachedCharCount=chars;cachedLineCount=lines;
        }
        char stats[64];
        std::snprintf(stats,sizeof(stats),"%d 字 · %d 行",cachedCharCount,cachedLineCount);
        MenuControls::detailLine(stats,scale);
    }
    if(revision.empty()){
        MenuTextStyle text(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",error.empty()?"正在读取文字…":error.c_str());
        return;
    }
    const char* tabs[]={"编辑","查找替换","整理","拆分","列表"};
    const char* styleTabs[]={"编辑","查找替换","整理","拆分","列表","排版"};
    const bool unified=mode=="typeset" && !tableObject;
    if(mode!="typeset"){
        if(canvasAvailable){
            ImGui::BeginDisabled(pending || draft!=sourceDisplay || hasStyles() || draftListChanged);
            if(MenuControls::button("打开文字排版",scale)){open("typeset");ImGui::EndDisabled();return;}
            ImGui::EndDisabled();
        }
        if(tableObject)return;
        if(sourceStyles.is_object()?MenuControls::segments("##text-tabs",styleTabs,textTab,scale):MenuControls::segments("##text-tabs",tabs,textTab,scale))changedText();
    }
    if(textTab==6 && !unified){
        if(!error.empty()){
            {MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",error.c_str());}
        }
        drawTable(scale);
        if(!pinnedAction)drawTypesetAction(scale,available);
        return;
    }
    sideTextActive=false;
    if(unified)drawTextKind(scale,available);
    if(!hasSplitFields() && !editingOnCanvas() && !draftInCanvas()){
        {MenuTextStyle text(MenuTextRole::Body);ImGui::TextUnformatted("编辑文字");}
        sideTextActive=drawDraft(110*scale,scale);
        markEditable(available);
    }
    int editingTool=textTab;
    const auto section=[&](int tool,const char* label){
        editingTool=tool;
        if(!unified)return textTab==tool;
        if(tool!=2 && tool!=3)return false;
        MenuControls::sectionHeading(label,scale);
        return true;
    };
    const auto updateTool=[&]{
        if(unified && editingTool!=3){
            if(directTextTool>=0){directTextTool=-1;textTab=0;changedText();}
            return;
        }
        textTab=editingTool;editingCanvasResult=false;changedText();
        if(unified && textTab==3)syncLocalSplitFields();
    };
    if(!unified && section(1,"查找替换")) {
        const char* modes[]={"普通查找","正则表达式"};if(MenuControls::segments("##replace-mode",modes,replaceMode,scale))updateTool();
        const char* cases[]={"区分大小写","忽略大小写"};if(MenuControls::segments("##replace-case",cases,caseMode,scale))updateTool();
        MenuControls::input("##find","查找内容",find,sizeof(find));if(ImGui::IsItemEdited())updateTool();
        MenuControls::input("##replacement","替换为（可留空）",replacement,sizeof(replacement));if(ImGui::IsItemEdited())updateTool();
        if(replaceMode==1){MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("Python 正则；替换可用 \\1 或 \\g<名称> 引用分组");}
    }
    if(section(2,"整理")) {
        // The canvas edits a reversible draft. The compact tool still previews a
        // selected operation until the user accepts the result.
        const bool blocked=directTextTool>=0 || (pending && !tableReadPending()) || composingText() || !kerningEdits.empty();
        const auto run=[&](int op){
            tidyMode=op;
            if(unified)applyToTextFrame(2);
            else updateTool();
        };
        const auto row=[&](const char* id,const char* const (&labels)[2],int left,int right){
            MenuControls::textSegments(id,labels,scale,
                [&](size_t i){return !unified && tidyMode==(i?right:left);},
                [&](size_t i){run(i?right:left);},false,true);
        };
        const char* letters[]={"全文大写","全文小写"};
        const char* spaces[]={"去首尾空白","合并空格"};
        const char* punctuation[]={"中英加空格","半角标点"};
        const char* lines[]={"删除空行","重复行去重"};
        const char* example="单位大写  20cm → 20CM";
        const char* units[]={ImGui::CalcTextSize(example).x+2*menuControlTextInset*scale<=ImGui::GetContentRegionAvail().x
            ?example:"单位大写"};
        ImGui::BeginDisabled(unified && blocked);
        MenuControls::textSegments("##tidy-unit",units,scale,
            [&](size_t){return !unified && tidyMode==9;},[&](size_t){run(9);},false,true);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("只把数字后的单位转大写，如 20cm → 20CM、500ml → 500ML。保留原文和乘号的大小写",scale);
        row("##tidy-case",letters,4,5);
        row("##tidy-space",spaces,0,2);
        row("##tidy-punctuation",punctuation,6,7);
        row("##tidy-lines",lines,1,8);
        const char* join[]={"合并行"};
        const float joinWidth=ImGui::CalcTextSize(join[0]).x+2*menuControlTextInset*scale;
        const bool inlineJoin=ImGui::GetContentRegionAvail().x>=joinWidth+ImGui::GetStyle().ItemSpacing.x+
            ImGui::CalcTextSize("连接符").x+2*menuControlTextInset*scale;
        MenuControls::textSegments("##tidy-join",join,scale,
            [&](size_t){return !unified && tidyMode==3;},[&](size_t){run(3);},inlineJoin);
        ImGui::EndDisabled();
        if(inlineJoin)ImGui::SameLine();
        MenuControls::input("##joiner","连接符",joiner,sizeof(joiner));
        if(ImGui::IsItemEdited() && !unified){tidyMode=3;updateTool();}
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip(std::string_view(joiner)==" "?"合并行时用一个空格连接":"合并行的连接符，留空则直接拼接",scale);
    }
    if(section(3,"拆分")) {
        const char* modes[]={"按行分组","分隔符","正则分隔"};
        if(unified){
            const bool splitActive=textTab==3;
            const float splitTop=ImGui::GetCursorScreenPos().y;
            int toggled=-1;
            ImGui::BeginDisabled(newText);
            MenuControls::textSegments("##split-mode",modes,scale,
                [&](size_t i){return splitActive && splitMode==int(i);},
                [&](size_t i){toggled=int(i);});
            ImGui::EndDisabled();
            if(newText && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
                MenuControls::tip("请先置入新文字后再拆分图层",scale);
            if(toggled>=0){
                directTextTool=-1;showCanvasSource=true;editingCanvasResult=false;
                // Leave the selection-only list preview before changedText resets its tab.
                localListRange={-1,-1};
                if(splitActive && splitMode==toggled){
                    textTab=0;groupFields.clear();pendingGroupFields.clear();pendingGroupGeneration=-1;
                    changedText();
                }else{
                    splitMode=toggled;
                    textTab=3;
                    if(splitMode==0 && !grouping[0])breakWrappedLinesForSplit();
                    splitLayout=splitMode==0 && std::string_view(draft).find_first_of("\r\n")!=std::string_view::npos?0:1;
                    changedText();
                    syncLocalSplitFields();
                }
            }
            if(textTab==3){
                if(splitMode==0){
                    MenuControls::input("##groups","留空按行，或填 1-2,3",grouping,sizeof(grouping));
                    if(ImGui::IsItemEdited())updateTool();
                }else{
                    MenuControls::input("##separator",splitMode==1?"输入分隔符":"如 [,，]",separator,sizeof(separator));
                    if(ImGui::IsItemEdited())updateTool();
                }
                const char* layouts[]={"保留位置","逐行排列"};
                if(MenuControls::segments("##split-layout",layouts,splitLayout,scale))updateTool();
                if(toggled>=0){
                    // Reveal the layout choice without scrolling the active split mode out of reach.
                    const auto& clip=ImGui::GetCurrentWindow()->InnerClipRect;
                    const float bottom=ImGui::GetItemRectMax().y;
                    if(bottom>clip.Max.y && bottom-splitTop<=clip.GetHeight())ImGui::SetScrollHereY(1.f);
                }
            }
        }else{
            if(MenuControls::segments("##split-mode",modes,splitMode,scale)){
                splitLayout=splitMode==0 && std::string_view(draft).find_first_of("\r\n")!=std::string_view::npos?0:1;
                updateTool();
            }
            if(splitMode==0){MenuControls::input("##groups","留空按行，或填 1-2,3",grouping,sizeof(grouping));if(ImGui::IsItemEdited())updateTool();}
            else {MenuControls::input("##separator",splitMode==1?"输入分隔符":"如 [,，]",separator,sizeof(separator));if(ImGui::IsItemEdited())updateTool();}
            const char* layouts[]={"保留位置","逐行排列"};if(MenuControls::segments("##split-layout",layouts,splitLayout,scale))updateTool();
            MenuControls::detailLine("留空按行拆分，最多 64 组",scale);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("分组示例：1-2,3。保留位置需要原有换行边界。",scale);
        }
    }
    if(!unified && textTab==4)drawListStyle(scale,false);
    if(textTab==5)drawTypography(scale);
    if(available && textDue(ImGui::GetTime())){textDirty=false;submit("text.preview",textParams());}
    if(textTab==1 && !planId.empty()) {
        {MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("匹配 %d 处 · 强调色为匹配内容",resultCount);}
        MenuControls::textPreview("##text-matches",matchSource.c_str(),80*scale,textMatches);
    }
    if(!pinnedAction){
        MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",textStatus().c_str());
        if(unified && textTab==3 && !planId.empty()){
            if(vectorObject && !objectSplitSupported)ImGui::TextWrapped("此对象缺少可核验的文字源或拆分能力");
            else if(const char* block=splitDraftBlockReason())ImGui::TextWrapped("%s",block);
        }
    }
    const bool showResult=mode!="typeset";
    if(showResult)
        MenuControls::textPreview("##text-result",planId.empty()?draft:resultPreview.c_str(),130*scale,{},textTab==4 && !planId.empty() && listMode!=2);
    const bool processed=textTab!=3 && !planId.empty() && resultKind=="replace";
    const bool typeset=mode=="typeset";
    ImGui::BeginDisabled(!processed || pending);
    if(textTab!=3 && (showResult || (usesCanvasResult() && directTextTool<0)) && MenuControls::button("将结果继续编辑",scale))
        continueTextResult(usesCanvasResult());
    ImGui::EndDisabled();
    if(typeset){
        if(!pinnedAction)drawTypesetAction(scale,available);
        return;
    }
    ImGui::BeginDisabled(!available || !fontCandidate.empty() || !fontPreview.empty() || !canWriteText() ||
        (hasStyles() && !processed) || (!kerningEdits.empty() && textTab!=0));
    if(MenuControls::button(vectorObject?"更新矢量文字对象":processed?"写回预览结果":"写回当前文字",scale)){
        if(processed)submit("text.apply",Json{{"revision",revision},{"plan_id",planId}});
        else {Json args={{"revision",revision},{"draft",draft}};if(draftListChanged)args["list_options"]=draftList;submit("text.write",args);}
    }
    if(!vectorObject && textTab!=3 && MenuControls::button("生成矢量智能对象",scale)){
        if(processed)submit("text.vector",Json{{"revision",revision},{"plan_id",planId}});
        else {Json args={{"revision",revision},{"draft",draft}};if(draftListChanged)args["list_options"]=draftList;submit("text.vector",args);}
    }
    ImGui::EndDisabled();
    if(textTab==3) {
        ImGui::BeginDisabled((vectorObject && !objectSplitSupported) || splitDraftBlockReason() || planId.empty() || resultKind!="split" || pending);
        if(MenuControls::button("拆成多个图层",scale))submit("text.apply",Json{{"revision",revision},{"plan_id",planId}});
        ImGui::EndDisabled();
    }
}
