#pragma once

// DirectWrite layout and hit testing, canvas background, and draft editing.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline void MenuToolsPanel::rotateViewTo(float degrees){
    const float next=std::remainder(degrees,360.f);
    canvasPan=CanvasViewTransform({},next-canvasAngle).apply(canvasPan);
    canvasAngle=next;
}

inline int MenuToolsPanel::groupCallback(ImGuiInputTextCallbackData* data){
    if(data->EventFlag==ImGuiInputTextFlags_CallbackCharFilter)return 0;
    auto& cursor=*static_cast<GroupCursor*>(data->UserData);
    if(cursor.hit>=0 && cursor.text==std::string_view(data->Buf,data->BufTextLen)){
        data->SelectionStart=cursor.anchor;data->CursorPos=data->SelectionEnd=cursor.hit;
    }
    cursor.start=data->SelectionStart;cursor.end=data->SelectionEnd;cursor.cursor=data->CursorPos;
    return 0;
}

inline bool MenuToolsPanel::shapeGroup(GroupLayout& layout,std::array<int,2> range,float width,float em,ImU32 ink,float pxPerPt){
    auto* painter=scopedStyles?canvasGlyphTarget.prepare(device):nullptr;
    if(!painter)return false;
    if(layout.generation==draftGeneration && layout.deviceGeneration==canvasGlyphTarget.generation() &&
       layout.first==range[0] && layout.last==range[1] && layout.width==width && layout.em==em &&
       layout.pxPerPt==pxPerPt && layout.ink==ink)return layout.ready;
    layout.generation=draftGeneration;layout.deviceGeneration=canvasGlyphTarget.generation();
    layout.first=range[0];layout.last=range[1];layout.width=width;layout.em=em;
    layout.pxPerPt=pxPerPt;layout.ink=ink;
    return layout.ready=shapeDraftRange(std::string_view(draft+range[0],range[1]-range[0]),range[0],styleDraft,false,
        width,1048576.f,em,ink,true,*painter,layout.rows,pxPerPt);
}

inline std::string MenuToolsPanel::splitRule()const{return std::to_string(splitMode)+"|"+std::to_string(splitLayout)+"|"+grouping+"|"+separator;}

inline bool MenuToolsPanel::hasSplitFields()const{
    return mode=="typeset" && textTab==3 && !groupFields.empty() && groupDraft==draft && groupRule==splitRule();
}

inline std::vector<std::array<int,2>> MenuToolsPanel::computeLocalSplitRanges()const{
    const std::string_view text(draft);
    if(text.empty())return {};
    std::vector<int> ends;
    if(splitMode==0){
        std::vector<int> lines;
        for(size_t i=0;i<text.size();++i)if(text[i]=='\n')lines.push_back(int(i)+1);
        // A final newline still contributes a (blank) line to the grouping expression.
        lines.push_back(int(text.size()));
        std::string spec=grouping[0]?std::string(grouping):menuDefaultGroups(draft);
        for(size_t i=0;(i=spec.find("，",i))!=std::string::npos;++i)spec.replace(i,3,",");
        int expected=1;
        size_t pos=0;
        bool ok=true;
        while(pos<spec.size()){
            while(pos<spec.size() && (spec[pos]==' ' || spec[pos]==','))++pos;
            if(pos>=spec.size())break;
            size_t comma=spec.find(',',pos);
            if(comma==std::string::npos)comma=spec.size();
            const std::string part=spec.substr(pos,comma-pos);
            pos=comma;
            int a=0,b=0;char extra=0;
            const int matched=std::sscanf(part.c_str()," %d - %d %c",&a,&b,&extra);
            if(matched==2){
                if(a!=expected || b<a || b>int(lines.size())){ok=false;break;}
                ends.push_back(lines[b-1]);expected=b+1;
            }else if(std::sscanf(part.c_str()," %d %c",&a,&extra)==1){
                if(a!=expected || a>int(lines.size())){ok=false;break;}
                ends.push_back(lines[a-1]);expected=a+1;
            }else{ok=false;break;}
            if(ends.size()>64){ok=false;break;}
        }
        if(!ok || expected!=int(lines.size())+1)return {};
    }else if(splitMode==1){
        const std::string_view sep(separator);
        if(sep.empty())return {};
        size_t at=0;
        while(at<text.size()){
            const size_t hit=text.find(sep,at);
            if(hit==std::string_view::npos)break;
            const int end=int(hit+sep.size());
            if(end>0 && (ends.empty() || end!=ends.back()))ends.push_back(end);
            if(ends.size()>64)return {};
            at=hit+sep.size();
        }
        if(ends.empty() || ends.back()!=int(text.size()))ends.push_back(int(text.size()));
    }else{
        return {};
    }
    std::vector<std::array<int,2>> ranges;
    int start=0;
    for(int end:ends){
        const int stop=(end>start && text[end-1]=='\n')?end-1:end;
        const auto group=wideText(text.substr(start,stop-start));
        if(!std::all_of(group.begin(),group.end(),menuGroupSpace))ranges.push_back({start,stop});
        start=end;
    }
    if(ranges.size()<2 || ranges.size()>64)return {};
    return ranges;
}

inline void MenuToolsPanel::syncLocalSplitFields(){
    if(mode!="typeset" || textTab!=3)return;
    auto ranges=computeLocalSplitRanges();
    if(ranges.size()>=2)replaceSplitFields(std::move(ranges));
}

inline bool MenuToolsPanel::breakWrappedLinesForSplit(){
    const std::string_view current(draft);
    // Preserve hard paragraph grouping whenever it already gives two or more groups.
    // Blank paragraphs around a single wrapped paragraph must not disable splitting.
    const auto text=wideText(current);
    const auto first=std::find_if_not(text.begin(),text.end(),menuGroupSpace);
    if(first==text.end())return false;
    const auto last=std::find_if_not(text.rbegin(),text.rend(),menuGroupSpace).base();
    if(std::find(first,last,L'\n')!=last)return false;
    const size_t index=std::count(text.begin(),first,L'\n');
    // The canvas can be off-screen or still showing the preceding preview.
    // Rebuild from the current paragraph metrics, never from stale line breaks.
    if(!localDraftReady || localDraftGeneration!=draftGeneration || !localLayoutPlan.empty()){
        if(!canvasWrap || textKindChanged() || !hasParagraphMetrics() || !scopedStyles)return false;
        const float factor=docPxPerPt>0?docPxPerPt:1.f;
        if(!layoutLocalDraft(draftBoxSize[0]*factor,draftBoxSize[1]*factor,boxFontPixels,false))return false;
    }
    if(index>=localLayout.size())return false;
    const auto& row=localLayout[index];
    if(!row.text || row.marker.text)return false;
    UINT32 count=0;
    row.text->GetLineMetrics(nullptr,0,&count);
    if(count<2 || count>64)return false;
    std::vector<DWRITE_LINE_METRICS> metrics(count);
    if(FAILED(row.text->GetLineMetrics(metrics.data(),count,&count)) || count<2)return false;
    const auto unitBytes=textUnitPositions(current);
    const UINT32 total=UINT32(unitBytes.size()-2);
    if(row.start>total || row.length>total-row.start)return false;
    std::vector<std::pair<UINT32,UINT32>> spans;
    UINT32 u=row.start;
    for(UINT32 i=0;i<count;++i){
        const auto& line=metrics[i];
        if(!line.length || line.length>total-u || line.trailingWhitespaceLength>line.length)return false;
        const UINT32 next=u+line.length;
        // Retain the original prefix and suffix, including real paragraph breaks.
        spans.emplace_back(i?u:0,i+1==count?total:next-line.trailingWhitespaceLength);
        u=next;
    }
    if(u!=row.start+row.length)return false;
    std::string rebuilt;
    std::vector<int> oldToNew(current.size()+1);
    // Track exact source units even for repeated words with different styles.
    const bool mapped=!findSourceOrigins.empty();
    if(mapped && (findOriginAnchor!=current || findSourceOrigins.size()!=total+1))return false;
    const bool track=mapped || current==sourceDisplay;
    const auto origin=[&](UINT32 n){return mapped?findSourceOrigins[n]:int(n);};
    std::vector<int> origins;
    UINT32 previous=0;
    for(size_t i=0;i<spans.size();++i){
        const auto [start,end]=spans[i];
        if(i){
            rebuilt.push_back('\n');
            if(track)origins.push_back(origin(previous));
        }
        const int b0=unitBytes[start],b1=unitBytes[end],at=int(rebuilt.size());
        for(int k=unitBytes[previous];k<b0;++k)oldToNew[k]=at;
        rebuilt.append(current.data()+b0,b1-b0);
        for(int k=b0;k<=b1;++k)oldToNew[k]=at+(k-b0);
        if(track)for(UINT32 k=start;k<end;++k)origins.push_back(origin(k));
        previous=end;
    }
    if(rebuilt.size()>=sizeof(draft))return false;
    checkpointDraft();
    if(track){
        origins.push_back(origin(total));
        findSourceOrigins=std::move(origins);findOriginAnchor=rebuilt;
    }
    const auto remap=[&](int byte,bool){return oldToNew[std::clamp(byte,0,int(current.size()))];};
    if(scopedStyles){styleDraft.remap(remap);nextCharacterStyles.clear();nextCharacterAt=-1;editorStyleRange={-1,-1,-1,-1};}
    else if(styleBytes[0]>=0){styleBytes={remap(styleBytes[0],false),remap(styleBytes[1],true)};}
    styleAnchor=rebuilt;
    std::memcpy(draft,rebuilt.c_str(),rebuilt.size()+1);
    ++draftBufferId;
    cursorPos=selectionStart=selectionEnd=0;
    return true;
}

inline int MenuToolsPanel::findGroupForCaret(const std::vector<std::array<int,2>>& ranges,int pos){
    int hit=-1;
    for(size_t i=0;i<ranges.size();++i)
        if(ranges[i][0]<=pos && pos<=ranges[i][1])hit=int(i);
    return hit;
}

inline void MenuToolsPanel::replaceSplitFields(std::vector<std::array<int,2>> ranges){
    // ImGui retains the active input's own buffer. When we can cleanly retarget
    // the caret into the matching new box (not composing IME, not dragging, no
    // range selection), split immediately with fresh widget IDs and focus it.
    if(groupFields!=ranges && groupFieldActive){
        const int target=(!composingText() && !ImGui::GetIO().MouseDown[0] && selectionStart==selectionEnd)
            ?findGroupForCaret(ranges,cursorPos):-1;
        if(target<0){
            pendingGroupFields=std::move(ranges);pendingGroupGeneration=draftGeneration;
            return;
        }
        ++groupFieldRevision;
        groupFields=std::move(ranges);groupDraft=draft;groupRule=splitRule();
        pendingGroupFields.clear();pendingGroupGeneration=-1;
        focusGroupAfterPaste=target;
        pickingGroup=-1;
        ImGui::ClearActiveID();
        return;
    }
    if(groupFields!=ranges)++groupFieldRevision;
    groupFields=std::move(ranges);groupDraft=draft;groupRule=splitRule();
    pendingGroupFields.clear();pendingGroupGeneration=-1;
}

inline void MenuToolsPanel::applyPendingSplitFields(){
    if(pendingGroupGeneration<0)return;
    if(pendingGroupGeneration!=draftGeneration || textTab!=3){
        pendingGroupFields.clear();pendingGroupGeneration=-1;
    }else if(!groupFieldActive || (!composingText() && !ImGui::GetIO().MouseDown[0] &&
             selectionStart==selectionEnd && findGroupForCaret(pendingGroupFields,cursorPos)>=0)){
        replaceSplitFields(std::move(pendingGroupFields));
    }
}

inline void MenuToolsPanel::replaceGroupText(size_t index,std::string_view text){
    auto& range=groupFields[index];
    const int previous=range[1]-range[0];
    const int delta=int(text.size())-previous;
    groupDraft.replace(range[0],previous,text);
    std::memcpy(draft,groupDraft.c_str(),groupDraft.size()+1);
    range[1]+=delta;
    for(size_t j=index+1;j<groupFields.size();++j){groupFields[j][0]+=delta;groupFields[j][1]+=delta;}
}

