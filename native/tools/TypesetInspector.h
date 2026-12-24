#pragma once

// Font lookup and the character and paragraph property editors.
// Included by ToolsPanelHost.h after the shared editor declaration.

inline bool MenuToolsPanel::eastAsianParagraphProperty(std::string_view key) {
    return key=="kinsokuSetName" || key=="mojiKumiName" || key=="burasagari" || key=="preferredKinsokuOrder";
}

inline bool MenuToolsPanel::paragraphProperty(std::string_view key) {
    return key=="align" || key.rfind("hyphenat",0)==0 || key.rfind("justify",0)==0 ||
        key=="hangingRoman" || key=="textEveryLineComposer" || key=="spaceBefore" || key=="spaceAfter" ||
        key=="startIndent" || key=="endIndent" || key=="firstLineIndent" || eastAsianParagraphProperty(key);
}

inline std::array<int,2> MenuToolsPanel::activeStyleRange(bool paragraph)const {
    const int length=int(std::strlen(draft));
    if(scopeExplicit && styleScope==0)return {0,length+1};
    const bool selected=selectionStart!=selectionEnd;
    auto range=selected || (scopeExplicit && styleScope==1)?selectedStyleBytes(1):
        std::array<int,2>{std::clamp(cursorPos,0,length),std::clamp(cursorPos,0,length)};
    if(paragraph || (scopeExplicit && styleScope==2)){
        if(scopeExplicit && styleScope==2)range={std::clamp(cursorPos,0,length),std::clamp(cursorPos,0,length)};
        int first=range[0],last=range[1]>first?range[1]-1:first;
        while(first>0 && draft[first-1]!='\n')--first;
        while(last<length && draft[last]!='\n')++last;
        return {first,last+1};
    }
    return range;
}

inline std::string MenuToolsPanel::displayStyle(std::string_view key,const Json& value) {
    if(value.is_boolean()){
        if(key=="textEveryLineComposer")return value.get<bool>()?"整段":"逐行";
        return value.get<bool>()?"开启":"关闭";
    }
    if(key.rfind("justify",0)==0 && value.is_array()){
        char digits[80]{};
        std::snprintf(digits,sizeof(digits),"%.6g, %.6g, %.6g",value.at(0).get<double>(),value.at(1).get<double>(),value.at(2).get<double>());
        return digits;
    }
    if(key=="color" && value.is_array()){
        char hex[8]{};std::snprintf(hex,sizeof(hex),"#%02X%02X%02X",value.at(0).get<unsigned>(),
            value.at(1).get<unsigned>(),value.at(2).get<unsigned>());return hex;
    }
    if(key=="leading" && value=="auto")return "自动";
    if(key=="align"){
        const char* labels[]={"左对齐","居中","右对齐","两端对齐，末行左","两端对齐，末行居中","两端对齐，末行右","全部两端对齐"};
        for(int i=0;i<IM_ARRAYSIZE(alignmentKeys);++i)if(value==alignmentKeys[i])return labels[i];
    }
    const char* aliases[][6]={{"","度量","视觉"},{"","正常","大写","小型大写"},
        {"","正常","上标","下标"},{"","关闭","开启"},{"","关闭","开启"},
        {"","默认","比例等高","等宽等高","比例旧式","等宽旧式"},
        {"","关闭","JIS 弱","JIS 最大"},{"","关闭","组合 1","组合 2","组合 3","组合 4"},
        {"","关闭","常规","强制"},{"","优先挤入","优先推出","仅推出"}};
    static_assert(IM_ARRAYSIZE(enumKeys)==IM_ARRAYSIZE(aliases));
    for(int i=0;i<IM_ARRAYSIZE(enumKeys);++i)if(key==enumKeys[i]){
        for(int j=1;j<IM_ARRAYSIZE(enumValues[i]) && enumValues[i][j] && enumValues[i][j][0];++j)
            if(value==enumValues[i][j])return aliases[i][j];
    }
    return value.is_string()?value.get<std::string>():value.dump();
}

inline std::string MenuToolsPanel::currentStyle(const char* key)const {
    if(multiText && multiLayerFocus<0){
        std::string result;
        for(const auto& layer:multiLayers){
            if(!layer.included)continue;
            const std::array<int,2> full{0,int(layer.draftText.size())+1};
            const auto value=layer.styles.current(key,full,displayStyle);
            if(result.empty())result=value;
            else if(result!=value)return "混合";
        }
        return result.empty()?sourceStyles.value(key,std::string("沿用原值")):result;
    }
    if(!scopedStyles)return sourceStyles.value(key,std::string("沿用原值"));
    const auto range=propertyRange(key);
    if(range[0]==range[1] && nextCharacterAt==range[0]){
        const auto it=nextCharacterStyles.find(key);
        if(it!=nextCharacterStyles.end())return displayStyle(key,it->second);
    }
    return styleDraft.current(key,range,displayStyle);
}

inline Json MenuToolsPanel::currentStyleOverride(const char* key)const {
    if(multiText && multiLayerFocus<0){
        Json result=nullptr;
        bool seen=false;
        for(const auto& layer:multiLayers){
            if(!layer.included)continue;
            const std::array<int,2> full{0,int(layer.draftText.size())+1};
            const auto value=layer.styles.overrideFor(key,full);
            if(value.is_null())return nullptr;
            if(!seen){result=value;seen=true;}
            else if(result!=value)return nullptr;
        }
        return seen?result:Json(nullptr);
    }
    const auto range=propertyRange(key);
    if(range[0]!=range[1])return styleDraft.overrideFor(key,range);
    const auto it=nextCharacterStyles.find(key);
    return nextCharacterAt==range[0] && it!=nextCharacterStyles.end()?it->second:Json(nullptr);
}

inline Json MenuToolsPanel::parseDisplayedStyle(const std::string& key,const std::string& shown){
    Json value;
    if(shown.empty() || shown=="继承" || shown=="混合" || shown=="沿用原值")return value;
    if(key=="fontPostScriptName")value=shown;
    else if(key=="leading" && shown=="自动")value="auto";
    else if(key=="color" && shown.size()==7 && shown[0]=='#'){
        unsigned int rgb=0;
        if(std::sscanf(shown.c_str(),"#%x",&rgb)==1)value=Json::array({(rgb>>16)&255,(rgb>>8)&255,rgb&255});
    }else if(key=="textEveryLineComposer")value=shown=="整段";
    else if(key.rfind("justify",0)==0){
        float a=0,b=0,c=0;
        if(std::sscanf(shown.c_str()," %f , %f , %f",&a,&b,&c)==3)value=Json::array({a,b,c});
    }else if(key=="align"){
        for(const char* name:alignmentKeys)if(displayStyle(key,name)==shown)value=name;
    }else{
        bool enumeration=false;
        for(int i=0;i<IM_ARRAYSIZE(enumKeys);++i)if(key==enumKeys[i]){
            enumeration=true;
            for(int j=1;j<IM_ARRAYSIZE(enumValues[i]) && enumValues[i][j] && enumValues[i][j][0];++j)
                if(displayStyle(key,enumValues[i][j])==shown)value=enumValues[i][j];
        }
        if(!enumeration){
            if(shown=="开启" || shown=="关闭")value=shown=="开启";
            else{
                char* end=nullptr;const double number=std::strtod(shown.c_str(),&end);
                if(end!=shown.c_str() && !*end && std::isfinite(number))value=number;
            }
        }
    }
    return value;
}

inline Json MenuToolsPanel::captureStylePreset(bool paragraph)const {
    auto fields=Json::object();
    for(const auto& [key,runs]:styleDraft.source){
        if(paragraphProperty(key)!=paragraph || (eastAsianParagraphProperty(key) && !eastAsianParagraphSupported))continue;
        auto value=currentStyleOverride(key.c_str());
        if(!value.is_null()){fields[key]=std::move(value);continue;}
        const auto shown=currentStyle(key.c_str());
        if(shown=="继承" || shown=="混合")continue;
        value=parseDisplayedStyle(key,shown);
        if(!value.is_null())fields[key]=std::move(value);
    }
    return fields;
}

inline bool MenuToolsPanel::captureFormatPainter() {
    if(!scopedStyles)return false;
    Json captured=captureStylePreset(false);
    const Json paragraph=captureStylePreset(true);
    if(!paragraph.empty())captured.update(paragraph);
    if(captured.empty()){
        formatPainterStatus="当前选区没有可吸取的统一格式";
        return false;
    }
    formatPainterStyles=std::move(captured);
    formatPainterArmed=true;
    formatPainterStatus="已吸取格式（"+std::to_string(formatPainterStyles.size())+" 项），选中目标文字即可刷入";
    return true;
}

inline bool MenuToolsPanel::applyFormatPainter() {
    if(!scopedStyles || formatPainterStyles.empty())return false;
    checkpointDraft();
    int applied=0;
    for(const auto& [key,value]:formatPainterStyles.items()){
        if(!canApplyStyleKey(key,value))continue;
        stageStyle(key.c_str(),value,false,true);
        ++applied;
    }
    editorStyleRange={-1,-1,-1,-1};
    if(!formatPainterLocked)formatPainterArmed=false;
    formatPainterStatus=applied>0?
        (formatPainterLocked?"已连续应用格式（Esc 退出连刷）":"已应用格式，可按 Ctrl+Z 撤销"):
        "当前选区无支持应用的格式项";
    return applied>0;
}

