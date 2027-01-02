#include "ScreenSample.h"
#include <charconv>
// Frame-coalesced paint and mask updates share one rollbackable transaction.
static constexpr const char* shapePaintKinds[]={"solid","gradient","pattern"};
static int shapePaintIndex(const Json& kind){return kind=="solid"?0:kind=="gradient"?1:2;}
static constexpr const char* shapePaintLabels[]={"纯色","渐变","图案"};
namespace patternThumbnails {
static constexpr int side=24;
static int request=0;
static ID3D11ShaderResourceView* texture=nullptr;
static std::map<std::string,int> indices;
static void clear(){
    if(texture){texture->Release();texture=nullptr;}
    indices.clear();
}
static void load(const Json& tiles){
    clear();
    if(!tiles.is_object() || tiles.empty() || tiles.size()>128)return;
    std::vector<unsigned char> pixels;
    for(auto it=tiles.begin();it!=tiles.end();++it){
        if(!it.value().is_string())continue;
        const auto& hex=it.value().get_ref<const std::string&>();
        if(hex.size()!=side*side*6)continue;
        const auto start=pixels.size();
        for(size_t i=0;i<hex.size();i+=2){
            unsigned char byte=0;
            const char* end=hex.data()+i+2;
            const auto result=std::from_chars(end-2,end,byte,16);
            if(result.ec!=std::errc{} || result.ptr!=end){pixels.resize(start);break;}
            pixels.push_back(byte);
            if(i%6==4)pixels.push_back(255);
        }
        if(pixels.size()>start)indices.emplace(it.key(),int(start/(side*side*4)));
    }
    if(indices.empty())return;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=side;desc.Height=side*UINT(indices.size());desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_IMMUTABLE;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),side*4,0};
    ID3D11Texture2D* atlas=nullptr;
    if(SUCCEEDED(device->CreateTexture2D(&desc,&data,&atlas))){
        device->CreateShaderResourceView(atlas,nullptr,&texture);atlas->Release();
    }
    if(!texture)indices.clear();
}
}
struct ShapeColorEditor {
    bool available=false,dirty=false,vector=true,livePreview=false,batchMask=false,gradientEditor=false;
    std::string nativeModel;
    int batchCount=0;Json maskValues,maskMixed;
    int channel=0,stop=0;
    std::array<GradientPanel,2> gradients;
    Json original,draft,patterns,lastPreview;
    std::array<Json,2> modes;
    std::array<Json,2> lastStops;
    std::array<bool,2> methodExplicit{},savedMethodExplicit{};
    char hexInput[8]{};
    std::string hexKey;
    ULONGLONG copiedAt=0;
    bool copyFailed=false;
    RECT kindBounds{},gradientKindBounds{},strokeRowBounds{},fillRowBounds{};
    RECT channelBounds{},bounds{},maskBounds{},copyBounds{},gradientBounds{},featherBounds{},densityBounds{},hexBounds{},strokeWidthBounds{};
    bool gradientDragging=false;
    std::array<ImGuiID,2> maskInputIDs{};
    std::array<ImGuiID,4> rgbInputIDs{};
    ImGuiID strokeWidthInputID=0;
    std::array<RECT,4> rgbBounds{};
    float gradientDragOffset=0;
    void rememberChanges(){
        if(PaintHistory::path.empty() || !available || !dirty || batchMask)return;
        for(const char* key:{"fill","stroke"}){
            const auto& value=draft.at(key);
            if(value!=original.at(key) && value.at("kind")!="pattern" && !PaintHistory::save(value,false))notice="颜色历史保存失败";
        }
    }
    void prepare(const Json& data) {
        rememberChanges();
        if(ImGui::GetCurrentContext()) {
            const auto active=ImGui::GetActiveID();
            // A fresh target must not inherit an old numeric edit buffer.
            if(active && (std::find(maskInputIDs.begin(),maskInputIDs.end(),active)!=maskInputIDs.end() ||
                          std::find(rgbInputIDs.begin(),rgbInputIDs.end(),active)!=rgbInputIDs.end() ||
                          active==strokeWidthInputID))
                ImGui::ClearActiveID();
        }
        maskPreviewStarted=false;shapeDraftOnly=false;livePreview=false;batchMask=false;batchCount=0;maskValues=maskMixed=Json::object();
        interactionError.clear();
        lastPreview=Json();maskInputIDs={};rgbInputIDs={};strokeWidthInputID=0;rgbBounds={};methodExplicit={};savedMethodExplicit={};gradients={};
        available=false;dirty=false;gradientEditor=false;nativeModel.clear();bounds=maskBounds=copyBounds=gradientBounds=featherBounds=densityBounds=hexBounds=strokeWidthBounds={};gradientDragging=false;gradientDragOffset=0;channel=stop=0;modes={};hexInput[0]=0;hexKey.clear();copiedAt=0;copyFailed=false;
        if(!data.value("available",false))return;
        if(data.value("mask_batch",false)) {
            batchCount=data.at("layer_ids").size();if(batchCount<2 || batchCount>128)return;
            maskValues=data.at("mask");maskMixed=data.at("mixed");
            original=draft=Json{{"revision",data.at("revision")},{"mask_batch",true},{"mask",Json::object()}};
            batchMask=true;vector=true;livePreview=data.value("live_preview",false);shapeDraftOnly=!livePreview;available=true;return;
        }
        if(!data.at("revision").is_string() || !data.at("fill").is_object() || !data.at("stroke").is_object())return;
        original=draft=Json{{"revision",data.at("revision")},{"fill",data.at("fill")},{"stroke",data.at("stroke")}};
        patterns=data.value("patterns",Json::array());
        for(const auto& item:patterns)if(item.is_string())requireText(item.get<std::string>());
        for(int i=0;i<2;++i){const auto& p=draft.at(i?"stroke":"fill");modes[i]=Json::object();modes[i][p.at("kind").get<std::string>()]=p;lastStops[i]=p.value("stops",Json());}
        vector=data.value("vector",true);livePreview=data.value("live_preview",false);
        nativeModel=data.value("native_model",std::string());
        gradientEditor=data.value("gradient_editor",false);
        shapeDraftOnly=!livePreview;available=true;
        if(vector && data.contains("mask") && data["mask"].is_object())original["mask"]=draft["mask"]=data["mask"];
    }
    Json& current(){return draft.at(channel?"stroke":"fill");}
    void setRgb(const Json& rgb){
        auto& p=current();
        if(p.at("kind")=="solid")p["rgb"]=rgb;
        else if(p.contains("options") && p.contains("opacity_stops")){
            auto& g=gradients[channel];
            g.embeddedPaint=&p;g.applyRgb(rgb);g.embeddedPaint=nullptr;g.dirty=false;
        }else p["stops"][stop]["rgb"]=rgb;
        colorChanged();
    }
    bool nativePaint(){const auto& p=current();return !nativeModel.empty() || p.contains("native") || p.contains("stops") && std::any_of(p["stops"].begin(),p["stops"].end(),[](const Json& s){return s.contains("native");});}
    static Json colorOf(const Json& p){return p.contains("native")?Json{{"native",p["native"]}}:Json{{"rgb",p.value("rgb",Json::array({0,0,0}))}};}
    static Json nativeWhite(const std::string& model){return Json{{"native",{{"model",model},{"values",model=="cmyk"?Json::array({0,0,0,0}):model=="lab"?Json::array({100,0,0}):Json::array({0})}}}};}
    bool ready() const {return available && holdMode && panelKind==2 && layerAware && (batchMask ? layerCount==batchCount : layerKind==6 && layerCount==1)
        && !layerLocked && !layerBackground && !inputFocused
        && (canExecute() || maskPreviewStarted && allowed && !taskBusy && !busyFeedback) && !holdFinished;}
    void colorChanged(){
        auto& p=current();
        p["enabled"]=true;
        if(channel && p.value("width",0.)<=0.)p["width"]=1.;
        changed();
    }
    void changed(){
        gradients[channel].refreshBar=true;
        if(!batchMask)for(int i=0;i<2;++i){
            auto& p=draft[i?"stroke":"fill"];
            const auto stops=p.value("stops",Json());
            if(p.value("kind","")=="gradient" && stops!=lastStops[i] && !methodExplicit[i])p["method"]="perceptual";
            if(p.value("kind","")!="gradient")methodExplicit[i]=false;
            lastStops[i]=stops;
        }
        dirty=draft!=original;
    }
    void mode(int next) {
        rememberChanges();
        gradients[channel]=GradientPanel{};
        auto& p=current();const std::string old=p.at("kind");modes[channel][old]=p;
        const bool enabled=p.value("enabled",true);const double width=p.value("width",1.);
        if(old=="gradient")savedMethodExplicit[channel]=methodExplicit[channel];
        if(modes[channel].contains(shapePaintKinds[next])){
            p=modes[channel][shapePaintKinds[next]];
            // Width and visibility belong to the channel, not the cached paint.
            p["enabled"]=enabled;
            if(channel)p["width"]=width;
            if(next==1){
                // Returning to a gradient is not a stop edit.
                lastStops[channel]=p.at("stops");
                methodExplicit[channel]=savedMethodExplicit[channel];
            }
        }
        else {
            Json color=colorOf(p.contains("stops")?p["stops"][0]:p);
            if(!nativeModel.empty() && !p.contains("rgb") && !p.contains("native") && !p.contains("stops"))color=nativeWhite(nativeModel);
            p=Json{{"kind",shapePaintKinds[next]},{"enabled",enabled}};
            if(next==0)p.update(color);
            if(next==1){Json white=color.contains("native")?nativeWhite(color["native"]["model"]):Json{{"rgb",Json::array({255,255,255})}};color["location"]=0;white["location"]=4096;p["stops"]=Json::array({color,white});p["method"]="perceptual";
                if(gradientEditor){
                    for(auto& node:p["stops"]){node["midpoint"]=50;node["source"]="userStop";}
                    p["opacity_stops"]=Json::array({Json{{"location",0},{"midpoint",50},{"opacity",100}},Json{{"location",4096},{"midpoint",50},{"opacity",100}}});
                    p["options"]={{"style","linear"},{"angle",0},{"scale",100},{"offset_x",0},{"offset_y",0},{"reverse",false},{"dither",false},{"align",true},{"smoothness",4096}};
                }
            }
            if(next==2)p["name"]=patterns.empty()?"":patterns[0].get<std::string>();
            if(channel)p["width"]=width;
        }
        stop=0;gradientDragging=false;changed();
    }
    bool valid() const {
        if(!available)return false;
        if(batchMask)return !draft.at("mask").empty();
        for(const char* name:{"fill","stroke"})if(draft.at(name).value("kind","")=="pattern" && draft.at(name).value("name","").empty())return false;
        return true;
    }
    bool hasMask() const {return vector && draft.contains("mask");}
    bool hit(POINT point) const {return PtInRect(&kindBounds,point) || PtInRect(&channelBounds,point) || PtInRect(&bounds,point) || PtInRect(&maskBounds,point);}
};
static ShapeColorEditor shapeEditor;
// Presentation only: a hidden panel retains its request, draft and rollback.
static bool shapePanelOpen=false,shapeAutoExpanded=false,shapeReturning=false,shapeHoverReady=false;
static int shapeHoverEntry=-1,shapeHoverMode=-1,shapePressedEntry=-1;
static bool shapeDirectGradient=true;
static double shapeDirectHoverSince=0;
static RECT shapeModeBounds{},shapeHoverBounds{};
static std::array<RECT,3> shapeModeRows{};
static bool shapePanelVisible(){return shapePanelOpen && shapeEditor.ready();}
static bool shapeExclusiveEditor(){return shapePanelVisible() && !shapeAutoExpanded;}
static void expandCurrentShapeFill(){
    if(!holdMode || panelKind!=2 || inputFocused || !shapeEditor.available || shapeEditor.batchMask)return;
    shapeHoverMode=shapePaintIndex(shapeEditor.current().at("kind"));
    shapeAutoExpanded=true;
    shapePanelOpen=!(shapeDirectGradient && shapeHoverMode==1);
}
static bool shapeDefaultMaskVisible(){
    return shapeEditor.ready() && shapeEditor.hasMask() && (!shapePanelOpen || shapeAutoExpanded || shapeEditor.batchMask) &&
        !inputFocused && !shapeReturning && (!gradientOffered || shapeAutoExpanded) && !gradientLaunching;
}
static bool gradientClipboardAvailable=false;
static RECT gradientPasteBounds{};
static int shapeTipCandidate=-1;
static constexpr int shapeModeTipBase=25+perceptual::wheelCount;
static constexpr int shapeEyedropTip=shapeModeTipBase+1;
static constexpr int shapeGradientEditorTip=shapeEyedropTip+1;
static constexpr int shapeGradientConfirmTip=shapeGradientEditorTip+1;
static constexpr int shapeFillEyeTip=shapeGradientConfirmTip+1;
static constexpr int shapeStrokeEyeTip=shapeFillEyeTip+1;
static constexpr int shapeTipCount=shapeStrokeEyeTip+1;
static constexpr float shapeChannelWidth=6*figmaDisplayIconWidth;
static std::array<RECT,shapeTipCount> shapeTipRows{};
static const char* shapeTipNames[shapeTipCount]={"填充 (X 切换)","描边 (X 切换)","纯色","渐变","图案","无填充／无描边","描边宽度：拖动或双击输入","复制当前Hex颜色","黑色","白色","交换填充与描边 (Shift+X)","复制形状填充与描边","粘贴到当前选中的形状图层","羽化：双击数值输入","密度：双击数值输入",
    "","","","","","","","切换渐变插值：感知／线性／经典",perceptualPickerTips[0],perceptualPickerTips[1],
    perceptualPickerTips[2],perceptualPickerTips[3],perceptualPickerTips[4],perceptualPickerTips[5],"","屏幕取色","打开渐变画布编辑","确认当前调整并打开渐变画布编辑","关闭填充","关闭描边"};