inline void MenuToolsPanel::drawGroupFields(ImVec2 at,float width,float em,ImU32 ink,float scale,bool reference,float sourceWidth){
    groupFieldActive=false;
    if(width<=0 || !hasSplitFields())return;
    // A paragraph frame describes the content area. Add the border outside it
    // and keep the same source-pixel layout through zoom, paint and hit testing.
    const float inset=menuCompactGap*scale;
    if(sourceWidth>0){
        at.x-=inset;at.y-=inset;width+=2*inset;
    }
    splitCanvasBounds=ImRect(at,at);
    ImGui::PushID("##canvas-split-fields");ImGui::PushID(draftBufferId);ImGui::PushID(groupFieldRevision);
    const float frameGap=std::max(8.f*scale,inset*2.f);
    const float inner=std::max(1.f,width-2*inset);
    const float layoutWidth=sourceWidth>0?sourceWidth:inner;
    const float zoom=inner/layoutWidth;
    const auto shape=[&](GroupLayout& layout,std::array<int,2> range){
        return shapeGroup(layout,range,layoutWidth,sourceWidth>0?boxFontPixels:em,ink,
                          sourceWidth>0?docPxPerPt:0.f) && !layout.rows.empty();
    };
    auto* draw=ImGui::GetWindowDrawList();
    auto* font=menuFont(MenuTextRole::Body);
    const auto& io=ImGui::GetIO();
    if(!io.MouseDown[0] || composingText())pickingGroup=-1;
    const ImRect clipBounds(draw->GetClipRectMin(),draw->GetClipRectMax());
    bool anyChanged=false;
    for(size_t i=0;i<groupFields.size();++i){
        auto& range=groupFields[i];
        const int bytes=range[1]-range[0];
        const int room=int(sizeof(draft))-int(groupDraft.size())+bytes;
        if(range[0]<0 || bytes<0 || range[1]>int(groupDraft.size()) || room<=bytes)break;
        auto& layout=groupLayouts[i];
        const bool styled=shape(layout,range);
        float height=styled?layout.rows.back().bottom*zoom:font->CalcTextSizeA(em,FLT_MAX,inner,draft+range[0],draft+range[1]).y;
        if(!styled && bytes && draft[range[1]-1]=='\n')height+=em;
        height=std::max(em,height);
        height=std::ceil(height)+2*inset;
        const ImVec2 end={at.x+width,at.y+height};
        const bool wantFocus=focusGroupAfterPaste==int(i);
        const bool visible=wantFocus || pickingGroup==int(i) || ImRect(at,end).Overlaps(clipBounds);
        if(!visible){
            splitCanvasBounds.Max=end;at.y=end.y+frameGap;
            continue;
        }
        ImGui::PushID(int(i));
        if(groupBuffer.size()<size_t(room))groupBuffer.resize(room);
        std::memcpy(groupBuffer.data(),draft+range[0],bytes);groupBuffer[bytes]=0;
        const char* content=groupBuffer.data();
        (void)content;
        draw->AddRectFilled(at,end,ImGui::GetColorU32(ImGuiCol_FrameBg,reference?1.f:.38f),ImGui::GetStyle().FrameRounding);
        const ImVec2 origin={at.x+inset,at.y+inset};
        GroupCursor cursor{std::clamp(selectionStart-range[0],0,bytes),std::clamp(selectionEnd-range[0],0,bytes),
            std::clamp(cursorPos-range[0],0,bytes),0,-1,std::string_view(draft+range[0],bytes)};
        if(styled && !composingText()){
            const bool click=ImGui::IsMouseHoveringRect(origin,{origin.x+inner,end.y}) && ImGui::IsMouseClicked(0);
            if(click || pickingGroup==int(i)){
                const int clicks=click?ImGui::GetMouseClickedCount(0):1;
                const int hit=layoutByteAt(layout.rows,{(io.MousePos.x-origin.x)/zoom,(io.MousePos.y-origin.y)/zoom},cursor.text,cursor.cursor,clicks==1);
                if(click){
                    pickingGroup=int(i);
                    groupAnchor=io.KeyShift?(cursor.cursor==cursor.start?cursor.end:cursor.start):hit;
                }
                cursor.hit=hit;cursor.anchor=groupAnchor;
                if(clicks>1){
                    pickingGroup=-1;
                    const auto selected=canvasClickRange(cursor.text,hit,clicks);
                    cursor.anchor=selected[0];cursor.hit=selected[1];
                }
            }
        }
        ImGui::SetCursorScreenPos(origin);
        if(focusGroupAfterPaste==int(i)){
            ImGui::SetKeyboardFocusHere();cursor.hit=cursor.anchor=cursor.cursor;focusGroupAfterPaste=-1;
        }
        if(styled && ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
           ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(origin,end)){
            const int hit=range[0]+layoutByteAt(layout.rows,{(io.MousePos.x-origin.x)/zoom,(io.MousePos.y-origin.y)/zoom},cursor.text,cursor.cursor);
            if(hit<std::min(selectionStart,selectionEnd) || hit>std::max(selectionStart,selectionEnd) ||
               std::min(selectionStart,selectionEnd)<range[0] || std::max(selectionStart,selectionEnd)>range[1]){
                selectionStart=selectionEnd=cursorPos=hit;cursor.hit=cursor.anchor=hit-range[0];
            }
        }
        const int previousGeneration=draftGeneration;
        const bool active=editDraftWidget(scale,[&]{
            return MenuControls::canvasText("##group-text",groupBuffer.data(),room,{inner,height-inset},em,ink,
                true,!styled,groupCallback,&cursor,true);
        },int(i));
        const bool changed=draftGeneration!=previousGeneration;
        anyChanged|=changed;
        groupFieldActive|=active;
        if(active && focusGroupAfterPaste!=int(i)){
            selectionStart=range[0]+cursor.start;selectionEnd=range[0]+cursor.end;cursorPos=range[0]+cursor.cursor;
            if(cursor.start!=cursor.end){
                lastSelectionStart=std::min(selectionStart,selectionEnd);lastSelectionEnd=std::max(selectionStart,selectionEnd);
            }
        }
        if(styled && (!changed || shape(layout,range))){
            const auto units=[&](int byte){return byte>0?MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,
                draft+range[0],std::min(byte,range[1]-range[0]),nullptr,0):0;};
            draw->PushClipRect(origin,end,true);
            drawLayoutSelection(*draw,CanvasViewTransform({},0),origin,{zoom,zoom},ink,active,false,layout.rows,
                layoutWidth,(height-inset)/zoom,units(cursor.start),units(cursor.end),units(cursor.cursor));
            draw->PopClipRect();
        }
        draw->AddRect(at,end,ImGui::GetColorU32(ImGuiCol_NavCursor,active?1.f:.48f),ImGui::GetStyle().FrameRounding,0,(active?1.5f:1.f)*menuControlBorder*scale);
        {
            MenuTextStyle badgeFont(MenuTextRole::Secondary);
            char tag[12];std::snprintf(tag,sizeof(tag),"%d",int(i)+1);
            const auto tagSize=ImGui::CalcTextSize(tag);
            const float padX=std::round(4.f*scale),padY=std::round(1.f*scale);
            const ImVec2 bEnd={at.x-std::round(4.f*scale),at.y+tagSize.y+2*padY};
            const ImVec2 bMin={bEnd.x-tagSize.x-2*padX,at.y};
            draw->AddRectFilled(bMin,bEnd,ImGui::GetColorU32(active?ImGuiCol_NavCursor:ImGuiCol_FrameBg),ImGui::GetStyle().FrameRounding);
            draw->AddText({bMin.x+padX,bMin.y+padY},ImGui::GetColorU32(active?ImGuiCol_WindowBg:ImGuiCol_TextDisabled),tag);
        }
        splitCanvasBounds.Max=end;at.y=end.y+frameGap;
        ImGui::PopID();
    }
    ImGui::PopID();ImGui::PopID();ImGui::PopID();
    if(anyChanged && !composingText() && !io.MouseDown[0]){
        syncLocalSplitFields();
        if(focusGroupAfterPaste>=0 && focusGroupAfterPaste<int(groupFields.size())){
            // The replacement input has a fresh ID. Activate it on its first
            // frame so the caret callback and incoming text use the new range.
            ImGui::PushID("##canvas-split-fields");ImGui::PushID(draftBufferId);
            ImGui::PushID(groupFieldRevision);ImGui::PushID(focusGroupAfterPaste);
            ImGui::ActivateItemByID(ImGui::GetID("##group-text"));
            ImGui::PopID();ImGui::PopID();ImGui::PopID();ImGui::PopID();
        }
    }
}

inline void MenuToolsPanel::loadViewSettings(const Json& value) {
    backgroundMode=value.value("background",0);
    const auto rgb=value.value("rgb",std::array<float,3>{1,1,1});
    std::copy(rgb.begin(),rgb.end(),backgroundRgb);
    canvasZoom=value.value("zoom",1.f);canvasPan={};canvasAngle=0;
    sourceCanvasScale=0.f;lastBaseFit=0.f;applySourceCanvasZoom=false;
    canvasZoomMode=canvasZoomDragging=canvasRotating=canvasPanning=false;
    const int scope=value.value("scope",0);
    scopeExplicit=scope!=0;styleScope=std::max(0,scope-1);
    editorStyleRange={-1,-1,-1,-1};
    viewDirty=false;
}

inline float MenuToolsPanel::photoshopViewportDpi(const Json& viewport)const{
    if(viewport.is_array() && viewport.size()==4 &&
       std::all_of(viewport.begin(),viewport.end(),[](const Json& v){return v.is_number() && std::isfinite(v.get<double>());})){
        const RECT rc{std::lround(viewport[0].get<double>()),std::lround(viewport[1].get<double>()),
                      std::lround(viewport[2].get<double>()),std::lround(viewport[3].get<double>())};
        if(rc.right>rc.left && rc.bottom>rc.top){
            if(const HMONITOR monitor=MonitorFromRect(&rc,MONITOR_DEFAULTTONEAREST)){
                const float dpi=ImGui_ImplWin32_GetDpiScaleForMonitor(monitor);
                if(std::isfinite(dpi) && dpi>0.f)return dpi;
            }
        }
    }
    if(const HWND owner=window?menuWorkspace():nullptr){
        const float dpi=ImGui_ImplWin32_GetDpiScaleForHwnd(owner);
        if(std::isfinite(dpi) && dpi>0.f)return dpi;
    }
    const float dpi=window?ImGui_ImplWin32_GetDpiScaleForHwnd(window):1.f;
    return std::isfinite(dpi) && dpi>0.f?dpi:1.f;
}

inline void MenuToolsPanel::loadDocumentView(const Json& value){
    sourceCanvasScale=0.f;applySourceCanvasZoom=false;
    if(!value.is_object())return;
    double scale=0.0;
    if(value.contains("zoom") && value.at("zoom").is_number()){
        scale=value.at("zoom").get<double>();
    }else if(value.contains("matrix_scale") && value.at("matrix_scale").is_number()){
        const double matrixScale=value.at("matrix_scale").get<double>();
        if(std::isfinite(matrixScale) && matrixScale>0.0)
            scale=matrixScale*double(photoshopViewportDpi(value.value("viewport",Json(nullptr))));
    }
    if(std::isfinite(scale) && scale>=.05 && scale<=32.0){
        sourceCanvasScale=float(scale);
        applySourceCanvasZoom=true;
    }
}

inline void MenuToolsPanel::changedView(){viewDirty=true;lastViewChange=ImGui::GetTime();}

inline void MenuToolsPanel::saveViewSettings(bool reset) {
    if(!viewDirty && !reset)return;
    const Json value=reset?Json(nullptr):Json{{"background",backgroundMode},
        {"rgb",std::array<float,3>{backgroundRgb[0],backgroundRgb[1],backgroundRgb[2]}},
        {"zoom",std::clamp(canvasZoom,.25f,8.f)},{"scope",scopeExplicit?styleScope+1:0}};
    sendMenuTool("menu.tools.preferences",Json{{"view_settings",value}});
    viewDirty=false;
}

inline std::vector<int> MenuToolsPanel::textUnitPositions(std::string_view value){
    std::vector<int> positions;
    for(int at=0;at<int(value.size());){
        unsigned code=0;
        const int bytes=ImTextCharFromUtf8(&code,value.data()+at,value.data()+value.size());
        positions.push_back(at);
        if(bytes==4)positions.push_back(at);
        at+=std::max(1,bytes);
    }
    positions.push_back(int(value.size()));
    positions.push_back(int(value.size())+1);
    return positions;
}

inline void MenuToolsPanel::clearProof(){
    for(auto** image:{&proofImage,&sharpProofImage})if(*image){(*image)->Release();*image=nullptr;}
    proofCurrent=false;sharpProofScale=sharpAttempt=1;
}

inline bool MenuToolsPanel::loadPixels(int w,int h,const void* pixels,ID3D11ShaderResourceView** proof,DXGI_FORMAT format){
    D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=1;desc.Format=format;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels,UINT(w*4),0};ID3D11Texture2D* texture=nullptr;
    if(!device || FAILED(device->CreateTexture2D(&desc,&data,&texture)))return false;
    ID3D11ShaderResourceView* view=nullptr;
    const auto created=device->CreateShaderResourceView(texture,nullptr,&view);texture->Release();
    if(FAILED(created))return false;
    if(proof){if(*proof)(*proof)->Release();*proof=view;}
    else {thumbnail=view;thumbnailSize={float(w),float(h)};}
    return true;
}

inline std::wstring MenuToolsPanel::wideText(std::string_view text){
    const int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0);
    std::wstring result(length,L'\0');
    if(length)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),result.data(),length);
    return result;
}

inline void MenuToolsPanel::setInkPreview(std::optional<EditorColorPicker::RGB> color,std::array<int,2> range){
    std::vector<std::array<int,2>> ranges;
    if(color && range[0]<range[1])ranges.push_back(range);
    setInkPreviewRanges(color,ranges);
}

inline void MenuToolsPanel::setInkPreviewRanges(std::optional<EditorColorPicker::RGB> color,const std::vector<std::array<int,2>>& ranges){
    auto* painter=color && scopedStyles && !multiText && !ranges.empty()?canvasGlyphTarget.prepare(device):nullptr;
    if(painter){
        previewInkFrame=ImGui::GetFrameCount();
        const D2D1_COLOR_F value=D2D1::ColorF((*color)[0]/255.f,(*color)[1]/255.f,(*color)[2]/255.f);
        if(previewInk && previewInkDevice==canvasGlyphTarget.generation() && previewInkRanges==ranges){
            previewInk->SetColor(value);
            return;
        }
        previewInkDevice=canvasGlyphTarget.generation();
        previewInkRanges=ranges;
        previewInkBytes=ranges.size()==1?ranges[0]:std::array<int,2>{-1,-1};
        previewInk.Reset();
        painter->CreateSolidColorBrush(value,previewInk.GetAddressOf());
    }else{
        if(!previewInk && previewInkRanges.empty())return;
        previewInk.Reset();
        previewInkRanges.clear();
        previewInkBytes={};
    }
    localDraftGeneration=-1;
    for(auto& entry:groupLayouts)entry.second.generation=-1;
}

inline bool MenuToolsPanel::layoutLocalDraft(float width,float height,float em,bool processed,ImU32 bodyInk){
    auto* painter=scopedStyles?canvasGlyphTarget.prepare(device):nullptr;
    if(!painter)return false;
    const std::string_view plan=processed?std::string_view(planId):std::string_view{};
    if(localGlyphDevice==canvasGlyphTarget.generation() && localDraftGeneration==draftGeneration &&
       std::string_view(localLayoutPlan)==plan && width==localDraftWidth && height==localDraftHeight && localDraftEm==em && localDraftInk==bodyInk)
        return localDraftReady;
    localGlyphDevice=canvasGlyphTarget.generation();++localLayoutSerial;
    localDraftGeneration=draftGeneration;localDraftWidth=width;localDraftHeight=height;localDraftEm=em;
    localLayoutPlan=plan;localDraftInk=bodyInk;
    const std::string_view text=processed?std::string_view(resultValue):std::string_view(draft);
    TextStyleDraft resultStyles;
    const auto* styles=&styleDraft;
    if(processed && !resultDraftOrigins.empty()){
        const auto before=textUnitPositions(draft);
        resultStyles=styleDraft;
        const auto after=textUnitPositions(text);
        resultStyles.remap([&](int byte,bool){return mapResultByte(byte,before,after);});
        styles=&resultStyles;
    }
    return localDraftReady=shapeDraftRange(text,0,*styles,processed,width,height,em,bodyInk,
        hasParagraphMetrics() || canvasWrap,*painter,localLayout,docPxPerPt);
}