inline void MenuToolsPanel::drawFormatPainter(float scale) {
    if(!scopedStyles)return;
    MenuControls::sectionHeading("格式刷",scale);
    const bool hasStyle=!formatPainterStyles.empty();
    if(formatPainterArmed && hasStyle){
        if(MenuControls::primaryButton("吸取",0,true))captureFormatPainter();
    }else if(MenuControls::button("吸取",scale))captureFormatPainter();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
        std::string tipText="吸取当前选区字符与段落样式（Ctrl+Alt+C）";
        if(!formatPainterStatus.empty())tipText+="\n"+formatPainterStatus;
        MenuControls::tip(tipText.c_str(),scale);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasStyle);
    if(MenuControls::button("应用",scale))applyFormatPainter();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
        std::string tipText="应用已吸取的样式到当前选区（Ctrl+Alt+V）";
        if(!formatPainterStatus.empty())tipText+="\n"+formatPainterStatus;
        MenuControls::tip(tipText.c_str(),scale);
    }
    ImGui::SameLine();
    bool locked=formatPainterLocked;
    if(MenuControls::check("连刷",locked)){
        formatPainterLocked=locked;
        if(locked)formatPainterArmed=true;
    }
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        MenuControls::tip("开启后选中目标文字松开鼠标即自动刷入，按 Esc 退出",scale);
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawStylePresets(float scale){
    drawFormatPainter(scale);
    if(!scopedStyles || !MenuControls::section("样式预设",false))return;
    const char* kinds[]={"字符","段落","组合"};
    const char* keys[]={"character","paragraph","combined"};
    if(MenuControls::segments("##preset-kind",kinds,stylePresetKind,scale)){
        selectedStylePreset.clear();styleName[0]='\0';stylePresetError.clear();presetFilter.Clear();
    }
    const char* kind=keys[stylePresetKind];
    std::vector<std::pair<std::string,std::string>> rows;
    for(const auto& [name,entry]:styleLibrary.items())if(entry.value("kind",std::string())==kind)rows.emplace_back(name,name);
    const int selected=MenuControls::listChoice("##saved-styles","应用已保存样式",rows,&presetFilter,nullptr,nullptr,{},scale,
        "暂无已保存样式","搜索样式");
    if(selected>=0){
        selectedStylePreset=rows[selected].second;
        std::snprintf(styleName,sizeof(styleName),"%s",selectedStylePreset.c_str());
        checkpointDraft();
        for(const auto& [key,value]:styleLibrary.at(selectedStylePreset).at("values").items()){
            if(!canApplyStyleKey(key,value))continue;
            stageStyle(key.c_str(),value,false,true);
        }
        editorStyleRange={-1,-1,-1,-1};
    }
    MenuControls::input("##style-name","样式名称",styleName,sizeof(styleName));
    ImGui::BeginDisabled(!styleName[0]);
    if(MenuControls::button(styleLibrary.contains(styleName)?"覆盖预设":"保存当前样式",scale)){
        Json fields;
        if(stylePresetKind==2){
            auto character=captureStylePreset(false);
            const auto paragraph=captureStylePreset(true);
            if(!character.empty() && !paragraph.empty()){character.update(paragraph);fields=std::move(character);}
        }else fields=captureStylePreset(stylePresetKind==1);
        if(fields.empty())stylePresetError=stylePresetKind==2?
            "当前范围需有统一的字符和段落样式":"当前范围没有统一的可保存样式";
        else{
            stylePresetError.clear();
            sendMenuTool("menu.tools.preferences",Json{{"style_name",styleName},{"style",Json{{"kind",kind},{"values",fields}}}});
        }
    }
    ImGui::EndDisabled();
    if(!selectedStylePreset.empty() && styleLibrary.contains(selectedStylePreset)){
        ImGui::BeginDisabled(!styleName[0] || selectedStylePreset==styleName);
        if(MenuControls::button("重命名",scale))
            sendMenuTool("menu.tools.preferences",Json{{"style_op","rename"},{"style_name",selectedStylePreset},{"new_name",styleName}});
        ImGui::EndDisabled();ImGui::SameLine();
        if(MenuControls::button("删除预设",scale))
            sendMenuTool("menu.tools.preferences",Json{{"style_op","delete"},{"style_name",selectedStylePreset}});
    }
    if(!stylePresetError.empty()){MenuTextStyle note(MenuTextRole::Secondary);ImGui::TextWrapped("%s",stylePresetError.c_str());}
}

inline void MenuToolsPanel::loadStyleRangesInto(TextStyleDraft& target,std::string_view text,const Json& profiles) {
    target={};
    if(!profiles.is_object())return;
    std::vector<int> offsets{0};
    for(int i=0;i<int(text.size());){
        unsigned int point=0;
        const int bytes=ImTextCharFromUtf8(&point,text.data()+i,text.data()+text.size());
        if(bytes<=0)break;
        if(point>0xffff)offsets.push_back(i);
        i+=bytes;offsets.push_back(i);
    }
    offsets.push_back(int(text.size())+1);
    for(const auto& rows:profiles)for(const auto& row:rows){
        const int first=row.at("from").get<int>(),last=row.at("to").get<int>();
        if(first<0 || last<=first || last>=int(offsets.size()))continue;
        for(const auto& [key,value]:row.at("values").items())
            target.source[key].push_back({offsets[first],offsets[last],value});
    }
}

inline void MenuToolsPanel::loadStyleRanges(const Json& profiles) {
    styleDraft={};scopedStyles=mode=="typeset" && profiles.is_object();
    editorStyleRange={-1,-1,-1,-1};
    nextCharacterStyles.clear();nextCharacterAt=-1;
    formatPainterStyles=Json::object();formatPainterArmed=false;formatPainterLocked=false;formatPainterStatus.clear();
    typingWidget=0;undoDrafts.clear();redoDrafts.clear();groupFields.clear();groupDraft.clear();groupFieldActive=false;pendingGroupGeneration=-1;pendingGroupFields.clear();
    styleAnchor=draft;
    if(!scopedStyles)return;
    loadStyleRangesInto(styleDraft,draft,profiles);
}

inline bool MenuToolsPanel::canApplyStyleKey(std::string_view key,const Json& value)const {
    if(key=="color" && !textRgb)return false;
    if(paragraphProperty(key)){
        if(key=="align"){
            if(!extendedTypography || !paragraphAlignmentSupported || listParagraphsManaged())return false;
            const bool justified=value.is_string() && value!="left" && value!="center" && value!="right";
            if(justified && (!advancedTypography || !paragraphIndentsSupported))return false;
        }else if(key!="spaceBefore" && key!="spaceAfter"){
            if(!paragraphIndentsSupported)return false;
            if(listParagraphsManaged() && key!="endIndent")return false;
            if(eastAsianParagraphProperty(key) && !eastAsianParagraphSupported)return false;
            if((key=="hyphenate" || key=="hyphenateCapitalized" || key=="hangingRoman" ||
                key=="textEveryLineComposer") && !advancedTypography)return false;
        }
        return true;
    }
    if((key=="otbaseline" || key=="figureStyle" || key=="contextualLigatures" || key=="discretionaryLigatures" ||
        key=="swash" || key=="oldStyle" || key=="stylisticAlternates" || key=="titling" || key=="ornaments" ||
        key=="ordinals" || key=="fractions") && !openTypeSupported)return false;
    return true;
}

inline void MenuToolsPanel::stageStyle(const char* key,Json value,bool remember,bool localOnly) {
    if(multiText && multiLayerFocus<0){
        if(remember)checkpointDraft();
        for(auto& layer:multiLayers){
            if(!layer.included)continue;
            if(paragraphProperty(key)){
                if(key==std::string_view("align") && !layer.paragraphAlignmentSupported)continue;
                if(key!=std::string_view("align") && key!=std::string_view("spaceBefore") && key!=std::string_view("spaceAfter") &&
                   !layer.paragraphIndentsSupported)continue;
            }
            layer.styles.set(key,{0,int(layer.draftText.size())+1},value);
        }
        refreshMultiAggregatedStyles();
        editorStyleRange={-1,-1,-1,-1};
        ++draftGeneration;
        return;
    }
    if(!scopedStyles){changedStyle();return;}
    const auto range=localOnly?activeStyleRange(paragraphProperty(key)):propertyRange(key);
    if(remember)checkpointDraft();
    if(range[0]==range[1]){
        if(nextCharacterAt!=range[0])nextCharacterStyles.clear();
        nextCharacterAt=range[0];
        if(value.is_null())nextCharacterStyles.erase(key);else nextCharacterStyles[key]=std::move(value);
        return;
    }
    styleDraft.set(key,range,std::move(value));
    changedText();
}

inline void MenuToolsPanel::refreshStyleEditor() {
    if(!scopedStyles)return;
    const auto character=activeStyleRange(false),paragraph=activeStyleRange(true);
    const std::array<int,4> stamp={character[0],character[1],paragraph[0],paragraph[1]};
    if(stamp==editorStyleRange)return;
    editorStyleRange=stamp;
    invalidComposition.clear();
    for(auto& [key,buffer]:compositionFields){
        const auto value=currentStyleOverride(key.c_str());
        std::snprintf(buffer.data(),buffer.size(),"%s",value.is_null()?"":displayStyle(key,value).c_str());
    }
    for(int i=0;i<IM_ARRAYSIZE(styleKeys);++i){
        const auto value=currentStyleOverride(styleKeys[i]);
        const auto text=value.is_null() || value=="auto"?std::string():displayStyle(styleKeys[i],value);
        std::snprintf(styleValues[i],sizeof(styleValues[i]),"%s",text.c_str());
    }
    const auto leading=currentStyleOverride("leading");
    leadingMode=leading.is_null()?0:leading=="auto"?2:1;
    for(int i=0;i<IM_ARRAYSIZE(enumKeys);++i){
        styleEnums[i]=0;
        const auto value=currentStyleOverride(enumKeys[i]);
        for(int j=1;j<IM_ARRAYSIZE(enumValues[i]) && enumValues[i][j] && enumValues[i][j][0];++j)
            if(value==enumValues[i][j])styleEnums[i]=j;
    }
    for(int i=0;i<IM_ARRAYSIZE(switchKeys);++i){
        const auto value=currentStyleOverride(switchKeys[i]);
        styleSwitches[i]=value.is_boolean()?(value.get<bool>()?2:1):0;
    }
    paragraphAlign=0;
    const auto align=currentStyleOverride("align");
    for(int i=0;i<IM_ARRAYSIZE(alignmentKeys);++i)if(align==alignmentKeys[i])paragraphAlign=i+1;
    const auto color=currentStyleOverride("color");
    textColorChanged=color.is_array();
    const auto shown=currentStyle("color");
    unsigned int rgb=0;
    if(shown.size()==7 && shown[0]=='#')std::sscanf(shown.c_str(),"#%x",&rgb);
    for(int i=0;i<3;++i)textRgbDraft[i]=((rgb>>(16-8*i))&255)/255.f;
}