static void shapeItemTip(int index,bool allowHover=true) {
    const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();shapeTipRows[index]={LONG(a.x),LONG(a.y),LONG(b.x),LONG(b.y)};
    if(allowHover && ImGui::IsItemHovered() && !ImGui::IsItemActive())shapeTipCandidate=200+index;
}
static Json testedShapePaint;
static size_t testedShapeGrants=0;
static std::vector<Json> testedMaskEvents;
static ULONGLONG maskPreviewSentAt=0;
static void emitMaskPreview(bool commit=false,bool returnToMenu=false) {
    if(stabilityInspection)return;
    if(!shapeEditor.livePreview)return;
    maskPreviewStarted=true;
    maskPreviewSentAt=GetTickCount64();
    shapeEditor.lastPreview=shapeEditor.draft;
    Json event={{"type","action"},{"action",commit?"mask.preview.commit":"mask.preview.update"},
        {"session",menuEpoch},{"params",shapeEditor.draft}};
    if(returnToMenu)event["return_to_menu"]=true;
    if(selfTest){testedMaskEvents.push_back(event);return;}
    std::cout<<event.dump()<<std::endl;
}
static std::string testedCopiedHex;
static std::string shapeHex(const Json& rgb) {
    const char* digits="0123456789ABCDEF";std::string result="#";
    for(const auto& channel:rgb){const int value=std::clamp(int(std::lround(channel.get<double>())),0,255);result+=digits[value>>4];result+=digits[value&15];}
    return result;
}
static bool parseShapeHex(const std::string& text,Json& rgb) {
    const size_t start=text.size()==7 && text[0]=='#'?1:0;if(text.size()-start!=6)return false;
    int values[3]={};
    for(int i=0;i<6;++i){char c=text[start+i];int digit=c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;
        if(digit<0)return false;values[i/2]=(values[i/2]<<4)|digit;}
    rgb=Json::array({values[0],values[1],values[2]});return true;
}
static void copyShapeHex(const Json& rgb) {
    const std::string value=shapeHex(rgb);
    if(selfTest)testedCopiedHex=value;
    else {
        ImGui::SetClipboardText(value.c_str());const char* readback=ImGui::GetClipboardText();
        if(!readback || value!=readback){shapeEditor.copyFailed=true;shapeEditor.copiedAt=0;return;}
    }
    shapeEditor.copyFailed=false;
    shapeEditor.copiedAt=GetTickCount64();
}
static void commitShapeDraft(bool returnToMenu=false) {
    if(stabilityInspection)return;
    if(!shapeEditor.ready() || (!shapeEditor.dirty && !maskPreviewStarted) || !shapeEditor.valid()){send("hide");return;}
    shapeEditor.rememberChanges();
    // Both draft and preview confirmation return from the foreground menu to
    // its own backend. Preserve the same bounded focus grant for both paths.
    if(selfTest)++testedShapeGrants;
    else if(backendParent)AllowSetForegroundWindow(backendParent);
    if(maskPreviewStarted){
        emitMaskPreview(true);
        if(selfTest){testedActions.emplace_back("shape.paint");testedShapePaint=shapeEditor.draft;}
        return;
    }
    if(selfTest){testedActions.emplace_back("shape.paint");testedShapePaint=shapeEditor.draft;return;}
    std::cout<<Json{{"type","action"},{"action","shape.paint"},{"session",menuEpoch},{"params",shapeEditor.draft},{"return_to_menu",returnToMenu}}.dump()<<std::endl;
}
static bool shapeSegment(const char* id,const std::vector<std::string>& names,int& selected,float width,bool lockSelection=false,const std::vector<int>& icons={},int tipBase=-1,const std::vector<bool>& enabled={},const std::vector<int>& tips={},bool quickGroup=false,bool vertical=false) {
    const ImVec2 start=ImGui::GetCursorScreenPos();const float height=(icons.empty()?menuControlHeight:figmaDisplayWidgetHeight)*scale,part=vertical?width:width/names.size();
    const ImVec2 end={start.x+width,start.y+height*(vertical?names.size():1)};
    auto* draw=ImGui::GetWindowDrawList();bool changed=false;
    if(quickGroup)MenuControls::surface(draw,start,end,scale);
    ImGui::PushID(id);
    for(int i=0;i<int(names.size());++i){
        ImGui::PushID(i);ImVec2 a={start.x+(vertical?0:part*i),start.y+(vertical?height*i:0)},b={a.x+part,a.y+height};
        const bool disabled=(lockSelection && selected!=i) || (!enabled.empty() && !enabled[i]);
        ImGui::BeginDisabled(disabled);
        ImGui::SetCursorScreenPos(a);bool click=ImGui::InvisibleButton("segment",{part,height});
        const bool itemDisabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
        const auto mouse=ImGui::GetIO().MousePos;
        const float coordinate=vertical?mouse.y:mouse.x;
        const bool divider=(i && coordinate<(vertical?a.y:a.x)+scale) ||
            (i+1<int(names.size()) && coordinate>=(vertical?b.y:b.x)-scale);
        if(click && !divider && selected!=i){selected=i;changed=true;}
        const bool active=!itemDisabled && selected==i;
        const bool hover=ImGui::IsItemHovered() && !divider;
        const bool first=i==0,last=i+1==int(names.size());
        ImU32 surface=ImGui::GetColorU32(ImGuiCol_FrameBg);
        if(quickGroup)surface=MenuControls::quickSegment(draw,a,b,first,last,hover,scale,active);
        else MenuControls::segment(draw,a,b,first,last,true,scale,vertical,
            active?ImGuiCol_FrameBgActive:hover?ImGuiCol_FrameBgHovered:ImGuiCol_FrameBg);
        const auto ink=ImGui::GetColorU32(itemDisabled?ImGuiCol_TextDisabled:ImGuiCol_Text);
        const bool swatch=!itemDisabled && (icons.size()>i && (icons[i]==19 || icons[i]==20));
        if(icons.empty()){const auto size=ImGui::CalcTextSize(names[i].c_str());draw->AddText({a.x+(part-size.x)*.5f,a.y+(height-size.y)*.5f},ink,names[i].c_str());}
        else drawStyledMenuIcon(draw,icons[i],{a.x+(part-menuIconContent*scale)*.5f,a.y+(height-menuIconContent*scale)*.5f},menuIconContent*scale,swatch?IM_COL32(37,37,37,255):ink,swatch?IM_COL32_WHITE:surface);
        if(tipBase>=0 || !tips.empty())shapeItemTip(tips.empty()?tipBase+i:tips[i],!divider);
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    MenuControls::outline(draw,start,end,scale);
    ImGui::PopID();
    if(!vertical)ImGui::SetCursorScreenPos({start.x,end.y+menuPanelGap*scale});
    return changed;
}
static bool shapeIconButton(const char* id,int icon,int tip,float width,bool enabled=true,bool swatch=false,float logicalHeight=menuControlHeight) {
    ImGui::BeginDisabled(!enabled);const auto at=ImGui::GetCursorScreenPos();
    const float height=logicalHeight*scale;
    const bool clicked=ImGui::InvisibleButton(id,{width,height});shapeItemTip(tip);
    const bool itemDisabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    auto* draw=ImGui::GetWindowDrawList();const auto color=ImGui::GetColorU32(ImGui::IsItemHovered()?ImGuiCol_FrameBgHovered:ImGuiCol_FrameBg);
    draw->AddRectFilled(at,{at.x+width,at.y+height},color,ImGui::GetStyle().FrameRounding);
    draw->AddRect(at,{at.x+width,at.y+height},ImGui::GetColorU32(ImGuiCol_Border),ImGui::GetStyle().FrameRounding,0,scale);
    drawStyledMenuIcon(draw,icon,{at.x+(width-menuIconContent*scale)*.5f,at.y+(height-menuIconContent*scale)*.5f},menuIconContent*scale,
        swatch && !itemDisabled?IM_COL32(37,37,37,255):ImGui::GetColorU32(itemDisabled?ImGuiCol_TextDisabled:ImGuiCol_Text),swatch && !itemDisabled?IM_COL32_WHITE:color);
    ImGui::EndDisabled();return clicked;
}
static void drawGradientPaste(ImVec2 at,float width){
    auto* font=menuFont(MenuTextRole::Control);
    auto* draw=ImGui::GetWindowDrawList();
    const auto saved=ImGui::GetCursorScreenPos();
    const float height=menuControlHeight*scale;
    const bool idle=canExecute() && !shapeEditor.dirty && !pieAnimating && !holdFinished && !gradientLaunching;
    const ImVec2 end={at.x+width,at.y+height};
    gradientPasteBounds={LONG(at.x),LONG(at.y),LONG(end.x),LONG(end.y)};
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginDisabled(!idle);
    const bool paste=ImGui::InvisibleButton("##paste-gradient",{width,height},ImGuiButtonFlags_EnableNav);
    MenuControls::surface(draw,at,end,scale,false);
    MenuControls::segment(draw,at,end,true,true,ImGui::IsItemHovered(),scale);
    MenuControls::iconText(draw,at,height,17,"粘贴渐变",font,scale,
        tint(idle?ImGuiCol_Text:ImGuiCol_TextDisabled),tint(ImGuiCol_Button));
    MenuControls::outline(draw,at,end,scale);
    MenuControls::buttonCursor();
    ImGui::EndDisabled();
    if(paste){holdFinished=true;send("gradient.pasteLayers");}
    ImGui::SetCursorScreenPos(saved);
}
static bool shapeRgbInputs(Json& rgb,float width,const std::string& model="") {
    const auto at=ImGui::GetCursorScreenPos();auto* draw=ImGui::GetWindowDrawList();
    const int count=int(rgb.size());const bool native=!model.empty();
    const float height=menuControlHeight*scale,part=native?width:width/count,totalHeight=height*(native?count:1),rounding=ImGui::GetStyle().FrameRounding;
    draw->AddRectFilled(at,{at.x+width,at.y+totalHeight},ImGui::GetColorU32(ImGuiCol_FrameBg),rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,0.f);ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    const auto pad=ImGui::GetStyle().FramePadding;ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{menuControlPadding*scale,pad.y});
    for(auto role:{ImGuiCol_FrameBg,ImGuiCol_FrameBgHovered,ImGuiCol_FrameBgActive})ImGui::PushStyleColor(role,ImVec4(0,0,0,0));
    draw->ChannelsSplit(2);bool changed=false;const char* formats[]={"R:%d","G:%d","B:%d"};
    const char* cmyk[]={"C: %.2f %%","M: %.2f %%","Y: %.2f %%","K: %.2f %%"};const char* lab[]={"L*: %.2f","a*: %.2f","b*: %.2f"};
    for(int i=0;i<count;++i){
        ImGui::PushID(i);draw->ChannelsSetCurrent(1);const ImVec2 a={at.x+(native?0:i*part),at.y+(native?i*height:0)},b={a.x+part,a.y+height};
        ImGui::SetCursorScreenPos(a);ImGui::SetNextItemWidth(part);
        shapeEditor.rgbInputIDs[i]=ImGui::GetID("##rgb");
        if(native){double value=rgb[i].get<double>(),low=model=="lab" && i?-128.:0.,high=model=="lab" && i?127.:100.;
            if(ImGui::DragScalar("##rgb",ImGuiDataType_Double,&value,.1f,&low,&high,model=="cmyk"?cmyk[i]:model=="lab"?lab[i]:"灰度: %.2f %%",ImGuiSliderFlags_AlwaysClamp)){rgb[i]=value;changed=true;}}
        else {int value=std::clamp(int(std::lround(rgb[i].get<double>())),0,255);
            if(ImGui::DragInt("##rgb",&value,1.f,0,255,formats[i],ImGuiSliderFlags_AlwaysClamp)){rgb[i]=value;changed=true;}}
        shapeEditor.rgbBounds[i]={LONG(a.x),LONG(a.y),LONG(b.x),LONG(b.y)};
        if(ImGui::IsItemHovered() || ImGui::IsItemActive()){
            draw->ChannelsSetCurrent(0);draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_HeaderActive:ImGuiCol_HeaderHovered),rounding,
                i==0?(native?ImDrawFlags_RoundCornersTop:ImDrawFlags_RoundCornersLeft):i==count-1?(native?ImDrawFlags_RoundCornersBottom:ImDrawFlags_RoundCornersRight):ImDrawFlags_RoundCornersNone);
        }
        ImGui::PopID();
    }
    draw->ChannelsMerge();ImGui::PopStyleColor(3);ImGui::PopStyleVar(3);
    for(int i=1;i<count;++i)draw->AddLine(native?ImVec2{at.x,at.y+i*height}:ImVec2{at.x+i*part,at.y},native?ImVec2{at.x+width,at.y+i*height}:ImVec2{at.x+i*part,at.y+height},ImGui::GetColorU32(ImGuiCol_Border),scale);
    draw->AddRect(at,{at.x+width,at.y+totalHeight},ImGui::GetColorU32(ImGuiCol_Border),rounding,0,scale);
    ImGui::SetCursorScreenPos({at.x,at.y+totalHeight+menuPanelGap*scale});return changed;
}
static void shapeHexInput(Json& rgb,float width) {
    const auto at=ImGui::GetCursorScreenPos();auto* draw=ImGui::GetWindowDrawList();
    const float height=menuControlHeight*scale,copyWidth=figmaDisplayIconWidth*scale,inputWidth=width-copyWidth,rounding=ImGui::GetStyle().FrameRounding;
    const auto surface=ImGui::GetColorU32(ImGuiCol_FrameBg);
    shapeEditor.hexBounds={LONG(at.x),LONG(at.y),LONG(at.x+width),LONG(at.y+height)};
    draw->AddRectFilled(at,{at.x+width,at.y+height},surface,rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,0.f);ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    const auto pad=ImGui::GetStyle().FramePadding;ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{menuControlPadding*scale,pad.y});
    for(auto role:{ImGuiCol_FrameBg,ImGuiCol_FrameBgHovered,ImGuiCol_FrameBgActive})ImGui::PushStyleColor(role,ImVec4(0,0,0,0));
    draw->ChannelsSplit(2);draw->ChannelsSetCurrent(1);
    const float prefixWidth=ImGui::CalcTextSize("#").x;
    ImGui::SetCursorScreenPos(at);if(ImGui::InvisibleButton("##hex-prefix",{prefixWidth,height}))ImGui::SetKeyboardFocusHere();
    ImGui::SetCursorScreenPos({at.x+prefixWidth,at.y});ImGui::SetNextItemWidth(inputWidth-prefixWidth);
    if(ImGui::InputText("##hex",shapeEditor.hexInput,7,ImGuiInputTextFlags_CharsUppercase|ImGuiInputTextFlags_CharsHexadecimal)){
        Json parsed;if(parseShapeHex(shapeEditor.hexInput,parsed)){rgb=parsed;shapeEditor.colorChanged();}
    }
    if(ImGui::IsItemHovered() || ImGui::IsItemActive()){
        draw->ChannelsSetCurrent(0);draw->AddRectFilled(at,{at.x+inputWidth,at.y+height},ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_HeaderActive:ImGuiCol_HeaderHovered),rounding,ImDrawFlags_RoundCornersLeft);
    }
    draw->ChannelsMerge();ImGui::PopStyleColor(3);ImGui::PopStyleVar(3);
    draw->AddText({at.x+menuControlPadding*scale,at.y+pad.y},ImGui::GetColorU32(ImGuiCol_Text),"#");
    Json parsed;ImGui::BeginDisabled(!parseShapeHex(shapeEditor.hexInput,parsed));
    ImGui::SetCursorScreenPos({at.x+inputWidth+scale,at.y+scale});
    const bool clicked=ImGui::InvisibleButton("##copy-hex",{copyWidth-2*scale,height-2*scale});shapeItemTip(7);
    if(ImGui::IsItemHovered())draw->AddRectFilled({at.x+inputWidth,at.y},{at.x+width,at.y+height},ImGui::GetColorU32(ImGuiCol_HeaderHovered),rounding,ImDrawFlags_RoundCornersRight);
    const bool disabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)!=0;
    drawStyledMenuIcon(draw,16,{at.x+inputWidth+(copyWidth-menuIconContent*scale)*.5f,at.y+(height-menuIconContent*scale)*.5f},menuIconContent*scale,ImGui::GetColorU32(disabled?ImGuiCol_TextDisabled:ImGuiCol_Text),surface);
    const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();shapeEditor.copyBounds={LONG(a.x),LONG(a.y),LONG(b.x),LONG(b.y)};
    if(clicked)copyShapeHex(rgb);ImGui::EndDisabled();
    draw->AddLine({at.x+inputWidth,at.y},{at.x+inputWidth,at.y+height},ImGui::GetColorU32(ImGuiCol_Border),scale);
    draw->AddRect(at,{at.x+width,at.y+height},ImGui::GetColorU32(parseShapeHex(shapeEditor.hexInput,parsed)?ImGuiCol_Border:MenuControls::warningText),rounding,0,scale);
    ImGui::SetCursorScreenPos({at.x,at.y+height+menuPanelGap*scale});
}
static int gradientPosition(float x,float left,float width) {
    return width>0?std::clamp(int(std::lround((x-left)/width*4096.f)),0,4096):0;
}
static void moveGradientStop(int position) {
    auto& stops=shapeEditor.current().at("stops");const int index=shapeEditor.stop;
    const int low=index?stops[index-1].at("location").get<int>():0;
    const int high=index+1<int(stops.size())?stops[index+1].at("location").get<int>():4096;
    stops[index]["location"]=std::clamp(position,low,high);shapeEditor.changed();
}
static PerceptualPickerState perceptualPicker;
static bool drawShapePicker(Json& rgb,float width) {
    const auto identity=std::to_string(menuEpoch)+":"+std::to_string(shapeEditor.channel)+":"+std::to_string(shapeEditor.stop);
    const bool changed=drawPerceptualPicker(perceptualPicker,rgb,width,identity);
    shapeTipRows[23]=perceptualPicker.hueBounds;shapeTipRows[24]=perceptualPicker.squareBounds;
    for(int i=0;i<perceptual::wheelCount;++i){
        const auto p=perceptualPicker.points[i];const float hit=(PerceptualPickerState::markerExtent(i)+2.5f)*scale;
        shapeTipRows[25+i]={LONG(p.x-hit),LONG(p.y-hit),LONG(p.x+hit),LONG(p.y+hit)};
    }
    if(perceptualPicker.hoverPart>=0)shapeTipCandidate=223+perceptualPicker.hoverPart;
    return changed;
}
static void drawGradientBar(float width) {
    auto& stops=shapeEditor.current().at("stops");
    shapeEditor.stop=std::clamp(shapeEditor.stop,0,int(stops.size())-1);
    const auto at=ImGui::GetCursorScreenPos();const float marker=menuGradientHandleSize*scale;
    const float left=at.x+marker*.5f,barWidth=width-marker,barHeight=menuGradientBarHeight*scale;
    const ImVec2 a={left,at.y},b={left+barWidth,at.y+barHeight};
    shapeEditor.gradientBounds={LONG(at.x),LONG(at.y),LONG(at.x+width),LONG(at.y+menuGradientEditorHeight*scale)};
    ImGui::InvisibleButton("##gradient-bar",{width,menuGradientEditorHeight*scale});
    const auto mouse=ImGui::GetIO().MousePos;const bool enabled=!(GImGui->LastItemData.ItemFlags&ImGuiItemFlags_Disabled);
    auto stopX=[&](int i){return left+stops[i].at("location").get<float>()/4096.f*barWidth;};
    if(enabled && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
        int nearest=shapeEditor.stop;float distance=std::abs(mouse.x-stopX(nearest));
        for(int i=0;i<int(stops.size());++i){const float d=std::abs(mouse.x-stopX(i));if(d<distance-.01f){nearest=i;distance=d;}}
        // Coincident stops remain independently selectable without reordering.
        if(distance<marker*.5f)for(int step=1;step<int(stops.size());++step){const int i=(shapeEditor.stop+step)%stops.size();
            if(std::abs(mouse.x-stopX(i))<=distance+.01f){nearest=i;break;}}
        shapeEditor.stop=nearest;
        shapeEditor.gradientDragging=mouse.y>=b.y && distance<=marker*.6f;
        shapeEditor.gradientDragOffset=mouse.x-stopX(nearest);
    }
    if(enabled && shapeEditor.gradientDragging && ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        moveGradientStop(gradientPosition(mouse.x-shapeEditor.gradientDragOffset,left,barWidth));
    if(!enabled || !ImGui::IsMouseDown(ImGuiMouseButton_Left))shapeEditor.gradientDragging=false;
    auto* draw=ImGui::GetWindowDrawList();
    const bool native=shapeEditor.nativePaint();
    auto color=[&](int i){return native?ImGui::GetColorU32(ImGuiCol_FrameBg):PerceptualPickerState::ink(PerceptualPickerState::color(stops[i].at("rgb")));};
    auto segment=[&](float x1,float x2,ImU32 c1,ImU32 c2){
        if(x2<=x1)return;
        ImDrawFlags corners=ImDrawFlags_RoundCornersNone;
        if(x1<=a.x+.01f)corners=ImDrawFlags_RoundCornersLeft;
        if(x2>=b.x-.01f)corners=corners==ImDrawFlags_RoundCornersNone?ImDrawFlags_RoundCornersRight:ImDrawFlags_RoundCornersAll;
        const int begin=draw->VtxBuffer.Size;
        draw->AddRectFilled({x1,a.y},{x2,b.y},IM_COL32_WHITE,ImGui::GetStyle().FrameRounding,corners);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw,begin,draw->VtxBuffer.Size,{x1,a.y},{x2,a.y},c1,c2);
    };
    segment(a.x,stopX(0),color(0),color(0));
    const auto method=shapeEditor.current().value("method",std::string("classic"));
    if(native){
        for(int i=0;i+1<int(stops.size());++i)segment(stopX(i),stopX(i+1),color(i),color(i+1));
    }else{
        struct RampSample {float first,last;ImU32 start,end;};
        static Json sampledStops;
        static std::string sampledMethod;
        static float sampledWidth=0,sampledScale=0;
        static std::vector<RampSample> samples;
        if(sampledStops!=stops || sampledMethod!=method || sampledWidth!=barWidth || sampledScale!=scale){
            sampledStops=stops;sampledMethod=method;sampledWidth=barWidth;sampledScale=scale;samples.clear();
            for(int i=0;i+1<int(stops.size());++i){
                const float begin=stopX(i)-left,span=stopX(i+1)-stopX(i);
                const auto c1=PerceptualPickerState::color(stops[i].at("rgb")),c2=PerceptualPickerState::color(stops[i+1].at("rgb"));
                const int count=method=="classic"?1:std::max(1,int(std::ceil(span/(4*scale))));
                ImU32 previous=PerceptualPickerState::ink(perceptual::mix(c1,c2,0,method));
                for(int n=0;n<count;++n){
                    const double end=double(n+1)/count;
                    const auto next=PerceptualPickerState::ink(perceptual::mix(c1,c2,end,method));
                    samples.push_back({begin+span*(float(n)/count),begin+span*float(end),previous,next});
                    previous=next;
                }
            }
        }
        for(const auto& sample:samples)segment(left+sample.first,left+sample.last,sample.start,sample.end);
    }
    segment(stopX(int(stops.size())-1),b.x,color(int(stops.size())-1),color(int(stops.size())-1));
    draw->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_Border),ImGui::GetStyle().FrameRounding,0,scale);
    auto handle=[&](int i){
        const float x=stopX(i),y=b.y+menuCompactGap*scale;
        const ImVec2 points[]={{x,y},{x+marker*.5f,y+marker*.35f},{x+marker*.5f,y+marker},{x-marker*.5f,y+marker},{x-marker*.5f,y+marker*.35f}};
        draw->AddConvexPolyFilled(points,5,color(i));
        draw->AddPolyline(points,5,ImGui::GetColorU32(i==shapeEditor.stop?ImGuiCol_CheckMark:ImGuiCol_Text),ImDrawFlags_Closed,(i==shapeEditor.stop?2.f:1.f)*scale);
    };
    for(int i=0;i<int(stops.size());++i)if(i!=shapeEditor.stop)handle(i);handle(shapeEditor.stop);
    ImGui::SetCursorScreenPos({at.x,at.y+menuGradientEditorHeight*scale+menuPanelGap*scale});
}
// Screen sampling consumes its own click; it never forwards a click to PS.
static bool shapeEyedropActive=false,shapeEyedropDown=false,shapeCanvasSample=false;
static POINT shapeLastCanvasPoint{};
static HWND shapeLastCanvas=nullptr;
static ULONGLONG shapeLastCanvasAt=0;
static bool shapeSampleAfterRedraw=false;
static POINT shapePendingCanvasPoint{};
static ULONGLONG shapePendingCanvasUntil=0;
static LPARAM shapeEyedropEpoch=0;
static std::string shapeEyedropRevision;
static int shapeEyedropChannel=0,shapeEyedropStop=0;
// A drag is a local preview. The draft and the PS preview transaction
// receive just the final pixel, so cancelling cannot leak a partial change.
static HCURSOR shapeRing=nullptr;
static COLORREF shapeDragColor=CLR_INVALID;
static ULONGLONG shapeDragTick=0;
static HCURSOR shapeSampleCursor(){return shapeRing?shapeRing:gradientCanvas.sampleCursor();}
static void clearShapeDrag(){
    if(shapeRing){
        if(GetCursor()==shapeRing)SetCursor(gradientCanvas.sampleCursor());
        DestroyCursor(shapeRing);shapeRing=nullptr;
    }
    if(shapeDragColor!=CLR_INVALID)frameDirty=true;
    shapeDragColor=CLR_INVALID;shapeDragTick=0;
}
static void stopShapeEyedrop() {
    clearShapeDrag();
    const bool owned=shapeEyedropActive;
    shapeEyedropActive=shapeEyedropDown=shapeCanvasSample=shapeSampleAfterRedraw=false;
    shapeLastCanvas=nullptr;shapeLastCanvasAt=0;
    if(owned){shapeHoverReady=false;shapeExpansion.left=false;}
    if(owned){
        RemovePropW(window,screenSampleProperty);
        if(GetCapture()==window)ReleaseCapture();
    }
}
static bool shapeEyedropAllowed() {
    if(!shapeEditor.ready() || !shapePanelOpen || holdFinished || !IsWindowVisible(window))return false;
    const HWND foreground=GetForegroundWindow(),owner=GetWindow(window,GW_OWNER);
    return selfTest || foreground==window || (!shapeEyedropActive && owner && foreground==owner);
}
static bool beginShapeEyedrop() {
    if(!shapeEyedropAllowed() || shapeEditor.batchMask || shapeEditor.nativePaint() || shapeEditor.current().value("kind","")=="pattern")return false;
    if(!selfTest && GetForegroundWindow()!=window){SetForegroundWindow(window);if(GetForegroundWindow()!=window)return false;}
    clearShapeDrag();
    shapeSampleAfterRedraw=false;
    shapeEyedropEpoch=menuEpoch;shapeEyedropRevision=shapeEditor.draft.value("revision",std::string());shapeEyedropChannel=shapeEditor.channel;shapeEyedropStop=shapeEditor.stop;
    shapeEyedropActive=true;shapeEyedropDown=false;shapeHoverReady=false;shapeExpansion.left=false;
    hoverTip.reset();tipVisual.reset();renderedHit=pendingHit=-1;
    SetCursor(gradientCanvas.sampleCursor());
    if(!selfTest){
        SetCapture(window);
        if(GetCapture()!=window || !SetPropW(window,screenSampleProperty,window)){stopShapeEyedrop();return false;}
    }
    return true;
}
static bool shapeSampleTargetCurrent() {
    return shapeEyedropActive && shapeEyedropAllowed() && menuEpoch==shapeEyedropEpoch &&
        shapeEditor.channel==shapeEyedropChannel && shapeEditor.stop==shapeEyedropStop && shapeEditor.draft.value("revision",std::string())==shapeEyedropRevision;
}
static bool applyShapeSample(COLORREF pixel) {
    if(pixel==CLR_INVALID || !shapeSampleTargetCurrent()){stopShapeEyedrop();return false;}
    // Keep capture between screen samples. Releasing it on every
    // mouse-up lets Photoshop briefly replace the pipette and take the next click.
    const auto kind=shapeEditor.current().value("kind","");
    const bool continuous=shapeCanvasSample && (kind=="solid" || (kind=="gradient" && !shapeEditor.gradients[shapeEditor.channel].editingOpacity()));
    if(continuous){clearShapeDrag();shapeEyedropDown=false;}
    else stopShapeEyedrop();
    if(kind!="solid" && kind!="gradient")return false;
    shapeEditor.setRgb(Json::array({GetRValue(pixel),GetGValue(pixel),GetBValue(pixel)}));
    return true;
}
static bool shapeEnterApplyAllowed() {
    return shapeEditor.ready() && !pieAnimating && !holdFinished && !gradientLaunching &&
        !shapeEyedropDown && !shapeEditor.gradientDragging &&
        (shapeEditor.valid() || (!shapeEditor.dirty && !maskPreviewStarted));
}
static bool applyShapeByEnter() {
    if(!shapeEnterApplyAllowed())return false;
    stopShapeEyedrop();
    commitShapeDraft();
    holdFinished=true;pieReady=false;setOpacity(0.f);
    return true;
}
// Committed snapshot of ONLY the controls actually rendered on screen in the
// last completed pie frame. Reading this snapshot avoids mid-frame races where
// holdRows/labelRows are briefly populated before `if (editing)` clears them.
struct ShapeMenuSurface {
    std::vector<RECT> rects;
    bool ringVisible=false;
    ImVec2 ringCenter{};
    float ringRadius=0.f;
    void clear(){rects.clear();ringVisible=false;ringRadius=0.f;}
    void addRect(const RECT& r,LONG margin=0){
        if(IsRectEmpty(&r))return;
        rects.push_back({r.left-margin,r.top-margin,r.right+margin,r.bottom+margin});
    }
    void addHSeam(const RECT& a,const RECT& b,LONG maxGap,LONG pad){
        if(IsRectEmpty(&a) || IsRectEmpty(&b))return;
        const LONG gapLeft=std::min(a.right,b.right),gapRight=std::max(a.left,b.left);
        if(gapRight<=gapLeft || gapRight-gapLeft>maxGap)return;
        const LONG top=std::max(a.top,b.top),bottom=std::min(a.bottom,b.bottom);
        if(bottom<=top)return;
        rects.push_back({gapLeft-pad,top-pad,gapRight+pad,bottom+pad});
    }
    void addVSeam(const RECT& a,const RECT& b,LONG maxGap,LONG pad){
        if(IsRectEmpty(&a) || IsRectEmpty(&b))return;
        const LONG gapTop=std::min(a.bottom,b.bottom),gapBottom=std::max(a.top,b.top);
        if(gapBottom<=gapTop || gapBottom-gapTop>maxGap)return;
        const LONG left=std::max(a.left,b.left),right=std::min(a.right,b.right);
        if(right<=left)return;
        rects.push_back({left-pad,gapTop-pad,right+pad,gapBottom+pad});
    }
    bool hit(POINT at) const {
        for(const auto& box:rects)if(PtInRect(&box,at))return true;
        if(ringVisible && ringRadius>0.f){
            const double dx=double(at.x)-ringCenter.x,dy=double(at.y)-ringCenter.y;
            if(dx*dx+dy*dy<=double(ringRadius)*double(ringRadius))return true;
        }
        return false;
    }
};
static ShapeMenuSurface shapeMenuSurface;
static bool shapeMenuSurfaceHit(POINT at){
    if(ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId))return true;
    return shapeMenuSurface.hit(at);
}
static HWND shapeDeepestChildAt(HWND root,POINT screenAt){
    HWND current=root;
    for(int depth=0;depth<32;++depth){
        POINT pt=screenAt;
        if(!ScreenToClient(current,&pt))break;
        const HWND child=ChildWindowFromPointEx(current,pt,CWP_SKIPINVISIBLE|CWP_SKIPTRANSPARENT);
        if(!child || child==current)break;
        current=child;
    }
    return current;
}
static HWND shapeWindowUnderMenu(POINT at,HWND owner){
    const DWORD selfPid=GetCurrentProcessId();
    for(HWND top=GetWindow(window,GW_HWNDNEXT);top;top=GetWindow(top,GW_HWNDNEXT)){
        if(!IsWindowVisible(top) || IsIconic(top))continue;
        if(GetWindowLongPtrW(top,GWL_EXSTYLE)&WS_EX_TRANSPARENT)continue;
        DWORD topPid=0;
        GetWindowThreadProcessId(top,&topPid);
        if(topPid==selfPid)continue;
        if(GradientNavigation::windowClass(top,L"OWL.ShadowView"))continue;
        DWORD cloaked=0;
        if(SUCCEEDED(DwmGetWindowAttribute(top,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)continue;
        RECT bounds{};
        if(!GetWindowRect(top,&bounds) || !PtInRect(&bounds,at))continue;
        // Stop at the first real visible window underneath our transparent menu.
        if(top!=owner && GetAncestor(top,GA_ROOTOWNER)!=owner)return nullptr;
        return shapeDeepestChildAt(top,at);
    }
    return nullptr;
}
// The popup HWND includes transparent space. Only visible controls own
// input there. The OS screen DC supplies the pixel on any display.
static bool shapeScreenSamplePoint(POINT at){
    return !shapeMenuSurface.rects.empty() && !shapeMenuSurfaceHit(at);
}
// Identify a PS image only for the transient preview-redraw guard. Never
// walk the window tree for eligibility on pointer motion or idle frames.
static bool shapeImagePixel(POINT at){
    HWND hit=WindowFromPoint(at);
    const HWND owner=GetWindow(window,GW_OWNER);
    if(!owner)return false;
    if(hit==window)hit=shapeWindowUnderMenu(at,owner);
    if(!hit || GetAncestor(hit,GA_ROOTOWNER)!=owner)return false;
    const HWND canvas=GradientNavigation::windowClass(hit,L"PSViewC")?hit:GetParent(hit);
    if(!GradientNavigation::windowClass(canvas,L"PSViewC"))return false;
    RECT surface{},image{};
    if(!GetWindowRect(canvas,&surface) || !GradientNavigation::findImage(canvas,surface,image) || !PtInRect(&image,at))return false;
    shapeLastCanvas=canvas;shapeLastCanvasPoint=at;shapeLastCanvasAt=GetTickCount64();
    return true;
}
// Legacy PS briefly hides its image child while redrawing a preview. Keep
// the gesture only at the last verified pixel. Never read the exposed parent.
static bool shapeCanvasRedrawing(POINT at){
    if(!shapeCanvasSample || !maskPreviewStarted || !shapeLastCanvas ||
       at.x!=shapeLastCanvasPoint.x || at.y!=shapeLastCanvasPoint.y ||
       GetTickCount64()-shapeLastCanvasAt>750 || shapeMenuSurfaceHit(at))return false;
    HWND hit=WindowFromPoint(at);
    const HWND owner=GetWindow(window,GW_OWNER);
    if(!owner || GetForegroundWindow()!=window)return false;
    if(hit==window)hit=shapeWindowUnderMenu(at,owner);
    return hit==owner || hit==shapeLastCanvas;
}
static void previewShapePixel(POINT at){
    const auto now=GetTickCount64();
    if(!shapeEyedropDown || (shapeDragTick && now-shapeDragTick<16) ||
       (shapeCanvasSample && !shapeScreenSamplePoint(at)) ||
       (shapeCanvasRedrawing(at) && !shapeImagePixel(at)))return;
    shapeDragTick=now;
    const COLORREF pixel=readScreenSample(at);
    if(pixel==CLR_INVALID || pixel==shapeDragColor)return;
    const auto& paint=shapeEditor.current();
    if(paint.contains("stops") && size_t(shapeEditor.stop)>=paint.at("stops").size())return;
    const auto& color=paint.contains("stops")?paint.at("stops").at(shapeEditor.stop):paint;
    if(!color.contains("rgb") || color.at("rgb").size()!=3)return;
    const auto& rgb=color.at("rgb");
    const auto previous=RGB(rgb[0].get<int>(),rgb[1].get<int>(),rgb[2].get<int>());
    if(auto next=GradientCanvasPanel::makeEyedropper(pixel,previous)){
        SetCursor(next);
        if(shapeRing)DestroyCursor(shapeRing);
        shapeRing=next;
    }
    shapeDragColor=pixel;frameDirty=true;
}
static void pickShapeScreenPixel(POINT at){
    if(!applyShapeSample(readScreenSample(at)))notice="屏幕取色失败，请重试";
}
static bool shapeCanvasSampleEligible(){
    if(pieAnimating || gradientLaunching || !shapePanelVisible() || shapeEditor.batchMask ||
       shapeEditor.nativePaint() || ImGui::IsAnyItemActive() || ImGui::IsAnyMouseDown() ||
       ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) ||
       GetForegroundWindow()!=window)return false;
    const auto kind=shapeEditor.current().value("kind",std::string());
    if(kind=="solid")return shapeHoverMode<=0;
    if(kind=="gradient")return shapeHoverMode==1 && !shapeEditor.gradients[shapeEditor.channel].editingOpacity();
    return false;
}
static void updateShapeCanvasSample(){
    POINT at{};
    if(!GetCursorPos(&at))return;
    if(shapeCanvasSample){
        if(!shapeScreenSamplePoint(at)){
            if(!shapeEyedropDown)stopShapeEyedrop();
            return;
        }
        if(shapeSampleAfterRedraw){
            if(at.x!=shapePendingCanvasPoint.x || at.y!=shapePendingCanvasPoint.y ||
               GetTickCount64()>shapePendingCanvasUntil)shapeSampleAfterRedraw=false;
            else if(shapeImagePixel(at)){
                shapeSampleAfterRedraw=false;
                pickShapeScreenPixel(at);
            }
        }
        return;
    }
    if(shapeEyedropActive || !shapeCanvasSampleEligible())return;
    if(shapeScreenSamplePoint(at) && beginShapeEyedrop())shapeCanvasSample=true;
}
static bool shapeEyedropMessage(UINT msg,WPARAM wp,LPARAM lp) {
    const bool down=msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK;
    const bool button=down || msg==WM_LBUTTONUP;
    POINT at{};
    if(button){
        at={LONG(short(LOWORD(lp))),LONG(short(HIWORD(lp)))};
        if(!ClientToScreen(window,&at))return false;
    }
    // An in-window click can arrive before the first hover frame.
    if(!shapeEyedropActive && down && !selfTest && shapeCanvasSampleEligible() &&
       shapeScreenSamplePoint(at) && beginShapeEyedrop())shapeCanvasSample=true;
    if(!shapeEyedropActive)return false;
    if(!shapeSampleTargetCurrent()){
        const bool owned=shapeEyedropDown && msg==WM_LBUTTONUP;
        stopShapeEyedrop();return owned;
    }
    if(shapeCanvasSample && (button || ((msg==WM_SETCURSOR || msg==WM_MOUSEMOVE) && !shapeEyedropDown))){
        if((!button && !GetCursorPos(&at)) || !shapeScreenSamplePoint(at)){
            const bool owned=shapeEyedropDown;
            stopShapeEyedrop();
            frameDirty=true;
            return owned && msg==WM_LBUTTONUP;
        }
        if(down){
            if(!shapeImagePixel(at) && !shapeCanvasRedrawing(at))shapeLastCanvas=nullptr;
        }else if(msg==WM_LBUTTONUP && shapeEyedropDown && shapeCanvasRedrawing(at) && !shapeImagePixel(at)){
            clearShapeDrag();shapeEyedropDown=false;shapeSampleAfterRedraw=true;
            shapePendingCanvasPoint=at;shapePendingCanvasUntil=shapeLastCanvasAt+750;
            return true;
        }
    }
    if(msg==WM_SETCURSOR){SetCursor(shapeSampleCursor());return true;}
    if(msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE){stopShapeEyedrop();return false;}
    // Esc and Enter must continue to the existing menu cancel/apply paths.
    if(msg==WM_KEYDOWN && wp==VK_ESCAPE){stopShapeEyedrop();return false;}
    if(msg==WM_RBUTTONDOWN || msg==WM_RBUTTONUP){stopShapeEyedrop();return true;}
    if(down){shapeSampleAfterRedraw=false;shapeEyedropDown=true;previewShapePixel(at);return true;}
    if(msg==WM_MOUSEMOVE && shapeEyedropDown){
        at={LONG(short(LOWORD(lp))),LONG(short(HIWORD(lp)))};
        if(ClientToScreen(window,&at))previewShapePixel(at);
        return true;
    }
    if(msg==WM_LBUTTONUP){
        if(shapeEyedropDown)pickShapeScreenPixel(at);
        return true;
    }
    // Mouse motion still updates ImGui so returning to the panel is immediate.
    return msg==WM_LBUTTONDBLCLK || msg==WM_MOUSEWHEEL || msg==WM_MOUSEHWHEEL;
}
static bool shapeGradientReady(){
    return shapeEditor.gradientEditor && !gradientLaunching && shapeEditor.ready() && shapeEditor.valid() &&
        !ImGui::GetIO().WantTextInput;
}
static void openShapeGradient(){
    gradientOffered=false;
    gradientLaunching=true;
    send("gradient.open",{{"channel",shapeEditor.channel?"stroke":"fill"},
        {"draft",shapeEditor.dirty || maskPreviewStarted?shapeEditor.draft:Json()},{"preview",maskPreviewStarted}});
}
// Only follow an explicit selection. A fresh gradient snapshot still
// offers a read-only timeline until the pointer enters it.
static void activateShapeGradient(){
    const auto& paint=shapeEditor.current();
    if(shapeDirectGradient && paint.value("kind","")=="gradient" && paint.value("enabled",true) &&
       !pieAnimating && !shapeEyedropActive && shapeGradientReady()){
        shapePanelOpen=false;
        shapeExpansion={};
        openShapeGradient();
    }
}
static bool shapeReturnedToEntry(int entryUnderPointer,bool blocked) {
    if(!shapePanelOpen || shapeEditor.batchMask || shapeExpansion.epoch!=menuEpoch || shapeExpansion.entry<0)return false;
    const auto& bounds=shapeModeRows[shapeExpansion.entry];
    if(blocked || IsRectEmpty(&bounds) || !EqualRect(&shapeExpansion.bounds,&bounds)){
        shapeExpansion.bounds=bounds;
        shapeExpansion.left=false;
        return false;
    }
    if(entryUnderPointer<0){shapeExpansion.left=true;return false;}
    return std::exchange(shapeExpansion.left,false) && entryUnderPointer==shapeExpansion.entry;
}
static float shapeMaskLabelWidth(ImFont* font) {
    const auto width=[&](const char* text){return font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,text).x;};
    return std::ceil(std::max(width("羽化"),width("密度")));
}
// Photoshop Properties panel vector mask Feather slider scale (measured on PS 24.0.1).
static constexpr std::array<MenuControls::SliderKnot,6> shapeFeatherKnots{{
    {0.00f,0.f},{0.27f,5.f},{0.40f,10.f},{0.55f,50.f},{0.82f,200.f},{1.00f,1000.f}
}};
static constexpr MenuControls::SliderScale shapeFeatherScale{
    shapeFeatherKnots.data(),int(shapeFeatherKnots.size()),0.1f
};
static float shapeMaskControlHeight(float textSize) {
    return std::max(menuMaskSliderHeight*scale,textSize+menuCompactGap*scale);
}
static void swapShapeFillStroke() {
    if(!shapeEditor.ready() || !shapeEditor.vector || shapeEditor.batchMask)return;
    const double widthValue=shapeEditor.draft["stroke"].value("width",1.);
    Json fill=shapeEditor.draft["fill"],stroke=shapeEditor.draft["stroke"];stroke.erase("width");
    fill["width"]=widthValue;shapeEditor.draft["fill"]=stroke;shapeEditor.draft["stroke"]=fill;
    shapeEditor.modes={};shapeEditor.gradients={};shapeEditor.savedMethodExplicit={};
    std::swap(shapeEditor.methodExplicit[0],shapeEditor.methodExplicit[1]);
    std::swap(shapeEditor.lastStops[0],shapeEditor.lastStops[1]);
    gradientOffered=false;
    for(int i=0;i<2;++i){
        const auto& v=shapeEditor.draft[i?"stroke":"fill"];
        shapeEditor.modes[i]=Json::object();
        shapeEditor.modes[i][v.at("kind").get<std::string>()]=v;
    }
    shapeEditor.stop=0;shapeEditor.gradientDragging=false;shapeEditor.hexKey.clear();
    shapeHoverMode=shapePaintIndex(shapeEditor.current().at("kind"));
    shapeEditor.changed();
}
static void drawPaintSwatch(ImDrawList* draw,ImVec2 a,ImVec2 b,const Json& paint,bool hollow,bool enabled) {
    const float rounding=2.f*scale;
    const float border=std::max(1.f,scale);
    const std::string kind=paint.value("kind",std::string("solid"));
    auto paintColor=[&](const Json& node)->ImU32{
        if(node.contains("rgb") && node["rgb"].is_array() && node["rgb"].size()==3){
            const auto& rgb=node["rgb"];
            return IM_COL32(
                std::clamp(int(std::lround(rgb[0].get<double>())),0,255),
                std::clamp(int(std::lround(rgb[1].get<double>())),0,255),
                std::clamp(int(std::lround(rgb[2].get<double>())),0,255),
                enabled?255:115);
        }
        return ImGui::GetColorU32(enabled?ImGuiCol_ButtonHovered:ImGuiCol_FrameBg);
    };
    if(!enabled){
        draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_FrameBg),rounding);
    }else if(kind=="gradient" && paint.contains("stops") && paint["stops"].is_array() && !paint["stops"].empty()){
        const auto& stops=paint["stops"];
        const ImU32 c0=paintColor(stops.front()),c1=paintColor(stops.back());
        const int begin=draw->VtxBuffer.Size;
        draw->AddRectFilled(a,b,IM_COL32_WHITE,rounding);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw,begin,draw->VtxBuffer.Size,a,{b.x,a.y},c0,c1);
    }else if(kind=="pattern"){
        ImGui::RenderColorRectWithAlphaCheckerboard(draw,a,b,0,std::max(3.f*scale,(b.x-a.x)*.34f),{0,0});
    }else{
        draw->AddRectFilled(a,b,paintColor(paint),rounding);
    }
    if(hollow && enabled){
        const float thick=std::max(2.5f*scale,(b.x-a.x)*.26f);
        const ImVec2 innerA={a.x+thick,a.y+thick},innerB={b.x-thick,b.y-thick};
        if(innerB.x>innerA.x+1.f && innerB.y>innerA.y+1.f){
            draw->AddRectFilled(innerA,innerB,ImGui::GetColorU32(ImGuiCol_WindowBg),std::max(0.f,rounding-scale));
            draw->AddRect(innerA,innerB,ImGui::GetColorU32(ImGuiCol_Border),std::max(0.f,rounding-scale),0,border);
        }
    }
    draw->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_Border),rounding,0,border);
    if(!enabled){
        draw->AddLine({a.x+1.5f*scale,b.y-1.5f*scale},{b.x-1.5f*scale,a.y+1.5f*scale},
            ImGui::GetColorU32(MenuControls::warningText),std::max(1.25f,1.5f*scale));
    }
}
// Figma-style unified Fill / Stroke two-row header inside the shape panel.
static float shapeChannelHeaderHeight(){return 2.f*menuControlHeight*scale;}
static void drawShapeChannelHeader(float inner,bool compactOfferOnly) {
    auto* draw=ImGui::GetWindowDrawList();
    auto* font=menuFont(MenuTextRole::Control);
    auto* secondary=menuFont(MenuTextRole::Secondary);
    const ImVec2 start=ImGui::GetCursorScreenPos();
    const float rowH=menuControlHeight*scale;
    const float totalH=2.f*rowH;
    const float rounding=ImGui::GetStyle().FrameRounding;
    const float border=menuControlBorder*scale;
    const float pad=menuCompactGap*scale;
    const float iconBtnW=menuControlHeight*scale;
    const float swatchSide=std::round(std::min(14.f*scale,rowH-8.f*scale));
    const ImVec2 end={start.x+inner,start.y+totalH};
    shapeEditor.channelBounds={LONG(start.x),LONG(start.y),LONG(end.x),LONG(end.y)};

    const bool fillOn=shapeEditor.draft.at("fill").value("enabled",true);
    const bool strokeOn=shapeEditor.draft.at("stroke").value("enabled",false);
    shapeTipNames[shapeFillEyeTip]=fillOn?"关闭填充":"开启填充";
    shapeTipNames[shapeStrokeEyeTip]=strokeOn?"关闭描边":"开启描边";

    // Keyboard shortcuts matching Illustrator / Photoshop: X switches channel, Shift+X swaps.
    if(!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
       !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) &&
       !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeySuper &&
       ImGui::IsKeyPressed(ImGuiKey_X,false)){
        if(ImGui::GetIO().KeyShift){
            swapShapeFillStroke();
            shapePanelOpen=true;
        }else{
            gradientOffered=false;shapeEditor.hexKey.clear();
            shapeEditor.channel=1-shapeEditor.channel;shapeEditor.stop=0;shapeEditor.gradientDragging=false;
            shapeHoverMode=shapePaintIndex(shapeEditor.current().at("kind"));
            shapePanelOpen=true;shapeExpansion={};
            activateShapeGradient();
        }
        ImGui::SetKeyOwner(ImGuiKey_X,ImGui::GetID("shape-channel-header"),ImGuiInputFlags_LockThisFrame);
    }

    draw->AddRectFilled(start,end,ImGui::GetColorU32(ImGuiCol_FrameBg),rounding);

    auto kindSummary=[](const Json& p)->const char*{
        if(!p.value("enabled",true))return "无";
        const auto k=p.value("kind",std::string("solid"));
        return k=="gradient"?"渐变":k=="pattern"?"图案":"纯色";
    };

    const float eyeX=end.x-iconBtnW;
    const float swapX=eyeX-iconBtnW;
    const float widthBoxW=std::clamp(58.f*scale,46.f*scale,std::max(46.f*scale,inner-iconBtnW-swatchSide-56.f*scale));
    const float widthBoxX=eyeX-widthBoxW-pad;

    for(int ch=0;ch<2;++ch){
        const float rowTop=start.y+ch*rowH;
        const ImVec2 rowA={start.x,rowTop},rowB={end.x,rowTop+rowH};
        const bool selected=!compactOfferOnly && shapeEditor.channel==ch;
        const auto& paint=shapeEditor.draft.at(ch?"stroke":"fill");
        const bool enabled=paint.value("enabled",ch==0);
        const float bodyRight=ch==0?swapX:widthBoxX-pad;
        (ch?shapeEditor.strokeRowBounds:shapeEditor.fillRowBounds)={LONG(rowA.x),LONG(rowTop),LONG(bodyRight),LONG(rowTop+rowH)};

        ImGui::PushID(ch);
        ImGui::SetCursorScreenPos(rowA);
        const bool rowClick=ImGui::InvisibleButton("##channel-row",{std::max(1.f,bodyRight-rowA.x),rowH});
        const bool rowHover=ImGui::IsItemHovered();
        shapeItemTip(ch);

        if(selected || rowHover){
            draw->AddRectFilled(rowA,rowB,ImGui::GetColorU32(selected?ImGuiCol_Header:ImGuiCol_HeaderHovered),
                rounding,ch==0?ImDrawFlags_RoundCornersTop:ImDrawFlags_RoundCornersBottom);
        }
        if(selected){
            draw->AddRectFilled({rowA.x+border,rowA.y+3.f*scale},{rowA.x+border+2.5f*scale,rowB.y-3.f*scale},
                ImGui::GetColorU32(ImGuiCol_CheckMark),scale);
        }

        // Real color / gradient / pattern swatch.
        const ImVec2 swA={std::round(rowA.x+pad+3.f*scale),std::round(rowA.y+(rowH-swatchSide)*.5f)};
        drawPaintSwatch(draw,swA,{swA.x+swatchSide,swA.y+swatchSide},paint,ch==1,enabled);

        // Channel label + subtle kind summary (on Fill row, or Stroke when compact).
        const char* title=ch?"描边":"填充";
        const float labelX=swA.x+swatchSide+pad;
        const float textY=std::round(rowA.y+(rowH-font->LegacySize)*.5f);
        const ImU32 ink=ImGui::GetColorU32(enabled || selected?ImGuiCol_Text:ImGuiCol_TextDisabled);
        draw->AddText(font,font->LegacySize,{labelX,textY},ink,title);
        if(ch==0){
            const float titleW=font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,title).x;
            const char* summary=kindSummary(paint);
            const float sumX=labelX+titleW+pad;
            if(sumX+secondary->CalcTextSizeA(secondary->LegacySize,FLT_MAX,0,summary).x+pad<=bodyRight){
                draw->AddText(secondary,secondary->LegacySize,{sumX,std::round(rowA.y+(rowH-secondary->LegacySize)*.5f)},
                    ImGui::GetColorU32(ImGuiCol_TextDisabled),summary);
            }
        }

        if(rowClick){
            if(shapeEditor.channel!=ch){gradientOffered=false;shapeEditor.hexKey.clear();}
            shapeEditor.channel=ch;shapeEditor.stop=0;shapeEditor.gradientDragging=false;
            shapeHoverMode=shapePaintIndex(shapeEditor.current().at("kind"));
            const bool wasOpen=shapePanelOpen;
            shapePanelOpen=true;
            activateShapeGradient();
            if(!wasOpen)shapeExpansion={};
        }

        // Row 0 right-side Swap button.
        if(ch==0){
            const ImVec2 sA={swapX,rowTop},sB={eyeX,rowTop+rowH};
            ImGui::SetCursorScreenPos(sA);
            const bool swapped=ImGui::InvisibleButton("##swap-paint",{iconBtnW,rowH});
            shapeItemTip(10);
            if(ImGui::IsItemHovered())
                draw->AddRectFilled(sA,sB,ImGui::GetColorU32(ImGuiCol_HeaderHovered),0);
            const float ico=std::min(menuIconContent*scale,rowH-6.f*scale);
            drawStyledMenuIcon(draw,18,{sA.x+(iconBtnW-ico)*.5f,sA.y+(rowH-ico)*.5f},ico,
                ImGui::GetColorU32(ImGuiCol_Text),ImGui::GetColorU32(ImGuiCol_Button));
            draw->AddLine({sA.x,rowTop+2.f*scale},{sA.x,rowTop+rowH-2.f*scale},ImGui::GetColorU32(ImGuiCol_Border),border);
            if(swapped)swapShapeFillStroke();
        }else{
            // Row 1 inline Stroke Width input — directly scrubbable / editable without switching channels!
            double strokeWidth=shapeEditor.draft["stroke"].value("width",1.);
            const ImVec2 wA={widthBoxX,rowTop+2.f*scale},wB={widthBoxX+widthBoxW,rowTop+rowH-2.f*scale};
            shapeEditor.strokeWidthBounds={LONG(wA.x),LONG(wA.y),LONG(wB.x),LONG(wB.y)};
            ImGui::SetCursorScreenPos(wA);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{menuCompactGap*scale,std::max(0.f,((wB.y-wA.y)-font->LegacySize)*.5f)});
            const bool frac=std::abs(strokeWidth-std::round(strokeWidth*10.)/10.)>1e-4;
            ImGui::SetNextItemWidth(widthBoxW);
            shapeEditor.strokeWidthInputID=ImGui::GetID("##stroke-width");
            const double minW=0.,maxW=1000.;
            const bool edited=ImGui::DragScalar("##stroke-width",ImGuiDataType_Double,&strokeWidth,.25f,
                &minW,&maxW,frac?"%.2f px":"%.1f px",ImGuiSliderFlags_AlwaysClamp);
            shapeItemTip(6);
            ImGui::PopStyleVar();
            if(edited){
                strokeWidth=std::clamp(strokeWidth,0.,1000.);
                auto& sp=shapeEditor.draft["stroke"];
                sp["width"]=strokeWidth;
                if(strokeWidth>0.)sp["enabled"]=true;
                shapeEditor.changed();
            }
        }

        // Rightmost Eye toggle (aligned vertically between Fill and Stroke).
        const ImVec2 eA={eyeX,rowTop},eB={end.x,rowTop+rowH};
        ImGui::SetCursorScreenPos(eA);
        const bool toggled=ImGui::InvisibleButton("##eye-toggle",{iconBtnW,rowH});
        shapeItemTip(ch?shapeStrokeEyeTip:shapeFillEyeTip);
        if(ImGui::IsItemHovered()){
            draw->AddRectFilled(eA,eB,ImGui::GetColorU32(ImGuiCol_HeaderHovered),rounding,
                ch==0?ImDrawFlags_RoundCornersTopRight:ImDrawFlags_RoundCornersBottomRight);
        }
        const float ico=std::min(menuIconContent*scale,rowH-6.f*scale);
        drawStyledMenuIcon(draw,enabled?123:124,{eA.x+(iconBtnW-ico)*.5f,eA.y+(rowH-ico)*.5f},ico,
            ImGui::GetColorU32(enabled?ImGuiCol_Text:ImGuiCol_TextDisabled),ImGui::GetColorU32(ImGuiCol_Button));
        draw->AddLine({eA.x,rowTop+2.f*scale},{eA.x,rowTop+rowH-2.f*scale},ImGui::GetColorU32(ImGuiCol_Border),border);
        if(toggled){
            auto& target=shapeEditor.draft.at(ch?"stroke":"fill");
            target["enabled"]=!enabled;
            if(ch==1 && !enabled && target.value("width",0.)<=0.)target["width"]=1.;
            shapeEditor.changed();
        }
        ImGui::PopID();
    }

    draw->AddLine({start.x,start.y+rowH},{end.x,start.y+rowH},ImGui::GetColorU32(ImGuiCol_Border),border);
    draw->AddRect(start,end,ImGui::GetColorU32(ImGuiCol_Border),rounding,0,border);
    ImGui::SetCursorScreenPos({start.x,end.y+menuCompactGap*scale});
}