inline bool MenuToolsPanel::shapeDraftRange(std::string_view text,int start,const TextStyleDraft& styles,bool processed,
                     float width,float height,float em,ImU32 bodyInk,bool wrap,ID2D1RenderTarget& painter,DraftRows& rows,float pxPerPt){
    const auto positions=textUnitPositions(text);
    const auto unitsAt=[&](int byte){return int(std::lower_bound(positions.begin(),positions.end(),byte)-positions.begin());};
    const bool listed=processed && textTab==4?listMode!=2:listParagraphsManaged();
    std::vector<FontSampleRaster::DraftParagraph> paragraphs;
    const int length=int(text.size());
    const auto number=[](const std::string& text,float fallback){
        char* end=nullptr;const float n=std::strtof(text.c_str(),&end);
        return end==text.c_str() || *end || !std::isfinite(n)?fallback:n;
    };
    const auto at=[&](const char* key,int byte,bool edited=true){
        return styles.current(key,{start+byte,start+byte},displayStyle,edited);
    };
    const auto referenceSize=sourceStyles.is_object() && sourceStyles.contains("size") && sourceStyles.at("size").is_string()?
        sourceStyles.at("size").get<std::string>():styleDraft.current("size",{0,0},displayStyle,false);
    const float point=pxPerPt>0?pxPerPt:em/std::max(1.f,number(referenceSize,number(styleDraft.current("size",{0,0},displayStyle,false),12.f)));
    auto hover=activeStyleRange(false);
    for(auto& pos:hover)pos=std::clamp(pos-start,0,length);
    std::vector<int> breaks{0,length};
    for(const auto* map:{&styles.source,&styles.edits})for(const auto& [key,runs]:*map){
        if(paragraphProperty(key))continue;
        for(const auto& run:runs){
            if(run.first>start && run.first<start+length)breaks.push_back(run.first-start);
            if(run.last>start && run.last<start+length)breaks.push_back(run.last-start);
        }
    }
    if(!processed && !fontPreview.empty()){breaks.push_back(hover[0]);breaks.push_back(std::min(length,hover[1]));}
    std::sort(breaks.begin(),breaks.end());breaks.erase(std::unique(breaks.begin(),breaks.end()),breaks.end());
    struct Feature {const char* key;DWRITE_FONT_FEATURE_TAG tag;};
    static constexpr Feature features[]={
        {"ligature",DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES},{"contextualLigatures",DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES},
        {"stylisticAlternates",DWRITE_FONT_FEATURE_TAG_STYLISTIC_ALTERNATES},{"swash",DWRITE_FONT_FEATURE_TAG_SWASH},
        {"titling",DWRITE_FONT_FEATURE_TAG_TITLING},{"ornaments",static_cast<DWRITE_FONT_FEATURE_TAG>(DWRITE_MAKE_OPENTYPE_TAG('o','r','n','m'))},
        {"fractions",DWRITE_FONT_FEATURE_TAG_FRACTIONS},{"ordinals",DWRITE_FONT_FEATURE_TAG_ORDINALS},
    };
    for(int first=0;first<=length;){
        int last=first;while(last<length && text[last]!='\n')++last;
        FontSampleRaster::DraftParagraph paragraph;
        paragraph.text=wideText(text.substr(first,last-first));
        paragraph.left=number(at("startIndent",first),0)*point;
        paragraph.right=number(at("endIndent",first),0)*point;
        paragraph.first=number(at("firstLineIndent",first),0)*point;
        paragraph.before=number(at("spaceBefore",first),0)*point;paragraph.after=number(at("spaceAfter",first),0)*point;
        paragraph.leading=number(at("leading",first),0)*point;
        paragraph.autoLeadingRatio=autoLeadingRatio;
        const auto align=at("align",first);
        if(align=="居中")paragraph.align=DWRITE_TEXT_ALIGNMENT_CENTER;
        else if(align=="右对齐")paragraph.align=DWRITE_TEXT_ALIGNMENT_TRAILING;
        else if(align.find("两端对齐")!=std::string::npos)paragraph.align=DWRITE_TEXT_ALIGNMENT_JUSTIFIED;
        if(listed && paragraph.align==DWRITE_TEXT_ALIGNMENT_LEADING){
            const auto leading=paragraph.text.find_first_not_of(L" \t");
            const auto delimiter=paragraph.text.find_first_of(L" \t",leading);
            if(delimiter!=std::wstring::npos && delimiter-leading<=32 &&
               paragraph.text[delimiter]==L'\t' && delimiter+1<paragraph.text.size()){
                paragraph.markerEnd=UINT32(delimiter+1);
                paragraph.listLevel=std::min<size_t>(5,(leading+3)/4);
            }
        }
        const int firstUnit=unitsAt(first);
        for(int offset=first;offset<last;){
            const int end=std::min(last,*std::upper_bound(breaks.begin(),breaks.end(),offset));
            unsigned int rgb=0;
            const auto color=at("color",offset);
            if(color.size()==7 && color[0]=='#')std::sscanf(color.c_str(),"#%x",&rgb);
            const auto font=!processed && !fontPreview.empty() && offset>=hover[0] && offset<hover[1]?fontPreview:at("fontPostScriptName",offset);
            const float size=std::clamp(number(at("size",offset),12.f)*point,.01f,65536.f);
            const int unit=unitsAt(offset);
            FontSampleRaster::DraftRun run{{UINT32(unit-firstUnit),UINT32(unitsAt(end)-unit)},
                wideText(font),size,number(at("tracking",offset),0)*size/1000,
                {float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255},
                at("syntheticBold",offset)=="开启",at("syntheticItalic",offset)=="开启",
                at("underline",offset)=="开启",at("strikethrough",offset)=="开启",{}};
            if(bodyInk && !(color.size()==7 && color[0]=='#')){
                const auto color=ImGui::ColorConvertU32ToFloat4(bodyInk);
                run.rgb={color.x,color.y,color.z};
            }
            for(const auto& feature:features){
                const auto value=at(feature.key,offset);
                if(value=="开启" || value=="关闭")run.features.push_back({feature.tag,value=="开启"?1u:0u});
            }
            const auto caps=at("fontCaps",offset),baseline=at("baseline",offset),figures=at("figureStyle",offset);
            // Photoshop's All Caps is a character style. Change only the
            // UTF-16 layout buffer, keeping the original draft and hit offsets.
            if(caps=="大写" && run.range.length && size_t(run.range.startPosition)+run.range.length<=paragraph.text.size())
                CharUpperBuffW(paragraph.text.data()+run.range.startPosition,run.range.length);
            else if(caps=="小型大写")run.features.push_back({DWRITE_FONT_FEATURE_TAG_SMALL_CAPITALS,1});
            if(baseline=="上标")run.features.push_back({DWRITE_FONT_FEATURE_TAG_SUPERSCRIPT,1});
            if(baseline=="下标")run.features.push_back({DWRITE_FONT_FEATURE_TAG_SUBSCRIPT,1});
            if(figures=="比例等高" || figures=="比例旧式")run.features.push_back({DWRITE_FONT_FEATURE_TAG_PROPORTIONAL_FIGURES,1});
            if(figures=="等宽等高" || figures=="等宽旧式")run.features.push_back({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES,1});
            if(figures=="比例等高" || figures=="等宽等高")run.features.push_back({DWRITE_FONT_FEATURE_TAG_LINING_FIGURES,1});
            if(figures=="比例旧式" || figures=="等宽旧式")run.features.push_back({DWRITE_FONT_FEATURE_TAG_OLD_STYLE_FIGURES,1});
            paragraph.runs.push_back(std::move(run));offset=end;
        }
        paragraphs.push_back(std::move(paragraph));
        if(last==length)break;
        first=last+1;
    }
    if(!fontRaster.layoutDraft(paragraphs,width,height,em,wrap,painter,rows))return false;
    if(previewInk && previewInkDevice==canvasGlyphTarget.generation() && !previewInkRanges.empty()){
        const auto before=processed && !resultDraftOrigins.empty()?textUnitPositions(draft):std::vector<int>{};
        for(auto range:previewInkRanges){
            if(processed && !resultDraftOrigins.empty()){
                for(auto& pos:range)pos=mapResultByte(pos,before,positions);
            }
            const auto from=UINT32(unitsAt(std::clamp(range[0]-start,0,length)));
            const auto to=UINT32(unitsAt(std::clamp(range[1]-start,0,length)));
            if(from>=to)continue;
            const auto tint=[&](const FontSampleRaster::DraftFragment& part){
                const auto lo=std::max(from,part.start),hi=std::min(to,part.start+part.length);
                if(part.text && lo<hi)part.text->SetDrawingEffect(previewInk.Get(),{lo-part.start,hi-lo});
            };
            for(const auto& row:rows){tint(row);tint(row.marker);}
        }
    }
    return true;
}

inline int MenuToolsPanel::layoutByteAt(const DraftRows& rows,ImVec2 point,std::string_view text,int fallback,bool caret){
    const auto row=std::lower_bound(rows.begin(),rows.end(),point.y,
        [](const auto& para,float y){return para.bottom<y;});
    if(row==rows.end())return int(text.size());
    const auto& span=row->marker.text && point.y<=row->firstLineBottom && point.x<row->x?
        row->marker:static_cast<const FontSampleRaster::DraftFragment&>(*row);
    DWRITE_HIT_TEST_METRICS hit{};BOOL trailing=FALSE,inside=FALSE;
    if(FAILED(span.text->HitTestPoint(point.x-span.x,point.y-span.y,&trailing,&inside,&hit)))return fallback;
    const auto unit=span.start+std::min(span.length,hit.textPosition+(caret && trailing?hit.length:0));
    const char* const end=text.data()+text.size();
    const char* byte=text.data();
    for(UINT32 next=0;next<unit && byte<end;){
        unsigned int ch=0;
        const int consumed=ImTextCharFromUtf8(&ch,byte,end);
        next+=ch>0xffff?2:1;
        if(!consumed || next>unit)break;
        byte+=consumed;
    }
    return int(byte-text.data());
}

inline int MenuToolsPanel::canvasByteAt(ImVec2 point,std::string_view text,bool caret)const{return layoutByteAt(localLayout,point,text,cursorPos,caret);}

inline int MenuToolsPanel::canvasByteAt(ImVec2 point)const{return canvasByteAt(point,draft);}

inline std::array<int,2> MenuToolsPanel::canvasClickRange(std::string_view text,int at,int clicks){
    const int length=int(text.size());
    at=std::clamp(at,0,length);
    if(clicks<2 || !length)return {at,at};
    int lo=at,hi=at;
    if(clicks>=3){
        while(lo>0 && text[lo-1]!='\n')--lo;
        while(hi<length && text[hi]!='\n')++hi;
        return {lo,hi};
    }
    const char* begin=text.data();
    const auto previous=[&](int i){return int(ImTextFindPreviousUtf8Codepoint(begin,begin+i)-begin);};
    if(at==length)at=previous(at);
    const auto kind=[&](int i,int& bytes){
        unsigned int cp=0;
        bytes=std::max(1,ImTextCharFromUtf8(&cp,begin+i,begin+length));
        if(cp=='\n' || cp=='\r')return 0;
        if(cp=='_')return 1;
        if(cp>0xffff)return cp>=0x20000 && cp<=0x323af?2:3;
        const WCHAR ch=WCHAR(cp);WORD flags=0,script=0;
        GetStringTypeW(CT_CTYPE1,&ch,1,&flags);GetStringTypeW(CT_CTYPE3,&ch,1,&script);
        if(flags&C1_SPACE)return 4;
        if(script&C3_IDEOGRAPH)return 2;
        if((flags&(C1_ALPHA|C1_DIGIT)) || (script&(C3_NONSPACING|C3_DIACRITIC)))return 1;
        return 3;
    };
    int bytes=0;
    const int type=kind(at,bytes);
    lo=at;hi=at+bytes;
    if(type!=0 && type!=3){
        while(lo>0){const int prev=previous(lo);if(kind(prev,bytes)!=type)break;lo=prev;}
        while(hi<length && kind(hi,bytes)==type)hi+=bytes;
    }
    return {lo,hi};
}

inline void MenuToolsPanel::beginCanvasSelection(ImVec2 point){
    const int clicks=ImGui::GetMouseClickedCount(0);
    const int at=canvasByteAt(point,draft,clicks==1);
    const auto range=canvasClickRange(draft,at,clicks);
    canvasPicking=true;canvasClickCount=clicks;
    canvasSelectionAnchor=clicks==1 && ImGui::GetIO().KeyShift?(cursorPos==selectionStart?selectionEnd:selectionStart):range[0];
    canvasPickedByte=range[1];
}