inline std::array<int,2> MenuToolsPanel::selectedStyleBytes(int scope)const {
    const int length=int(std::strlen(draft));
    if(!scope)return {-1,-1};
    const bool selected=selectionStart!=selectionEnd;
    int start=std::clamp(selected?std::min(selectionStart,selectionEnd):lastSelectionStart,0,length);
    int end=std::clamp(selected?std::max(selectionStart,selectionEnd):lastSelectionEnd,0,length);
    if(scope==2){
        start=end=std::clamp(cursorPos,0,length);
        while(start>0 && draft[start-1]!='\n')--start;
        while(end<length && draft[end]!='\n')++end;
        ++end;
    }
    return {start,end};
}

inline Json MenuToolsPanel::styleChanges()const {
    Json changes=Json::object();
    for(int i=0;i<IM_ARRAYSIZE(styleKeys);++i)if(styleValues[i][0])changes[styleKeys[i]]=styleValues[i];
    if(extendedTypography){
        if(leadingMode==2)changes["leading"]="auto";
        if(paragraphAlign)changes["align"]=alignmentKeys[paragraphAlign-1];
    }
    if(advancedTypography){
        for(int i=0;i<IM_ARRAYSIZE(enumKeys);++i)if(styleEnums[i])changes[enumKeys[i]]=enumValues[i][styleEnums[i]];
        for(int i=0;i<IM_ARRAYSIZE(switchKeys);++i)if(styleSwitches[i])changes[switchKeys[i]]=styleSwitches[i]==2;
        if(textColorChanged)changes["color"]={int(std::lround(textRgbDraft[0]*255)),int(std::lround(textRgbDraft[1]*255)),int(std::lround(textRgbDraft[2]*255))};
    }
    const auto range=changes.empty() && !fontPreview.empty()
        ? selectedStyleBytes(!scopeExplicit && selectionStart!=selectionEnd?1:styleScope)
        : std::array<int,2>{styleBytes[0],styleBytes[1]+int(styleEndOfText)};
    if(!fontPreview.empty())changes["fontPostScriptName"]=fontPreview;
    if(range[0]>=0 && !changes.empty()){
        if(range[0]>=range[1])return Json::object();
        const int length=int(std::strlen(draft));
        changes["range"]={draftUnits(range[0]),draftUnits(std::min(range[1],length))+(range[1]>length?1:0)};
    }
    return changes;
}

inline std::pair<int,int> MenuToolsPanel::pairSpan(std::string_view text,int at){
    const auto trail=[](char value){return (static_cast<unsigned char>(value)&0xc0)==0x80;};
    if(at<1 || at>=int(text.size()) || trail(text[at]) || text[at]=='\n' || text[at-1]=='\n')return {-1,-1};
    int from=at-1,to=at+1;
    while(from>0 && trail(text[from]))--from;
    while(to<int(text.size()) && trail(text[to]))++to;
    return {from,to};
}

inline void MenuToolsPanel::remapKerning(){
    if(kerningEdits.empty() || kerningAnchor==draft)return;
    const std::string_view newer(draft),older(kerningAnchor);
    const size_t limit=std::min(older.size(),newer.size());
    size_t prefix=0,suffix=0;
    while(prefix<limit && older[prefix]==newer[prefix])++prefix;
    while(suffix<limit-prefix && older[older.size()-suffix-1]==newer[newer.size()-suffix-1])++suffix;
    std::map<int,Json> kept;
    for(const auto& [at,value]:kerningEdits){
        const auto [start,end]=pairSpan(older,at);
        if(start<0)continue;
        const int mapped=end<=int(prefix)?at:start>=int(older.size()-suffix)?at+int(newer.size())-int(older.size()):-1;
        const auto [mappedStart,mappedEnd]=pairSpan(newer,mapped);
        if(mappedStart>=0 && newer.substr(mappedStart,mappedEnd-mappedStart)==older.substr(start,end-start))kept.emplace(mapped,value);
    }
    kerningEdits=std::move(kept);kerningAnchor=draft;kerningFieldAt=-1;
}

inline void MenuToolsPanel::remapStyleRange(){
    if((!scopedStyles && styleBytes[0]<0) || styleAnchor==draft)return;
    const std::string_view old(styleAnchor),next(draft);
    int prefix=0,suffix=0;
    const int oldSize=int(old.size()),nextSize=int(next.size());
    while(prefix<std::min(oldSize,nextSize) && old[prefix]==next[prefix])++prefix;
    while(prefix>0 && prefix<nextSize && (static_cast<unsigned char>(next[prefix])&0xc0)==0x80)--prefix;
    while(suffix<std::min(oldSize,nextSize)-prefix && old[oldSize-1-suffix]==next[nextSize-1-suffix])++suffix;
    while(suffix>0 && (static_cast<unsigned char>(next[nextSize-suffix])&0xc0)==0x80)--suffix;
    const int oldEnd=oldSize-suffix,newEnd=nextSize-suffix;
    const bool pureInsert=oldEnd==prefix && newEnd>prefix;
    const auto remap=[&](int offset,bool end){
        if(offset<prefix || (end && offset==prefix))return offset;
        if(offset>=oldEnd)return offset+newEnd-oldEnd;
        return end?newEnd:prefix;
    };
    const auto remapScoped=[&](int offset,bool end){
        if(pureInsert){
            if(prefix==0 && !end && offset==0)return 0;
            if(prefix>0 && end && offset==prefix)return newEnd;
        }
        return remap(offset,end);
    };
    if(scopedStyles){
        styleDraft.remap(remapScoped);
        if(pureInsert && nextCharacterAt==prefix){
            for(const auto& [key,value]:nextCharacterStyles)styleDraft.set(key.c_str(),{prefix,newEnd},value);
            nextCharacterAt=newEnd;
        }else{nextCharacterStyles.clear();nextCharacterAt=-1;}
        editorStyleRange={-1,-1,-1,-1};
    }else{
        styleBytes={remap(styleBytes[0],false),remap(styleBytes[1],true)};
        styleBytes[1]=std::max(styleBytes[0],styleBytes[1]);
    }
    styleAnchor=draft;
}

inline void MenuToolsPanel::loadFonts(const Json& rows){
    fonts.clear();families.clear();fontById.clear();fontsByFamilyStyle.clear();familyFaces.clear();
    if(!rows.is_array())return;
    fonts.reserve(rows.size());
    for(const auto& row:rows)if(row.is_array() && (row.size()==2 || row.size()==3) &&
        std::all_of(row.begin(),row.end(),[](const auto& value){return value.is_string();})){
        const auto& id=row.back().get_ref<const std::string&>();
        if(!id.empty() && id.size()<sizeof(styleValues[0]))
            fonts.push_back({row[0].get<std::string>(),row.size()==3?row[1].get<std::string>():"",id});
    }
    for(size_t i=0;i<fonts.size();++i){
        const auto& face=fonts[i];
        fontById.try_emplace(face.id,i);
        fontsByFamilyStyle[face.family].try_emplace(face.style,i);
        auto& faces=familyFaces[face.family];
        faces.emplace_back(face.style.empty()?face.id:face.style,face.id);
        if(faces.size()==1)families.emplace_back(face.family,face.id);
    }
}

inline std::string MenuToolsPanel::sourceFont()const{
    if(scopedStyles)return currentStyle("fontPostScriptName");
    const auto whole=sourceStyles.value("fontPostScriptName",std::string("沿用原值"));
    if(sourceDisplay!=draft || sourceFontRuns.empty() || (scopeExplicit&&styleScope==0))return whole;
    const int start=draftUnits(std::min(selectionStart,selectionEnd));
    const int end=draftUnits(std::max(selectionStart,selectionEnd));
    if(start==end)return whole;
    std::string result;
    for(const auto& row:sourceFontRuns)if(row[0].get<int>()<end && row[1].get<int>()>start){
        const auto& name=row[2].get_ref<const std::string&>();
        if(!result.empty() && result!=name)return "混合";
        result=name;
    }
    return result.empty()?whole:result;
}

inline std::wstring MenuToolsPanel::chosenFontSample()const {
    const int length=int(std::strlen(draft)),start=std::clamp(std::min(selectionStart,selectionEnd),0,length);
    const int selectionEndByte=std::clamp(std::max(selectionStart,selectionEnd),0,length);
    const int from=start==selectionEndByte?0:start;
    int to=std::min(from+96,start==selectionEndByte?length:selectionEndByte);
    while(to>from && to<length && (static_cast<unsigned char>(draft[to])&0xc0)==0x80)--to;
    const int count=to==from?0:MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,draft+from,to-from,nullptr,0);
    if(count<=0)return L"Aa";
    std::wstring text(count,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,draft+from,to-from,text.data(),count);
    for(auto& ch:text)if(ch<32)ch=L' ';
    const auto first=text.find_first_not_of(L' ');
    if(first==std::wstring::npos)return L"Aa";
    auto result=text.substr(first);
    if(result.size()>20)result.resize(20);
    return result;
}

inline void MenuToolsPanel::closeFontSamples(){
    if(fontSampleScope){fontSampleWork().cancel(fontSampleScope);fontSampleScope=0;}
}