static void drawShapeModeSwitch(const RECT& row) {
    shapeModeBounds={};shapeModeRows={};
    if(!shapeEditor.ready() || shapeEditor.batchMask){
        shapeHoverEntry=shapePressedEntry=-1;shapeExpansion.left=false;return;
    }
    auto* font=menuFont(MenuTextRole::Control);const float textSize=font->LegacySize;
    const float inset=figmaBasicRightPadding*scale;
    const int activeKind=shapePaintIndex(shapeEditor.current().at("kind"));
    const bool singlePaint=!shapeEditor.vector;
    const bool passiveGradient=shapeAutoExpanded && shapeDirectGradient && activeKind==1 &&
        !shapePanelOpen && shapeHoverMode==1;
    if(passiveGradient && !pieAnimating && !holdFinished && !shapeEyedropActive && shapeGradientReady() &&
       !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) &&
       !shapeEditor.dirty && !maskPreviewStarted && !gradientOffered && !gradientOfferFailed){
        gradientOffered=true;
        send("gradient.offer",{{"channel",shapeEditor.channel?"stroke":"fill"}});
    }
    // In default auto-expanded mode, Fill/Stroke switching and paint types live
    // inside the unified Figma-style shape panel — never duplicate them beside the ring.
    if(shapeAutoExpanded){shapeHoverEntry=shapePressedEntry=-1;return;}
    std::array<int,3> choices{};
    int count=0;
    for(int kind=0;kind<3;++kind){
        if(singlePaint && kind!=activeKind)continue;
        choices[count++]=kind;
    }
    if(!count){shapeHoverEntry=shapePressedEntry=-1;return;}
    const auto measure=[&](const char* label){return font->CalcTextSizeA(textSize,FLT_MAX,0,label).x;};
    float labelWidth=0;
    for(int i=0;i<count;++i)labelWidth=std::max(labelWidth,measure(shapePaintLabels[choices[i]]));
    const float width=std::ceil(labelWidth+basicTextOffset()+inset);
    const float height=menuControlHeight*scale;
    float x=std::round((row.left+row.right-width)*.5f);
    const float y=std::round(pieCenter.y-height*count*.5f);
    shapeModeBounds={LONG(x),LONG(y),LONG(x+width),LONG(y+height*count)};
    const auto saved=ImGui::GetCursorScreenPos();ImGui::SetCursorScreenPos({x,y});
    ImGui::PushFont(font);
    ImGui::BeginChild("editor-mode",{width,height*count},ImGuiChildFlags_None,
        ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    auto* draw=ImGui::GetWindowDrawList();
    const auto mouse=ImGui::GetIO().MousePos;
    int entryUnderPointer=-1,hovered=-1;
    bool entryActive=false;
    for(int i=0;i<count;++i){
        const int kind=choices[i];
        const float top=y+height*i;
        const auto& r=shapeModeRows[kind]={LONG(x),LONG(top),LONG(x+width),LONG(top+height)};
        ImGui::PushID(kind);
        ImGui::SetCursorScreenPos({float(r.left),float(r.top)});
        ImGui::InvisibleButton("##paint-entry",{width,height});
        entryActive|=ImGui::IsItemActive();
        ImGui::PopID();
        if(mouse.x>=r.left && mouse.x<r.right && mouse.y>=r.top && mouse.y<r.bottom){
            entryUnderPointer=kind;
            if(mouse.y>=r.top+(i?scale:0))hovered=kind;
        }
    }
    const bool editing=(ImGui::IsAnyItemActive() && !entryActive) || ImGui::GetIO().WantTextInput || ImGui::IsMouseDown(1) ||
        ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId);
    const bool available=!pieAnimating && !holdFinished && !editing && !shapeEyedropActive && !gradientLaunching;
    const bool canSwitch=available && !ImGui::IsMouseDown(0);
    const bool current=hovered==activeKind;
    if(!available || hovered!=shapePressedEntry || ImGui::IsMouseDragging(0))shapePressedEntry=-1;
    if(available && (current || shapeEditor.vector) && ImGui::IsMouseClicked(0))shapePressedEntry=hovered;
    const bool clicked=ImGui::IsMouseReleased(0) && std::exchange(shapePressedEntry,-1)==hovered && hovered>=0;
    shapeHoverEntry=hovered;
    const bool inArea=entryUnderPointer>=0;
    const bool entered=inArea && shapeHoverReady;
    shapeHoverReady=!inArea || pieAnimating;
    if(!shapeAutoExpanded && shapePanelOpen && shapeExpansion.entry<0 && shapeHoverMode>=0)
        shapeExpansion={menuEpoch,shapeHoverMode,shapeModeRows[shapeHoverMode]};
    const bool blockedReturn=!available || ImGui::IsAnyMouseDown() || ImGui::IsMouseReleased(0) ||
        ImGui::IsMouseReleased(1) || ImGui::IsMouseReleased(2) || shapeEditor.gradientDragging;
    const bool returned=!shapeAutoExpanded && shapeReturnedToEntry(entryUnderPointer,blockedReturn);
    const bool resume=!shapePanelOpen && inArea && shapeExpansion.entry>=0 && shapeExpansion.epoch==menuEpoch;
    const bool direct=!shapeAutoExpanded && canSwitch && !shapePanelOpen && !resume && inArea && activeKind==1 && (!clicked || hovered==1) &&
        shapeDirectGradient && shapeGradientReady() && !shapeEditor.dirty && !maskPreviewStarted;
    if(!direct && !gradientLaunching)shapeDirectHoverSince=0;
    // One transition per entry. Holding over the icon cannot oscillate, and
    // an entry during dragging/input/sampling is consumed rather than deferred.
    const bool select=canSwitch && (shapeAutoExpanded ? clicked : clicked || entered && !shapePanelOpen);
    if(returned || select){
        if(select)gradientOfferFailed=false;
        if(!direct)gradientOffered=false;
        const bool opening=!shapePanelOpen && !direct;
        shapePanelOpen=!returned && !direct;shapeEditor.gradientDragging=false;
        if(returned)shapeAutoExpanded=false;
        if(returned)shapeExpansion.left=false;
        else {
            if(!resume || clicked)shapeHoverMode=clicked?hovered:activeKind;
            if(!shapePanelOpen)shapeExpansion={};
            else if(opening)shapeExpansion={menuEpoch,entryUnderPointer,shapeModeRows[entryUnderPointer]};
        }
        if(returned){shapeHoverBounds={};shapeHoverReady=false;}
        shapeEditor.copyBounds=shapeEditor.gradientBounds=shapeEditor.featherBounds=shapeEditor.densityBounds=shapeEditor.hexBounds={};
        shapeEditor.rgbBounds={};shapeTipCandidate=-1;hoverTip.reset();tipVisual.reset();renderedHit=pendingHit=-1;
        if(direct)shapeDirectHoverSince=ImGui::GetTime();
        if(clicked && !current && hovered!=2){
            shapeEditor.mode(hovered);shapeEditor.current()["enabled"]=true;shapeEditor.changed();
            if(hovered==1 && shapeDirectGradient && shapeGradientReady())openShapeGradient();
        }
    }
    if(direct && !gradientOffered && shapeDirectHoverSince && ImGui::GetTime()-shapeDirectHoverSince>=.15){
        gradientOffered=true;send("gradient.offer",{{"channel",shapeEditor.channel?"stroke":"fill"}});
    }
    const ImVec2 a={x,y},b={x+width,y+height*count};
    MenuControls::surface(draw,a,b,scale,false);
    for(int i=0;i<count;++i){
        const int kind=choices[i];
        const auto& r=shapeModeRows[kind];
        const bool selected=shapePanelOpen?kind==shapeHoverMode:kind==activeKind;
        MenuControls::segment(draw,{float(r.left),float(r.top)},{float(r.right),float(r.bottom)},i==0,i==count-1,
            selected || (canSwitch && kind==hovered),scale,true,selected?ImGuiCol_ButtonActive:ImGuiCol_ButtonHovered);
        MenuControls::iconText(draw,{float(r.left),float(r.top)},height,13+kind,shapePaintLabels[kind],font,
            scale,tint(ImGuiCol_Text),tint(ImGuiCol_Button));
    }
    MenuControls::outline(draw,a,b,scale);
    ImGui::Dummy({0,0});
    ImGui::EndChild();ImGui::PopFont();ImGui::SetCursorScreenPos(saved);
}
namespace simpleGradientPreview {
static constexpr int columns=64,rows=20;
static std::array<ImU32,columns*rows> pixels;
static Json lastPaint;
static ImVec2 lastSize;
static ID3D11Texture2D* texture=nullptr;
static ID3D11ShaderResourceView* view=nullptr;

static void release(){
    if(view){view->Release();view=nullptr;}
    if(texture){texture->Release();texture=nullptr;}
    lastPaint=nullptr;
}
static bool sample(GradientPanel& model,float width,float height){
    if(lastSize.x==width && lastSize.y==height && lastPaint==model.paint())return false;
    const auto& o=model.paint().at("options");
    const std::string type=o.at("style");
    const bool radial=type=="radial",angular=type=="angle",diamond=type=="diamond",reflected=type=="reflected";
    const double angle=o.at("angle").get<double>()*GradientCanvasPanel::Axis::pi/180;
    const double dx=std::cos(angle),dy=-std::sin(angle);
    const double cx=width*(.5+o.value("offset_x",0.)/100),cy=height*(.5+o.value("offset_y",0.)/100);
    const double radius=std::max(1.,(radial || diamond?height:width*std::abs(dx)+height*std::abs(dy))*.5*o.at("scale").get<double>()/100);
    std::array<ImU32,129> colors;
    for(int i=0;i<int(colors.size());++i)
        colors[i]=GradientPanel::rampColor(model.track(1),model.track(0),float(i)*GradientPanel::end/(colors.size()-1),model.paint().value("method",std::string("classic")));
    const bool reverse=o.at("reverse");
    for(int y=0;y<rows;++y)for(int x=0;x<columns;++x){
        const double px=(x+.5)*width/columns-cx,py=(y+.5)*height/rows-cy;
        const double along=px*dx+py*dy,across=-px*dy+py*dx;
        double t=(1+along/radius)*.5;
        if(radial)t=std::hypot(px,py)/radius;
        else if(angular)t=std::fmod(std::atan2(-across,along)/(2*GradientCanvasPanel::Axis::pi)+1,1.);
        else if(reflected)t=std::abs(along)/radius;
        else if(diamond)t=(std::abs(along)+std::abs(across))/radius;
        pixels[y*columns+x]=colors[std::lround(std::clamp(reverse?1-t:t,0.,1.)*(colors.size()-1))];
    }
    lastPaint=model.paint();lastSize={width,height};
    return true;
}
static void upload(){
    if(view){
        context->UpdateSubresource(texture,0,nullptr,pixels.data(),columns*sizeof(ImU32),0);
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=columns;desc.Height=rows;desc.ArraySize=desc.MipLevels=1;desc.SampleDesc.Count=1;
    desc.Format=IM_COL32_R_SHIFT==0?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),columns*sizeof(ImU32),0};
    if(SUCCEEDED(device->CreateTexture2D(&desc,&data,&texture)) &&
       FAILED(device->CreateShaderResourceView(texture,nullptr,&view))){texture->Release();texture=nullptr;}
}
}
static void drawSimpleGradientPreview(GradientPanel& model,float width){
    if(!model.hasRgbPicker())return;
    using namespace simpleGradientPreview;
    const auto at=ImGui::GetCursorScreenPos();
    const float height=2*menuControlHeight*scale;
    ImGui::Dummy({width,height});
    if(!ImGui::IsItemVisible())return;
    auto* draw=ImGui::GetWindowDrawList();
    ImGui::RenderColorRectWithAlphaCheckerboard(draw,at,{at.x+width,at.y+height},0,menuPanelGap*scale,{0,0});
    if(sample(model,width,height))upload();
    if(view)draw->AddImage((ImTextureID)(intptr_t)view,at,{at.x+width,at.y+height});
    else for(int y=0;y<rows;++y)for(int x=0;x<columns;++x)
        draw->AddRectFilled({at.x+width*x/columns,at.y+height*y/rows},{at.x+width*(x+1)/columns,at.y+height*(y+1)/rows},pixels[y*columns+x]);
}
static void drawSimpleGradient(float width,float cell,ShapeColorEditor& editor=shapeEditor){
    auto& g=editor.gradients[editor.channel];
    g.embeddedPaint=&editor.current();g.overlay=true;
    if(g.primaryColor<0 && !g.selection[0] && !g.selection[1])g.select(1,0,false,false);
    g.types();
    drawSimpleGradientPreview(g,width);
    g.timeline(scale);
    editor.gradientDragging=g.gesture!=GradientPanel::none;
    if(!editor.gradientDragging && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyMods &&
       !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) && ImGui::IsKeyPressed(ImGuiKey_Delete,false))g.remove();
    const int target=g.colorTarget();
    if(target>=0)editor.stop=target;
    const auto method=g.paint().at("method");
    if(MenuControls::button("参数",scale,true))ImGui::OpenPopup("##simple-gradient-options");
    ImGui::SameLine();
    ImGui::BeginDisabled(!g.canRemove());
    if(MenuControls::button("删除",scale,true))g.remove();
    ImGui::EndDisabled();ImGui::SameLine();
    ImGui::BeginDisabled(!g.hasCustomMidpoint());
    if(MenuControls::button("重置中点",scale,true))g.resetMidpoints();
    ImGui::EndDisabled();ImGui::SameLine();
    if(&editor==&shapeEditor && shapeIconButton("gradient-editor",14,editor.dirty || maskPreviewStarted?shapeGradientConfirmTip:shapeGradientEditorTip,cell,
        shapeGradientReady(),false,figmaDisplayWidgetHeight))openShapeGradient();
    if(&editor!=&shapeEditor){
        if(MenuControls::button(method=="perceptual"?"感知":method=="linear"?"线性":"经典",scale,true))
            g.paint()["method"]=method=="perceptual"?"linear":method=="linear"?"classic":"perceptual";
    }
    ImGui::SetNextWindowSize({std::min(ImGui::GetMainViewport()->WorkSize.x,GradientPanel::minWidth*scale),0},ImGuiCond_Appearing);
    if(ImGui::BeginPopup("##simple-gradient-options")){g.parameters();ImGui::EndPopup();}
    if(method!=g.paint().at("method"))editor.methodExplicit[editor.channel]=true;
    const float pickerWidth=std::min(width,std::max(100*scale,ImGui::GetContentRegionAvail().y-2*ImGui::GetFrameHeightWithSpacing()));
    if(g.editingOpacity())g.opacityPicker(pickerWidth);
    else {if(g.hasRgbPicker())g.colorPicker(pickerWidth);g.colorValues();}
    editor.stop=std::clamp(editor.stop,0,int(g.track(1).size())-1);
    if(g.dirty){g.dirty=false;g.paint()["enabled"]=true;editor.changed();}
    g.embeddedPaint=nullptr;
}
static void drawPaintPatterns(ShapeColorEditor& editor,float inner,bool needsType){
    auto& p=editor.current();
    const float gap=menuPanelGap*scale;
    std::string name=needsType?"":p.value("name","");ImGui::SetNextItemWidth(inner);
    static ImGuiTextFilter patternFilter;
    if(ImGui::BeginCombo("##pattern",name.empty()?"选择图案":name.c_str())){
        if(ImGui::IsWindowAppearing()){
            patternFilter.Clear();ImGui::SetKeyboardFocusHere();patternThumbnails::clear();
            std::cout<<Json{{"type","pattern.thumbnails"},{"epoch",menuEpoch},{"request",++patternThumbnails::request},
                {"names",editor.patterns}}.dump()<<std::endl;
        }
        MenuControls::input("##pattern-filter","搜索图案",patternFilter.InputBuf,sizeof(patternFilter.InputBuf));
        if(ImGui::IsItemEdited())patternFilter.Build();
        const float side=menuControlHeight*scale;
        int index=0;
        for(const auto& item:editor.patterns){const std::string value=item;
            if(!patternFilter.PassFilter(value.c_str()))continue;
            ImGui::PushID(index++);
            const auto at=ImGui::GetCursorScreenPos();
            if(ImGui::Selectable("##pattern-choice",value==name,0,{0,side})){
                if(needsType)editor.mode(2);
                p["name"]=value;p["enabled"]=true;editor.changed();
            }
            if(ImGui::IsItemVisible()){
                const auto thumb=patternThumbnails::indices.find(value);
                auto* draw=ImGui::GetWindowDrawList();
                draw->AddRect(at,{at.x+side,at.y+side},tint(ImGuiCol_Border),ImGui::GetStyle().FrameRounding);
                if(thumb!=patternThumbnails::indices.end()){
                    const float count=float(patternThumbnails::indices.size());
                    const float inset=.5f/patternThumbnails::side;
                    draw->AddImage((ImTextureID)(intptr_t)patternThumbnails::texture,at,{at.x+side,at.y+side},
                        {inset,(thumb->second+inset)/count},{1-inset,(thumb->second+1-inset)/count});
                }
                draw->AddText({at.x+side+gap,at.y+(side-ImGui::GetFontSize())*.5f},tint(ImGuiCol_Text),value.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if(editor.patterns.empty())ImGui::TextWrapped("没有已加载的图案预设");
}

// The picker is laid out before drawCapsBar has populated capsRows.
static bool smartButtonsVisible(){
    return capsReady && individualSmartReady && layerAware && panelKind!=3 && panelKind!=4 && layerCount && layerKind;
}
static float smartButtonWidth(){
    auto* font=menuFont(MenuTextRole::Control);
    float width=figmaWidgetHeight*scale;
    for(int i=layerCount>1?9:10;i<=10;++i)
        width=std::max(width,font->CalcTextSizeA(font->LegacySize,FLT_MAX,0,capsKeys[i]).x+2*figmaBasicLeftPadding*scale);
    return std::ceil(width);
}
static float smartPaletteEdge(){return holdRows[1].left-quickGroupGap*scale;}

// Measure the attached mask and Smart Object row before placing the picker.
// Keep the same slider width while a live edit temporarily hides Caps actions.
struct ShapeMaskLayout { float width, reserve; };
static ShapeMaskLayout shapeMaskLayout(float paintWidth) {
    auto* font=menuFont(MenuTextRole::Control);
    const float gap=quickGroupGap*scale;
    const float maskHeight=3*menuCompactGap*scale+2*shapeMaskControlHeight(font->LegacySize);
    ShapeMaskLayout layout{paintWidth,gap+maskHeight};
    if(smartButtonsVisible() && layerCount==1){
        const float smartWidth=smartButtonWidth();
        const float minimum=shapeMaskLabelWidth(font)+(3*menuCompactGap+menuMaskMinRailWidth)*scale;
        if(paintWidth-gap-smartWidth>=minimum)layout.width-=gap+smartWidth;
        else layout.reserve+=gap+figmaWidgetHeight*scale;
    }
    return layout;
}

static void drawShapeEditorPanel(const RECT& anchor,bool open,bool showMask,bool gradientAvailable,bool compactOfferOnly=false) {
    const bool gradient=gradientAvailable && panelKind==2 && layerKind==6 && layerCount>0 && layerCount<=128 &&
        !layerLocked && (!shapeEditor.ready() || shapeEditor.vector || shapeEditor.current().at("kind")=="gradient");
    if((!open && !showMask && !gradient) || IsRectEmpty(&anchor))return;
    const auto windowPos=ImGui::GetWindowPos(),windowSize=ImGui::GetWindowSize();
    const int entry=shapeEditor.ready() && !shapeEditor.batchMask?shapePaintIndex(shapeEditor.current().at("kind")):0;
    RECT panelEntry=shapeModeRows[entry];
    if(IsRectEmpty(&panelEntry)){
        panelEntry=anchor;
        if(!IsRectEmpty(&shapeModeBounds)){panelEntry.left=shapeModeBounds.left;panelEntry.right=shapeModeBounds.right;}
    }
    const float gap=menuPanelGap*scale;
    const LONG sortLeft=holdRows[2].left;
    const LONG sortRight=capsRows[6].right?capsRows[6].right:holdRows[3].right;
    float leftEdgeAnchor=IsRectEmpty(&shapeModeBounds)?pieCenter.x-menuQuickGroupOffset*scale:
        float(panelEntry.left)-gap;
    if(IsRectEmpty(&shapeModeBounds) && !IsRectEmpty(&holdRows[2]) && !shapePanelRight){
        leftEdgeAnchor=std::min(leftEdgeAnchor,float(sortLeft)-gap);
    }
    float rightStart=IsRectEmpty(&shapeModeBounds)?pieCenter.x+pieRightInset*scale:
        shapeModeBounds.right+gap;
    if(shapePanelRight && (shapeAutoExpanded || showMask || IsRectEmpty(&shapeModeBounds))){
        const float quickRight=pieCenter.x+(menuQuickGroupOffset+menuQuickGroupMaxCount*figmaDisplayIconWidth)*scale;
        rightStart=std::max(rightStart,quickRight+gap);
        if(IsRectEmpty(&shapeModeBounds) && !IsRectEmpty(&holdRows[2]))
            rightStart=std::max(rightStart,float(sortRight)+gap);
    }
    // Put the automatic column on the ring side. In explicit hover mode
    // the existing type switch owns that edge and its full-height corridor.
    const float cell=figmaDisplayIconWidth*scale;
    const float railSpace=open && shapeEditor.vector?cell+gap:0.f;
    if(shapePanelRight)rightStart+=railSpace;
    else if(shapeAutoExpanded){
        // Without a mask the Smart Object row stays beside the label palette.
        // Keep its space even while an edit temporarily hides the actions.
        if(!shapeDefaultMaskVisible() && smartButtonsVisible() && !IsRectEmpty(&holdRows[1])){
            const float edge=std::floor(smartPaletteEdge()-smartButtonWidth()-quickGroupGap*scale);
            if(edge-windowPos.x-16*scale-railSpace>=140*scale)leftEdgeAnchor=std::min(leftEdgeAnchor,edge);
        }
        leftEdgeAnchor-=railSpace;
    }
    const float paintSpace=shapePanelRight?windowPos.x+windowSize.x-rightStart-16*scale:
        leftEdgeAnchor-windowPos.x-16*scale-(shapeAutoExpanded?0.f:railSpace);
    const auto& palette=holdRows[1];
    const float maskRight=palette.left-quickGroupGap*scale;
    const float maskSpace=maskRight-windowPos.x-gap;
    const float maskLabel=showMask?shapeMaskLabelWidth(menuFont(MenuTextRole::Control)):0.f;
    const float maskMinWidth=showMask?maskLabel+(3*menuCompactGap+menuMaskMinRailWidth)*scale:0.f;
    const auto& paint=shapeEditor.bounds;
    const bool attached=showMask && !IsRectEmpty(&paint);
    // The gradient invitation and multi-selection have no picker rectangle.
    // Honour the menu's opening side even when the left gutter happens to fit.
    const bool maskBesidePalette=showMask && !attached && !shapePanelRight && !IsRectEmpty(&palette) && maskSpace>=maskMinWidth;
    const float available=attached?float(paint.right-paint.left):maskBesidePalette?maskSpace:paintSpace;
    if(gradient && (maskBesidePalette || !open && !showMask) && paintSpace>=140*scale){
        const float width=std::floor(std::min(menuPanelWidth*scale,paintSpace));
        const float x=shapePanelRight?rightStart:leftEdgeAnchor-width;
        drawGradientPaste({std::round(x),float(IsRectEmpty(&shapeModeBounds)?anchor.top:shapeModeBounds.top)},width);
    }
    if(!open && !showMask)return;
    if(available<(showMask?maskMinWidth:140*scale))return;
    const float actionHeight=gradient && !maskBesidePalette?(menuControlHeight+menuCompactGap)*scale:0;
    auto* panelFont=menuFont(MenuTextRole::Control);
    auto textWidth=[&](const char* value){return panelFont->CalcTextSizeA(panelFont->LegacySize,FLT_MAX,0,value).x;};
    const float rgbMinimum=std::max({textWidth("R:255"),textWidth("G:255"),textWidth("B:255")})+2*menuControlPadding*scale;
    float hexGlyph=0;for(char ch:std::string("0123456789ABCDEF")){char text[]={ch,0};hexGlyph=std::max(hexGlyph,textWidth(text));}
    const float hexMinimum=textWidth("#")+6*hexGlyph+(2*menuControlPadding+figmaDisplayIconWidth+2)*scale;
    const float valuesWidth=3*rgbMinimum+gap+hexMinimum;
    const float preferredWidth=showMask?maskMinWidth+(menuMaskPreferredRailWidth-menuMaskMinRailWidth)*scale:
        std::max(menuPanelWidth*scale,valuesWidth+2*(menuControlPadding+1)*scale);
    const float row=menuControlHeight*scale+gap;
    const auto kind=shapeEditor.batchMask?std::string("mask"):shapeEditor.current().value("kind",std::string("solid"));
    const float iconRow=figmaDisplayWidgetHeight*scale+gap;
    const float channelHeaderH=shapeEditor.vector?shapeChannelHeaderHeight()+menuCompactGap*scale:0.f;
    const float toolsHeight=channelHeaderH;
    const bool nativeChannels=!shapeEditor.batchMask && shapeEditor.nativePaint();
    const bool browseOther=!showMask && !compactOfferOnly && shapeHoverMode>=0 && kind!=shapePaintKinds[shapeHoverMode];
    const auto& currentColor=shapeEditor.batchMask?shapeEditor.draft:kind=="gradient"?shapeEditor.current()["stops"][std::clamp(shapeEditor.stop,0,int(shapeEditor.current()["stops"].size())-1)]:shapeEditor.current();
    const int nativeRows=currentColor.contains("native")?int(currentColor["native"]["values"].size()):1;
    const bool showHistory=!showMask && !compactOfferOnly && !shapeEditor.batchMask && !browseOther && kind!="pattern";
    const int historyCols=kind=="gradient"?5:10;
    const bool solidRgb=open && !compactOfferOnly && kind=="solid" && !nativeChannels && !browseOther;
    const bool alignRight=open && shapePanelRight && !IsRectEmpty(&shapeModeBounds);
    int historyRows=kind=="gradient"?4:2;
    if(showHistory && solidRgb){
        PaintHistory::ensureLoaded();
        const int count=int(PaintHistory::stripEntries(shapeEditor.current(),GradientPanel::rampColor).size());
        historyRows=std::min(historyRows,(count+historyCols-1)/historyCols);
    }
    const float historyTileH=kind=="gradient"?13.f:16.f;
    const float historyHeight=showHistory && historyRows?PaintHistory::inlineHeight(historyRows,historyTileH,scale)+gap:0.f;
    // Width follows horizontal space only. A low entry must not resize
    // either the panel or the hue/saturation control inside it.
    const float width=std::floor(attached?shapeMaskLayout(available).width:std::min(preferredWidth,available));
    const float colorSquare=perceptualSquareSide(width-2*menuControlPadding*scale);
    const bool wrapActions=shapeEditor.vector && kind!="pattern" && width-2*menuControlPadding*scale<4*cell+2*gap;
    const bool wrapValues=width-2*menuControlPadding*scale<valuesWidth;
    const float maxHistoryHeight=!shapeEditor.batchMask?PaintHistory::inlineHeight(4,13.f,scale)+gap:0.f;
    const float bodyHeight=compactOfferOnly?2*menuControlPadding*scale+toolsHeight:
        2*menuControlPadding*scale+toolsHeight+
        (browseOther?2*row:(kind=="pattern"?row:(nativeChannels?(nativeRows+2)*row:colorSquare+(wrapValues?2:1)*row)+
            (kind=="gradient"?menuGradientEditorHeight*scale+gap:0))+iconRow*(wrapActions?2:1))+historyHeight;
    const float railHeight=4*figmaDisplayWidgetHeight*scale;
    const float content=railSpace?std::max(bodyHeight,railHeight):bodyHeight;
    const float panelPadding=(showMask?menuCompactGap:menuControlPadding)*scale;
    const float panelGap=(showMask?menuCompactGap:menuPanelGap)*scale;
    const float controlTextSize=panelFont->LegacySize;
    const float controlHeight=showMask?shapeMaskControlHeight(controlTextSize):
        std::max(controlTextSize,menuControlHeight*scale);
    const float maskHeight=2*panelPadding+2*controlHeight+panelGap;
    float height=showMask?0:std::min(content,windowSize.y-24*scale-actionHeight);
    // Reserve vertical placement for every editable channel/type. Switching
    // stroke to fill or gradient to solid must not move the header down and
    // turn a stationary click into a hover exit/implicit confirmation.
    const bool layoutWrapActions=shapeEditor.vector && width-2*menuControlPadding*scale<4*cell+2*gap;
    const float largestContent=(!shapeEditor.batchMask && !compactOfferOnly)?
        2*menuControlPadding*scale+toolsHeight+(nativeChannels?6*row:colorSquare+(wrapValues?2:1)*row)+
        menuGradientEditorHeight*scale+gap+iconRow*(layoutWrapActions?2:1)+maxHistoryHeight:content;
    const float placementHeight=actionHeight+(showMask?maskHeight:std::min(largestContent,windowSize.y-24*scale-actionHeight));
    const float panelX=attached?paint.left:maskBesidePalette?maskRight-width:shapePanelRight?rightStart:
        std::max(windowPos.x+16*scale,leftEdgeAnchor-width);
    const bool besideActions=maskBesidePalette || (showMask && shapePanelRight && !IsRectEmpty(&palette));
    const float defaultTop=compactOfferOnly?std::round(pieCenter.y-content*.5f):
        (showMask || IsRectEmpty(&shapeModeBounds)?panelEntry.top:shapeModeBounds.top);
    const float top=attached?paint.bottom+quickGroupGap*scale:besideActions?palette.top:defaultTop;
    ImVec2 at={panelX,std::max(windowPos.y+12*scale,top)};
    if(!attached && !alignRight)at.y=std::max(windowPos.y+12*scale,std::min(at.y,windowPos.y+windowSize.y-placementHeight-12*scale));
    float bottom=windowPos.y+windowSize.y-12*scale;
    if(open && shapeDefaultMaskVisible())bottom-=std::ceil(shapeMaskLayout(width).reserve);
    if(open){
        // All paint types share one header. Keep it level with the entry
        // where a full RGB editor fits, otherwise lift it by the shortfall.
        const float rgbHeight=2*menuControlPadding*scale+toolsHeight+
            colorSquare+(wrapValues?2:1)*row+iconRow*(layoutWrapActions?2:1)+
            PaintHistory::inlineHeight(2,16.f,scale)+2*gap;
        const float reserve=compactOfferOnly?actionHeight+content:
            (alignRight && !nativeChannels?actionHeight+rgbHeight:placementHeight);
        at.y=std::max(windowPos.y+12*scale,std::min(at.y,bottom-reserve));
    }
    const bool detailed=kind=="gradient" && shapeEditor.current().contains("options") && shapeEditor.current().contains("opacity_stops");
    const bool simpleGradient=!shapeDirectGradient && detailed;
    const bool gradientRgb=open && !compactOfferOnly && kind=="gradient" && !nativeChannels && !browseOther && !simpleGradient;
    const bool fixedRgbPicker=solidRgb || gradientRgb;
    bool fixedScroll=false;
    if(fixedRgbPicker){
        // Scroll overflow in a short workspace instead of shrinking the square.
        const float sharedHeight=content+gap;
        const float room=std::max(0.f,bottom-at.y-actionHeight);
        height=std::min(room,content+gap);
        fixedScroll=sharedHeight>room+.5f;
    }
    if(open && at.y+height+actionHeight>bottom){
        height=std::max(0.f,std::min(height,bottom-at.y-actionHeight));
        if(height<row+2*menuControlPadding*scale)return;
    }

    at.x=std::round(at.x);at.y=std::round(at.y);
    if(actionHeight){
        drawGradientPaste(at,width);
        at.y+=actionHeight;
    }
    if(!showMask)shapeEditor.bounds={LONG(at.x),LONG(at.y),LONG(at.x+width),LONG(at.y+height)};
    const auto saved=ImGui::GetCursorScreenPos();ImGui::SetCursorScreenPos(at);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImGui::GetStyle().Colors[ImGuiCol_WindowBg]);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,ImGui::GetStyle().FrameRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{panelPadding,panelPadding});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{panelGap,panelGap});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{panelGap,panelGap});
    ImGui::PushFont(panelFont);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{menuControlTextInset*scale,(controlHeight-controlTextSize)*.5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,scale);
    float inner=width-2*menuControlPadding*scale;
    if(!showMask) {
    const auto noScroll=ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse;
    int clickedPaint=-1;
    if(railSpace && !gradientLaunching){
        const float center=compactOfferOnly?height*.5f:
            std::min(height*.5f+channelHeaderH*.5f,menuControlPadding*scale+channelHeaderH+colorSquare*.5f);
        const float topY=std::round(std::clamp(at.y+center-railHeight*.5f,at.y,std::max(at.y,bottom-railHeight)));
        const float railX=std::round(!shapePanelRight && shapeAutoExpanded?at.x+width+gap:at.x-railSpace);
        shapeEditor.kindBounds={LONG(railX),LONG(topY),LONG(railX+cell),LONG(topY+railHeight)};
        ImGui::SetCursorScreenPos({railX,topY});
        ImGui::BeginChild("shape-kinds",{cell,railHeight},ImGuiChildFlags_None,noScroll);
        ImGui::BeginDisabled(pieAnimating || (shapeEyedropActive && !shapeCanvasSample));
        const auto& paint=shapeEditor.current();
        int choice=paint.value("enabled",true)?shapePaintIndex(paint.at("kind"))+1:0;
        if(shapeSegment("kind",{"无","纯色","渐变","图案"},choice,cell,false,{23,13,14,15},-1,{}, {5,2,3,4},false,true))
            clickedPaint=choice;
        if(!pieAnimating)shapeEditor.gradientKindBounds=shapeTipRows[3];
        ImGui::EndDisabled();ImGui::EndChild();
        ImGui::SetCursorScreenPos(at);
    }
    const auto scrollFlags=compactOfferOnly?noScroll:fixedRgbPicker?(fixedScroll?ImGuiWindowFlags_AlwaysVerticalScrollbar:noScroll):
        (simpleGradient || height+actionHeight<content?ImGuiWindowFlags_AlwaysVerticalScrollbar:noScroll);
    ImGui::BeginChild("shape-color",{width,height},ImGuiChildFlags_Borders,scrollFlags);
    ImGui::SetWindowFontScale(1.f);
    if(selfTest && std::abs(ImGui::GetFontSize()-controlTextSize)>.01f)
        throw std::runtime_error("Shape controls must share the menu panel body font");
    ImGui::BeginDisabled(pieAnimating || (shapeEyedropActive && !shapeCanvasSample) || gradientLaunching);
    inner=ImGui::GetContentRegionAvail().x;
    if(!shapeEditor.vector)shapeEditor.channel=0;
    const auto toolsAt=ImGui::GetCursorScreenPos();
    if(shapeEditor.vector){
        drawShapeChannelHeader(inner,compactOfferOnly);
    }
    auto& p=shapeEditor.current();
    // The timeline invitation still needs a way back to solid paint.
    if(!gradientLaunching && shapeEditor.vector){
        const auto selectPaint=[&](int choice){
            gradientOffered=false;shapeDirectHoverSince=0;shapePanelOpen=true;
            if(choice){
                if(shapePaintIndex(p.at("kind"))!=choice-1)shapeEditor.mode(choice-1);
                p["enabled"]=true;
                if(shapeEditor.channel && p.value("width",0.)<=0.)p["width"]=1.;
            }else p["enabled"]=false;
            shapeHoverMode=shapePaintIndex(p.at("kind"));
            shapeEditor.changed();
            if(choice==2)activateShapeGradient();
        };
        int mode=shapePaintIndex(p.at("kind"));
        if(!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Tab,false) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt){
            mode=(mode+(ImGui::GetIO().KeyShift?2:1))%3;selectPaint(mode+1);
            ImGui::SetKeyOwner(ImGuiKey_Tab,ImGui::GetID("shape-kind"),ImGuiInputFlags_LockThisFrame);
        }
        if(clickedPaint>=0)selectPaint(clickedPaint);
    }
    if(!compactOfferOnly && kind==p.at("kind")){
    const std::string paintKind=p.at("kind");
    const bool needsType=shapeHoverMode>=0 && paintKind!=shapePaintKinds[shapeHoverMode];
    if(gradientLaunching){
        // Do not paint or handle a second, inline editor during handoff.
    }else if(needsType && shapeHoverMode<2){
        if(MenuControls::button(shapeHoverMode==0?"使用纯色":"使用渐变",scale)){
            shapeEditor.mode(shapeHoverMode);p["enabled"]=true;shapeEditor.changed();
            if(shapeHoverMode==1 && shapeDirectGradient && shapeGradientReady())openShapeGradient();
        }
    } else if(paintKind=="pattern" || needsType){
        drawPaintPatterns(shapeEditor,inner,needsType);
    } else if(!shapeDirectGradient && paintKind=="gradient" && p.contains("options") && p.contains("opacity_stops")){
        drawSimpleGradient(inner,cell);
    } else {
        if(paintKind=="gradient"){
            const auto gradientAt=ImGui::GetCursorScreenPos();
            const float tools=shapeEditor.gradientEditor?2*(cell+gap):cell+gap;
            drawGradientBar(inner-tools);
            if(shapeEditor.gradientEditor){
                const auto nextAt=ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos({gradientAt.x+inner-2*cell-gap,gradientAt.y});
                const bool confirm=shapeEditor.dirty || maskPreviewStarted;
                if(shapeIconButton("gradient-editor",14,confirm?shapeGradientConfirmTip:shapeGradientEditorTip,cell,
                    shapeGradientReady(),false,figmaDisplayWidgetHeight))openShapeGradient();
                ImGui::SetCursorScreenPos(nextAt);
            }
            const auto nextAt=ImGui::GetCursorScreenPos();ImGui::SetCursorScreenPos({gradientAt.x+inner-cell,gradientAt.y});
            if(shapeIconButton("gradient-method",31,22,cell,true,false,figmaDisplayWidgetHeight)){
                const auto method=p.value("method",std::string("classic"));p["method"]=method=="perceptual"?"linear":method=="linear"?"classic":"perceptual";shapeEditor.methodExplicit[shapeEditor.channel]=true;shapeEditor.changed();}
            ImGui::SetCursorScreenPos(nextAt);
        }
        if(shapeEditor.nativePaint()){
            Json& color=paintKind=="solid"?p:p["stops"][shapeEditor.stop];
            const auto model=color.contains("native")?color["native"]["model"].get<std::string>():std::string();
            {MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("%s",model=="cmyk"?"CMYK 原生通道":model=="lab"?"Lab 原生通道":model=="gray"?"灰度原生通道":"RGB 原始颜色");}
            if(shapeRgbInputs(color.contains("native")?color["native"]["values"]:color["rgb"],inner,model))shapeEditor.colorChanged();
            {MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextWrapped("确认后更新PS；颜色以画布为准。");}
        } else {
        Json drag;
        if(shapeDragColor!=CLR_INVALID)drag=Json::array({GetRValue(shapeDragColor),GetGValue(shapeDragColor),GetBValue(shapeDragColor)});
        Json& c=!drag.is_null()?drag:paintKind=="solid"?p["rgb"]:p["stops"][shapeEditor.stop]["rgb"];
        const float reserve=(wrapValues?2:1)*row+iconRow*(wrapActions?2:1)+historyHeight;
        const float pickerWidth=fixedRgbPicker?inner:std::min(inner,std::max(120*scale,ImGui::GetContentRegionAvail().y-reserve+(2*menuPanelGap+menuHueBarWidth+menuHarmonyLaneWidth)*scale));
        ImGui::SetNextItemWidth(pickerWidth);
        if(drawShapePicker(c,pickerWidth))shapeEditor.colorChanged();
        const std::string hexKey=std::to_string(shapeEditor.channel)+paintKind+std::to_string(shapeEditor.stop);
        const ImGuiID hexId=ImGui::GetID("##hex");
        if(shapeEditor.hexKey!=hexKey){if(ImGui::GetActiveID()==hexId)ImGui::ClearActiveID();shapeEditor.hexKey=hexKey;}
        if(ImGui::GetActiveID()!=hexId){const auto value=shapeHex(c).substr(1);std::copy(value.begin(),value.end(),shapeEditor.hexInput);shapeEditor.hexInput[6]=0;}
        const auto valuesAt=ImGui::GetCursorScreenPos();const float rgbWidth=wrapValues?inner:inner-gap-hexMinimum;
        if(shapeRgbInputs(c,rgbWidth)){shapeEditor.colorChanged();const auto hex=shapeHex(c).substr(1);std::copy(hex.begin(),hex.end(),shapeEditor.hexInput);shapeEditor.hexInput[6]=0;}
        ImGui::SetCursorScreenPos(wrapValues?ImVec2{valuesAt.x,valuesAt.y+row}:ImVec2{valuesAt.x+rgbWidth+gap,valuesAt.y});
        shapeHexInput(c,wrapValues?inner:hexMinimum);
        ImGui::SetCursorScreenPos({valuesAt.x,valuesAt.y+row*(wrapValues?2:1)});
        }
    }
    if(!needsType){
    const auto actionsAt=ImGui::GetCursorScreenPos();
    const bool quickColors=paintKind!="pattern" && !shapeEditor.nativePaint() &&
        !(paintKind=="gradient" && shapeEditor.gradients[shapeEditor.channel].editingOpacity());
    if(quickColors){
        int quickColor=-1;
        if(shapeSegment("quick-color",{"黑色","白色"},quickColor,2*cell,false,{19,20},8)){
            shapeEditor.setRgb(quickColor?Json::array({255,255,255}):Json::array({0,0,0}));}
    }
    if(quickColors)ImGui::SetCursorScreenPos({actionsAt.x+2*cell+gap,actionsAt.y});
    if(!shapeEditor.vector && quickColors){
        if(!compactOfferOnly && shapeIconButton("##screen-eyedrop",34,shapeEyedropTip,cell,true,false,figmaDisplayWidgetHeight))beginShapeEyedrop();
        ImGui::SameLine();
    }
    if(paintKind!="pattern" && MenuControls::button("收藏",scale,true)){
        if(!PaintHistory::save(p,true))notice="收藏保存失败或已满";
        else notice="已收藏到历史";
    }
    if(shapeEditor.vector && paintKind!="pattern"){
        ImGui::SetCursorScreenPos({actionsAt.x+inner-cell,actionsAt.y+(wrapActions?iconRow:0)});
        if(shapeIconButton("##screen-eyedrop",34,shapeEyedropTip,cell,quickColors,false,figmaDisplayWidgetHeight) &&
           !beginShapeEyedrop())notice="无法开始屏幕取色，请保持菜单在前台";
    }
    if(!shapeEditor.vector && solidRgb){
        const float right=actionsAt.x+inner;
        const float restoreWidth=ImGui::CalcTextSize("还原原色").x+2*menuControlPadding*scale;
        if(ImGui::GetItemRectMax().x+gap+restoreWidth<=right){
            ImGui::SetCursorScreenPos({right-restoreWidth,actionsAt.y});
            ImGui::BeginDisabled(p==shapeEditor.original.at("fill"));
            if(MenuControls::button("还原原色",scale,true)){
                p=shapeEditor.original.at("fill");shapeEditor.changed();
            }
            ImGui::EndDisabled();
        }
    }
    ImGui::SetCursorScreenPos({actionsAt.x,actionsAt.y+iconRow*(wrapActions?2:1)});
    }
    if(showHistory && historyRows){
        const ImRect panelArea{at,{at.x+width,at.y+height}};
        if(PaintHistory::drawInlineStrip(p,scale,GradientPanel::rampColor,historyCols,historyRows,historyTileH,&panelArea)){
            shapeEditor.methodExplicit[shapeEditor.channel]=true;
            shapeEditor.gradients[shapeEditor.channel]=GradientPanel{};
            shapeEditor.stop=0;shapeEditor.changed();
        }
    }
    }
    ImGui::Dummy({0,0});
    ImGui::EndDisabled();ImGui::EndChild();
    }
    if(showMask) {
        const ImVec2 maskAt=at;
        shapeEditor.maskBounds={LONG(maskAt.x),LONG(maskAt.y),LONG(maskAt.x+width),LONG(maskAt.y+maskHeight)};
        ImGui::SetCursorScreenPos(maskAt);
        ImGui::BeginChild("shape-mask",{width,maskHeight},ImGuiChildFlags_Borders,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::BeginDisabled(pieAnimating || (shapeEyedropActive && !shapeCanvasSample) || gradientLaunching);
        inner=ImGui::GetContentRegionAvail().x;
        const float labelSpace=maskLabel+panelGap;
        auto slider=[&](const char* label,const char* id,const char* key,float maximum,const char* format,ImGuiSliderFlags flags,RECT& bounds,const MenuControls::SliderScale* customScale){
            float value=shapeEditor.draft["mask"].contains(key)?shapeEditor.draft["mask"][key].get<float>():shapeEditor.maskValues[key].get<float>();
            const auto fieldAt=ImGui::GetCursorScreenPos();const auto fieldId=ImGui::GetID(id);
            const int index=std::string_view(key)=="feather"?0:1;
            shapeEditor.maskInputIDs[index]=fieldId;
            const bool enter=!pieAnimating && !shapeEyedropActive && !gradientLaunching &&
                ImGui::IsMouseHoveringRect(fieldAt,{fieldAt.x+inner,fieldAt.y+controlHeight}) &&
                (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                 ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
            if(enter){GImGui->NavActivateId=fieldId;GImGui->NavActivateFlags=ImGuiActivateFlags_PreferInput;}
            ImRect rail;
            ImGui::SetNextItemWidth(inner);
            if(MenuControls::labeledSliderRail(label,id,value,maximum,format,flags|ImGuiSliderFlags_AlwaysClamp,
                menuMaskRailHeight*scale,labelSpace,rail,0.f,customScale)){
                shapeEditor.draft["mask"][key]=value;shapeEditor.changed();}
            if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::TempInputIsActive(fieldId)){
                char labelValue[64];std::snprintf(labelValue,sizeof(labelValue),index?"密度 %.1f%%":"羽化 %.2f px",double(value));
                MenuControls::tip(labelValue,scale);
            }else shapeItemTip(13+index);
            bounds={LONG(rail.Min.x),LONG(rail.Min.y),LONG(rail.Max.x),LONG(rail.Max.y)};
        };
        slider("羽化","##mask-feather","feather",1000.f,"%.2f px",ImGuiSliderFlags_None,shapeEditor.featherBounds,&shapeFeatherScale);
        slider("密度","##mask-density","density",100.f,"%.1f%%",ImGuiSliderFlags_None,shapeEditor.densityBounds,nullptr);
        ImGui::EndDisabled();ImGui::EndChild();
    }
    shapeHoverBounds=open || attached?shapeEditor.bounds:shapeEditor.maskBounds;
    ImGui::PopStyleVar(6);ImGui::PopFont();ImGui::PopStyleColor();ImGui::SetCursorScreenPos(saved);
}
static void drawShapeEditor(const RECT& anchor) {
    shapeTipCandidate=-1;shapeTipRows={};gradientPasteBounds={};
    // Enter applies all Tab color/mask edits when not typing in a text field or popup.
    const auto& io=ImGui::GetIO();
    if(!ImGui::IsAnyItemActive() && !io.WantTextInput && !io.KeyMods &&
       !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) &&
       (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false)) &&
       shapeEnterApplyAllowed()){
        GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=0;
        applyShapeByEnter();
        return;
    }
    // If canvas sampling was active and the pointer returned onto the previous
    // frame's committed visible panel/menu controls, release capture before
    // drawing so the color panel renders interactive on this frame without flicker.
    if(shapeCanvasSample){
        POINT cursor{};
        if(!shapeEyedropDown && GetCursorPos(&cursor) && shapeMenuSurfaceHit(cursor))stopShapeEyedrop();
    }
    shapeEditor.bounds=shapeEditor.maskBounds=shapeEditor.copyBounds=shapeEditor.gradientBounds=shapeEditor.featherBounds=shapeEditor.densityBounds=shapeEditor.hexBounds=shapeEditor.strokeWidthBounds={};shapeEditor.rgbBounds={};
    shapeEditor.channelBounds={};
    shapeEditor.kindBounds=shapeEditor.gradientKindBounds=shapeEditor.strokeRowBounds=shapeEditor.fillRowBounds={};
    if(layerKind==6 && gradientInvitation=="style" && shapeDirectGradient && !pieAnimating && !holdFinished && !gradientLaunching &&
       !gradientOffered && !gradientOfferFailed && !inputFocused && !shapeEditor.channel && !shapeEditor.dirty &&
       !maskPreviewStarted && canExecute() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput){
        gradientOffered=true;
        send("gradient.offer",{{"channel","fill"}});
    }
    drawShapeModeSwitch(anchor);
    const bool open=shapePanelVisible() && !shapeEditor.batchMask;
    const bool compactOffer=!open && shapeAutoExpanded && shapeEditor.ready() && shapeEditor.vector && !shapeEditor.batchMask;
    const bool showMask=shapeDefaultMaskVisible();
    if(open || compactOffer || !showMask)drawShapeEditorPanel(anchor,open || compactOffer,false,gradientClipboardAvailable,compactOffer);
    if(showMask)drawShapeEditorPanel(anchor,false,true,!open && !compactOffer && gradientClipboardAvailable,false);
    // The envelope/bridge retain hover only; separate panel rectangles remain the only commit hits.
    // Release and confirmation send the latest draft immediately.
    if(shapeEditor.livePreview && !pieAnimating && !gradientLaunching && shapeEditor.valid() && (shapeEditor.dirty || maskPreviewStarted) &&
       shapeEditor.draft!=shapeEditor.lastPreview && (!maskPreviewStarted || !ImGui::IsMouseDown(0) ||
           GetTickCount64()-maskPreviewSentAt>=30))emitMaskPreview();
}
// Run AFTER all pie/quick/caps/footer widgets have written their current-frame
// rects so hovering buttons like 「单层智能对象」 never triggers canvas sampling.
static void syncShapeCanvasSample() {
    const bool eyedropBefore=shapeEyedropActive;
    if(shapeEyedropActive && !shapeEyedropAllowed())stopShapeEyedrop();
    updateShapeCanvasSample();
    if(shapeEyedropActive!=eyedropBefore)frameDirty=true;
    if(shapeEyedropActive)SetCursor(shapeSampleCursor());
}