inline void MenuToolsPanel::drawGlyphs(ImDrawList& draw,const CanvasViewTransform& view,ImVec2 at,ImVec2 factor,
                       float width,float height,const std::vector<FontSampleRaster::DraftLayout>& layout,int skip){
    struct GlyphDraw {
        const std::vector<FontSampleRaster::DraftLayout>* paragraphs;
        ImVec2 at,right,down;
        float width,height;
        int skip;
        bool axisAligned;
    };
    const auto origin=view.apply(at),right=view.apply({at.x+factor.x,at.y}),down=view.apply({at.x,at.y+factor.y});
    GlyphDraw glyphs{&layout,origin,{right.x-origin.x,right.y-origin.y},{down.x-origin.x,down.y-origin.y},
        width,height,skip,view.sine==0.f && view.cosine==1.f};
    draw.AddCallback([](const ImDrawList*,const ImDrawCmd* command){
        const auto& glyphs=*static_cast<const GlyphDraw*>(command->UserCallbackData);
        const auto& data=*ImGui::GetDrawData();
        const auto* state=static_cast<ImGui_ImplDX11_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
        auto* gpu=state->DeviceContext;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
        gpu->OMGetRenderTargets(1,view.GetAddressOf(),nullptr);
        gpu->OMSetRenderTargets(0,nullptr,nullptr);
        if(auto* painter=canvasGlyphTarget.prepare(state->Device);painter && canvasGlyphTarget.bind(view.Get())){
            const auto scale=data.FramebufferScale;
            const auto screen=[&](float x,float y){return D2D1::Point2F((x-data.DisplayPos.x)*scale.x,(y-data.DisplayPos.y)*scale.y);};
            const auto min=screen(command->ClipRect.x,command->ClipRect.y),max=screen(command->ClipRect.z,command->ClipRect.w);
            const auto origin=screen(glyphs.at.x,glyphs.at.y);
            const auto ink=canvasGlyphTarget.blackBrush();
            if(min.x<max.x && min.y<max.y && ink){
                painter->BeginDraw();
                painter->SetTransform(D2D1::Matrix3x2F::Identity());
                painter->PushAxisAlignedClip(D2D1::RectF(min.x,min.y,max.x,max.y),D2D1_ANTIALIAS_MODE_ALIASED);
                painter->SetTransform(D2D1::Matrix3x2F(glyphs.right.x*scale.x,glyphs.right.y*scale.y,
                    glyphs.down.x*scale.x,glyphs.down.y*scale.y,origin.x,origin.y));
                Microsoft::WRL::ComPtr<ID2D1Factory> factory;
                Microsoft::WRL::ComPtr<ID2D1RectangleGeometry> box;
                const auto layoutBounds=D2D1::RectF(0,0,glyphs.width,glyphs.height);
                if(glyphs.axisAligned)painter->PushAxisAlignedClip(layoutBounds,D2D1_ANTIALIAS_MODE_ALIASED);
                else{
                    painter->GetFactory(factory.GetAddressOf());
                    if(SUCCEEDED(factory->CreateRectangleGeometry(layoutBounds,box.GetAddressOf())))
                        painter->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(),box.Get()),nullptr);
                }
                for(size_t i=0;i<glyphs.paragraphs->size();++i){
                    if(int(i)==glyphs.skip)continue;
                    const auto& paragraph=(*glyphs.paragraphs)[i];
                    const auto& marker=paragraph.marker;
                    if(marker.text)painter->DrawTextLayout({marker.x,marker.y},marker.text.Get(),ink,D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                    const auto options=paragraph.clipToLayout?
                        D2D1_DRAW_TEXT_OPTIONS(D2D1_DRAW_TEXT_OPTIONS_NO_SNAP|D2D1_DRAW_TEXT_OPTIONS_CLIP):
                        D2D1_DRAW_TEXT_OPTIONS_NO_SNAP;
                    painter->DrawTextLayout({paragraph.x,paragraph.y},paragraph.text.Get(),ink,options);
                }
                if(glyphs.axisAligned)painter->PopAxisAlignedClip();
                else if(box)painter->PopLayer();
                painter->PopAxisAlignedClip();
                if(FAILED(painter->EndDraw()))canvasGlyphTarget.detach();
            }
        }
        gpu->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);
    },&glyphs,sizeof(glyphs));
    draw.AddCallback(ImDrawCallback_ResetRenderState,nullptr);
}

inline void MenuToolsPanel::updateFindRects(float clipHeight){
    if(findRectsLayout==localLayoutSerial && findRectsMatches==findMatchesSerial)return;
    findRectsLayout=localLayoutSerial;findRectsMatches=findMatchesSerial;findRects.clear();
    std::vector<DWRITE_HIT_TEST_METRICS> boxes;
    std::vector<bool> zeroPlaced(findUnits.size(),false);
    const auto append=[&](const DWRITE_HIT_TEST_METRICS& hit,int index,float minimum){
        const float left=minimum>0?std::min(hit.left,localDraftWidth-minimum):hit.left;
        const ImRect clipped({std::max(0.f,left),std::max(0.f,hit.top)},
            {std::min(localDraftWidth,left+std::max(hit.width,minimum)),std::min(clipHeight,hit.top+hit.height)});
        if(clipped.Min.x<clipped.Max.x && clipped.Min.y<clipped.Max.y)findRects.push_back({clipped,index});
    };
    for(const auto& paragraph:localLayout)for(const auto* span:{
        static_cast<const FontSampleRaster::DraftFragment*>(&paragraph),&paragraph.marker}){
        if(!span->text)continue;
        const UINT32 end=span->start+span->length;
        auto found=std::lower_bound(findUnits.begin(),findUnits.end(),span->start,
            [](const auto& range,UINT32 position){return range.second<position;});
        for(;found!=findUnits.end() && found->first<=end;++found){
            const int index=int(found-findUnits.begin());
            const UINT32 first=std::max(found->first,span->start),last=std::min(found->second,end);
            if(first<last){
                UINT32 count=0;
                span->text->HitTestTextRange(first-span->start,last-first,span->x,span->y,nullptr,0,&count);
                boxes.resize(count);
                if(count && SUCCEEDED(span->text->HitTestTextRange(first-span->start,last-first,span->x,span->y,boxes.data(),count,&count)))
                    for(UINT32 n=0;n<count;++n)append(boxes[n],index,0.f);
            }else if(found->first==found->second && first==last && !zeroPlaced[index]){
                DWRITE_HIT_TEST_METRICS hit{};float x=0,y=0;
                const UINT32 position=first-span->start;
                const bool trailing=position && position==span->length;
                if(SUCCEEDED(span->text->HitTestTextPosition(position-(trailing?1:0),trailing,&x,&y,&hit))){
                    hit.left=span->x+x;hit.top=span->y+y;hit.width=0;
                    const size_t previous=findRects.size();append(hit,index,1.f);zeroPlaced[index]=findRects.size()!=previous;
                }
            }
        }
    }
}

inline void MenuToolsPanel::drawFindHighlights(ImDrawList& draw,const CanvasViewTransform& view,ImVec2 at,ImVec2 factor,float clipHeight){
    if(findDraft!=draftGeneration || findUnits.empty())return;
    updateFindRects(clipHeight);
    const ImRect visible(draw.GetClipRectMin(),draw.GetClipRectMax());
    const auto transform=[&](ImVec2 p){return ImVec2{at.x+p.x*factor.x,at.y+p.y*factor.y};};
    const auto neutral=ImGui::GetColorU32(ImGuiCol_CheckMark,.26f),selected=ImGui::GetColorU32(ImGuiCol_CheckMark,.58f);
    bool reveal=revealFindMatch;
    for(const auto& item:findRects){
        const auto points=view.quad(transform(item.bounds.Min),transform(item.bounds.Max));
        ImRect bounds(points[0],points[0]);for(const auto& corner:points)bounds.Add(corner);
        const bool current=item.index==findIndex;
        if(reveal && current){
            revealFindMatch=reveal=false;
            if(!visible.Overlaps(bounds)){
                const auto center=visible.GetCenter(),match=bounds.GetCenter();
                canvasPan.x+=center.x-match.x;canvasPan.y+=center.y-match.y;
                changedView();
            }
        }
        if(visible.Overlaps(bounds))draw.AddQuadFilled(points[0],points[1],points[2],points[3],current?selected:neutral);
    }
    if(reveal)revealFindMatch=false;
}

inline void MenuToolsPanel::drawCanvasSelection(ImDrawList& draw,const CanvasViewTransform& view,ImVec2 at,ImVec2 factor,ImU32 ink,bool focus,bool followCaret,bool matches){
    const float clipHeight=localDraftInk && !localLayout.empty()?std::max(localDraftHeight,localLayout.back().bottom):localDraftHeight;
    matches=matches && findDraft==draftGeneration && localDraftGeneration==draftGeneration;
    if(matches)drawFindHighlights(draw,view,at,factor,clipHeight);
    const bool activeMatch=matches && findIndex>=0 && findIndex<int(findRanges.size()) &&
        findRanges[findIndex].first==std::min(selectionStart,selectionEnd) &&
        findRanges[findIndex].second==std::max(selectionStart,selectionEnd);
    drawLayoutSelection(draw,view,at,factor,ink,focus,followCaret,localLayout,localDraftWidth,clipHeight,
        draftUnits(selectionStart),draftUnits(selectionEnd),draftUnits(cursorPos),!activeMatch);
}

inline void MenuToolsPanel::drawLayoutSelection(ImDrawList& draw,const CanvasViewTransform& view,ImVec2 at,ImVec2 factor,ImU32 ink,
                                bool focus,bool followCaret,const DraftRows& rows,float width,float clipHeight,
                                UINT32 firstUnit,UINT32 lastUnit,UINT32 cursorUnit,bool drawSelection){
    const UINT32 lo=std::min(firstUnit,lastUnit),hi=std::max(firstUnit,lastUnit);
    const auto transform=[&](float x,float y){return ImVec2{at.x+x*factor.x,at.y+y*factor.y};};
    if(focus && drawSelection && hi>lo){
        const auto background=ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        const bool isMainCanvas=&rows==&localLayout;
        if(isMainCanvas){
            if(cachedSelLayout!=localLayoutSerial || cachedSelFirst!=lo || cachedSelLast!=hi ||
               cachedSelWidth!=width || cachedSelHeight!=clipHeight){
                cachedSelLayout=localLayoutSerial;cachedSelFirst=lo;cachedSelLast=hi;
                cachedSelWidth=width;cachedSelHeight=clipHeight;
                cachedSelRects.clear();
                for(const auto& para:rows)for(const auto* fragment:{
                    static_cast<const FontSampleRaster::DraftFragment*>(&para),&para.marker}){
                    const auto& span=*fragment;
                    const UINT32 first=std::max(lo,span.start),last=std::min(hi,span.start+span.length);
                    if(first>=last)continue;
                    UINT32 count=0;
                    span.text->HitTestTextRange(first-span.start,last-first,span.x,span.y,nullptr,0,&count);
                    std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
                    if(SUCCEEDED(span.text->HitTestTextRange(first-span.start,last-first,span.x,span.y,boxes.data(),count,&count)))
                        for(const auto& box:boxes){
                            const ImRect clipped({std::max(0.f,box.left),std::max(0.f,box.top)},
                                {std::min(width,box.left+box.width),std::min(clipHeight,box.top+box.height)});
                            if(clipped.Min.x<clipped.Max.x && clipped.Min.y<clipped.Max.y)
                                cachedSelRects.push_back(clipped);
                        }
                }
            }
            for(const auto& clipped:cachedSelRects){
                const auto points=view.quad(transform(clipped.Min.x,clipped.Min.y),transform(clipped.Max.x,clipped.Max.y));
                draw.AddQuadFilled(points[0],points[1],points[2],points[3],background);
            }
        }else{
            for(const auto& para:rows)for(const auto* fragment:{
                static_cast<const FontSampleRaster::DraftFragment*>(&para),&para.marker}){
                const auto& span=*fragment;
                const UINT32 first=std::max(lo,span.start),last=std::min(hi,span.start+span.length);
                if(first>=last)continue;
                UINT32 count=0;
                span.text->HitTestTextRange(first-span.start,last-first,span.x,span.y,nullptr,0,&count);
                std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
                if(SUCCEEDED(span.text->HitTestTextRange(first-span.start,last-first,span.x,span.y,boxes.data(),count,&count)))
                    for(const auto& box:boxes){
                        const ImRect clipped({std::max(0.f,box.left),std::max(0.f,box.top)},
                            {std::min(width,box.left+box.width),std::min(clipHeight,box.top+box.height)});
                        if(clipped.Min.x>=clipped.Max.x || clipped.Min.y>=clipped.Max.y)continue;
                        const auto points=view.quad(transform(clipped.Min.x,clipped.Min.y),transform(clipped.Max.x,clipped.Max.y));
                        draw.AddQuadFilled(points[0],points[1],points[2],points[3],background);
                    }
            }
        }
    }
    drawGlyphs(draw,view,at,factor,width,clipHeight,rows);
    if(!focus)return;
    const UINT32 unit=cursorUnit;
    const auto row=std::lower_bound(rows.begin(),rows.end(),unit,
        [](const auto& para,UINT32 at){return para.start+para.length<at;});
    if(row==rows.end())return;
    const auto& span=row->marker.text && unit<row->start?row->marker:static_cast<const FontSampleRaster::DraftFragment&>(*row);
    const auto pos=unit-span.start;
    const bool trailing=pos && pos==span.length;
    float x=0,y=0;DWRITE_HIT_TEST_METRICS hit{};
    if(FAILED(span.text->HitTestTextPosition(pos-(trailing?1:0),trailing,&x,&y,&hit)))return;
    const auto top=view.apply(transform(span.x+x,span.y+y)),bottom=view.apply(transform(span.x+x,span.y+y+hit.height));
    if(followCaret)ImGui::ScrollToRect(ImGui::GetCurrentWindow(),ImRect(top,{top.x+1,bottom.y}),
        ImGuiScrollFlags_KeepVisibleEdgeX|ImGuiScrollFlags_KeepVisibleEdgeY);
    const auto& state=GImGui->InputTextState;
    if(!ImGui::GetIO().ConfigInputTextCursorBlink || state.CursorAnim<=0 || std::fmod(state.CursorAnim,1.2f)<=.8f)
        draw.AddLine(top,bottom,ink);
    if(GImGui->PlatformImeData.WantTextInput){
        const auto min=draw.GetClipRectMin(),max=draw.GetClipRectMax();
        GImGui->PlatformImeData.InputPos={std::clamp(top.x,min.x,max.x),std::clamp(top.y,min.y,max.y)};
        GImGui->PlatformImeData.InputLineHeight=hit.height*factor.y;
    }
}