inline auto MenuToolsPanel::leastRecentlyUsedFontSample(int frame) -> decltype(fontSamples)::iterator {
    auto oldest=fontSamples.end();
    for(auto it=fontSamples.begin();it!=fontSamples.end();++it){
        // ImGui keeps the raw texture ID until the current draw data is rendered.
        if(it->second.lastDrawFrame==frame)continue;
        if(oldest==fontSamples.end() || it->second.lastUse<oldest->second.lastUse)oldest=it;
    }
    return oldest;
}

inline void MenuToolsPanel::drawFontSample(const std::string& id,const std::wstring& sample,ImVec2 at,ImVec2 end){
    const int visibleWidth=int(std::round(end.x-at.x)),height=int(std::round(end.y-at.y));
    const float em=ImGui::GetFontSize();
    if(visibleWidth<8 || visibleWidth>2048 || height<8 || !device)return;
    // Keep a little horizontal overscan. Crop the texture at 1:1, so a
    // narrower weight picker or a small resize never stretches the glyphs.
    const int width=std::max(fontSampleWidth,((visibleWidth+63)/64)*64);
    const auto frame=ImGui::GetFrameCount();
    if(frame!=fontSampleFrame){
        fontSampleFrame=frame;fontSampleDrawn=0;
        if(fontSampleText!=sample || fontSampleWidth!=width || fontSampleHeight!=height ||
           fontSampleEm!=em || fontSampleDevice!=device){closeFontSamples();fontSamples.clear();fontSampleUseSerial=0;}
        fontSampleText=sample;fontSampleWidth=width;fontSampleHeight=height;fontSampleEm=em;fontSampleDevice=device;
        if(fontSampleScope)fontSampleWork().nextFrame(fontSampleScope,frame);
    }
    auto found=fontSamples.find(id);
    if(found==fontSamples.end()){
        auto oldest=fontSamples.end();
        if(fontSamples.size()>=fontSampleLimit){
            oldest=leastRecentlyUsedFontSample(frame);
            if(oldest==fontSamples.end())return;
        }
        if(!fontSampleScope)fontSampleScope=fontSampleWork().begin(GetWindow(window,GW_OWNER),window);
        auto rendered=fontSampleWork().request(fontSampleScope,frame,id,wideText,sample,width,height,em);
        if(!rendered)return;
        ++fontSampleDrawn;
        FontSample image;image.status=rendered->status;
        if(image.status==FontSampleRaster::Result::pixels && !loadPixels(width,height,rendered->pixels.data(),image.image.GetAddressOf()))
            image.status=FontSampleRaster::Result::unavailable;
        if(oldest!=fontSamples.end())fontSamples.erase(oldest);
        found=fontSamples.emplace(id,std::move(image)).first;
    }
    if(found==fontSamples.end())return;
    found->second.lastUse=++fontSampleUseSerial;
    found->second.lastDrawFrame=frame;
    auto* draw=ImGui::GetWindowDrawList();
    if(found->second.image)draw->AddImage((ImTextureID)(intptr_t)found->second.image.Get(),at,end,{0,0},{(end.x-at.x)/width,1},ImGui::GetColorU32(ImGuiCol_Text));
    else {
        draw->PushClipRect(at,end,true);
        draw->AddText(at,ImGui::GetColorU32(ImGuiCol_TextDisabled),found->second.status==FontSampleRaster::Result::missingGlyph?"部分缺字":"仅画布预览");
        draw->PopClipRect();
    }
}

inline void MenuToolsPanel::prefetchFontSample(const std::string& id,const std::wstring& sample,ImVec2 size){
    const int width=int(std::round(size.x)),height=int(std::round(size.y));
    const float em=ImGui::GetFontSize();
    if(width<8 || height<8 || !device || fontSamples.find(id)!=fontSamples.end())return;
    if(fontSampleText!=sample || fontSampleWidth<width || fontSampleHeight!=height ||
       fontSampleEm!=em || fontSampleDevice!=device)return;
    const auto frame=ImGui::GetFrameCount();
    if(!fontSampleScope)fontSampleScope=fontSampleWork().begin(GetWindow(window,GW_OWNER),window);
    fontSampleWork().prefetch(fontSampleScope,frame,id,wideText,sample,fontSampleWidth,height,em);
}

inline void MenuToolsPanel::setFont(const std::string& id){
    if(!scopedStyles && scopeSupported && !scopeExplicit && selectionStart!=selectionEnd)styleScope=1;
    faceFilter.Clear();
    std::snprintf(styleValues[0],sizeof(styleValues[0]),"%s",id.c_str());stageStyle(styleKeys[0],id);
}

inline void MenuToolsPanel::updateFontPreview(std::string candidate){
    const auto now=ImGui::GetTime();
    if(candidate!=fontCandidate){fontCandidate=std::move(candidate);fontHoverSince=now;}
    else if(!candidate.empty() && ImGui::GetIO().MouseWheel!=0.f){fontHoverSince=now;}
    if(fontCandidate!=fontPreview && (fontCandidate.empty() || now-fontHoverSince>=.20)){
        fontPreview=fontCandidate;
        if(scopedStyles)localDraftGeneration=-1;
        else changedText();
    }
}

inline void MenuToolsPanel::drawManualKerning(float scale){
    MenuTextStyle role(MenuTextRole::Control);
    const int at=cursorPos;
    const auto [first,last]=pairSpan(draft,at);
    const bool flat=mode=="typeset";
    const float flatResetReserve=flat?menuControlHeight*scale+menuCompactGap*scale:0.f;
    if(first<0 || selectionStart!=selectionEnd){
        kerningFieldAt=-1;kerningFieldInvalid=false;
        ImGui::BeginDisabled();
        MenuControls::fieldIcon("手动字偶微调 (1/1000 em)",62,scale,menuCompactGap*scale);
        char empty[1]{};
        if(flat){
            MenuControls::propertyInput("##kerning-inactive","光标置于两字之间",empty,sizeof(empty),"‰",scale,flatResetReserve);
            ImGui::SameLine(0,menuCompactGap*scale);
            MenuControls::iconButton("恢复自动字偶",88,scale);
        }else MenuControls::input("##kerning-inactive","光标置于两字之间",empty,sizeof(empty));
        ImGui::EndDisabled();
        return;
    }
    const std::string left(draft+first,draft+at),right(draft+at,draft+last);
    const std::string pair=left+" | "+right;
    if(!flat)ImGui::TextUnformatted(pair.c_str());
    const auto edit=kerningEdits.find(at);
    Json value=edit==kerningEdits.end()?Json(nullptr):edit->second;
    if(edit==kerningEdits.end() && sourceDisplay==draft){
        const int offset=draftUnits(at);
        for(const auto& row:sourceKerns)if(row[0].get<int>()==offset){value=row[1];break;}
    }
    if(kerningFieldAt!=at){
        kerningFieldAt=at;kerningFieldInvalid=false;
        if(value.is_number_integer())std::snprintf(kerningField,sizeof(kerningField),"%d",value.get<int>());
        else kerningField[0]='\0';
    }
    const auto stage=[&](Json change,bool remember=true){
        if(kerningEdits.size()>=256 && edit==kerningEdits.end()){
            error="字偶草稿已达 256 对，请先写回";
            return;
        }
        if(remember)checkpointDraft();
        kerningAnchor=draft;kerningEdits[at]=std::move(change);changedText();
    };
    ImGui::PushID(at);
    MenuControls::FieldScrub numeric{kerningField[0]?propertyValue(kerningField,"0"):
        value.is_number()?value.get<float>():0.f,-1000,1000,1,1};
    const auto stageNumber=[&]{
        const int amount=int(std::lround(numeric.value));
        std::snprintf(kerningField,sizeof(kerningField),"%d",amount);
        kerningFieldInvalid=false;stage(amount,numeric.firstChange);
    };
    if(MenuControls::fieldIcon("手动字偶微调 (1/1000 em)",62,scale,menuCompactGap*scale,flat?&numeric:nullptr))stageNumber();
    const bool hasKerning=!value.is_null();
    const std::string flatHint=pair+" · 自动";
    if(flat)MenuControls::propertyInput("##manual-kerning",flatHint.c_str(),kerningField,sizeof(kerningField),"‰",scale,flatResetReserve);
    else MenuControls::input("##manual-kerning","自动",kerningField,sizeof(kerningField));
    if(flat && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
        const std::string tipText=kerningFieldInvalid
            ?("当前字对 · "+pair+"\n请输入 −1000 到 1000 的整数")
            :("手动字偶微调 (1/1000 em)\n当前字对 · "+pair);
        MenuControls::tip(tipText.c_str(),scale);
    }
    if(ImGui::IsItemEdited()){
        char* end=nullptr;
        const long amount=std::strtol(kerningField,&end,10);
        kerningFieldInvalid=end==kerningField || *end!='\0' || amount<-1000 || amount>1000;
        if(!kerningFieldInvalid)stage(int(amount));
        if(!kerningField[0]){
            kerningFieldInvalid=false;
            if(!value.is_null())stage(nullptr);
        }
    }else if(flat && MenuControls::stepNumber(numeric,composingText())){
        stageNumber();
        if(auto* input=ImGui::GetInputTextState(ImGui::GetItemID()))input->ReloadUserBufAndKeepSelection();
    }
    if(!flat && kerningFieldInvalid){MenuTextStyle hint(MenuTextRole::Secondary);ImGui::TextWrapped("请输入 −1000 到 1000 的整数");}
    if(flat || hasKerning){
        if(flat)ImGui::SameLine(0,menuCompactGap*scale);
        ImGui::BeginDisabled(!hasKerning);
        if(MenuControls::iconButton("恢复自动字偶",88,scale) && hasKerning){
            kerningField[0]='\0';kerningFieldInvalid=false;stage(nullptr);
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
}

inline float MenuToolsPanel::propertyValue(const char* entry,const char* inherited){
    const char* text=*entry?entry:inherited;
    char* end=nullptr;const float value=std::strtof(text,&end);
    return end!=text && !*end && std::isfinite(value)?value:std::numeric_limits<float>::quiet_NaN();
}

inline void MenuToolsPanel::drawTypography(float scale,TypographyRegion region,int ribbonColumns) {
    if(!sourceStyles.is_object() || revision.empty() || tableObject){closeFontSamples();updateFontPreview({});return;}
    const bool inBar=region==TypographyRegion::character;
    const bool paragraphs=!inBar;
    const bool characters=region!=TypographyRegion::paragraph;
    if(inBar){
        const int columns=ribbonColumns>0?ribbonColumns:(ImGui::GetContentRegionAvail().x>=820*scale?4:2);
        if(!MenuControls::beginCharacterRibbonTable("##character-fields",columns,scale))return;
        ImGui::TableNextColumn();
    }
    std::string hoveredFont;
    ImGui::BeginDisabled(textTab==3 || textTab==6);
    const char* scopes[]={"整层","文字选区","当前段落"};
    const char* automaticScopes[]={"自动","整层","文字选区","当前段落"};
    const bool flat=mode=="typeset";
    if(paragraphs){
        if(scopedStyles){
            int selected=scopeExplicit?styleScope+1:0;
            if(MenuControls::segments("##style-scope",automaticScopes,selected,scale)){
                scopeExplicit=selected!=0;styleScope=std::max(0,selected-1);
                updateFontPreview({});
                changedView();
            }
            refreshStyleEditor();
        }else if(scopeSupported && MenuControls::segments("##style-scope",scopes,styleScope,scale)){scopeExplicit=true;}
        drawStylePresets(scale);
    }
    const auto label=[&](const char* title){ImGui::TextWrapped("%s",title);};
    const auto section=[&](const char* title,bool first=false,bool expanded=false){
        if(!flat)return MenuControls::section(title,first||expanded);
        MenuControls::sectionHeading(title,scale,inBar?!first:(!first || scopeSupported));
        return true;
    };
    const auto icon=[&](const char* title,int glyph){MenuControls::fieldIcon(title,glyph,scale,flat?menuCompactGap*scale:-1);};
    const auto original=[&](const char* key){return currentStyle(key);};
    const auto field=[&](int index){
        ImGui::PushID(styleKeys[index]);
        const int glyphs[]={57,59,60,61,63,64,65,66,67,68,69,70};
        const char* units[]={"","pt","pt","‰","pt","%","%","pt","pt","pt","pt","pt"};
        const auto hint=original(styleKeys[index]);
        requireText(hint);
        const float low[]={0,.01f,.01f,-1000,-1296,1,1,0,0,0,0,-1296};
        const float high[]={0,1296,1296,1000,1296,1000,1000,1296,1296,1296,1296,1296};
        const float step[]={0,.25f,.25f,1.f,.25f,.5f,.5f,.25f,.25f,.25f,.25f,.25f};
        MenuControls::FieldScrub numeric{propertyValue(styleValues[index],hint.c_str()),low[index],high[index],step[index],index==3?1.f:.01f};
        const bool leading=index==leadingField && extendedTypography;
        const auto stageNumber=[&]{
            std::snprintf(styleValues[index],sizeof(styleValues[index]),"%.7g",numeric.value);
            stageStyle(styleKeys[index],numeric.value,numeric.firstChange);
        };
        if(flat && index && (!leading || leadingMode==1)){
            if(MenuControls::fieldIcon(styleLabels[index],glyphs[index],scale,menuCompactGap*scale,&numeric))stageNumber();
        }else icon(styleLabels[index],glyphs[index]);
        if(leading){
            const char* modes[]={"沿用原行距","固定行距","自动行距"};
            const char* compactModes[]={"沿用","固定","自动"};
            size_t selected=leadingMode;
            const float inlineGap=menuCompactGap*scale;
            const float available=ImGui::GetContentRegionAvail().x-inlineGap;
            const float padding=2*ImGui::GetStyle().FramePadding.x;
            const float modeWidth=ImGui::CalcTextSize("沿用").x+padding+ImGui::GetFrameHeight();
            const float numberWidth=std::max(ImGui::CalcTextSize("自动").x,ImGui::CalcTextSize("00.0").x)+padding;
            const bool inlineValue=flat && (inBar || available>=modeWidth+numberWidth);
            const float comboWidth=std::min(modeWidth,std::max(1.f,available*.52f));
            ImGui::SetNextItemWidth(inlineValue?comboWidth:-1.f);
            if(flat?MenuControls::choice("##leading-mode",compactModes,selected):MenuControls::choice("##leading-mode",modes,selected)){
                leadingMode=int(selected);styleValues[index][0]='\0';
                stageStyle(styleKeys[index],leadingMode==2?Json("auto"):Json(nullptr));
            }
            if(flat && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip(modes[selected],scale);
            if(inlineValue)ImGui::SameLine(0,inlineGap);
            else if(!flat && leadingMode==1)icon("固定行距 (pt)",60);
        }
        if(!leading || flat || leadingMode==1){
            const bool fixed=(!leading || leadingMode==1);
            if(!fixed)ImGui::BeginDisabled();
            if(flat && index)MenuControls::propertyInput("##style",hint.c_str(),styleValues[index],sizeof(styleValues[index]),units[index],scale);
            else MenuControls::input("##style",hint.c_str(),styleValues[index],sizeof(styleValues[index]));
            if(!fixed)ImGui::EndDisabled();
            if(fixed && ImGui::IsItemEdited())stageStyle(styleKeys[index],styleValues[index][0]?Json(styleValues[index]):Json(nullptr));
            else if(fixed && flat && index && MenuControls::stepNumber(numeric,composingText())){
                stageNumber();
                if(auto* input=ImGui::GetInputTextState(ImGui::GetItemID()))input->ReloadUserBufAndKeepSelection();
            }
        }
        ImGui::PopID();
    };
    const auto select=[&](const char* title,const char* key,const auto& choices,int& index,int glyph,bool inlineLabel=false){
        ImGui::PushID(key);
        const auto hint=original(key);
        const char* preview=flat && index==0?hint.c_str():choices[index];
        requireText(preview);
        if(!flat){
            label(title);
            if(index==0){MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",hint.c_str());}
        }
        icon(title,glyph);
        float indent=0;
        if(flat && inlineLabel){
            const float nameWidth=ImGui::CalcTextSize(title).x+menuCompactGap*scale;
            if(inBar || ImGui::GetContentRegionAvail().x>=nameWidth+ImGui::CalcTextSize(preview).x+
                ImGui::GetFrameHeight()+2*ImGui::GetStyle().FramePadding.x)MenuControls::fieldLabel(title,nameWidth);
            else{label(title);indent=(menuIconContent+menuCompactGap)*scale;ImGui::Indent(indent);}
        }
        size_t choice=index;
        ImGui::SetNextItemWidth(-1);
        if(MenuControls::choice("##option",choices,choice,preview)){
            index=int(choice);
            Json value=nullptr;
            if(index){
                const auto it=std::find(std::begin(enumKeys),std::end(enumKeys),key);
                value=it==std::end(enumKeys)?Json(index==2):Json(enumValues[it-std::begin(enumKeys)][index]);
            }
            stageStyle(key,std::move(value));
        }
        if(flat && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
            const char* value=index?choices[index]:hint.c_str();
            MenuControls::tip((std::string(title)+"\n当前值 · "+value).c_str(),scale);
        }
        if(indent)ImGui::Unindent(indent);
        ImGui::PopID();
    };
    const auto pair=[&](const char* id,const auto& left,const auto& right,float leftWeight=1.f,float rightWeight=1.f){
        MenuControls::propertyPair(id,scale,flat,left,right,leftWeight,rightWeight,inBar);
    };
    const auto unavailableFace=[&](const char* value){
        ImGui::BeginDisabled();
        icon("样式／字重",58);
        MenuControls::detailLine(value,scale);
        ImGui::EndDisabled();
    };
    const char* switches[]={"沿用","关闭","开启"};
    struct StyleToggle {const char* title;const char* key;int glyph;int& draftValue;};
    const auto toggles=[&](const char* id,const auto& rows){
        constexpr int count=std::extent_v<std::remove_reference_t<decltype(rows)>>;
        const bool edited=std::any_of(std::begin(rows),std::end(rows),[](const StyleToggle& row){return row.draftValue!=0;});
        MenuControls::iconGroup<count+1>(id,scale,false,[&](int i)->MenuControls::IconGroupItem{
            if(i==count)return {"恢复本组原值",88,false,edited};
            const auto& row=rows[i];
            std::string value=row.draftValue?switches[row.draftValue]:original(row.key);
            const bool on=value=="开启",known=on || value=="关闭";
            return {row.title,row.glyph,on,true,!known,std::move(value)};
        },[&](int i){
            if(i==count){
                if(scopedStyles)checkpointDraft();
                for(const auto& row:rows){
                    if(scopedStyles && row.draftValue)stageStyle(row.key,nullptr,false);
                    row.draftValue=0;
                }
                if(!scopedStyles)changedText();
                return;
            }
            const auto& row=rows[i];
            const auto inherited=scopedStyles?styleDraft.current(row.key,activeStyleRange(false),displayStyle,false):original(row.key);
            const bool on=row.draftValue?row.draftValue==2:original(row.key)=="开启";
            const int next=on?1:2;
            row.draftValue=inherited==switches[next]?0:next;
            if(scopedStyles){
                Json value=nullptr;
                if(row.draftValue){
                    const auto it=std::find(std::begin(enumKeys),std::end(enumKeys),row.key);
                    value=it==std::end(enumKeys)?Json(next==2):Json(enumValues[it-std::begin(enumKeys)][next]);
                }
                stageStyle(row.key,std::move(value));
            }else if(row.draftValue)changedStyle();
            else changedText();
        },false,true);
    };
    if(characters && section("字符",true)){
        if(mode=="typeset" && (fontsAvailable || !fonts.empty())){
            const auto id=styleValues[0][0]?std::string(styleValues[0]):sourceFont();
            const auto identity=fontById.find(id);
            const auto face=identity==fontById.end()?fonts.end():fonts.begin()+identity->second;
            icon("字体",57);
            const char* family=face==fonts.end()?(id=="沿用原值"?"浏览 Photoshop 字体":id.c_str()):face->family.c_str();
            requireText(family);
            bool opened=false;
            int familyHover=-1;
            const std::string preferredStyle=face==fonts.end()?"Regular":face->style;
            const auto familyFace=[&](int index)->const std::string&{
                const auto& picked=families[index];
                const auto family=fontsByFamilyStyle.find(picked.first);
                if(family==fontsByFamilyStyle.end())return picked.second;
                const auto preferred=family->second.find(preferredStyle);
                return preferred==family->second.end()?picked.second:fonts[preferred->second].id;
            };
            std::optional<std::wstring> sample;
            const auto drawSample=[&](const std::string& face,ImVec2 at,ImVec2 end){
                if(!sample)sample=chosenFontSample();
                drawFontSample(face,*sample,at,end);
            };
            const auto prefetchSample=[&](const std::string& face,ImVec2 size){
                if(!sample)sample=chosenFontSample();
                prefetchFontSample(face,*sample,size);
            };
            const int chosen=MenuControls::listChoice("##font-family",family,families,&fontFilter,&opened,&familyHover,
                [&](int row,ImVec2 at,ImVec2 end){drawSample(familyFace(row),at,end);},scale,
                "正在读取字体…","搜索字体",nullptr,
                [&](int row,ImVec2 size){prefetchSample(familyFace(row),size);});
            if(opened && fonts.empty() && !fontsRequested && !pending){
                fontsRequested=true;submit("text.fonts",Json{{"revision",revision}});
            }
            if(chosen>=0)setFont(familyFace(chosen));
            else if(familyHover>=0 && familyFace(familyHover)!=id)hoveredFont=familyFace(familyHover);
            const bool fontEdited=styleValues[0][0]!='\0';
            const float fontResetReserve=inBar?menuControlHeight*scale+menuCompactGap*scale:0.f;
            static const std::vector<std::pair<std::string,std::string>> emptyFaces;
            if(face!=fonts.end()){
                icon("样式／字重",58);
                const float faceWidth=fontResetReserve>0.f?std::max(1.f,ImGui::GetContentRegionAvail().x-fontResetReserve):-1.f;
                const auto shown=face->style.empty()?face->id:face->style;
                requireText(shown);
                const auto facesIt=familyFaces.find(face->family);
                const auto& faces=facesIt==familyFaces.end()?emptyFaces:facesIt->second;
                int faceHover=-1;
                const int picked=MenuControls::listChoice("##font-face",shown.c_str(),faces,&faceFilter,nullptr,&faceHover,
                    [&](int row,ImVec2 at,ImVec2 end){drawSample(faces[row].second,at,end);},scale,"没有可用字重","搜索字重",id.c_str(),
                    [&](int row,ImVec2 size){prefetchSample(faces[row].second,size);},faceWidth);
                if(picked>=0){
                    setFont(faces[picked].second);
                }else if(faceHover>=0 && faces[faceHover].second!=id)hoveredFont=faces[faceHover].second;
            }else{
                ImGui::BeginDisabled();
                icon("样式／字重",58);
                const float faceWidth=fontResetReserve>0.f?std::max(1.f,ImGui::GetContentRegionAvail().x-fontResetReserve):-1.f;
                if(inBar)MenuControls::listChoice("##font-face",id=="混合"?"混合":"沿用原值",emptyFaces,nullptr,nullptr,nullptr,{},scale,"没有可用字重","搜索字重",nullptr,{},faceWidth);
                else MenuControls::detailLine(id=="混合"?"混合":"沿用原值",scale,fontResetReserve);
                ImGui::EndDisabled();
            }
            if(inBar || fontEdited){
                if(inBar)ImGui::SameLine(0,menuCompactGap*scale);
                ImGui::BeginDisabled(!fontEdited);
                if(MenuControls::iconButton("沿用原字体",88,scale) && fontEdited){styleValues[0][0]='\0';stageStyle(styleKeys[0],nullptr);}
                ImGui::EndDisabled();
            }
        }else if(flat){
            icon("字体",57);
            MenuControls::detailLine(original(styleKeys[0]).c_str(),scale);
            unavailableFace("沿用原值");
        }else field(0);
        if(inBar){ImGui::TableNextColumn();MenuControls::sectionHeading("字号与间距",scale,false);}
        if(flat && !inBar && extendedTypography){field(1);field(2);}
        else pair("##size-leading",[&]{field(1);},[&]{field(2);},inBar?0.74f:1.f,inBar?1.26f:1.f);
        pair("##kerning-tracking",[&]{
            if(advancedTypography){
                const char* kern[]={"沿用","度量","视觉"};
                select("字偶间距",enumKeys[0],kern,styleEnums[0],62);
            }
        },[&]{field(3);});
        if(!inBar && advancedTypography && textRgb){
            icon("文字颜色",71);
            drawTextColor(scale,0.f);
        }
    }
    if(paragraphs && section("段落",false,true)){
        const bool paragraphEditable=!listParagraphsManaged() && textTab!=4;
        const bool canAlign=extendedTypography && paragraphAlignmentSupported && paragraphEditable;
        const bool canHyphenate=advancedTypography && paragraphIndentsSupported && paragraphEditable;
        if(flat || canAlign){
            ImGui::BeginDisabled(!canAlign);
            if(!flat){label("对齐");MenuControls::detailLine(original("align").c_str(),scale);}
            int selected=paragraphAlign-1;
            const char* basic[]={"左对齐","居中","右对齐"};
            const int basicIcons[]={50,51,52};
            const char* full[]={"左对齐","居中","右对齐","两端对齐，末行左","两端对齐，末行居中","两端对齐，末行右","全部两端对齐"};
            const int fullIcons[]={50,51,52,53,54,55,56};
            const bool changed=advancedTypography && paragraphIndentsSupported
                ?MenuControls::iconSegments("##align",full,fullIcons,selected,scale,false,false,true)
                :MenuControls::iconSegments("##align",basic,basicIcons,selected,scale,false,false,true);
            if(changed){paragraphAlign=selected+1;stageStyle("align",alignmentKeys[selected]);}
            if(paragraphAlign && MenuControls::iconButton("沿用原对齐",88,scale)){paragraphAlign=0;stageStyle("align",nullptr);}
            ImGui::EndDisabled();
        }
        if(flat || paragraphIndentsSupported){
            if(flat || paragraphEditable){
                const auto indent=[&](int index){
                    ImGui::BeginDisabled(!paragraphIndentsSupported || (!paragraphEditable && index!=10));
                    field(index);
                    ImGui::EndDisabled();
                };
                pair("##indents",[&]{indent(9);},[&]{indent(10);});indent(11);
            }else field(10);
        }
        pair("##paragraph-spacing",[&]{field(7);},[&]{field(8);});
        if(flat || canHyphenate){
            ImGui::BeginDisabled(!canHyphenate);
            select("自动断字",switchKeys[4],switches,styleSwitches[4],73);
            ImGui::EndDisabled();
        }
    }
    if(paragraphs && scopedStyles && paragraphIndentsSupported && !listParagraphsManaged() && textTab!=4 &&
       MenuControls::section("高级段落排版",false)){
        const auto choice=[&](const char* key,const char* title,const char* const (&values)[3]){
            const auto value=currentStyleOverride(key);
            int selection=value.is_boolean()?(value.get<bool>()?2:1):0;
            select(title,key,values,selection,73,true);
        };
        const char* composers[]={"沿用","逐行","整段"};
        choice("textEveryLineComposer","排版方式",composers);
        choice("hangingRoman","罗马标点悬挂",switches);
        choice("hyphenateCapitalized","断开大写单词",switches);
        if(eastAsianParagraphSupported){
            const auto eastAsian=[&](std::string_view key,const char* title,const auto& values){
                const auto it=std::find_if(std::begin(enumKeys),std::end(enumKeys),
                    [key](const char* candidate){return key==candidate;});
                if(it!=std::end(enumKeys))select(title,*it,values,styleEnums[it-std::begin(enumKeys)],73,true);
            };
            const char* kinsoku[]={"沿用","关闭","JIS 弱","JIS 最大"};
            const char* mojikumi[]={"沿用","关闭","组合 1","组合 2","组合 3","组合 4"};
            const char* burasagari[]={"沿用","关闭","常规","强制"};
            const char* order[]={"沿用","优先挤入","优先推出","仅推出"};
            eastAsian("kinsokuSetName","避头尾规则",kinsoku);
            eastAsian("mojiKumiName","日文标点间距",mojikumi);
            ImGui::BeginDisabled(original("kinsokuSetName")=="关闭");
            eastAsian("preferredKinsokuOrder","避头尾方式",order);
            eastAsian("burasagari","东亚标点悬挂",burasagari);
            ImGui::EndDisabled();
        }
        const auto edit=[&](const char* key,const char* title,const char* unit,bool triple=false){
            ImGui::PushID(key);label(title);
            auto& buffer=compositionFields[key];
            const auto hint=original(key);requireText(hint);
            if(*unit)MenuControls::propertyInput("##composition",hint.c_str(),buffer.data(),buffer.size(),unit,scale);
            else MenuControls::input("##composition",hint.c_str(),buffer.data(),buffer.size());
            if(ImGui::IsItemEdited()){
                Json value=nullptr;
                bool valid=true;
                if(buffer[0]){
                    if(triple){
                        float a=0,b=0,c=0;char extra=0;
                        valid=std::sscanf(buffer.data()," %f , %f , %f %c",&a,&b,&c,&extra)==3 &&
                              std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && a<=b && b<=c;
                        if(valid)value=Json::array({a,b,c});
                    }else value=buffer.data();
                }
                if(valid){invalidComposition.erase(key);stageStyle(key,std::move(value));}
                else invalidComposition.insert(key);
            }
            if(invalidComposition.count(key)){
                MenuTextStyle note(MenuTextRole::Secondary);
                ImGui::TextWrapped("输入最小、理想、最大三个值，用逗号隔开");
            }
            ImGui::PopID();
        };
        pair("##hyphen-lengths",[&]{edit("hyphenateWordSize","最短单词","");},[&]{edit("hyphenateLimit","连续断字上限","");});
        pair("##hyphen-sides",[&]{edit("hyphenatePreLength","断字前字符数","");},[&]{edit("hyphenatePostLength","断字后字符数","");});
        edit("hyphenationZone","断字区域","pt");
        edit("justifyWord","词距 · 最小／理想／最大","%",true);
        edit("justifyLetter","字距 · 最小／理想／最大","%",true);
        edit("justifyGlyph","字形缩放 · 最小／理想／最大","%",true);
    }
    if(inBar)ImGui::TableNextColumn();
    if(characters && extendedTypography && section(flat?"高级字符":"更多字符设置",inBar)){
        if(!flat)field(0);
        pair("##scale-pair",[&]{field(5);},[&]{field(6);});field(4);
        if(advancedTypography){
            const char* caps[]={"沿用","正常","大写","小型大写"};
            const char* baseline[]={"沿用","正常","上标","下标"};
            pair("##caps-baseline",[&]{select("大小写",enumKeys[1],caps,styleEnums[1],89);},
                 [&]{select("上下标",enumKeys[2],baseline,styleEnums[2],90);});
            const StyleToggle chars[]={{"仿粗体",switchKeys[0],58,styleSwitches[0]},
                {"仿斜体",switchKeys[1],93,styleSwitches[1]},{"下划线",enumKeys[3],91,styleEnums[3]},
                {"删除线",enumKeys[4],92,styleEnums[4]},{"标准连字",switchKeys[2],94,styleSwitches[2]},
                {"禁止换行",switchKeys[3],74,styleSwitches[3]}};
            if(flat)toggles("##character-switches",chars);
            else for(const auto& item:chars)select(item.title,item.key,switches,item.draftValue,item.glyph);
        }
    }
    if(inBar)ImGui::TableNextColumn();
    const bool drewKerning=characters && kerningSupported && (inBar || textTab==0) && section("手动字偶",inBar);
    if(drewKerning){
        const bool kerningLocked=textTab!=0;
        if(kerningLocked)ImGui::BeginDisabled();
        drawManualKerning(scale);
        if(kerningLocked)ImGui::EndDisabled();
    }
    if(inBar && drewKerning && characters && openTypeSupported){
        const float alignSpacer=std::max(1.f,menuControlHeight*scale-menuFont(MenuTextRole::Secondary)->LegacySize-menuCompactGap*scale);
        ImGui::Dummy({0.f,alignSpacer});
    }
    if(characters && openTypeSupported && section("OpenType",inBar)){
        const char* figures[]={"沿用","默认","比例等高","等宽等高","比例旧式","等宽旧式"};
        select("数字样式",enumKeys[5],figures,styleEnums[5],101,true);
        const StyleToggle features[]={{"上下文连字",switchKeys[5],102,styleSwitches[5]},
            {"样式替代",switchKeys[6],103,styleSwitches[6]},{"花体",switchKeys[7],104,styleSwitches[7]},
            {"标题替代",switchKeys[8],105,styleSwitches[8]},{"装饰字形",switchKeys[9],106,styleSwitches[9]},
            {"分数",switchKeys[10],107,styleSwitches[10]},{"序数",switchKeys[11],108,styleSwitches[11]}};
        if(flat)toggles("##opentype-switches",features);
        else for(const auto& item:features)select(item.title,item.key,switches,item.draftValue,item.glyph);
    }
    ImGui::EndDisabled();
    if(inBar)MenuControls::endCharacterRibbonTable();
    if(characters){
        updateFontPreview(mode=="typeset" && (scopedStyles || proofAvailable) && textTab==0?std::move(hoveredFont):std::string());
        if(fontSampleFrame!=ImGui::GetFrameCount())closeFontSamples();
    }
}

inline std::string MenuToolsPanel::compactSampleText(std::string_view text,int first,int last,int maxChars){
    first=std::clamp(first,0,int(text.size()));
    last=std::clamp(last,first,int(text.size()));
    std::string out;
    int chars=0;
    for(int i=first;i<last && chars<maxChars;){
        unsigned int cp=0;
        const int n=ImTextCharFromUtf8(&cp,text.data()+i,text.data()+last);
        if(n<=0)break;
        if(cp=='\r' || cp=='\n' || cp=='\t'){
            if(!out.empty() && out.back()!=' '){out.push_back(' ');++chars;}
        }else{
            out.append(text.data()+i,size_t(n));
            ++chars;
        }
        i+=n;
    }
    if(chars>=maxChars && first<last)out+="…";
    return out;
}

inline std::vector<MenuToolsPanel::MixedColorGroup> MenuToolsPanel::collectMixedColorGroups()const{
    std::vector<MixedColorGroup> groups;
    if(!scopedStyles || !advancedTypography || !textRgb)return groups;
    std::unordered_map<std::string,size_t> byHex;
    std::vector<std::set<int>> groupLayers;

    const auto scanDraft=[&](int layerIndex,std::string_view text,const TextStyleDraft& sd,std::array<int,2> scopeRange){
        const int fullEnd=int(text.size())+1;
        const int lo=std::clamp(scopeRange[0],0,fullEnd);
        const int hi=std::clamp(scopeRange[1],lo,fullEnd);
        if(lo>=hi)return;
        const auto base=sd.source.find("color");
        const auto edit=sd.edits.find("color");
        std::vector<int> stops{lo,hi};
        if(base!=sd.source.end())for(const auto& r:base->second)for(int pt:{r.first,r.last})if(pt>lo && pt<hi)stops.push_back(pt);
        if(edit!=sd.edits.end())for(const auto& r:edit->second)for(int pt:{r.first,r.last})if(pt>lo && pt<hi)stops.push_back(pt);
        std::sort(stops.begin(),stops.end());
        stops.erase(std::unique(stops.begin(),stops.end()),stops.end());
        const int textBytes=int(text.size());
        for(size_t i=0;i+1<stops.size();++i){
            const int a=stops[i],b=stops[i+1];
            if(a>=b)continue;
            // Ignore trailing Photoshop paragraph sentinel if it has no characters on its own unless text is empty.
            if(textBytes>0 && a>=textBytes)continue;
            const auto* staged=edit==sd.edits.end()?nullptr:TextStyleDraft::valueAt(edit->second,a);
            const auto* orig=base==sd.source.end()?nullptr:TextStyleDraft::valueAt(base->second,a);
            const std::string srcHex=(orig && orig->is_string())?orig->get<std::string>():std::string();
            const std::string effHex=staged?displayStyle("color",*staged):srcHex;
            if(effHex.size()!=7 || effHex[0]!='#')continue;
            const auto parsed=EditorColorPicker::parse(effHex.c_str());
            if(!parsed)continue;
            const int spanEnd=(b==textBytes && hi==fullEnd)?fullEnd:b;
            auto it=byHex.find(effHex);
            if(it==byHex.end()){
                const size_t idx=groups.size();
                byHex.emplace(effHex,idx);
                MixedColorGroup g;
                g.hex=effHex;g.rgb=*parsed;
                g.sample=compactSampleText(text,a,std::min(b,textBytes),8);
                groups.push_back(std::move(g));
                groupLayers.emplace_back();
                it=byHex.find(effHex);
            }
            auto& g=groups[it->second];
            if(g.sample.empty())g.sample=compactSampleText(text,a,std::min(b,textBytes),8);
            g.spans.push_back({layerIndex,a,spanEnd,srcHex});
            ++g.spanCount;
            if(staged && effHex!=srcHex)g.modified=true;
            groupLayers[it->second].insert(layerIndex);
        }
    };

    if(multiText && multiLayerFocus<0){
        for(int i=0;i<int(multiLayers.size());++i){
            if(!multiLayers[i].included)continue;
            scanDraft(i,multiLayers[i].draftText,multiLayers[i].styles,{0,int(multiLayers[i].draftText.size())+1});
        }
    }else{
        const int length=int(std::strlen(draft));
        const auto activeRange=(selectionStart!=selectionEnd || (scopeExplicit && styleScope!=0))?activeStyleRange(false):std::array<int,2>{0,length+1};
        scanDraft(multiText?multiLayerFocus:-1,std::string_view(draft,size_t(length)),styleDraft,activeRange);
    }
    for(size_t i=0;i<groups.size();++i)groups[i].layerCount=std::max(1,int(groupLayers[i].size()));
    return groups;
}

inline void MenuToolsPanel::applyMixedColorToSpans(const std::vector<MixedColorSpan>& spans,const std::optional<EditorColorPicker::RGB>& rgb,bool remember){
    if(spans.empty())return;
    if(remember)checkpointDraft();
    const Json value=rgb?Json::array({(*rgb)[0],(*rgb)[1],(*rgb)[2]}):Json(nullptr);
    bool touchedSingle=false;
    for(const auto& span:spans){
        if(span.first>=span.last)continue;
        if(multiText && span.layerIndex>=0 && span.layerIndex<int(multiLayers.size())){
            auto& layer=multiLayers[span.layerIndex];
            const int limit=int(layer.draftText.size())+1;
            const int lo=std::clamp(span.first,0,limit),hi=std::clamp(span.last,lo,limit);
            if(lo>=hi)continue;
            layer.styles.set("color",{lo,hi},value);
            if(span.layerIndex==multiLayerFocus){
                styleDraft.set("color",{lo,hi},value);
                touchedSingle=true;
            }
        }else if(!multiText){
            const int limit=int(std::strlen(draft))+1;
            const int lo=std::clamp(span.first,0,limit),hi=std::clamp(span.last,lo,limit);
            if(lo>=hi)continue;
            styleDraft.set("color",{lo,hi},value);
            touchedSingle=true;
        }
    }
    if(multiText)refreshMultiAggregatedStyles();
    if(touchedSingle)changedText();
    else ++draftGeneration;
    editorStyleRange={-1,-1,-1,-1};
}

inline void MenuToolsPanel::drawMixedColorsSection(float scale){
    if(!scopedStyles || !advancedTypography || !textRgb || tableObject || revision.empty())return;
    const auto groups=collectMixedColorGroups();
    if(groups.size()<=1 && mixedColorLockedSpans.empty()){
        mixedColorSelectedKey.clear();
        mixedColorUnifiedMode=false;
        return;
    }
    if(groups.size()<=1 && !mixedColorLockedSpans.empty()){
        // Keep locked group editable until the user leaves or resets.
    }
    MenuControls::sectionHeading(multiText?"混合颜色（各层／各段）":"混合颜色（各段独立改色）",scale,false);
    const char* modes[]={"各自改色","统一全部"};
    int modeIdx=mixedColorUnifiedMode?1:0;
    if(MenuControls::segments("##mixed-color-mode",modes,modeIdx,scale)){
        mixedColorUnifiedMode=(modeIdx==1);
        if(mixedColorUnifiedMode){mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();}
    }
    if(mixedColorUnifiedMode)return;

    // Ensure a valid selected group when entering mixed mode.
    int activeIdx=-1;
    for(int i=0;i<int(groups.size());++i){
        if(groups[i].hex==mixedColorSelectedKey){activeIdx=i;break;}
    }
    if(activeIdx<0 && !groups.empty() && mixedColorLockedSpans.empty()){
        activeIdx=0;
        mixedColorSelectedKey=groups[0].hex;
        mixedColorLockedSpans=groups[0].spans;
        for(int c=0;c<3;++c)mixedColorRgb[c]=groups[0].rgb[c]/255.f;
    }

    const float rowH=menuControlHeight*scale;
    const float gap=menuCompactGap*scale;
    const float availW=ImGui::GetContentRegionAvail().x;
    for(int i=0;i<int(groups.size());++i){
        const auto& g=groups[i];
        const bool selected=(g.hex==mixedColorSelectedKey);
        ImGui::PushID(i);
        const bool swatchHit=MenuControls::colorButton("##mix-swatch",EditorColorPicker::ink(g.rgb),{rowH,rowH});
        ImGui::SameLine(0,gap);
        std::string title=g.hex;
        if(multiText && multiLayerFocus<0){
            title+=" · "+std::to_string(g.layerCount)+" 层";
            if(g.spanCount>g.layerCount)title+=" ("+std::to_string(g.spanCount)+" 处)";
        }else if(!g.sample.empty()){
            title+=" · "+g.sample;
        }else{
            title+=" · "+std::to_string(g.spanCount)+" 处";
        }
        requireText(title);
        const float resetReserve=g.modified?(rowH+gap):0.f;
        const float btnW=std::max(1.f,availW-rowH-gap-resetReserve);
        const bool rowHit=selected
            ? MenuControls::primaryButton(title.c_str(),btnW,true)
            : MenuControls::button(title.c_str(),scale,false,rowH,btnW);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)){
            std::string tip=g.hex+" · "+std::to_string(g.spanCount)+" 处";
            if(multiText && multiLayerFocus<0)tip+="（覆盖 "+std::to_string(g.layerCount)+" 个图层）";
            if(!g.sample.empty())tip+="\n示例："+g.sample;
            if(g.modified)tip+="\n已修改（点击右侧图标恢复原色）";
            else tip+="\n点击后在下方拾色器中单独修改此颜色";
            MenuControls::tip(tip.c_str(),scale);
        }
        if(swatchHit || rowHit){
            mixedColorSelectedKey=g.hex;
            mixedColorLockedSpans=g.spans;
            for(int c=0;c<3;++c)mixedColorRgb[c]=g.rgb[c]/255.f;
        }
        if(g.modified){
            ImGui::SameLine(0,gap);
            if(MenuControls::iconButton("恢复此组原色",88,scale,false,rowH)){
                applyMixedColorToSpans(g.spans,std::nullopt,true);
                if(selected){mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();}
            }
        }
        ImGui::PopID();
    }
}

inline void MenuToolsPanel::drawMixedColorDock(float scale,float dockWidth){
    const auto groups=collectMixedColorGroups();
    const bool useMixed=!mixedColorUnifiedMode && !mixedColorLockedSpans.empty() && (groups.size()>1 || !mixedColorSelectedKey.empty());
    if(!useMixed){
        drawTextColor(scale,dockWidth);
        return;
    }
    ImGui::BeginDisabled(textTab==3 || textTab==6);
    const std::string targetTag=mixedColorSelectedKey.empty()?"mixed":mixedColorSelectedKey;
    const EditorColorPicker::Target target{0,menuEpoch,revision+":mix:"+std::to_string(multiLayerFocus)+":"+targetTag,{0,int(mixedColorLockedSpans.size())}};
    std::optional<EditorColorPicker::RGB> preview;
    const auto gap=ImGui::GetStyle().ItemSpacing.x;
    const float reserve=ImGui::GetFrameHeight()+2*menuControlHeight*scale+3*gap;
    const float hexWidth=dockWidth>0?std::max(1.f,ImGui::GetContentRegionAvail().x-reserve):0.f;
    const bool accepted=editorColors.draw("##混合文字颜色",mixedColorRgb,target,nullptr,hexWidth,&preview,dockWidth);
    if(!multiText){
        std::vector<std::array<int,2>> ranges;
        ranges.reserve(mixedColorLockedSpans.size());
        for(const auto& sp:mixedColorLockedSpans)ranges.push_back({sp.first,sp.last});
        setInkPreviewRanges(preview,ranges);
    }
    if(accepted){
        const auto rgb=EditorColorPicker::fromFloat(mixedColorRgb);
        char hex[8]{};EditorColorPicker::format(hex,rgb);
        mixedColorSelectedKey=hex;
        applyMixedColorToSpans(mixedColorLockedSpans,rgb,true);
    }
    ImGui::SameLine();
    if(MenuControls::iconButton("恢复当前混合色原值",88,scale)){
        applyMixedColorToSpans(mixedColorLockedSpans,std::nullopt,true);
        mixedColorSelectedKey.clear();mixedColorLockedSpans.clear();
    }
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawTextColor(float scale,float dockWidth){
    ImGui::BeginDisabled(textTab==3 || textTab==6);
    const auto shown=currentStyle("color");
    const char* hint=(!textColorChanged && !shown.empty() && shown[0]!='#')?shown.c_str():nullptr;
    const auto gap=ImGui::GetStyle().ItemSpacing.x;
    const float reserve=ImGui::GetFrameHeight()+2*menuControlHeight*scale+3*gap;
    const float hexWidth=dockWidth>0?std::max(1.f,ImGui::GetContentRegionAvail().x-reserve):0.f;
    if(editorColor("##文字颜色",textRgbDraft,true,hint,hexWidth,dockWidth)){
        textColorChanged=true;
        stageStyle("color",EditorColorPicker::fromFloat(textRgbDraft));
    }
    if(dockWidth>0 || textColorChanged){
        ImGui::SameLine();
        ImGui::BeginDisabled(!textColorChanged);
        if(MenuControls::iconButton("沿用原文字颜色",88,scale) && textColorChanged){
            std::copy_n(textRgbOriginal,3,textRgbDraft);textColorChanged=false;stageStyle("color",nullptr);
            editorStyleRange={-1,-1,-1,-1};
        }
        ImGui::EndDisabled();
    }
    ImGui::EndDisabled();
}

inline void MenuToolsPanel::drawParagraphInspector(float scale,ImVec2 extent) {
    MenuControls::PropertyRowSpacing spacing(scale);
    const float row=std::max(ImGui::GetFrameHeight(),menuControlHeight*scale);
    const auto gap=ImGui::GetStyle().ItemSpacing;
    const bool showInk=!tableObject && advancedTypography && textRgb && !revision.empty() && sourceStyles.is_object();
    const float extra=extent.x-perceptualSquareSide(extent.x);
    // The hex input sets the line baseline before the two square icon buttons.
    // Include that offset and the separator in the child, even at high DPI.
    const float fixed=row+2*gap.y+ImGui::GetStyle().FramePadding.y+menuControlBorder*scale;
    const float recentRow=ImGui::GetFrameHeight()+gap.y;
    const float width=std::floor(std::min(extent.x,extra+std::max(40.f*scale,extent.y*.42f-fixed-recentRow)));
    const float height=std::ceil(perceptualSquareSide(width)+fixed+(editorColors.recentCount?recentRow:0.f));
    const bool dock=showInk && height+row+gap.y<extent.y;
    ImGui::BeginGroup();
    ImGui::BeginChild("##layout-typography",{extent.x,dock?extent.y-height-gap.y:extent.y},ImGuiChildFlags_None,ImGuiWindowFlags_AlwaysVerticalScrollbar);
    if(tablePlaced || tableInspector || tableObject)drawTableTypography(scale);
    if(showInk)drawMixedColorsSection(scale);
    drawTypography(scale,TypographyRegion::paragraph);
    if(!tableObject && !multiText && !revision.empty())drawListStyle(scale,true);
    if(showInk && !dock)drawMixedColorDock(scale,ImGui::GetContentRegionAvail().x);
    ImGui::EndChild();
    if(dock){
        ImGui::BeginChild("##layout-ink",{extent.x,height},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::Separator();
        drawMixedColorDock(scale,width);
        ImGui::EndChild();
    }
    ImGui::EndGroup();
}