inline bool MenuToolsPanel::loadProofPixels(BYTE* bytes,DWORD length,int width,int height,ID3D11ShaderResourceView** image){
    const auto factory=fontRaster.imagingFactory();
    if(!factory)return false;
    IWICStream* stream=nullptr;IWICBitmapDecoder* decoder=nullptr;
    IWICBitmapFrameDecode* frame=nullptr;IWICFormatConverter* converter=nullptr;
    HRESULT hr=factory->CreateStream(&stream);
    if(SUCCEEDED(hr))hr=stream->InitializeFromMemory(bytes,length);
    if(SUCCEEDED(hr))hr=factory->CreateDecoderFromStream(stream,nullptr,WICDecodeMetadataCacheOnLoad,&decoder);
    if(SUCCEEDED(hr))hr=decoder->GetFrame(0,&frame);
    UINT w=0,h=0;
    if(SUCCEEDED(hr))hr=frame->GetSize(&w,&h);
    if(SUCCEEDED(hr) && (w!=UINT(width)||h!=UINT(height)))hr=E_INVALIDARG;
    if(SUCCEEDED(hr))hr=factory->CreateFormatConverter(&converter);
    if(SUCCEEDED(hr))hr=converter->Initialize(frame,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
    bool loaded=false;
    if(SUCCEEDED(hr)){
        std::vector<BYTE> pixels(size_t(w)*h*4);
        if(SUCCEEDED(converter->CopyPixels(nullptr,w*4,UINT(pixels.size()),pixels.data())))loaded=loadPixels(width,height,pixels.data(),image);
    }
    if(converter)converter->Release();if(frame)frame->Release();if(decoder)decoder->Release();
    if(stream)stream->Release();
    return loaded;
}

inline bool MenuToolsPanel::loadCanvas(const Json& value){
    const bool proof=value.value("encoding",std::string())=="png";
    const bool reference=value.value("reference",false);
    DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto order=value.find("pixel_format");
    if(order!=value.end()){
        if(value.contains("encoding") || !order->is_string())return false;
        if(*order=="bgra")format=DXGI_FORMAT_B8G8R8A8_UNORM;
        else if(*order!="rgba")return false;
    }
    if(!proof || reference)clearPreview();
    const auto key=value.value("mapping",std::string());
    const int w=value.value("width",0),h=value.value("height",0);
    const int limit=proof?8192:(reference || value.value("background",false))?2048:640;
    if(key.size()!=32 || key.find_first_not_of("0123456789abcdef")!=std::string::npos || w<1 || h<1 || w>limit || h>limit || size_t(w)*h>16777216)return false;
    const int bytes=proof?value.value("bytes",0):w*h*4;
    if(bytes<=0||bytes>80*1024*1024)return false;
    HANDLE file=OpenFileMappingA(FILE_MAP_READ,FALSE,("Local\\151500px-menu-canvas-"+key).c_str());
    if(!file)return false;
    void* view=MapViewOfFile(file,FILE_MAP_READ,0,0,bytes);
    const bool loaded=view && (proof?loadProofPixels(static_cast<BYTE*>(view),DWORD(bytes),w,h,
        reference?&thumbnail:value.value("scale",1)>1?&sharpProofImage:&proofImage):loadPixels(w,h,view,nullptr,format));
    if(loaded && proof && reference)thumbnailSize={float(w),float(h)};
    if(view)UnmapViewOfFile(view);
    CloseHandle(file);return loaded;
}

inline void MenuToolsPanel::drawCanvasBackground(ImDrawList& draw,const std::array<ImVec2,4>& corners,int mode,bool showImage){
    if(mode==2)draw.AddQuadFilled(corners[0],corners[1],corners[2],corners[3],
        ImGui::ColorConvertFloat4ToU32({backgroundRgb[0],backgroundRgb[1],backgroundRgb[2],1.f}));
    else transparency.draw(draw,corners,device,[&](const ImU32* pixels,ID3D11ShaderResourceView** image){
        return loadPixels(2,2,pixels,image);
    });
    if(mode==0 && showImage && thumbnail)
        draw.AddImageQuad((ImTextureID)(intptr_t)thumbnail,corners[0],corners[1],corners[2],corners[3]);
}

inline void MenuToolsPanel::requestCanvas(){
    if(pending || revision.empty() || canvasState==CanvasState::stale)return;
    canvasState=CanvasState::waiting;canvasMessage.clear();
    Json args{{"revision",revision},{"background",!standaloneTable && !standaloneDimension && !standaloneArrange && !newText && !multiText}};
    if(standaloneDimension && dimensionEditingGroupId>0)args["exclude_group_id"]=dimensionEditingGroupId;
    submit("text.canvas",std::move(args));
}

inline bool MenuToolsPanel::draftInCanvas()const{
    return mode=="typeset" && textTab!=6 && !revision.empty() && (!thumbnail || fallbackDraftActive);
}

inline bool MenuToolsPanel::editingOnCanvas()const{
    return mode=="typeset" && canvasTextFrame && thumbnail && textTab!=6 && !fallbackDraftActive;
}

inline bool MenuToolsPanel::hasParagraphMetrics()const{
    return boxFontPixels>0 && draftBoxSize[0]>0 && draftBoxSize[1]>0;
}

inline bool MenuToolsPanel::ownsDraftContext(POINT screen)const{
    if(!active || mode!="typeset")return false;
    if(standaloneDimension)return true;
    if(!ready || composingText())return false;
    const ImVec2 point{float(screen.x),float(screen.y)};
    return std::any_of(draftContextAreas.begin(),draftContextAreas.end(),
        [&](const ImRect& area){return area.Contains(point);});
}

inline MenuToolsPanel::StyledTextClip& MenuToolsPanel::textClipboard(){
    static StyledTextClip clip{};
    return clip;
}

inline TextStyleDraft::Runs MenuToolsPanel::clipboardStyles(int first,int last,bool includeParagraphs)const{
    TextStyleDraft::Runs result;
    std::set<std::string> keys;
    for(const auto* ranges:{&styleDraft.source,&styleDraft.edits})
        for(const auto& [key,runs]:*ranges)if(includeParagraphs || !paragraphProperty(key))keys.insert(key);
    const std::string_view body(draft);
    for(const auto& key:keys){
        if(paragraphProperty(key)){
            for(int head=first;head<last;){
                const auto newline=body.find('\n',head);
                const int stop=int(newline==body.npos?body.size():newline);
                if((!head || body[head-1]=='\n') && stop<=last){
                    const auto base=styleDraft.source.find(key),edit=styleDraft.edits.find(key);
                    const auto staged=edit==styleDraft.edits.end()?nullptr:TextStyleDraft::valueAt(edit->second,head);
                    const auto original=base==styleDraft.source.end()?nullptr:TextStyleDraft::valueAt(base->second,head);
                    Json value=staged?*staged:original?parseDisplayedStyle(key,original->get<std::string>()):Json(nullptr);
                    if(!value.is_null())result[key].push_back({head-first,stop+1-first,std::move(value)});
                }
                head=stop+1;
            }
            continue;
        }
        std::set<int> edges{first,last};
        for(const auto* ranges:{&styleDraft.source,&styleDraft.edits}){
            auto it=ranges->find(key);
            if(it==ranges->end())continue;
            for(const auto& run:it->second){
                if(run.first>first && run.first<last)edges.insert(run.first);
                if(run.last>first && run.last<last)edges.insert(run.last);
            }
        }
        for(auto at=edges.begin();at!=edges.end() && std::next(at)!=edges.end();++at){
            const int end=*std::next(at);
            Json value=styleDraft.overrideFor(key.c_str(),{*at,end});
            if(value.is_null())value=parseDisplayedStyle(key,styleDraft.current(key.c_str(),{*at,*at},displayStyle,false));
            if(!value.is_null())result[key].push_back({*at-first,end-first,std::move(value)});
        }
    }
    return result;
}

inline void MenuToolsPanel::applyClipboardStyles(const TextStyleDraft::Runs& runs,int at,int length,bool uniform){
    const std::string_view body(draft);
    for(const auto& [key,entries]:runs){
        if(key=="color" && !textRgb)continue;
        const bool paragraph=paragraphProperty(key);
        for(const auto& run:entries){
            const int first=at+(uniform?0:run.first),last=at+(uniform?length:run.last);
            if(!canApplyStyleKey(key,run.value))continue;
            if(paragraph){
                // Only a complete pasted paragraph owns the destination's paragraph marker.
                if(uniform || first<0 || last<=first || size_t(last-1)>body.size() ||
                   (first && body[first-1]!='\n') || (size_t(last-1)<body.size() && body[last-1]!='\n'))continue;
            }
            styleDraft.set(key.c_str(),{first,last},run.value);
        }
    }
    editorStyleRange={-1,-1,-1,-1};
    localDraftGeneration=-1;
}

inline std::array<int,2> MenuToolsPanel::clipboardSelection(int anchor,int end,int caret){
    if(anchor==end)return {caret,caret};
    return {std::min(anchor,end),std::max(anchor,end)};
}

template<class Draw>
inline bool MenuToolsPanel::editDraftWidget(float scale,const Draw& drawInput,int group){
    const auto id=ImGui::GetID(group>=0?"##group-text":"##draft");
    const int start=group>=0?groupFields[group][0]:0;
    const int end=group>=0?groupFields[group][1]:int(std::strlen(draft));
    auto* state=ImGui::GetInputTextState(id);
    const auto& io=ImGui::GetIO();
    const bool active=scopedStyles && state && ImGui::GetActiveID()==id && !composingText() &&
        !(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled);
    const auto range=active?clipboardSelection(start+state->GetSelectionStart(),start+state->GetSelectionEnd(),start+state->GetCursorPos()):
        clipboardSelection(selectionStart,selectionEnd,cursorPos);
    const int first=range[0],last=range[1];
    const bool ctrl=active && io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper;
    const bool shift=active && io.KeyShift && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper;
    const auto pressed=[&](ImGuiKey k){return ImGui::IsKeyPressed(k,ImGuiInputFlags_None,id);};
    const bool copy=(ctrl && (pressed(ImGuiKey_C) || pressed(ImGuiKey_X) || pressed(ImGuiKey_Insert))) ||
        (shift && pressed(ImGuiKey_Delete));
    const bool paste=(ctrl && pressed(ImGuiKey_V)) || (shift && pressed(ImGuiKey_Insert));
    auto& clip=textClipboard();
    const std::string_view before(draft);
    const bool valid=first>=start && last>=first && last<=end && size_t(last)<=before.size();
    StyledTextClip copied{};
    if(copy && valid && last>first){
        copied.text=before.substr(first,last-first);copied.styles=clipboardStyles(first,last,true);
    }
    const auto sequence=GetClipboardSequenceNumber();
    const bool richPaste=paste && valid && sequence && sequence==clip.sequence && !clip.styles.empty();
    std::string expected;
    if(richPaste){
        expected=before;expected.replace(first,last-first,clip.text);
    }
    const bool structuralEdit=indentCommand!=0 || ImGui::IsKeyPressed(ImGuiKey_Tab,ImGuiInputFlags_None,ImGuiKeyOwner_Any);
    const bool liveList=mode=="typeset" && group<0 && !scopedListSaved && localListRange[0]<0 &&
        textTab!=3 && listParagraphsManaged() && listMode!=2;
    const std::string prevSnapshot=liveList?std::string(draft):std::string();
    const std::array<int,3> priorSelection=active?
        std::array<int,3>{state->GetSelectionStart(),state->GetSelectionEnd(),state->GetCursorPos()}:
        std::array<int,3>{selectionStart,selectionEnd,cursorPos};
    listIndented=false;
    const bool edited=drawInput();
    const bool focused=ImGui::IsItemActive();
    if(scopedStyles && ImGui::IsItemVisible() && !(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled)){
        ImRect area(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        area.ClipWith(ImGui::GetCurrentWindow()->ClipRect);
        draftContextAreas.push_back(area);
    }
    if(copy && !copied.text.empty()){
        const auto after=GetClipboardSequenceNumber();
        const char* text=ImGui::GetClipboardText();
        if(after && after!=sequence && text && copied.text==text){
            copied.sequence=after;clip=std::move(copied);
        }
    }
    if(edited || (richPaste && expected==draft && sequence==GetClipboardSequenceNumber())){
        const auto oldText=group>=0?std::string_view(groupDraft).substr(start,end-start):std::string_view(styleAnchor);
        const auto newText=group>=0?std::string_view(groupBuffer.data()):std::string_view(draft);
        const int at=first-start,added=int(newText.size())-int(oldText.size());
        const bool typing=focused && first==last && at>=0 && size_t(at)<=oldText.size() && added>0 &&
            !copy && !paste && !structuralEdit && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper &&
            newText.substr(0,at)==oldText.substr(0,at) && newText.substr(at+added)==oldText.substr(at) &&
            newText.substr(at,added).find_first_of("\r\n\t")==std::string_view::npos;
        const double now=ImGui::GetTime();
        if(!typing || typingWidget!=id || typingCaret!=first || now-typingTime>=.6){
            checkpointDraft(group>=0?nullptr:styleAnchor.c_str());
            if(liveList)undoDrafts.back().textSelection=priorSelection;
        }
        typingWidget=typing?id:0;typingCaret=first+added;typingTime=now;
        if(group>=0 && edited)replaceGroupText(group,groupBuffer.data());
        changedText();
        if(richPaste && expected==draft && sequence==GetClipboardSequenceNumber())
            applyClipboardStyles(clip.styles,first,int(clip.text.size()),false);
        if(liveList && draft[0]){
            const bool handledBackspace=edited && handleListMarkerBackspace(prevSnapshot,draft,first,last);
            if(listIndented || handledBackspace || draftNeedsListSync(prevSnapshot,draft))scheduleLiveList(false,0.0,true);
        }
    }
    if(!edited && typingWidget==id && (!focused || selectionStart!=selectionEnd || cursorPos!=typingCaret))typingWidget=0;
    if(scopedStyles && !composingText() && !(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled) &&
       ImGui::BeginPopupContextItem("##draft-paste")){
        const char* clipboard=ImGui::GetClipboardText();
        std::string text;
        if(clipboard){
            const size_t bytes=strnlen(clipboard,sizeof(draft));
            if(bytes<sizeof(draft))text.assign(clipboard,bytes);
        }
        const auto destination=clipboardSelection(selectionStart,selectionEnd,cursorPos);
        const int lo=destination[0],hi=destination[1];
        const bool rich=clip.sequence && clip.sequence==GetClipboardSequenceNumber() && text==clip.text && !clip.styles.empty();
        std::string normalized;
        for(size_t i=0;i<text.size();++i){
            if(text[i]=='\r'){
                normalized.push_back('\n');
                if(i+1<text.size() && text[i+1]=='\n')++i;
            }else normalized.push_back(text[i]);
        }
        std::string next=draft;
        bool fits=lo>=start && hi>=lo && hi<=end && size_t(hi)<=next.size() && !normalized.empty();
        if(fits){
            next.replace(lo,hi-lo,normalized);
            const int units=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,next.data(),int(next.size()),nullptr,0);
            fits=next.size()<sizeof(draft) && units>0 && units<=20000;
        }
        ImGui::BeginDisabled(!rich || !fits);
        const bool keep=MenuControls::button("保留样式粘贴",scale);
        ImGui::EndDisabled();ImGui::BeginDisabled(!fits);
        const bool plain=MenuControls::button("不带样式粘贴",scale);
        ImGui::EndDisabled();
        if(keep || plain){
            const int styleAt=lo==end && lo>start?int(ImTextFindPreviousUtf8Codepoint(draft,draft+lo)-draft):lo;
            const auto target=plain?clipboardStyles(styleAt,styleAt+1):TextStyleDraft::Runs{};
            checkpointDraft();
            if(liveList)undoDrafts.back().textSelection=std::array<int,3>{selectionStart,selectionEnd,cursorPos};
            if(group>=0){
                replaceGroupText(group,std::string_view(next).substr(start,end-start-(hi-lo)+normalized.size()));
                focusGroupAfterPaste=group;
            }else std::memcpy(draft,next.c_str(),next.size()+1);
            changedText();
            applyClipboardStyles(keep?clip.styles:target,lo,int(normalized.size()),plain);
            cursorPos=selectionStart=selectionEnd=lo+int(normalized.size());
            ++draftBufferId;restoreDraftFocus=group<0;ImGui::CloseCurrentPopup();
            if(mode=="typeset" && group<0 && !scopedListSaved && localListRange[0]<0 &&
               textTab!=3 && listParagraphsManaged() && listMode!=2 && draft[0])
                scheduleLiveList(false,0.0,true);
        }
        ImGui::EndPopup();
    }
    return focused;
}

inline bool MenuToolsPanel::drawDraft(float height,float scale) {
    ImGui::PushID(int(menuEpoch));
    ImGui::PushID(draftBufferId);
    bool active;
    if(hasParagraphMetrics()){
        // Lay out in Photoshop source pixels. Only the viewport scrolls when the panel is narrow.
        MenuTextStyle body(MenuTextRole::Body);
        ImGui::BeginChild("##body-viewport",{-1,height},ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar);
        const ImVec2 origin=ImGui::GetCursorScreenPos();
        const float boxScale=docPxPerPt>0.f?docPxPerPt:1.f;
        const float boxW=draftBoxSize[0]*boxScale,boxH=draftBoxSize[1]*boxScale;
        const float em=ImGui::GetFontSize(),zoom=em/boxFontPixels;
        const auto ink=ImGui::GetColorU32(ImGuiCol_Text);
        const bool styled=layoutLocalDraft(boxW,boxH,boxFontPixels,false,ink);
        const float contentHeight=styled && !localLayout.empty()?std::max(boxH,localLayout.back().bottom):boxH;
        const ImVec2 size={std::max(1.f,boxW*zoom),std::max(em,contentHeight*zoom)};
        const int before=cursorPos;
        const auto pointer=ImGui::GetIO().MousePos;
        if(!ImGui::IsMouseDown(0))canvasPicking=false;
        if(styled && ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
           ImGui::IsMouseHoveringRect(origin,{origin.x+size.x,origin.y+size.y})){
            beginCanvasSelection({(pointer.x-origin.x)/zoom,(pointer.y-origin.y)/zoom});
        }
        pickFromLayout=styled && canvasPicking && !composingText();
        if(pickFromLayout && canvasClickCount==1)canvasPickedByte=canvasByteAt({(pointer.x-origin.x)/zoom,(pointer.y-origin.y)/zoom});
        if(restoreDraftFocus)ImGui::SetKeyboardFocusHere();
        active=editDraftWidget(scale,[&]{return MenuControls::canvasText("##draft",draft,sizeof(draft),size,em,ink,true,!styled,draftCallback,this,mode=="typeset");});
        pickFromLayout=false;
        if(styled){
            // Keep overset paragraphs editable here even though the document clips them.
            drawCanvasSelection(*ImGui::GetWindowDrawList(),CanvasViewTransform({},0),origin,{zoom,zoom},ink,
                active && localDraftGeneration==draftGeneration,active && cursorPos!=before);
        }
        ImGui::EndChild();
    }else{
        if(restoreDraftFocus)ImGui::SetKeyboardFocusHere();
        active=editDraftWidget(scale,[&]{return MenuControls::multiline("##draft",draft,sizeof(draft),height,draftCallback,this,mode=="typeset");});
    }
    ImGui::PopID();ImGui::PopID();
    return active;
}

inline void MenuToolsPanel::maybeProof(bool available,const std::string& key,Json args){
    const auto now=ImGui::GetTime();
    if(!available || pending || resizeHandle || now-std::max(textChanged,canvasInteraction)<(fontPreview.empty()?.35:.12) || composingText())return;
    if(proofAttempt!=key){
        proofAttempt=key;pendingProofScale=1;
    }else if(proofCurrent && wantedProofScale>sharpAttempt && now-proofZoomChanged>=.4){
        pendingProofScale=sharpAttempt=wantedProofScale;args["scale"]=pendingProofScale;
    }else return;
    if(backgroundMode)args["isolated"]=true;
    previewGeneration=draftGeneration;submit("text.proof",std::move(args));
}

inline bool MenuToolsPanel::usesCanvasResult()const{return mode=="typeset" && textTab>=1 && textTab<=4;}

inline bool MenuToolsPanel::showsCanvasResult()const{return usesCanvasResult() && !showCanvasSource && !editingCanvasResult && !planId.empty() &&
    (textTab==3?resultKind=="split":resultKind=="replace") &&
    (!(canvasTextActive || fallbackDraftActive) || !composingText());}

inline void MenuToolsPanel::drawTypesetViewport(float scale,ImVec2 bounds,float gap,float h,ImU32 pasteboardColor,
                            bool available,bool hostForeground,bool canIsolate,bool focusText,bool fitView) {
    const float centerWidth=bounds.x,bodyHeight=bounds.y;
    // Only canvasPan moves this viewport. ImGui can otherwise scroll the
    // child to reveal an off-screen text caret, leaving a bare strip.
    const bool showFind=textTab!=3 && !tableObject && !revision.empty();
    const bool wideFind=centerWidth>=420*scale;
    const float findHeight=showFind?(wideFind?2.f:3.f)*(h+ImGui::GetStyle().ItemSpacing.y)+menuDenseGap*scale:0.f;
    ImGui::BeginGroup();
    const bool showCharacterBar=!tableObject && sourceStyles.is_object() && !revision.empty();
    const int ribbonColumns=centerWidth>=820.f*scale?4:2;
    const float ribbonHeading=menuFont(MenuTextRole::Secondary)->LegacySize;
    const float ribbonRowGap=menuCompactGap*scale;
    const float exactRibbonHeight=std::ceil(2.f*7.f*scale+ribbonHeading+4.f*h+4.f*ribbonRowGap+2.f*menuControlBorder*scale);
    const bool ribbonFitsNoScroll=ribbonColumns==4 && exactRibbonHeight<=bodyHeight*.44f;
    const float characterHeight=showCharacterBar?(ribbonFitsNoScroll?exactRibbonHeight:std::min(bodyHeight*.36f,exactRibbonHeight)):0;
    if(showCharacterBar){
        MenuControls::CharacterRibbonStyle ribbonStyle(scale);
        const ImGuiWindowFlags ribbonFlags=ribbonFitsNoScroll?(ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse):ImGuiWindowFlags_None;
        ImGui::BeginChild("##layout-character-bar",{centerWidth,characterHeight},ImGuiChildFlags_Borders,ribbonFlags);
        drawTypography(scale,TypographyRegion::character,ribbonColumns);
        ImGui::EndChild();
    }
    if(previewInk && previewInkFrame!=ImGui::GetFrameCount())
        setInkPreviewRanges(std::nullopt,{});
    ImGui::SetNextWindowScroll({0,0});
    ImGui::BeginChild("##layout-canvas",{centerWidth,std::max(h,bodyHeight-findHeight-(showFind?gap:0)-characterHeight-(showCharacterBar?gap:0))},
        ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    applyPendingSplitFields();
    const bool splitCanvas=hasSplitFields();
    if(!splitCanvas){groupFieldActive=false;splitCanvasBounds={};}
    const bool processedCanvas=textTab!=3 && directTextTool<0 && showsCanvasResult();
    const bool shapedResult=processedCanvas && textTab!=3 && editingOnCanvas() && scopedStyles && canvasGlyphTarget.prepare(device);
    const int shownBackground=canIsolate?backgroundMode:0;
    if(canvasState==CanvasState::limited || canvasState==CanvasState::failed){
        ImGui::BeginDisabled(pending || !hostForeground);
        if(MenuControls::button("重试背景",scale))requestCanvas();
        ImGui::EndDisabled();
    }
    if(canvasState==CanvasState::waiting || !canvasMessage.empty()){
        MenuTextStyle status(MenuTextRole::Secondary);
        ImGui::TextWrapped("%s",canvasState==CanvasState::waiting?"正在读取背景…":canvasMessage.c_str());
    }else if(textTab==6 && tableObject && backgroundMode==0 && thumbnail && !tableHasPlacement()){
        MenuTextStyle status(MenuTextRole::Secondary);
        ImGui::TextWrapped("表格变换无法对齐文档背景，可切换透明或纯色背景。");
    }
    const auto extent=ImGui::GetContentRegionAvail(),p=ImGui::GetCursorScreenPos();
    if(multiText){
        canvasTextActive=fallbackDraftActive=false;
        drawMultiTextCanvas(scale,available && hostForeground,extent,pasteboardColor);
    }else if(tableObject && textTab==6){
        canvasTextActive=fallbackDraftActive=false;
        drawTableCanvas(scale,pasteboardColor,available && hostForeground && (!pending || tableReadPending()));
    }else if(processedCanvas && !shapedResult){
        canvasTextActive=fallbackDraftActive=false;
        MenuControls::textPreview("##canvas-processed-text",resultPreview.c_str(),std::max(h,extent.y-gap),
            {},textTab==4 && listMode!=2);
        if(available && hostForeground && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            if(textTab==3){showCanvasSource=true;restoreDraftFocus=true;}
            else continueTextResult(true);
        }
    }else if(draftInCanvas()){
        const ImVec2 doc={tableCanvas[0],tableCanvas[1]},end={p.x+extent.x,p.y+extent.y};
        const bool withTable=doc.x>0 && doc.y>0 && !cells.empty() && (tablePlaced || ImGui::GetDragDropPayload());
        const float fit=withTable?std::min(extent.x/doc.x,extent.y/doc.y)*canvasZoom:0;
        const ImVec2 top={p.x+(extent.x-doc.x*fit)*.5f+canvasPan.x,p.y+(extent.y-doc.y*fit)*.5f+canvasPan.y};
        const auto pointer=ImGui::GetIO().MousePos;
        const bool hit=withTable && tablePlaced && tableControlBounds(top,doc,fit,h).Contains(pointer);
        if(hit)ImGui::GetIO().MousePos={-FLT_MAX,-FLT_MAX};
        if(splitCanvas){
            fallbackDraftActive=canvasTextActive=false;
            if(ImGui::BeginChild("##split-without-background",extent)){
                drawGroupFields(ImGui::GetCursorScreenPos(),ImGui::GetContentRegionAvail().x,
                    ImGui::GetFontSize(),ImGui::GetColorU32(ImGuiCol_Text),scale);
            }
            ImGui::EndChild();
        }else fallbackDraftActive=drawDraft(std::max(h,extent.y-gap),scale);
        if(hit)ImGui::GetIO().MousePos=pointer;
        if(withTable)drawTableControl(scale,available && hostForeground && (!pending || tableReadPending()),
            p,end,top,doc,fit,CanvasViewTransform({},0));
        markEditable(available && hostForeground);
    }else if(thumbnail && extent.x>1 && extent.y>1){
        if(editingOnCanvas())markEditable(available && hostForeground);
        const ImVec2 end={p.x+extent.x,p.y+extent.y};
        const auto visibleSize=ImVec2{canvasSourceWidth>0?canvasSourceWidth:(tableCanvas[0]>0?tableCanvas[0]:thumbnailSize.x),
            canvasSourceHeight>0?canvasSourceHeight:(tableCanvas[1]>0?tableCanvas[1]:thumbnailSize.y)};
        const float baseFit=std::min(extent.x/visibleSize.x,extent.y/visibleSize.y);
        lastBaseFit=baseFit;
        const float minZoom=minCanvasZoom(baseFit),maxZoom=maxCanvasZoom(baseFit);
        const auto& io=ImGui::GetIO();
        const auto pointer=io.MousePos;
        const bool hovered=ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows|ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
            && ImGui::IsMouseHoveringRect(p,end);
        if(!hostForeground)canvasPanning=canvasRotating=canvasZoomDragging=false;
        if(!hostForeground || (canvasZoomMode && !composingText() &&
           (ImGui::IsKeyPressed(ImGuiKey_Escape,false) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))))
            canvasZoomMode=canvasZoomDragging=false;
        // The editor owns these view shortcuts only between text edits.
        // ImGui assigns a window move ID to a drag starting on empty canvas.
        const bool canvasDrag=canvasRotating || canvasZoomDragging || canvasPanning;
        const bool ownsBlankDrag=canvasDrag && GImGui->ActiveIdWindow && GImGui->ActiveId==GImGui->ActiveIdWindow->MoveId;
        const bool browseBase=available && hostForeground && (!ImGui::IsAnyItemActive() || ownsBlankDrag) && !restoreDraftFocus &&
            !resizeHandle && !io.KeyCtrl && !io.KeySuper && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && !composingText();
        const bool browse=browseBase && !io.KeyAlt;
        const bool framing=browse && !io.KeyShift && editingOnCanvas() && ImGui::IsKeyDown(ImGuiKey_F);
        if(framing && ImGui::IsKeyPressed(ImGuiKey_F,false))focusText=true;
        const bool hand=browse && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_Space);
        const bool rotate=browse && editingOnCanvas() && scopedStyles && canvasGlyphTarget.prepare(device) &&
            ImGui::IsKeyDown(ImGuiKey_R);
        const bool zooming=!hand && !rotate && (canvasZoomMode || (browseBase && !io.KeyShift && ImGui::IsKeyDown(ImGuiKey_Z)));
        const ImVec2 center={p.x+extent.x*.5f,p.y+extent.y*.5f};
        const ImVec2 zoomEnd={std::clamp(pointer.x,p.x,end.x),std::clamp(pointer.y,p.y,end.y)};
        if(!rotate || !ImGui::IsMouseDown(ImGuiMouseButton_Left))canvasRotating=false;
        const ImVec2 ray={pointer.x-center.x,pointer.y-center.y};
        if(rotate && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            canvasRotating=true;previousRotationRay=ray;unsnappedAngle=canvasAngle;
        }
        if(canvasRotating && ImGui::IsMousePosValid(&pointer)){
            unsnappedAngle=std::remainder(unsnappedAngle+CanvasViewTransform::turn(previousRotationRay,ray,5*scale),360.f);
            previousRotationRay=ray;
            rotateViewTo(io.KeyShift?std::round(unsnappedAngle/15.f)*15.f:unsnappedAngle);
        }
        if(hovered && framing)navigationPointer=CanvasPointer::focus;
        if(hovered && hand)navigationPointer=CanvasPointer::hand;
        if((hovered && rotate) || canvasRotating)navigationPointer=CanvasPointer::rotate;
        if((hand || rotate) && hovered)canvasCursor=ImGuiMouseCursor_Hand;
        if(zooming && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            canvasZoomDragging=true;canvasZoomStart=zoomEnd;
        }
        if((zooming && hovered) || canvasZoomDragging){
            canvasCursor=ImGuiMouseCursor_ResizeAll;navigationPointer=CanvasPointer::zoom;
        }
        if(canvasZoomDragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)){
            canvasZoomDragging=false;
            const float width=std::abs(canvasZoomStart.x-zoomEnd.x),height=std::abs(canvasZoomStart.y-zoomEnd.y);
            if(ImGui::IsMousePosValid(&pointer) && width>=6*scale && height>=6*scale){
                const float next=std::clamp(canvasZoom*std::min(extent.x/width,extent.y/height),minZoom,maxZoom);
                canvasPan={(center.x+canvasPan.x-(canvasZoomStart.x+zoomEnd.x)*.5f)*next/canvasZoom,
                    (center.y+canvasPan.y-(canvasZoomStart.y+zoomEnd.y)*.5f)*next/canvasZoom};
                canvasZoom=next;canvasZoomMode=false;applySourceCanvasZoom=false;changedView();
            }else if(zooming && hovered && width<6*scale && height<6*scale){
                const float next=std::clamp(canvasZoom*(io.KeyAlt?1.f/1.2f:1.2f),minZoom,maxZoom);
                const float ratio=next/canvasZoom;
                canvasPan={pointer.x-center.x+(center.x+canvasPan.x-pointer.x)*ratio,
                    pointer.y-center.y+(center.y+canvasPan.y-pointer.y)*ratio};
                canvasZoom=next;canvasZoomMode=false;applySourceCanvasZoom=false;changedView();
            }
        }
        if(hovered){
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,ImGui::GetCurrentWindow()->ID);
            if(!zooming && io.MouseWheel && !resizeHandle && io.KeyAlt && editingOnCanvas() && scopedStyles && !composingText()){
                rotateViewTo(canvasAngle+io.MouseWheel*15.f);
            }else if(!zooming && io.MouseWheel && !resizeHandle){
                const float next=std::clamp(canvasZoom*std::pow(1.2f,io.MouseWheel),minZoom,maxZoom);
                const float shift=1.f-next/canvasZoom;
                canvasPan.x+=(io.MousePos.x-p.x-extent.x*.5f-canvasPan.x)*shift;
                canvasPan.y+=(io.MousePos.y-p.y-extent.y*.5f-canvasPan.y)*shift;
                canvasZoom=next;applySourceCanvasZoom=false;
                changedView();
            }
        }
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle))canvasPanning=false;
        if(canvasPanning && (ImGui::IsMouseDragging(0,2*scale) || ImGui::IsMouseDragging(2,2*scale))){
            canvasPan={panBefore.x+io.MousePos.x-panGestureStart.x,panBefore.y+io.MousePos.y-panGestureStart.y};
        }
        const CanvasViewTransform rotation({},canvasAngle);
        const auto rotatedSize=[&](ImVec2 size){
            return ImVec2{std::abs(rotation.cosine)*size.x+std::abs(rotation.sine)*size.y,
                std::abs(rotation.sine)*size.x+std::abs(rotation.cosine)*size.y};
        };
        if(applySourceCanvasZoom && sourceCanvasScale>0.f && baseFit>0.f){
            canvasZoom=std::clamp(sourceCanvasScale/baseFit,minZoom,maxZoom);
            const float appliedFit=baseFit*canvasZoom;
            const ImVec2 appliedSize={visibleSize.x*appliedFit,visibleSize.y*appliedFit};
            canvasPan={};
            if((appliedSize.x>extent.x+1.f || appliedSize.y>extent.y+1.f) && !newText && !tableObject && canvasTextFrame){
                const float width=textBox[2]-textBox[0],height=textBox[3]-textBox[1];
                const float unitsX=sourceBoxSize[0]>0?width/sourceBoxSize[0]:0,unitsY=sourceBoxSize[1]>0?height/sourceBoxSize[1]:0;
                const auto offset=rotation.apply({
                    (textBox[0]+draftBoxOffset*unitsX+(unitsX?draftBoxSize[0]*unitsX:width)*.5f-.5f)*visibleSize.x*appliedFit,
                    (textBox[1]+(unitsY?draftBoxSize[1]*unitsY:height)*.5f-.5f)*visibleSize.y*appliedFit});
                if(appliedSize.x>extent.x+1.f)canvasPan.x=-offset.x;
                if(appliedSize.y>extent.y+1.f)canvasPan.y=-offset.y;
            }
            applySourceCanvasZoom=false;
        }
        if(fitView){
            applySourceCanvasZoom=false;
            const auto bounds=rotatedSize(visibleSize);
            canvasZoom=std::clamp(std::min(extent.x/bounds.x,extent.y/bounds.y)/baseFit,minZoom,maxZoom);
        }
        if(focusText){
            applySourceCanvasZoom=false;
            const float width=textBox[2]-textBox[0],height=textBox[3]-textBox[1];
            const float unitsX=sourceBoxSize[0]>0?width/sourceBoxSize[0]:0,unitsY=sourceBoxSize[1]>0?height/sourceBoxSize[1]:0;
            const auto textSize=rotatedSize({(unitsX?draftBoxSize[0]*unitsX:width)*visibleSize.x,
                (unitsY?draftBoxSize[1]*unitsY:height)*visibleSize.y});
            if(textSize.x>0 && textSize.y>0){
                canvasZoom=std::clamp(.85f*std::min(extent.x/textSize.x,extent.y/textSize.y)/baseFit,minZoom,maxZoom);
                const auto offset=rotation.apply({(textBox[0]+draftBoxOffset*unitsX+
                    (unitsX?draftBoxSize[0]*unitsX:width)*.5f-.5f)*visibleSize.x*baseFit*canvasZoom,
                    (textBox[1]+(unitsY?draftBoxSize[1]*unitsY:height)*.5f-.5f)*visibleSize.y*baseFit*canvasZoom});
                canvasPan={-offset.x,-offset.y};
                changedView();
            }
        }
        const float fit=baseFit*canvasZoom;
        const ImVec2 imageSize={visibleSize.x*fit,visibleSize.y*fit};
        const CanvasViewTransform view({center.x+canvasPan.x,center.y+canvasPan.y},canvasAngle);
        const ImVec2 min={view.center.x-imageSize.x*.5f,view.center.y-imageSize.y*.5f};
        const auto planePointer=view.unapply(pointer);
        const bool placingThisFrame=newText && pickTextOrigin;
        if(placingThisFrame){
            const ImVec2 plane={(planePointer.x-min.x)/imageSize.x,(planePointer.y-min.y)/imageSize.y};
            if(!hostForeground || !available){placingText=false;}
            else if(hovered && ImGui::IsMouseClicked(0) && plane.x>=0 && plane.x<=1 && plane.y>=0 && plane.y<=1){
                placingText=true;placeStart=plane;
            }
            if(placingText){
                const ImVec2 tip={std::clamp(plane.x,0.f,1.f),std::clamp(plane.y,0.f,1.f)};
                const float x=std::min(tip.x,placeStart.x),y=std::min(tip.y,placeStart.y);
                const float w=std::abs(tip.x-placeStart.x),h=std::abs(tip.y-placeStart.y);
                const bool box=w*imageSize.x>=4*scale && h*imageSize.y>=4*scale &&
                    w*visibleSize.x>=1 && h*visibleSize.y>=1;
                if(box){
                    const ImVec2 corners[]={{x,y},{x+w,y},{x+w,y+h},{x,y+h}};
                    ImVec2 outline[4];
                    for(int i=0;i<4;++i)outline[i]=view.apply({min.x+corners[i].x*imageSize.x,min.y+corners[i].y*imageSize.y});
                    ImGui::GetWindowDrawList()->AddPolyline(outline,4,ImGui::GetColorU32(ImGuiCol_NavCursor),ImDrawFlags_Closed,menuControlBorder*scale);
                }
                if(ImGui::IsMouseReleased(0)){
                    checkpointDraft();
                    const float pxToPt=docPxPerPt>0.f?(1.f/docPxPerPt):1.f;
                    textOrigin=box?ImVec2{x,y}:ImVec2{std::min(placeStart.x,.99f),std::min(placeStart.y,std::max(0.f,1.f-canvasEm))};
                    draftBoxSize=box?std::array<float,2>{w*visibleSize.x*pxToPt,h*visibleSize.y*pxToPt}:std::array<float,2>{};
                    paragraphIndentsSupported=box;pickTextOrigin=placingText=false;restoreDraftFocus=true;changedText();
                }
            }
        }
        if(newText){
            canvasWrap=draftBoxSize[0]>0;
            const float boxScale=docPxPerPt>0.f?docPxPerPt:1.f;
            textBox={textOrigin.x,textOrigin.y,canvasWrap?textOrigin.x+draftBoxSize[0]*boxScale/visibleSize.x:1.f,
                canvasWrap?textOrigin.y+draftBoxSize[1]*boxScale/visibleSize.y:1.f};
        }
        const bool supportsTable=!tableObject && tableCanvas[0]>0 && tableCanvas[1]>0 && !cells.empty();
        const ImVec2 tableDoc={tableCanvas[0],tableCanvas[1]};
        const float tableFit=supportsTable?imageSize.x/tableDoc.x:0;
        const bool tableHit=supportsTable && tablePlaced && ([&]{
            if(tableMoving || tableColumnDrag>=0 || tableGrip!=0 || tableHeaderDrag.snapshot || tableCellDrag.snapshot)return true;
            const float th=menuControlHeight*scale,gr=menuCompactGap*scale;
            const auto tb=tableControlBounds(min,tableDoc,tableFit,th);
            if(ImRect({tb.Min.x-gr,tb.Min.y-gr},{tb.Max.x+gr,tb.Max.y+gr}).Contains(planePointer))return true;
            if(int(cells.size())<TableGrid::maxRows &&
               ImRect({tb.Min.x,tb.Max.y},{tb.Min.x+th,tb.Max.y+th}).Contains(planePointer))return true;
            if(int(cells.front().size())<TableGrid::maxColumns &&
               ImRect({tb.Max.x,tb.Min.y},{tb.Max.x+th,tb.Min.y+th}).Contains(planePointer))return true;
            return false;
        }());
        if(proofNativeSize.x>0){
            const float demand=std::max(imageSize.x/proofNativeSize.x,imageSize.y/proofNativeSize.y);
            const int scale=std::min(maxProofScale,demand>4.f?8:demand>2.f?4:demand>1.15f?2:1);
            if(scale!=wantedProofScale){wantedProofScale=scale;proofZoomChanged=ImGui::GetTime();}
        }
        const ImVec2 max={min.x+imageSize.x,min.y+imageSize.y};
        auto draftFrame=textBox;
        if(canvasTextFrame && textKindChanged() && textShapeDocument[0]>0 && textShapeDocument[1]>0){
            canvasWrap=draftTextKind=="box";
            const float boxScale=docPxPerPt>0.f?docPxPerPt:1.f;
            if(canvasWrap){draftFrame[0]=measuredTextOrigin[0];draftFrame[1]=measuredTextOrigin[1];}
            draftFrame[2]=canvasWrap?draftFrame[0]+draftBoxSize[0]*boxScale/textShapeDocument[0]:1.f;
            draftFrame[3]=canvasWrap?draftFrame[1]+draftBoxSize[1]*boxScale/textShapeDocument[1]:1.f;
        }
        const ImVec2 inputStart={min.x+draftFrame[0]*imageSize.x,min.y+draftFrame[1]*imageSize.y};
        const ImVec2 inputEnd={min.x+draftFrame[2]*imageSize.x,min.y+draftFrame[3]*imageSize.y};
        ImVec2 textAt=inputStart,textEnd=inputEnd;
        std::array<ImVec2,5> handles{};
        constexpr int gripMasks[]={1,2,3,4,6};
        const bool paragraphBox=editingOnCanvas() && canvasWrap && draftBoxSize[0]>0 && draftBoxSize[1]>0 &&
            inputEnd.x>inputStart.x && inputEnd.y>inputStart.y;
        const bool resizable=!splitCanvas && paragraphBox && (!pending || pendingAction=="text.preview" || pendingAction=="text.proof");
        if(!resizable || !ImGui::IsMouseDown(ImGuiMouseButton_Left))resizeHandle=0;
        const float grip=3.f*scale;
        int gripHover=0;
        if(paragraphBox){
            const float refW=(!textKindChanged() && sourceBoxSize[0]>0)?sourceBoxSize[0]:draftBoxSize[0];
            const float refH=(!textKindChanged() && sourceBoxSize[1]>0)?sourceBoxSize[1]:draftBoxSize[1];
            const ImVec2 pixelsPerUnit={(inputEnd.x-inputStart.x)/refW,(inputEnd.y-inputStart.y)/refH};
            const bool allowLeftShift=boxShiftSupported && !textKindChanged() && !newText;
            const auto updateHandles=[&]{
                textAt.x=inputStart.x+(allowLeftShift?draftBoxOffset*pixelsPerUnit.x:0.f);
                textEnd={textAt.x+draftBoxSize[0]*pixelsPerUnit.x,textAt.y+draftBoxSize[1]*pixelsPerUnit.y};
                handles={{{textEnd.x,(textAt.y+textEnd.y)*.5f},{(textAt.x+textEnd.x)*.5f,textEnd.y},
                    textEnd,{textAt.x,(textAt.y+textEnd.y)*.5f},{textAt.x,textEnd.y}}};
            };
            updateHandles();
            if(resizeHandle && (trackedResize || ImGui::IsMouseDragging(0,2*scale))){
                if(!trackedResize){checkpointDraft();trackedResize=true;}
                const auto before=draftBoxSize;const float offsetBefore=draftBoxOffset;
                const float dx=(planePointer.x-resizeGestureStart.x)/pixelsPerUnit.x;
                const float dy=(planePointer.y-resizeGestureStart.y)/pixelsPerUnit.y;
                if(resizeHandle&1)draftBoxSize[0]=std::clamp(resizeStartSize[0]+dx,1.f,100000.f);
                if(resizeHandle&4 && allowLeftShift){
                    const float right=resizeStartOffset+resizeStartSize[0];
                    draftBoxSize[0]=std::clamp(resizeStartSize[0]-dx,std::max(1.f,right-100000.f),std::min(100000.f,right+100000.f));
                    draftBoxOffset=right-draftBoxSize[0];
                }
                if(resizeHandle&2)draftBoxSize[1]=std::clamp(resizeStartSize[1]+dy,1.f,100000.f);
                if(draftBoxSize!=before || draftBoxOffset!=offsetBefore){updateHandles();changedText();canvasInteraction=ImGui::GetTime();}
            }
            if(resizable && !tableHit && hovered && !canvasPanning && !zooming && !hand && !rotate && !canvasZoomDragging){
                const float hit=2*grip;
                if(planePointer.y>=textAt.y-hit && planePointer.y<=textEnd.y+hit){
                    if(allowLeftShift && std::abs(planePointer.x-textAt.x)<=hit)gripHover=4;
                    if(std::abs(planePointer.x-textEnd.x)<=hit && (!gripHover || planePointer.x>=(textAt.x+textEnd.x)*.5f))gripHover=1;
                }
                if(planePointer.x>=textAt.x-hit && planePointer.x<=textEnd.x+hit && std::abs(planePointer.y-textEnd.y)<=hit)gripHover|=2;
                // Keep the generous hit area outside the frame. Inside it, line starts
                // and ends belong to the text unless the pointer is on a visible grip.
                const float border=.5f*menuControlBorder*scale;
                if(gripHover && planePointer.x>textAt.x+border && planePointer.x<textEnd.x-border &&
                   planePointer.y>=textAt.y && planePointer.y<textEnd.y-border){
                    gripHover=0;
                    for(size_t i=0;i<(allowLeftShift?handles.size():3);++i){
                        const auto center=view.apply(handles[i]);
                        if(std::abs(pointer.x-center.x)<=grip && std::abs(pointer.y-center.y)<=grip)
                            gripHover=gripMasks[i];
                    }
                }
            }
            if(gripHover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                resizeHandle=gripHover;trackedResize=false;
                resizeGestureStart=planePointer;resizeStartSize=draftBoxSize;resizeStartOffset=draftBoxOffset;
            }
        }
        const bool onText=!tableHit && (splitCanvas?splitCanvasBounds.Contains(pointer):editingOnCanvas() && ImRect(textAt,textEnd).Contains(planePointer));
        if(hovered && onText && tableEditing && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            selectTableCell(-1,false);
            ImGui::ClearActiveID();
        }
        if(hovered && !resizeHandle && !zooming && !rotate && !canvasZoomDragging && (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
           ((hand || (!onText && !tableHit && !ImGui::GetDragDropPayload())) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))){
            canvasPanning=true;panGestureStart=io.MousePos;panBefore=canvasPan;
        }
        const bool navigating=placingThisFrame || zooming || canvasZoomDragging || rotate || hand || canvasPanning;
        if(canvasPanning){canvasCursor=ImGuiMouseCursor_Hand;navigationPointer=CanvasPointer::grabbing;}
        else if(available && hostForeground && hovered && onText && !navigating)canvasCursor=ImGuiMouseCursor_TextInput;
        if(hovered && canvasTextActive && ((ImGui::IsMouseClicked(0) && (!onText || resizeHandle)) ||
           ImGui::IsMouseClicked(ImGuiMouseButton_Middle))){
            ImGui::ClearActiveID();restoreDraftFocus=false;
        }
        if((hovered && onText && ImGui::IsMouseDown(ImGuiMouseButton_Left)) || restoreDraftFocus ||
           (canvasTextActive && (io.InputQueueCharacters.Size || ImGui::IsKeyPressed(ImGuiKey_Backspace) ||
              ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Enter) ||
              (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Z) || ImGui::IsKeyPressed(ImGuiKey_Y) ||
                             ImGui::IsKeyPressed(ImGuiKey_V) || ImGui::IsKeyPressed(ImGuiKey_X))))))
            canvasInteraction=ImGui::GetTime();
        auto* draw=ImGui::GetWindowDrawList();
        draw->PushClipRect(p,end,true);
        draw->AddRectFilled(p,end,pasteboardColor);
        const auto canvasPoints=view.quad(min,max),textPoints=view.quad(textAt,textEnd);
        drawCanvasBackground(*draw,canvasPoints,shownBackground,true);
        if(editingOnCanvas() && !splitCanvas)draw->AddPolyline(textPoints.data(),int(textPoints.size()),ImGui::GetColorU32(ImGuiCol_NavCursor),
            ImDrawFlags_Closed,menuControlBorder*scale);
        if(resizable)for(size_t i=0;i<((boxShiftSupported && !textKindChanged() && !newText)?handles.size():3);++i){
            const auto pos=view.apply(handles[i]);
            const float radius=grip*((resizeHandle?resizeHandle:gripHover)==gripMasks[i]?1.4f:1.f);
            draw->AddRectFilled({pos.x-radius,pos.y-radius},{pos.x+radius,pos.y+radius},ImGui::GetColorU32(ImGuiCol_PopupBg));
            const float inset=menuControlBorder*scale;
            draw->AddRect({pos.x-radius+inset,pos.y-radius+inset},{pos.x+radius-inset,pos.y+radius-inset},
                ImGui::GetColorU32(ImGuiCol_Text),0,0,inset);
        }
        draw->PopClipRect();
        ImGui::Dummy(extent);
        const bool wasTextActive=canvasTextActive;
        canvasTextActive=false;
        ImRect rotatedText(textPoints[0],textPoints[0]);
        for(const auto point:textPoints)rotatedText.Add(point);
        if(splitCanvas){
            const auto start=canvasTextFrame?view.apply(textAt):view.apply(min);
            const float sourceWidth=paragraphBox && hasParagraphMetrics() && scopedStyles
                ?draftBoxSize[0]*(docPxPerPt>0.f?docPxPerPt:1.f):0.f;
            const float width=std::max(sourceWidth>0?1.f:h,canvasTextFrame?textEnd.x-textAt.x:imageSize.x);
            const float em=canvasEm>0?std::clamp(canvasEm*imageSize.y,4.f,192.f):ImGui::GetFontSize();
            ImGui::PushClipRect(p,end,true);
            if(tableHit || navigating)ImGui::GetIO().MousePos={-FLT_MAX,-FLT_MAX};
            drawGroupFields(start,width,em,canvasTextFrame?canvasInk:ImGui::GetColorU32(ImGuiCol_Text),scale,canvasReference,sourceWidth);
            if(tableHit || navigating)ImGui::GetIO().MousePos=pointer;
            ImGui::PopClipRect();
        }else if(editingOnCanvas() && (rotatedText.Overlaps(ImRect(p,end)) || wasTextActive || revealFindMatch)
           && textEnd.x>textAt.x && textEnd.y>textAt.y){
            ImGui::PushClipRect(p,end,true);
            const float layoutWidth=canvasSourceWidth>0?canvasSourceWidth:(tableCanvas[0]>0?tableCanvas[0]:thumbnailSize.x);
            const float layoutHeight=canvasSourceHeight>0?canvasSourceHeight:(tableCanvas[1]>0?tableCanvas[1]:thumbnailSize.y);
            const float draftEm=canvasEm>0?canvasEm*layoutHeight:(docPxPerPt>0?12.f*docPxPerPt:menuFont(MenuTextRole::Body)->LegacySize);
            const float boxWidth=(draftFrame[2]-draftFrame[0])*layoutWidth;
            const float boxHeight=(draftFrame[3]-draftFrame[1])*layoutHeight;
            const float boxScale=docPxPerPt>0.f?docPxPerPt:1.f;
            const bool styled=paragraphBox && hasParagraphMetrics()
                ?layoutLocalDraft(draftBoxSize[0]*boxScale,draftBoxSize[1]*boxScale,boxFontPixels,processedCanvas)
                :layoutLocalDraft((paragraphBox && !textKindChanged() && sourceBoxSize[0]>0)?boxWidth*draftBoxSize[0]/sourceBoxSize[0]:boxWidth,
                    (paragraphBox && !textKindChanged() && sourceBoxSize[1]>0)?boxHeight*draftBoxSize[1]/sourceBoxSize[1]:boxHeight,draftEm,processedCanvas);
            ImVec2 factor=styled?ImVec2{(textEnd.x-textAt.x)/localDraftWidth,(textEnd.y-textAt.y)/localDraftHeight}:ImVec2{1,1};
            if(styled && factor.x>0 && factor.y>0 && std::abs(factor.x-factor.y)<=.01f*std::max(factor.x,factor.y)){
                const float uniform=(factor.x+factor.y)*.5f;
                factor={uniform,uniform};
            }
            const auto ink=canvasEm>0?canvasInk:ImGui::GetColorU32(ImGuiCol_Text);
            if(processedCanvas){
                canvasPicking=pickFromLayout=false;
                if(styled){
                    drawCanvasSelection(*draw,view,textAt,factor,ink,false);
                    if(available && hostForeground && hovered && onText && !resizeHandle && !navigating &&
                       ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                        const int byte=canvasByteAt({(planePointer.x-textAt.x)/factor.x,(planePointer.y-textAt.y)/factor.y},resultValue);
                        continueTextResult(true);
                        cursorPos=selectionStart=selectionEnd=std::clamp(byte,0,int(std::strlen(draft)));
                    }
                }
                else{
                    ImGui::SetCursorScreenPos(p);
                    MenuControls::textPreview("##canvas-result-fallback",resultPreview.c_str(),extent.y,{},textTab==4 && listMode!=2);
                }
            }else{
                const bool rotated=canvasAngle!=0;
                ImGui::SetCursorScreenPos(rotated?p:textAt);
                ImGui::PushID(int(menuEpoch));ImGui::PushID(draftBufferId);
                const float em=canvasEm>0?std::clamp(canvasEm*imageSize.y,4.f,192.f):menuFont(MenuTextRole::Body)->LegacySize;
                const bool wasCanvasPicking=canvasPicking;
                if(!io.MouseDown[0] || resizeHandle || !styled || navigating)canvasPicking=false;
                if(styled && !resizeHandle && !navigating && hovered && onText && ImGui::IsMouseClicked(0)){
                    beginCanvasSelection({(planePointer.x-textAt.x)/factor.x,(planePointer.y-textAt.y)/factor.y});
                    if(rotated && !composingText()){
                        selectionStart=canvasSelectionAnchor;selectionEnd=cursorPos=canvasPickedByte;
                        restoreDraftFocus=true;
                    }
                }
                pickFromLayout=canvasPicking && !composingText();
                if(pickFromLayout && canvasClickCount==1)canvasPickedByte=canvasByteAt({(planePointer.x-textAt.x)/factor.x,(planePointer.y-textAt.y)/factor.y});
                if(restoreDraftFocus)ImGui::SetKeyboardFocusHere();
                // A rotated text box uses the layout hit-test above. Hide
                // its backing input's unrotated pointer hit area.
                if(rotated || navigating || tableHit)ImGui::GetIO().MousePos={-FLT_MAX,-FLT_MAX};
                ImGui::BeginDisabled(resizeHandle!=0);
                canvasTextActive=editDraftWidget(scale,[&]{return MenuControls::canvasText("##draft",draft,sizeof(draft),
                    {textEnd.x-textAt.x,textEnd.y-textAt.y},em,ink,canvasWrap,!styled,draftCallback,this,true);});
                if(rotated || navigating || tableHit)ImGui::GetIO().MousePos=pointer;
                pickFromLayout=false;
                ImGui::EndDisabled();
                if(wasCanvasPicking && !canvasPicking && available && hostForeground && scopedStyles &&
                   formatPainterArmed && !formatPainterStyles.empty() && !composingText() &&
                   !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) && selectionStart!=selectionEnd){
                    applyFormatPainter();
                }
                if(styled){
                    draw->PushClipRect(p,end,true);
                    drawCanvasSelection(*draw,view,textAt,factor,ink,canvasTextActive && localDraftGeneration==draftGeneration,false,showFind);
                    draw->PopClipRect();
                }
                ImGui::PopID();ImGui::PopID();
            }
            ImGui::PopClipRect();
        }
        if(canvasZoomDragging){
            draw->PushClipRect(p,end,true);
            const ImVec2 first={std::min(canvasZoomStart.x,zoomEnd.x),std::min(canvasZoomStart.y,zoomEnd.y)};
            const ImVec2 last={std::max(canvasZoomStart.x,zoomEnd.x),std::max(canvasZoomStart.y,zoomEnd.y)};
            draw->AddRectFilled(first,last,ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
            draw->AddRect(first,last,ImGui::GetColorU32(ImGuiCol_NavCursor),0,0,menuControlBorder*scale);
            draw->PopClipRect();
        }
        if(canvasRotating && ImGui::IsMouseDragging(ImGuiMouseButton_Left,2*scale)){
            draw->PushClipRect(p,end,true);
            const CanvasViewTransform compass(center,canvasAngle);
            const float radius=20*scale;
            const auto north=compass.apply({center.x,center.y-radius}),south=compass.apply({center.x,center.y+radius});
            const auto left=compass.apply({center.x-4*scale,center.y}),right=compass.apply({center.x+4*scale,center.y});
            const auto ink=ImGui::GetColorU32(ImGuiCol_Text);
            draw->AddCircle(center,radius,ImGui::GetColorU32(ImGuiCol_PopupBg),40,3*scale);
            draw->AddCircle(center,radius,ink,40,scale);
            draw->AddTriangleFilled(north,left,right,labelColors[1].color);
            draw->AddTriangleFilled(south,right,left,ink);
            char angle[32];std::snprintf(angle,sizeof(angle),"%.1f°",canvasAngle);
            MenuTextStyle status(MenuTextRole::Secondary);
            draw->AddText({center.x+radius+menuCompactGap*scale,center.y-ImGui::GetTextLineHeight()*.5f},ink,angle);
            draw->PopClipRect();
        }
        if(supportsTable && (tablePlaced || ImGui::GetDragDropPayload()))
            drawTableControl(scale,available && hostForeground && !navigating && (!pending || tableReadPending()),
                             p,end,min,tableDoc,tableFit,view);
        const int gripCursor=resizeHandle?resizeHandle:gripHover;
        if(gripCursor){canvasCursor=view.resizeCursor(gripCursor);navigationPointer=CanvasPointer::normal;}
        if(canvasCursor!=ImGuiMouseCursor_None)ImGui::SetMouseCursor(canvasCursor);
    }
    ImGui::EndChild();
    if(showFind){
        const auto separator=ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(separator,{separator.x+centerWidth,separator.y},ImGui::GetColorU32(ImGuiCol_Border),menuControlBorder*scale);
        ImGui::BeginChild("##canvas-find-bar",{centerWidth,findHeight},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::Dummy({0,menuDenseGap*scale});
        ImGui::BeginDisabled(!available || !hostForeground);drawFindBar(scale,wideFind);ImGui::EndDisabled();
        ImGui::EndChild();
    }
    ImGui::EndGroup();
}
