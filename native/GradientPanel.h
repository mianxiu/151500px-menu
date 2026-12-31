#pragma once

#include <functional>
#include "GradientCssClipboard.h"
#include "GradientMapDraft.h"

struct GradientPanel {
    static constexpr int end=4096;
    // Photoshop clamps interval midpoints in both lanes, independently
    // of each stop's full 0..4096 position (fill and layer effects).
    static constexpr int midpointMin=5,midpointMax=95;
    static int editMidpoint(double value){
        return int(std::lround(std::clamp(value,double(midpointMin),double(midpointMax))));
    }
    static constexpr int minWidth=560,maxWidth=900,overlayHeight=212;
    static constexpr int pickerBodyWidth=216;
    static constexpr int pickerWidth=int(pickerBodyWidth+2*menuDenseGap);
    static constexpr int pickerHeight=247;
    RECT moveGrip{};
    static constexpr float fieldWidth=76,minSpan=64;
    Json draft;
    Json clipboard;
    Json offeredPaint,openedDraft,baseDraft,overlays,overlayDrafts,overlayStack;
    bool multiEdit=false,canReorder=false;
    std::vector<int> overlayOrder;
    int overlayIndex=0;
    static constexpr int stylesWidth=164;
    Json overlayNames;
    int renameOverlay=-1;
    bool focusOverlayName=false;
    char overlayNameBuffer[193]{};
    bool creatingOverlay=false,allowClear=false;
    std::vector<Json> history;
    size_t historyIndex=0;
    bool historyDirty=false,comparing=false,fitArmed=false;
    std::uint64_t mapGeneration=0;
    std::function<void(const Json&)> mapEventSink;
    int mapEndpoint=0;
    bool mapMode() const { return mapGeneration!=0; }
    bool docked() const { return overlay || mapMode(); }
    bool acceptsState(const Json& state) const {
        return mapMode()?GradientMapDraft::generation(state)==mapGeneration:
            !state.contains("map_mode") || state["map_mode"]==false;
    }
    void selectMapEndpoint(int index) {
        mapEndpoint=index;
        selection={0,bit(index)};
        activeLane=1;primaryColor=index;hexIndex=-1;
    }
    int hexIndex=-1,hexChannel=-1;
    char hexBuffer[9]{};
    void checkpoint(){
        if(!historyDirty || embeddedPaint || !ready() || history.empty())return;
        historyDirty=false;
        if(history[historyIndex]==draft)return;
        history.resize(historyIndex+1);history.push_back(draft);
        if(history.size()>49)history.erase(history.begin());
        historyIndex=history.size()-1;
    }
    void replaceDraft(const Json& next){
        draft=next;selection={};primaryColor=anchorLane=anchorIndex=-1;picker.key.clear();
        if(mapMode())selectMapEndpoint(mapEndpoint);
        hexIndex=-1;gesture=none;released=true;paintChanged();
    }
    void undoDraft(int direction){
        if(history.empty())return;
        checkpoint();
        if((direction<0 && !historyIndex) || (direction>0 && historyIndex+1>=history.size()))return;
        historyIndex=direction<0?historyIndex-1:historyIndex+1;
        replaceDraft(history[historyIndex]);historyDirty=false;flush(true);
    }
    void resetDraft(){
        if(baseDraft.is_object() && draft!=baseDraft){checkpoint();replaceDraft(baseDraft);checkpoint();flush(true);}
    }
    bool canResetScale(){
        if(!editable() || comparing || embeddedPaint || mapMode() || !ready())return false;
        const auto& options=paint().at("options");
        return options.at("style")!="angle" && options.at("scale")!=100;
    }
    void resetScale(){
        if(!canResetScale())return;
        checkpoint();
        paint()["options"]["scale"]=100;
        paintChanged(false);
        flush(true);
        showNotice("渐变缩放已恢复到 100%");
    }
    void scaleValue(const char* label,float width=fieldWidth){
        optionValue(label,"scale",1,1000,.25f,"%.2f%%",width);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("拖动调整画布渐变范围，双击输入 1% 至 1000%，按 Enter 确认",scale);
    }
    void scaleResetButton(){
        if(paint().at("options").at("style")=="angle")return;
        ImGui::SameLine(0,menuDenseGap*scale);
        ImGui::BeginDisabled(!canResetScale());
        if(MenuControls::iconButton("##reset-scale",88,scale,true,0,false,
            canResetScale()?"将画布渐变范围恢复到 100%":"当前画布渐变范围已为 100%"))resetScale();
        ImGui::EndDisabled();
    }
    int overlayPosition() const {
        return int(std::find(overlayOrder.begin(),overlayOrder.end(),overlayIndex)-overlayOrder.begin());
    }
    bool stackReady() const {
        return (overlays.size()>1 || !overlayStack.empty()) && editable() && !pending && !dirty && !comparing && !clipboardPending &&
            (multiEdit || (phase=="editing" && draft==baseDraft));
    }
    bool dropOverlay(int source,int destination){
        const int count=int(overlayOrder.size());
        if(!canReorder || !stackReady() || source<0 || destination<0 || source>=count ||
           destination>=count || source==destination)return false;
        const int id=overlayOrder[source];
        overlayOrder.erase(overlayOrder.begin()+source);
        overlayOrder.insert(overlayOrder.begin()+destination,id);
        dirty=released=true;
        return true;
    }
    bool moveOverlay(int step){
        const int pos=overlayPosition();
        return (step==-1 || step==1) && dropOverlay(pos,pos+step);
    }
    void activateOverlay(int index){
        overlayIndex=index;
        baseDraft["fill"]=overlays[index];
        openedDraft=baseDraft;
        openedDraft["fill"]=overlayDrafts[index];
        replaceDraft(openedDraft);
        history={draft};historyIndex=0;dirty=historyDirty=released=false;
    }
    bool canSelectStyle() const {
        return !overlayStack.empty() && multiEdit && editable() && !comparing && !clipboardPending;
    }
    bool selectStyle(int id){
        if(!canSelectStyle() || id==overlayIndex || id<0 || size_t(id)>=overlayStack.size())return false;
        // A full stack update carries both the new selection and every row's
        // gradient. Keep the last drag sample even while an older ACK is due.
        const bool unsent=dirty;
        overlayDrafts.at(overlayIndex)=draft.at("fill");
        activateOverlay(id);
        dirty=released=unsent;
        return true;
    }
    bool canClearOverlays() const {
        return allowClear && !creatingOverlay && overlayStack.size()==1 && overlays.size()==1 && stackReady();
    }
    bool resizeOverlay(bool add){
        if(overlayStack.empty() || !stackReady() || (add?overlays.size()>=32:overlays.size()<=1))return false;
        const int pos=overlayPosition(),index=overlayIndex;
        overlayDrafts[index]=draft.at("fill");
        if(add){
            // Copy the complete current draft, keeping its original FX source
            // for fields the gradient editor doesn't own.
            const Json meta=overlayStack[index],base=overlays[index],fill=overlayDrafts[index];
            const int next=int(overlays.size());
            overlayStack.push_back(meta);overlays.push_back(base);overlayDrafts.push_back(fill);
            overlayOrder.insert(overlayOrder.begin()+pos+1,next);
            activateOverlay(next);
        }else{
            for(Json* list:{&overlayStack,&overlays,&overlayDrafts})list->erase(list->begin()+index);
            overlayOrder.erase(overlayOrder.begin()+pos);
            for(int& id:overlayOrder)if(id>index)--id;
            activateOverlay(overlayOrder[std::min(pos,int(overlayOrder.size())-1)]);
        }
        dirty=released=true;
        return true;
    }
    Json orderedStack() const {
        Json rows=Json::array();
        for(int id:overlayOrder){
            Json row=overlayStack.at(id);
            const auto& fill=id==overlayIndex?draft.at("fill"):overlayDrafts.at(id);
            if(fill!=overlays.at(id))row["gradient"]=fill;
            rows.push_back(std::move(row));
        }
        return rows;
    }
    bool selectNextOverlay(){
        if(!stackReady())return false;
        int pos=overlayPosition(),next;
        do {pos=(pos+1)%int(overlayOrder.size());next=overlayOrder[pos];}while(next!=overlayIndex && overlays[next].is_null());
        if(next==overlayIndex)return false;
        overlayDrafts[overlayIndex]=draft.at("fill");
        activateOverlay(next);
        return true;
    }
    // Photoshop stores each interval midpoint on its right stop, even for opacity.
    bool hasCustomMidpoint(bool selectedOnly=false) const {
        const auto& current=embeddedPaint?*embeddedPaint:draft.at(channel==0?"fill":"stroke");
        for(int lane=0;lane<2;++lane){
            const auto& nodes=track(current,lane);
            for(int i=1;i<int(nodes.size());++i)
                if((!selectedOnly || selected(lane,i)) && nodes[i].value("midpoint",50)!=50)return true;
        }
        return false;
    }
    void resetMidpoints(){
        const bool scoped=hasCustomMidpoint(true);
        bool changed=false;
        for(int lane=0;lane<2;++lane){
            auto& nodes=track(lane);
            for(int i=1;i<int(nodes.size());++i){
                if(scoped && !selected(lane,i))continue;
                if(nodes[i].value("midpoint",50)!=50){nodes[i]["midpoint"]=50;changed=true;}
            }
        }
        if(changed){
            paintChanged();
            if(!embeddedPaint){checkpoint();flush(true);showNotice("已重置中点为 50%");}
        }
    }
    bool canDistributeStops() const {
        const auto& current=embeddedPaint?*embeddedPaint:draft.at(channel==0?"fill":"stroke");
        const int lane=selection[activeLane]?activeLane:1;
        return track(current,lane).size()>=3;
    }
    void distributeStops(){
        const int lane=selection[activeLane]?activeLane:1;
        auto& nodes=track(lane);
        if(nodes.size()<3)return;
        std::vector<int> indices;
        for(int i=0;i<int(nodes.size());++i)if(selected(lane,i))indices.push_back(i);
        if(indices.size()<3){
            indices.clear();
            for(int i=0;i<int(nodes.size());++i)indices.push_back(i);
        }
        const int firstLoc=nodes[indices.front()].at("location").get<int>();
        const int lastLoc=nodes[indices.back()].at("location").get<int>();
        const int steps=int(indices.size())-1;
        bool changed=false;
        for(int k=1;k<steps;++k){
            const int next=int(std::lround(firstLoc+double(lastLoc-firstLoc)*k/steps));
            if(nodes[indices[k]]["location"]!=next){nodes[indices[k]]["location"]=next;changed=true;}
        }
        if(changed){
            paintChanged();
            if(!embeddedPaint){checkpoint();flush(true);showNotice("已等距分布节点");}
        }
    }
    void reverseStops(){
        bool changed=false;
        for(int lane=0;lane<2;++lane){
            auto& nodes=track(lane);
            const size_t n=nodes.size();
            if(n<2)continue;
            Json reversed=Json::array();
            for(size_t i=0;i<n;++i){
                Json item=nodes[n-1-i];
                item["location"]=end-item.at("location").get<int>();
                item["midpoint"]=i?100-nodes[n-i].value("midpoint",50):nodes[0].value("midpoint",50);
                reversed.push_back(std::move(item));
            }
            if(reversed!=nodes){nodes=std::move(reversed);changed=true;}
        }
        if(changed){
            selection={};primaryColor=anchorLane=anchorIndex=-1;picker.key.clear();
            paintChanged();
            if(!embeddedPaint){checkpoint();flush(true);showNotice("已反转色标");}
        }
    }
    void fadeOpacity(){
        auto& alpha=track(0);
        const bool alreadyFaded=alpha.size()==2 && alpha[0].at("location")==0 && alpha[1].at("location")==end &&
            alpha[0].at("opacity").get<double>()>=99.5 && alpha[1].at("opacity").get<double>()<=.5;
        alpha=Json::array({
            Json{{"location",0},{"midpoint",50},{"opacity",100}},
            Json{{"location",end},{"midpoint",50},{"opacity",alreadyFaded?100:0}},
        });
        selection[0]=0;
        paintChanged();
        if(!embeddedPaint){checkpoint();flush(true);showNotice(alreadyFaded?"已恢复 100% 不透明":"已应用透明淡出");}
    }
    bool canSwapChannels() const {
        return !embeddedPaint && !mapMode() && draft.is_object() &&
            draft.value("fill",Json::object()).value("kind","")=="gradient" &&
            draft.value("stroke",Json::object()).value("kind","")=="gradient";
    }
    void swapChannels(){
        if(!canSwapChannels())return;
        const double strokeW=draft["stroke"].value("width",1.);
        Json fill=draft["fill"],stroke=draft["stroke"];
        stroke.erase("width");fill["width"]=strokeW;
        draft["fill"]=std::move(stroke);draft["stroke"]=std::move(fill);
        selection={};primaryColor=anchorLane=anchorIndex=-1;gesture=none;picker.key.clear();
        paintChanged();checkpoint();flush(true);showNotice("已互换填充与描边渐变");
    }
    void compare(bool active){
        if(mapMode())return;
        if(comparing==active || (active && (!live || !editable())))return;
        comparing=active;
        std::cout<<Json{{"type","gradient.compare"},{"active",active}}.dump()<<std::endl;
    }
    void selectAll(){
        for(int lane=0;lane<2;++lane){selection[lane]=0;for(int i=0;i<int(track(lane).size());++i)selection[lane]|=bit(i);}
    }
    void nudge(int delta){
        if(!selection[0] && !selection[1])return;
        const Json before=paint();delta=shift(before,delta);if(delta){moveBy(before,delta);checkpoint();flush(true);}
    }

    bool clipboardPending=false;
    std::string legacyCssToken;
    Json* embeddedPaint=nullptr;
    std::string phase,message;
    bool live=false,pending=false,dirty=false,released=false,terminal=false,dismissRequested=false;
    bool unflushed=false,wholeFillAngle=false;
    bool overlay=false,viewWaiting=false,showParameters=false;
    int channel=0,cursor=end/2,anchorLane=-1,anchorIndex=-1,activeLane=1;
    int primaryColor=-1;
    PerceptualPickerState picker;
    float start=0,span=end;
    std::array<uint32_t,2> selection{};
    enum Gesture { none, move, box, pan, dragMidpoint } gesture=none;
    int midpointIndex=-1,midpointStart=50;
    ImVec2 press{};
    int pressLane=-1;
    bool dragged=false;
    float panStart=0,overviewOffset=0;
    int panButton=ImGuiMouseButton_Middle,panLane=-1,panStop=-1,panMidpoint=-1;
    enum OverviewDrag { viewportPan, viewportLeft, viewportRight } overviewDrag=viewportPan;
    ImGuiMouseButton overviewButton=ImGuiMouseButton_Left;
    std::array<uint32_t,2> boxBase{};
    DWORD numericTick=0;
    ULONGLONG lastSent=0,noticeUntil=0;
    std::string noticeText,handleHint;
    void showNotice(std::string text){noticeText=std::move(text);noticeUntil=GetTickCount64()+1800;}
    bool refreshBar=true;
    uint64_t paintRevision=1;
    void paintChanged(bool ramp=true){
        // The canvas handles, pasted gradients and channel swaps also edit this value.
        if(wholeFillAngle && !embeddedPaint && draft.contains("fill")){
            auto& fill=draft.at("fill");
            if(fill.value("kind","")=="gradient" && fill.contains("options") && fill.at("options").contains("angle")){
                auto& angle=fill.at("options").at("angle");
                if(angle.is_number())angle=std::lround(angle.get<double>());
            }
        }
        ++paintRevision;dirty=true;refreshBar|=ramp;historyDirty=true;
    }
    float barStart=-1,barSpan=0;
    bool barReverse=false;
    std::array<ImU32,129> barColors{};

    Json& paint(){return embeddedPaint?*embeddedPaint:draft[channel==0?"fill":"stroke"];}
    Json& track(int lane){return paint()[lane==0?"opacity_stops":"stops"];}
    static const Json& track(const Json& paint,int lane){return paint.at(lane==0?"opacity_stops":"stops");}
    bool ready() const {return draft.is_object();}
    bool editable() const {return !terminal && (phase=="editing" || phase=="preview");}
    static uint32_t bit(int index){return uint32_t(1)<<index;}
    static RECT dockBounds(RECT clip,UINT dpi,RECT work,bool styles=false){
        const LONG gap=MulDiv(int(menuPanelGap),dpi,96);
        const LONG side=MulDiv(pickerWidth,dpi,96)+gap;
        const LONG available=std::min(clip.right-clip.left-2*gap,work.right-work.left-side-2*gap);
        const LONG width=std::clamp<LONG>(available,MulDiv(minWidth,dpi,96),MulDiv(maxWidth,dpi,96))+side;
        const LONG height=MulDiv(std::max(overlayHeight,pickerHeight),dpi,96);
        const LONG left=std::clamp(clip.left+(clip.right-clip.left-(width-side))/2,work.left,std::max(work.left,work.right-width));
        const LONG top=std::clamp(clip.bottom-gap-height,work.top,std::max(work.top,work.bottom-height));
        const LONG extra=styles?std::clamp<LONG>(work.right-work.left-width-2*gap,0,MulDiv(stylesWidth,dpi,96)+gap):0;
        const LONG start=std::max(work.left,left-extra);
        return {start,top,start+width+extra,top+height};
    }
    static LONG styleListWidth(RECT timeline,UINT dpi){
        const LONG room=timeline.right-timeline.left-MulDiv(minWidth+int(menuPanelGap),dpi,96);
        return room<MulDiv(120,dpi,96)?0:std::min(room,LONG(MulDiv(stylesWidth,dpi,96)));
    }
    std::string invitation;
    Json offeredStyle;
    RECT plusBounds{},invitationBounds{},colorRailBounds{},applyBounds{};
    std::array<RECT,10> styleRowBounds{};
    ULONGLONG invitationSince=0;
    int pendingInvitation=-1;
    static constexpr ULONGLONG invitationDwellMs=80;
    void setInvitation(const Json& event){
        invitation=event.value("invitation","");
        offeredStyle=event.value("style_paint",Json());
        invitationBounds=plusBounds={};pendingInvitation=-1;
    }
    // The owner has accepted this exact row. Keep its swatch read-only
    // until open() replaces it with a verified draft and revision.
    void acceptInvitation(int route){
        if(route==1){
            offeredPaint=std::move(offeredStyle);
            if(offeredPaint.is_object() && !offeredPaint.contains("opacity_stops"))
                offeredPaint["opacity_stops"]=Json::array();
            refreshBar=true;
            ++paintRevision;
        }
        pendingInvitation=-1;
    }
    // Return 0 for fill, 1 for style, 2 for an explicit conversion click.
    int invitationHit(POINT p,bool click,ULONGLONG now){
        if(!PtInRect(&invitationBounds,p)){pendingInvitation=-1;return -1;}
        if(invitation=="convert" && PtInRect(&plusBounds,p)){
            pendingInvitation=-1;
            return click?2:-1;
        }
        if(click)return -1;
        int route=invitation=="style"?1:0;
        if(invitation=="split"){
            const auto mid=(invitationBounds.top+invitationBounds.bottom)/2;
            if(std::abs(p.y-mid)<=1){pendingInvitation=-1;return -1;}
            route=p.y>mid?1:0;
        }
        if(invitation=="split" || invitation=="convert"){
            if(route!=pendingInvitation){pendingInvitation=route;invitationSince=now;}
            if(now-invitationSince<invitationDwellMs)return -1;
        }
        return route;
    }
    static RECT dockTimeline(RECT frame,UINT dpi,bool loading=false){
        return {frame.left,frame.bottom-MulDiv(loading?105:overlayHeight,dpi,96),
            frame.right-MulDiv(pickerWidth+int(menuPanelGap),dpi,96),frame.bottom};
    }
    static RECT dockPicker(RECT frame,UINT dpi){
        return {frame.right-MulDiv(pickerWidth,dpi,96),frame.bottom-MulDiv(pickerHeight,dpi,96),frame.right,frame.bottom};
    }
    bool editingOpacity() const{return activeLane==0 && selection[0];}
    bool canSampleColor(){return hasRgbPicker() && !editingOpacity();}
    bool hasRgbPicker(){return track(1).front().contains("rgb");}
    bool selected(int lane,int index) const {return (selection[lane]&bit(index))!=0;}
    int colorTarget(){
        auto& stops=track(1);
        if(primaryColor>=0 && primaryColor<int(stops.size()) && selected(1,primaryColor))return primaryColor;
        for(int i=0;i<int(stops.size());++i)if(selected(1,i))return i;
        if(!overlay)return -1;
        const auto distance=[&](const Json& stop){return std::abs(stop.at("location").get<int>()-cursor);};
        return int(std::min_element(stops.begin(),stops.end(),[&](const Json& a,const Json& b){return distance(a)<distance(b);})-stops.begin());
    }
    void applyRgb(const Json& rgb){
        if(mapMode()){
            if(GradientMapDraft::setEndpointColor(draft,mapEndpoint,rgb))paintChanged();
            return;
        }
        const int index=colorTarget();
        if(index<0)return;
        auto& stops=track(1);
        for(int i=0;i<int(stops.size());++i)if(selection[1]?selected(1,i):i==index){
            stops[i]["rgb"]=rgb;stops[i]["source"]="userStop";
        }
        paintChanged();
    }
    void open(const Json& state){
        draft=state.at("draft");live=state.value("live",false);
        wholeFillAngle=state.value("whole_fill_angle",false);
        overlays=state.value("overlays",Json::array());overlayIndex=state.value("overlay_index",0);
        multiEdit=state.value("multi_edit",false);
        canReorder=multiEdit && state.value("can_reorder",false);
        renameOverlay=-1;focusOverlayName=false;
        overlayNames=state.value("overlay_names",Json::array());
        creatingOverlay=state.value("overlay_creating",false);
        allowClear=state.value("overlay_clear",false);
        overlayStack=state.value("overlay_stack",Json::array());
        if(!overlayStack.empty()){
            const Json sources=overlays;
            overlays=Json::array();overlayDrafts=Json::array();
            for(auto& row:overlayStack){
                const auto& base=sources.at(row.at("source").get<size_t>());
                overlays.push_back(base);
                overlayDrafts.push_back(row.value("gradient",base));
                row.erase("gradient");
            }
            multiEdit=canReorder=true;
        }else overlayDrafts=overlays;
        overlayOrder.clear();
        for(int i=0;i<int(overlays.size());++i)overlayOrder.push_back(i);
        if(canReorder && state.contains("overlay_order") && !state.at("overlay_order").empty()){
            const auto order=state.at("overlay_order").get<std::vector<int>>();
            if(!std::is_permutation(order.begin(),order.end(),overlayOrder.begin(),overlayOrder.end()))
                throw std::runtime_error("Invalid overlay order");
            overlayOrder=order;
        }
        for(const auto& edit:state.value("overlay_edits",Json::array()))
            overlayDrafts.at(edit.at("index").get<size_t>())=edit.at("gradient");
        legacyCssToken.clear();
        offeredPaint=nullptr;refreshBar=true;++paintRevision;
        clipboard=state.value("clipboard",Json());
        channel=state.value("channel",std::string())=="stroke" || draft.at("fill").at("kind")!="gradient"?1:0;
        openedDraft=draft;baseDraft=state.value("base",draft);history={draft};historyIndex=0;historyDirty=comparing=fitArmed=false;
        mapGeneration=GradientMapDraft::generation(state);
        if(mapMode()){
            live=false;channel=0;clipboard=nullptr;selectMapEndpoint(0);
        }
        receive(state);
    }
    void pasteGradient(){
        auto target=paint();
        for(const auto* key:{"stops","opacity_stops","method"}) {
            if(clipboard.contains(key))target[key]=clipboard.at(key);
            else target.erase(key);
        }
        for(auto& [key,value]:target["options"].items())
            if(clipboard.at("options").contains(key))value=clipboard.at("options").at(key);
        if(target==paint())return;
        paint()=std::move(target);
        selection={};anchorLane=anchorIndex=primaryColor=-1;gesture=none;
        released=true;paintChanged();
    }
    void cssClipboard(bool copy) {
        Json event{{"type",copy?"gradient.css.copy":"gradient.css.paste"},
                   {"channel",channel?"stroke":"fill"},{"generation",paintRevision},{"draft",draft}};
        if(!copy){
            const char* clipboardText=ImGui::GetClipboardText();
            if(!clipboardText || !*clipboardText){message="剪贴板没有 CSS 渐变";return;}
            const std::string_view text(clipboardText);
            if(text.size()>8192){message="CSS 渐变文本过长";return;}
            event["text"]=text;
        }
        clipboardPending=true;
        std::cout<<event.dump(-1,' ',false,Json::error_handler_t::replace)<<std::endl;
    }
    void receiveCssClipboard(const Json& event, bool owned, HWND clipboardOwner) {
        if(mapMode())return;
        clipboardPending=false;
        if(!owned || !editable() || event.value("generation",uint64_t{})!=paintRevision ||
           event.value("channel",std::string())!=(channel?"stroke":"fill"))return;
        message=event.value("message","");
        if(event.contains("text")){
            const auto& text=event.at("text");
            if(!text.is_string() || !GradientCssClipboard::write(clipboardOwner,text.get_ref<const std::string&>()))
                message="剪贴板写入失败，未复制 CSS 渐变";
        }else if(event.contains("paint") && event.at("paint")!=paint()){
            const auto token=event.value("legacy_css_token",std::string{});
            if(!token.empty())legacyCssToken=token;
            paint()=event.at("paint");
            selection={};primaryColor=anchorLane=anchorIndex=-1;gesture=none;picker.key.clear();
            released=true;paintChanged();
            if(!token.empty())flush(true);
        }
    }
    void applyFittedColors(const std::vector<perceptual::Color>& samples){
        const auto fitted=perceptual::fitRamp(samples,paint().value("method",std::string("classic")));
        if(fitted.size()<2)return;
        Json stops=Json::array();
        for(const auto index:fitted)stops.push_back({{"location",std::lround(double(index)*end/(samples.size()-1))},
            {"midpoint",50},{"rgb",samples[index]},{"source","userStop"}});
        if(stops==track(1))return;
        track(1)=std::move(stops);
        selection={};primaryColor=anchorLane=anchorIndex=-1;gesture=none;picker.key.clear();
        released=true;paintChanged();checkpoint();flush(true);
    }
    float clipboardButtons(float scale,float applyLeft,float y,const ImRect& timelineBounds,HWND window){
        const float side=menuShortcutHeight*scale,gap=menuDenseGap*scale;
        const float moreLeft=applyLeft-menuPanelGap*scale-side;
        const float pasteLeft=moreLeft-gap-side;
        const float copyLeft=pasteLeft-gap-side;
        const float pinLeft=copyLeft-gap-side;
        const bool hasOptions=paint().contains("options");
        const bool cssEditable=editable() && !clipboardPending && !pending && hasOptions &&
            !paint().at("stops").empty() && paint().at("stops").front().contains("rgb");
        ImGui::SetCursorScreenPos({pinLeft,y});
        if(MenuControls::iconButton("##gradient-pin",119,scale,true,0,false,"收藏当前渐变 · 右键仅收藏类型与过渡")){
            if(!PaintHistory::save(paint(),true))showNotice("收藏保存失败或已满");
            else showNotice("已收藏到渐变历史");
        }
        if(ImGui::BeginPopupContextItem("##gradient-save-options")){
            MenuControls::PanelStyle popup(scale,true);
            if(MenuControls::button("收藏类型与过渡",scale,true)){
                showNotice(PaintHistory::save(PaintHistory::transition(paint()),true)?"已收藏类型与过渡":"收藏保存失败或已满");
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos({copyLeft,y});
        ImGui::BeginDisabled(clipboardPending || pending || !hasOptions);
        if(MenuControls::iconButton("##gradient-copy",16,scale,true,0,false,
            cssEditable?"复制整个渐变 · 右键可复制/粘贴 CSS":"复制整个渐变")){
            clipboardPending=true;
            std::cout<<Json{{"type","gradient.copy"},{"channel",channel?"stroke":"fill"},{"draft",draft}}.dump()<<std::endl;
        }
        ImGui::EndDisabled();
        if(cssEditable && ImGui::BeginPopupContextItem("##gradient-css")){
            {
                MenuControls::PanelStyle popup(scale,true);
                if(MenuControls::button("复制 CSS",scale,true)){cssClipboard(true);ImGui::CloseCurrentPopup();}
                if(MenuControls::button("粘贴 CSS",scale,true)){cssClipboard(false);ImGui::CloseCurrentPopup();}
                if(overlay && canSampleColor() && MenuControls::button("画布取样拟合",scale,true)){
                    fitArmed=SetPropW(window,GradientNavigation::sampleProperty,window)!=FALSE;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos({pasteLeft,y});
        const auto model=[](const Json& gradient){
            return gradient.at("stops").front().value("native",Json::object()).value("model",std::string());
        };
        const bool compatible=clipboard.is_object() && hasOptions && model(clipboard)==model(paint());
        ImGui::BeginDisabled(clipboardPending || !compatible);
        if(MenuControls::iconButton("##gradient-paste",17,scale,true,0,false,
            compatible?"粘贴已复制的渐变":"粘贴渐变（暂无兼容的渐变剪贴板）"))pasteGradient();
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos({moreLeft,y});
        ImGui::BeginDisabled(clipboardPending || pending || !hasOptions);
        if(MenuControls::iconButton("##gradient-more",122,scale,true,0,false,"更多渐变工具（反转色标 / 等距 / CSS / 画布取样拟合）"))
            ImGui::OpenPopup("##gradient-more-menu");
        ImGui::EndDisabled();
        if(ImGui::BeginPopup("##gradient-more-menu")){
            {
                MenuControls::PanelStyle popup(scale,true);
                if(MenuControls::button("反转色标顺序",scale,true)){reverseStops();ImGui::CloseCurrentPopup();}
                ImGui::BeginDisabled(!canDistributeStops());
                if(MenuControls::button("等距分布节点",scale,true)){distributeStops();ImGui::CloseCurrentPopup();}
                ImGui::EndDisabled();
                if(MenuControls::button("切换透明淡出",scale,true)){fadeOpacity();ImGui::CloseCurrentPopup();}
                ImGui::BeginDisabled(!hasCustomMidpoint());
                if(MenuControls::button("重置中点为 50%",scale,true)){resetMidpoints();ImGui::CloseCurrentPopup();}
                ImGui::EndDisabled();
                if(canSwapChannels() && MenuControls::button("互换填充与描边",scale,true)){swapChannels();ImGui::CloseCurrentPopup();}
                if(MenuControls::button("收藏类型与过渡",scale,true)){
                    showNotice(PaintHistory::save(PaintHistory::transition(paint()),true)?"已收藏类型与过渡":"收藏保存失败或已满");
                    ImGui::CloseCurrentPopup();
                }
                if(cssEditable){
                    ImGui::Separator();
                    if(MenuControls::button("复制 CSS 渐变",scale,true)){cssClipboard(true);ImGui::CloseCurrentPopup();}
                    if(MenuControls::button("粘贴 CSS 渐变",scale,true)){cssClipboard(false);ImGui::CloseCurrentPopup();}
                    if(overlay && canSampleColor() && MenuControls::button("画布拉线取样拟合",scale,true)){
                        fitArmed=SetPropW(window,GradientNavigation::sampleProperty,window)!=FALSE;
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
            ImGui::EndPopup();
        }
        return pinLeft;
    }
    void receive(const Json& state){
        phase=state.at("phase").get<std::string>();message=state.value("message","");
        const bool wasLive=live;
        live=state.value("live",live);
        if(phase=="editing" && !live && !dismissRequested){
            const bool retry=state.value("retry_apply",false);
            if(retry)terminal=pending=false;
            if((wasLive || retry) && !message.empty())showNotice(message);
        }
        if(state.value("ack",false))pending=false;
        if(phase=="error")terminal=dismissRequested=false;
    }
    void emit(const char* action,bool clear=false){
        const bool finalSample=released;
        unflushed=!mapMode() && !terminal && !released;
        pending=true;dirty=released=false;lastSent=GetTickCount64();
        Json event{{"type",action},{"draft",draft},{"pointerReleased",finalSample}};
        if(!overlayStack.empty()){
            event["overlay_index"]=overlayPosition();
            event["overlay_stack"]=orderedStack();
            if(clear)event["clear_overlays"]=true;
        }else{
            if(multiEdit)event["overlay_index"]=overlayIndex;
            if(canReorder)event["overlay_order"]=overlayOrder;
        }
        if(mapMode()){
            event["map_generation"]=mapGeneration;
            if(mapEventSink){mapEventSink(event);return;}
        }
        if(numericTick){
            const DWORD elapsed=DWORD(lastSent)-numericTick;
            if(overlay && !terminal && elapsed<1000)event["numeric_ms"]=elapsed;
            numericTick=0;
        }
        if(!legacyCssToken.empty())event["legacy_css_token"]=legacyCssToken;
        std::cout<<event.dump()<<std::endl;
    }
    void finish(bool apply,bool clear=false){
        if(!ready() || (clear && (!apply || !canClearOverlays())))return;
        compare(false);
        if(!apply)dismissRequested=true;
        if(terminal || (apply && !editable()))return;
        if(!clear && !mapMode() && !PaintHistory::path.empty())for(const char* key:{"fill","stroke"}){
            if(!draft.contains(key) || !draft.at(key).is_object() || draft.at(key).value("kind","")!="gradient")continue;
            if(draft.at(key)!=openedDraft.value(key,Json()) && !PaintHistory::save(draft.at(key),false))notice="渐变历史保存失败";
        }
        terminal=true;gesture=none;
        phase=apply?"applying":"closing";
        emit(apply?"gradient.apply":"gradient.cancel",clear);
    }
    // ImGui preserves successive key-down/up pairs by spreading a typed
    // number over several logical frames. Never send a prefix from that
    // queue to Photoshop. Do not delay a pointer sample or a terminal edit.
    bool queuedNumericInput(const ImGuiContext& ctx)const{
        if(!overlay || mapMode() || !editable() || !ctx.TempInputId ||
           ctx.ActiveId!=ctx.TempInputId || ctx.InputEventsQueue.empty())return false;
        const auto type=ctx.InputEventsQueue.front().Type;
        return type==ImGuiInputEventType_Key || type==ImGuiInputEventType_Text;
    }
    void flush(bool pointerReleased=false){
        if(pointerReleased)checkpoint();
        // Retain the final sample while an earlier update is awaiting its ACK.
        released|=pointerReleased && dirty;
        if(pointerReleased && unflushed && !dirty){
            unflushed=false;
            std::cout<<Json{{"type","gradient.flush"}}.dump()<<std::endl;
        }
        if(editable() && dirty && !pending && (released || GetTickCount64()-lastSent>=(overlay && !mapMode()?16:33)))emit("gradient.update");
    }

    void select(int lane,int index,bool ctrl,bool shift){
        activeLane=lane;
        if(shift && anchorLane==lane){
            if(!ctrl)selection={};
            for(int i=std::min(index,anchorIndex);i<=std::max(index,anchorIndex);++i)selection[lane]|=bit(i);
        }else{
            if(ctrl)selection[lane]^=bit(index);
            else if(!selected(lane,index)){selection={};selection[lane]=bit(index);}
            anchorLane=lane;anchorIndex=index;
        }
        if(lane==1)primaryColor=index;
    }
    static float mixAmount(int lo,int hi,int midpoint,float at){
        const float t=hi>lo?std::clamp((at-lo)/(hi-lo),0.f,1.f):1.f;
        const float middle=std::clamp(midpoint/100.f,.0001f,.9999f);
        return t<=middle?.5f*t/middle:.5f+.5f*(t-middle)/(1-middle);
    }
    static float mixAmount(const Json& a,const Json& b,float at){
        return mixAmount(a.at("location"),b.at("location"),b.value("midpoint",50),at);
    }
    static std::pair<const Json&,const Json&> sampleNeighbors(const Json& stops,float at){
        const auto right=std::upper_bound(stops.begin(),stops.end(),at,[](float x,const Json& stop){return x<stop.at("location").get<int>();});
        const auto& left=right==stops.begin()?*right:*std::prev(right);
        return {left,right==stops.end()?left:*right};
    }
    static double interpolate(double from,double to,float t){return from+(to-from)*t;}
    static Json sample(const Json& stops,int lane,float at,const std::string& method="classic"){
        const auto [left,right]=sampleNeighbors(stops,at);
        Json value=left;
        if(&left!=&right){
            const float t=mixAmount(left,right,at);
            if(lane==0)value["opacity"]=interpolate(left.at("opacity"),right.at("opacity"),t);
            else if(left.contains("rgb") && right.contains("rgb")){
                const auto rgb=perceptual::mix(left.at("rgb").get<perceptual::Color>(),right.at("rgb").get<perceptual::Color>(),t,method);
                for(int i=0;i<3;++i)value["rgb"][i]=std::lround(rgb[i]);
            }else if(left.contains("native") && right.contains("native") && left["native"]["model"]==right["native"]["model"]){
                for(size_t i=0;i<left["native"]["values"].size();++i){
                    value["native"]["values"][i]=interpolate(left["native"]["values"][i],right["native"]["values"][i],t);
                }
            }
        }
        return value;
    }
    bool add(int lane,int location){
        auto& stops=track(lane);
        if(stops.size()>=32)return false;
        auto value=sample(stops,lane,location,paint().value("method",std::string("classic")));
        value["location"]=location;value["midpoint"]=50;
        if(lane==1){value.erase("origin");value["source"]="userStop";}
        auto at=std::upper_bound(stops.begin(),stops.end(),location,[](int x,const Json& s){return x<s.at("location").get<int>();});
        const int index=int(at-stops.begin());stops.insert(at,std::move(value));
        activeLane=lane;selection={};selection[lane]=bit(index);anchorLane=lane;anchorIndex=index;
        if(lane==1){primaryColor=index;picker.key.clear();}
        paintChanged();return true;
    }
    bool canRemove(){
        if(!(selection[0] || selection[1]))return false;
        for(int lane=0;lane<2;++lane){
            int remaining=0;
            for(int i=0;i<int(track(lane).size());++i)remaining+=!selected(lane,i);
            if(remaining<1)return false;
        }
        return true;
    }
    void remove(){
        if(!canRemove())return;
        for(int lane=0;lane<2;++lane){auto& nodes=track(lane);for(int i=int(nodes.size())-1;i>=0;--i)if(selected(lane,i))nodes.erase(nodes.begin()+i);}
        selection={};anchorLane=primaryColor=-1;picker.key.clear();paintChanged();
    }
    int shift(const Json& baseline,int delta){
        int low=-end,high=end;
        for(int lane=0;lane<2;++lane){
            const auto& nodes=track(baseline,lane);
            for(int i=0;i<int(nodes.size());++i)if(selected(lane,i)){
                const int pos=nodes[i].at("location");
                low=std::max(low,(i>0 && !selected(lane,i-1)?nodes[i-1].at("location").get<int>():0)-pos);
                high=std::min(high,(i+1<int(nodes.size()) && !selected(lane,i+1)?nodes[i+1].at("location").get<int>():end)-pos);
            }
        }
        return std::clamp(delta,low,high);
    }
    void moveBy(const Json& baseline,int delta){
        for(int lane=0;lane<2;++lane){
            auto& nodes=track(lane);const auto& prior=track(baseline,lane);
            for(int i=0;i<int(nodes.size());++i)if(selected(lane,i))nodes[i]["location"]=prior[i].at("location").get<int>()+delta;
        }
        paintChanged();
    }
    struct StopDrag{
        Json start;
        int lane=-1,index=-1,current=-1,delta=0;
        bool single=false,copy=false;
    } stopDrag;
    void beginStopDrag(int lane,int index,bool alt){
        stopDrag={paint(),lane,index,index,0,selection[lane]==bit(index) && !selection[1-lane],false};
        stopDrag.copy=alt && stopDrag.single && track(lane).size()<32;
    }
    bool canDropStops(){
        if(stopDrag.copy && track(stopDrag.lane).size()==track(stopDrag.start,stopDrag.lane).size())return false;
        return canRemove();
    }
    int snapStop(const Json& source,int lane,int position) const{
        int target=0,distance=end+1;
        const auto test=[&](int candidate){const int diff=std::abs(candidate-position);if(diff<distance){distance=diff;target=candidate;}};
        for(int i=0;i<=4;++i)test(i*(end/4));
        for(const auto& other:track(source,1-lane))test(other.at("location").get<int>());
        return target;
    }
    void dragStops(int delta,bool snap){
        auto& d=stopDrag;
        if(d.lane<0 || d.index<0)return;
        const int old=track(d.start,d.lane)[d.index].at("location").get<int>();
        if(snap)delta=snapStop(d.start,d.lane,std::clamp(old+delta,0,end))-old;
        if(!d.single){
            delta=shift(d.start,delta);if(delta!=d.delta)moveBy(d.start,delta);d.delta=delta;return;
        }
        const int position=std::clamp(old+delta,0,end);
        if(position-old==d.delta)return;
        d.delta=position-old;
        auto nodes=track(d.start,d.lane);
        auto moving=nodes[d.index];moving["location"]=position;
        if(!d.copy)nodes.erase(nodes.begin()+d.index);
        else {moving.erase("origin");if(d.lane==1)moving["source"]="userStop";}
        auto next=std::upper_bound(nodes.begin(),nodes.end(),position,[](int pos,const Json& node){return pos<node.at("location").get<int>();});
        d.current=int(next-nodes.begin());nodes.insert(next,std::move(moving));track(d.lane)=std::move(nodes);
        selection={};selection[d.lane]=bit(d.current);anchorLane=d.lane;anchorIndex=d.current;
        if(d.lane==1){primaryColor=d.current;picker.key.clear();}cursor=position;paintChanged();
    }
    // A viewport may lie entirely between stops. Only the ramp bounds limit it.
    void zoom(float factor,float anchor){
        const float next=std::clamp(span/factor,minSpan,float(end));
        start=std::clamp(start+anchor*(span-next),0.f,end-next);span=next;
    }
    static float intervalMidpoint(float a,float b,const Json& right){
        return a+(b-a)*right.value("midpoint",50)/100.f;
    }
    void resizeOverview(OverviewDrag edge,float at){
        if(edge==viewportLeft){
            const float right=start+span;
            start=std::clamp(at,0.f,std::max(0.f,right-minSpan));
            span=right-start;
        }else span=std::clamp(at-start,minSpan,std::max(minSpan,end-start));
    }
    static float rulerStep(float span,float width,float labelSpacing){
        const float ideal=span*100.f/end*labelSpacing/std::max(width,labelSpacing);
        for(float step:{.25f,.5f,1.f,2.f,5.f,10.f,20.f,25.f,50.f,100.f})
            if(step>=ideal)return step;
        return 100.f;
    }
    static ImU32 swatch(const Json& stop,ImU32 fallback,int alpha=255){
        if(!stop.contains("rgb"))return fallback;
        const auto& rgb=stop.at("rgb");
        return ImGui::ColorConvertFloat4ToU32({rgb[0].get<float>()/255,rgb[1].get<float>()/255,rgb[2].get<float>()/255,alpha/255.f});
    }
    static ImU32 opacitySwatch(const Json& stop){
        return ImGui::ColorConvertFloat4ToU32({1,1,1,stop.at("opacity").get<float>()/100});
    }
    static ImU32 rampColor(const Json& colors,const Json& opacity,float at,const std::string& method="classic"){
        const auto [left,right]=sampleNeighbors(colors,at);
        const float t=mixAmount(left,right,at);
        const auto& a=left.at("rgb");const auto& b=right.at("rgb");
        int alpha=255;
        if(!opacity.empty()){
            const auto [low,high]=sampleNeighbors(opacity,at);
            alpha=std::lround(float(interpolate(low.at("opacity"),high.at("opacity"),mixAmount(low,high,at)))*2.55f);
        }
        return rampSample(a.get<perceptual::Color>(),b.get<perceptual::Color>(),t,method,alpha);
    }
    static ImU32 rampSample(const perceptual::Color& a,const perceptual::Color& b,float t,const std::string& method,int alpha){
        const auto mixed=perceptual::mix(a,b,t,method);
        return ImGui::ColorConvertFloat4ToU32({float(std::round(mixed[0])/255.),float(std::round(mixed[1])/255.),
            float(std::round(mixed[2])/255.),alpha/255.f});
    }
    // Samples are monotone. Decode each interval once instead of looking up JSON
    // fields and binary-searching both tracks for every pixel of the ramp.
    static void sampleRamp(std::array<ImU32,129>& output,const Json& colors,const Json& opacity,
                           const std::string& method,float start,float span,bool reverse){
        struct Interval {
            size_t next=0;
            int lo=0,hi=-1,midpoint=50;
            bool advance(const Json& nodes,float pos){
                if(next==nodes.size() || pos<hi)return false;
                while(next<nodes.size() && nodes[next].at("location").get<int>()<=pos)++next;
                const auto& right=nodes[std::min(next,nodes.size()-1)];
                hi=right.at("location");lo=next?nodes[next-1].at("location").get<int>():hi;
                midpoint=right.value("midpoint",50);
                return true;
            }
            float amount(float pos)const{return mixAmount(lo,hi,midpoint,pos);}
        } rgb,alpha;
        perceptual::Color a{},b{};
        double x=100,y=100;
        for(int i=0;i<=128;++i){
            const int index=reverse?128-i:i;
            const float point=start+index*span/128,at=reverse?end-point:point;
            if(rgb.advance(colors,at)){
                a=colors[rgb.next?rgb.next-1:0].at("rgb").get<perceptual::Color>();
                b=colors[std::min(rgb.next,colors.size()-1)].at("rgb").get<perceptual::Color>();
            }
            if(!opacity.empty() && alpha.advance(opacity,at)){
                x=opacity[alpha.next?alpha.next-1:0].at("opacity");
                y=opacity[std::min(alpha.next,opacity.size()-1)].at("opacity");
            }
            const int opacityByte=std::lround(float(interpolate(x,y,alpha.amount(at)))*2.55f);
            output[index]=rampSample(a,b,rgb.amount(at),method,opacityByte);
        }
    }
    static void offerRamp(std::array<ImU32,129>& samples,const Json& swatch){
        const bool reverse=swatch.contains("options") && swatch.at("options").value("reverse",false);
        sampleRamp(samples,swatch.at("stops"),swatch.value("opacity_stops",Json::array()),
                   swatch.value("method",std::string("classic")),0,end,reverse);
    }
    void timeline(float scale,bool interactive=true){
        auto* draw=ImGui::GetWindowDrawList();const auto& io=ImGui::GetIO();
        const ImVec2 at=ImGui::GetCursorScreenPos();const float height=(interactive?18.f:13.f)*scale;
        const float marker=menuGradientHandleSize*scale;
        const float inset=marker+(overlay && interactive?menuPanelGap*2*scale:0);
        const float width=std::max(inset*3,ImGui::GetContentRegionAvail().x),left=at.x+inset;
        const float trackWidth=width-inset*2,trackRight=left+trackWidth;
        const float rows[]={at.y+height,at.y+height*3};
        const float laneCenter[]={rows[0]+height*.5f,rows[1]+height*.5f};
        if(interactive){
            const auto origin=ImGui::GetMainViewport()->Pos;
            colorRailBounds={LONG(left-origin.x),LONG(rows[1]-origin.y),
                LONG(trackRight-origin.x),LONG(rows[1]+height-origin.y)};
        }
        const ImVec2 bottom={at.x+width,at.y+height*4};
        if(interactive){
            ImGui::InvisibleButton("##gradient-timeline",{width,height*4},ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle|ImGuiButtonFlags_MouseButtonRight);
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        }else ImGui::Dummy({width,height*4});
        const bool hovered=interactive && ImGui::IsItemHovered();
        const auto mouse=io.MousePos;
        auto x=[&](float pos){return left+(pos-start)*trackWidth/span;};
        const bool reverse=paint().contains("options") && paint().at("options").value("reverse",false);
        auto stopX=[&](float pos){return x(reverse?end-pos:pos);};
        auto location=[&](float px){const int pos=std::clamp(int(std::lround(start+(px-left)*span/trackWidth)),0,end);return reverse?end-pos:pos;};
        auto laneAt=[&](float y){return y>=rows[0] && y<rows[0]+height?0:y>=rows[1] && y<rows[1]+height?1:-1;};
        const bool dropOutside=ImGui::IsMousePosValid(&mouse) &&
            pressLane>=0 && pressLane<2 &&
            std::abs(mouse.y-laneCenter[pressLane])>height*.5f+menuGradientHandleSize*scale;
        if(hovered && gesture==none && io.MouseWheel!=0){
            if(io.KeyShift)start=std::clamp(start-io.MouseWheel*span*.1f,0.f,end-span);
            else zoom(std::pow(1.2f,io.MouseWheel),std::clamp((mouse.x-left)/trackWidth,0.f,1.f));
        }
        if(interactive){
            if(ImGui::BeginPopup("##gradient-timeline-actions")){
                {
                    MenuControls::PanelStyle popup(scale,true);
                    ImGui::BeginDisabled(!canDistributeStops());
                    if(MenuControls::button("等距分布",scale,true)){distributeStops();ImGui::CloseCurrentPopup();}
                    ImGui::EndDisabled();
                    if(MenuControls::button("反转色标",scale,true)){reverseStops();ImGui::CloseCurrentPopup();}
                    if(MenuControls::button("透明淡出",scale,true)){fadeOpacity();ImGui::CloseCurrentPopup();}
                    ImGui::BeginDisabled(!hasCustomMidpoint());
                    if(MenuControls::button("重置中点",scale,true)){resetMidpoints();ImGui::CloseCurrentPopup();}
                    ImGui::EndDisabled();
                    if(canSwapChannels() && MenuControls::button("互换填充与描边",scale,true)){swapChannels();ImGui::CloseCurrentPopup();}
                }
                ImGui::EndPopup();
            }
        }
        const float diamondRadius=marker*.32f;
        const auto midpointX=[&](int lane,int i,float& px){
            const auto& stops=track(lane);
            if(!interactive || i<0 || i+1>=int(stops.size()))return false;
            if(!overlay && !selected(lane,i) && !selected(lane,i+1))return false;
            const float a=stopX(stops[i].at("location").get<int>()),b=stopX(stops[i+1].at("location").get<int>());
            px=intervalMidpoint(a,b,stops[i+1]);
            // Never cover a stop or create a hit outside the visible rail.
            return px>=left && px<=trackRight && std::min(std::abs(px-a),std::abs(px-b))>marker*.55f+diamondRadius+scale;
        };
        int hotMidpoint=-1;
        const int hotLane=laneAt(mouse.y);
        if(hovered && hotLane>=0 && std::abs(mouse.y-laneCenter[hotLane])<=diamondRadius+2*scale){
            const auto& stops=track(hotLane);
            for(int i=0;i+1<int(stops.size());++i){
                float px;
                if(midpointX(hotLane,i,px) && std::abs(mouse.x-px)<=diamondRadius+2*scale){hotMidpoint=i;break;}
            }
        }
        int hit=-1;float distance=marker*.55f+3.5f*scale;
        if(hovered && hotLane>=0)for(int i=0;i<int(track(hotLane).size());++i){
            const float px=stopX(track(hotLane)[i].at("location").get<int>());
            if(px<left-.1f || px>trackRight+.1f)continue;
            const float offset=std::abs(mouse.x-px);
            if(offset<=distance){hit=i;distance=offset;}
        }
        if(hovered && gesture==none && (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))){
            gesture=pan;press=mouse;panStart=start;dragged=false;
            panButton=ImGui::IsMouseClicked(ImGuiMouseButton_Right)?ImGuiMouseButton_Right:ImGuiMouseButton_Middle;
            panLane=hotLane;panStop=hit;panMidpoint=hotMidpoint;
        }else if(hovered && gesture==none && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
            press=mouse;cursor=location(mouse.x);pressLane=laneAt(mouse.y);dragged=false;
            if(pressLane>=0)activeLane=pressLane;
            if(hit>=0){
                select(pressLane,hit,io.KeyCtrl,io.KeyShift);
                gesture=move;beginStopDrag(pressLane,hit,io.KeyAlt);
            }
            else if(hotMidpoint>=0){
                midpointIndex=hotMidpoint+1;
                selection={};select(pressLane,midpointIndex,false,false);
                auto& stop=track(pressLane)[midpointIndex];
                midpointStart=stop.value("midpoint",50);
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
                    if(midpointStart!=50){stop["midpoint"]=50;paintChanged();}
                }else gesture=dragMidpoint;
            }else {gesture=box;boxBase=io.KeyCtrl?selection:std::array<uint32_t,2>{};}
        }
        if(interactive && gesture==pan){
            const bool right=panButton==ImGuiMouseButton_Right;
            dragged|=ImGui::IsMouseDragPastThreshold(panButton,2*scale);
            if(!ImGui::IsMousePosValid(&mouse) || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))gesture=none;
            else if(ImGui::IsMouseDown(panButton)){
                if(!right || dragged)start=std::clamp(panStart-(mouse.x-press.x)*span/trackWidth,0.f,end-span);
            }else{
                if(right && !dragged && hovered && ImGui::IsMouseReleased(panButton) && panLane==hotLane &&
                   ((hit>=0 && hit==panStop) || (hotMidpoint>=0 && hotMidpoint==panMidpoint)))
                    ImGui::OpenPopup("##gradient-timeline-actions");
                gesture=none;
            }
        }else if(interactive && gesture==dragMidpoint){
            auto& stops=track(pressLane);
            const bool down=ImGui::IsMouseDown(ImGuiMouseButton_Left);
            if(!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || midpointIndex<=0 ||
               midpointIndex>=int(stops.size()) || !ImGui::IsMousePosValid(&mouse))gesture=none;
            else{
                auto& stop=stops[midpointIndex];
                const int gap=stop.at("location").get<int>()-stops[midpointIndex-1].at("location").get<int>();
                const float delta=(mouse.x-press.x)*span/trackWidth*(reverse?-1.f:1.f);
                dragged|=std::abs(mouse.x-press.x)>=io.MouseDragThreshold;
                if(gap>0 && dragged && (down || ImGui::IsMouseReleased(ImGuiMouseButton_Left))){
                    const int value=editMidpoint(midpointStart+100.f*delta/gap);
                    if(value!=stop.value("midpoint",50)){stop["midpoint"]=value;paintChanged();}
                }
                if(!down)gesture=none;
            }
        }else if(interactive && (gesture==move || gesture==box)){
            const bool down=ImGui::IsMouseDown(ImGuiMouseButton_Left);
            const bool up=ImGui::IsMouseReleased(ImGuiMouseButton_Left);
            if(!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ||
               !ImGui::IsMousePosValid(&mouse) || (!down && !up)){gesture=none;}
            else{
                // A fast drag can start and finish without an intermediate held frame.
                dragged|=ImGui::IsMouseDragging(ImGuiMouseButton_Left) ||
                    std::hypot(mouse.x-press.x,mouse.y-press.y)>=io.MouseDragThreshold;
                if(dragged && gesture==move && (selection[0] || selection[1])){
                    dragStops(location(mouse.x)-location(press.x),io.KeyShift);
                    if(dropOutside && canDropStops()){
                        if(up)remove();
                        else MenuControls::tip("松开删除所选节点",scale);
                    }
                }
                if(dragged && gesture==box){
                    selection=boxBase;const int a=location(press.x),b=location(mouse.x);
                    for(int lane=0;lane<2;++lane)if(std::max(press.y,mouse.y)>=rows[lane] && std::min(press.y,mouse.y)<=rows[lane]+height)
                        for(int i=0;i<int(track(lane).size());++i){const int pos=track(lane)[i].at("location");if(pos>=std::min(a,b) && pos<=std::max(a,b))selection[lane]|=bit(i);}
                }else if(up && gesture==box && hovered){
                    if(pressLane>=0 && laneAt(mouse.y)==pressLane && !io.KeyCtrl && !io.KeyShift)add(pressLane,cursor);
                    else selection=boxBase;
                }
                if(up)gesture=none;
            }
        }
        const auto border=ImGui::GetColorU32(ImGuiCol_Border),active=ImGui::GetColorU32(ImGuiCol_CheckMark);
        const auto neutral=ImGui::GetColorU32(ImGuiCol_Button);
        const auto text=ImGui::GetColorU32(ImGuiCol_Text);
        draw->PushClipRect(at,bottom,true);
        {
            MenuTextStyle ruler(MenuTextRole::Ruler);
            const float step=rulerStep(span,trackWidth,ImGui::CalcTextSize("100.00%").x+2*menuPanelGap*scale);
            const int divisions=step==2.f?4:5;
            const float minor=step*end/(100.f*divisions);
            const int first=int(std::ceil(start/minor-.0001f)),last=int(std::floor((start+span)/minor+.0001f));
            for(int i=first;i<=last;++i){
                const float px=std::clamp(x(i*minor),left,trackRight);
                const bool major=i%divisions==0;
                if(major || !overlay)draw->AddLine({px,at.y+height-(major?(overlay?4:8):4)*scale},{px,at.y+height},border);
                if(!major)continue;
                char label[16];std::snprintf(label,sizeof(label),"%.*f%%",step<.5f?2:step<1.f?1:0,i*step/divisions);
                const auto size=ImGui::CalcTextSize(label);
                draw->AddText({std::clamp(px-size.x*.5f,at.x,std::max(at.x,bottom.x-size.x)),at.y+std::max(0.f,(height-4*scale-size.y)*.5f)},text,label);
            }
        }
        const ImVec2 strip={left,at.y+height*2};
        ImGui::RenderColorRectWithAlphaCheckerboard(draw,strip,{trackRight,strip.y+height},0,height*.5f,{0,0});
        auto& colors=track(1);auto& alpha=track(0);
        const bool rgb=colors.front().contains("rgb");
        if(rgb){
            if(refreshBar || start!=barStart || span!=barSpan || barReverse!=reverse){
                sampleRamp(barColors,colors,alpha,paint().value("method",std::string("classic")),start,span,reverse);
                barStart=start;barSpan=span;barReverse=reverse;refreshBar=false;
            }
            for(int i=0;i<128;++i){
                const float lo=left+i*trackWidth/128,hi=left+(i+1)*trackWidth/128;
                draw->AddRectFilledMultiColor({lo,strip.y},{hi,strip.y+height},barColors[i],barColors[i+1],barColors[i+1],barColors[i]);
            }
        }
        draw->AddRect(strip,{trackRight,strip.y+height},border);
        const int target=interactive && overlay?colorTarget():-1;
        for(int lane=0;lane<2;++lane){
            draw->AddLine({left,laneCenter[lane]},{trackRight,laneCenter[lane]},border);
            for(int i=0;interactive && i+1<int(track(lane).size());++i){
                float px;
                if(!midpointX(lane,i,px))continue;
                const float y=laneCenter[lane],r=diamondRadius;
                const bool hot=(gesture==none && lane==hotLane && i==hotMidpoint) ||
                    (gesture==dragMidpoint && lane==pressLane && i+1==midpointIndex);
                const ImVec2 a{px,y-r},b{px+r,y},c{px,y+r},d{px-r,y};
                draw->AddQuadFilled(a,b,c,d,hot?active:ImGui::GetColorU32(ImGuiCol_WindowBg));
                draw->AddQuad(a,b,c,d,hot?active:text,scale);
                if(hot){
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                    char label[96];std::snprintf(label,sizeof(label),"中点 %d%% · 双击重置",track(lane)[i+1].value("midpoint",50));
                    MenuControls::tip(label,scale);
                }
            }
            for(int i=0;i<int(track(lane).size());++i){
                const auto& stop=track(lane)[i];const float px=stopX(stop.at("location").get<int>());
                if(px<left-.1f || px>trackRight+.1f)continue;
                const float radius=marker*.5f,y=laneCenter[lane];
                const ImVec2 a={px-radius,y-radius},b={px+radius,y+radius};
                const float rounding=ImGui::GetStyle().FrameRounding;
                if(lane==0)ImGui::RenderColorRectWithAlphaCheckerboard(draw,a,b,opacitySwatch(stop),radius,{0,0},rounding);
                else draw->AddRectFilled(a,b,swatch(stop,neutral),rounding);
                if(hovered && std::abs(mouse.x-px)<=radius+3.5f*scale && std::abs(mouse.y-y)<=height*.5f){
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if(gesture==none){
                        const auto detail=lane?(stop.contains("rgb")?shapeHex(stop.at("rgb")):std::string()):
                            std::to_string(int(std::round(stop.at("opacity").get<double>())))+"%";
                        char label[100];std::snprintf(label,sizeof(label),"%s · %.1f%% · %s",lane?"颜色标":"透明度",stop.at("location").get<int>()*100./end,detail.c_str());
                        MenuControls::tip(label,scale);
                    }
                }
                if(gesture==move && dragged && dropOutside && selected(lane,i) && canDropStops()){
                    draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_WindowBg,.55f),rounding);
                    draw->AddText({b.x,a.y-ImGui::GetTextLineHeight()*.5f},text,"×");
                }
                const bool activeStop=interactive && (selected(lane,i) || (lane==1 && i==target));
                draw->AddRect(a,b,activeStop?active:border,rounding,0,activeStop?2*scale:scale);
            }
        }
        if(interactive && gesture==box && dragged){
            const ImVec2 a={std::min(press.x,mouse.x),std::min(press.y,mouse.y)},b={std::max(press.x,mouse.x),std::max(press.y,mouse.y)};
            draw->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_CheckMark,.16f));draw->AddRect(a,b,active);
        }
        draw->PopClipRect();
    }

    void beginOverview(float point,OverviewDrag edge,ImGuiMouseButton button){
        overviewButton=button;
        // Right drag translates the range from anywhere, including either grip.
        overviewDrag=button==ImGuiMouseButton_Right?viewportPan:edge;
        if(overviewDrag==viewportPan)
            overviewOffset=button==ImGuiMouseButton_Right || (point>=start && point<=start+span)?point-start:span*.5f;
        else overviewOffset=point-(overviewDrag==viewportLeft?start:start+span);
    }
    void dragOverview(float point){
        if(overviewDrag==viewportPan)start=std::clamp(point-overviewOffset,0.f,std::max(0.f,end-span));
        else resizeOverview(overviewDrag,point-overviewOffset);
    }
    void overview(float reserve=0){
        const auto at=ImGui::GetCursorScreenPos();
        const float inset=(menuGradientHandleSize+(overlay?menuPanelGap*2:0))*scale,height=menuShortcutHeight*.6f*scale;
        const float fullWidth=std::max(inset*3,ImGui::GetContentRegionAvail().x-reserve),width=fullWidth-inset*2,left=at.x+inset;
        ImGui::InvisibleButton("##gradient-viewport",{fullWidth,height},
            ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const auto& io=ImGui::GetIO();
        const float point=(io.MousePos.x-left)*end/width;
        const bool reverse=paint().contains("options") && paint().at("options").value("reverse",false);
        if(ImGui::IsItemHovered() && !ImGui::IsItemActive() && gesture==none && io.MouseWheel!=0){
            // The overview spans the full ramp, unlike the zoomed timeline.
            if(io.KeyShift)start=std::clamp(start-io.MouseWheel*span*.1f,0.f,end-span);
            // Zoom towards a point outside the viewport without jumping to it.
            else zoom(std::pow(1.2f,io.MouseWheel),(std::clamp(point,0.f,float(end))-start)/span);
        }
        const float grip=std::min(7*scale*end/width,span*.32f);
        const auto hoveredEdge=std::abs(point-start)<=grip?viewportLeft:
            std::abs(point-start-span)<=grip?viewportRight:viewportPan;
        if(ImGui::IsItemActivated())
            beginOverview(point,hoveredEdge,ImGui::IsMouseClicked(ImGuiMouseButton_Right)?ImGuiMouseButton_Right:ImGuiMouseButton_Left);
        const bool active=ImGui::IsItemActive();
        if(active && ImGui::IsMouseDown(overviewButton))dragOverview(point);
        if(active?overviewDrag!=viewportPan:ImGui::IsItemHovered() && hoveredEdge!=viewportPan)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        else if((active || ImGui::IsItemHovered()) && span<end)ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if(!active && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("滚轮缩放 · 右键拖动平移 · 左键拖动两端缩放",scale);
        auto* draw=ImGui::GetWindowDrawList();
        const float railHeight=menuGradientOverviewRailHeight*scale,rounding=railHeight*.5f;
        const ImVec2 railA={left,at.y+(height-railHeight)*.5f},railB={left+width,railA.y+railHeight};
        const auto position=[&](float location){return left+location*width/end;};
        const ImVec2 visibleA={position(start),railA.y},visibleB={position(start+span),railB.y};
        draw->AddRectFilled(railA,railB,ImGui::GetColorU32(ImGuiCol_FrameBg),rounding);
        draw->AddRectFilled(visibleA,visibleB,ImGui::GetColorU32(ImGuiCol_CheckMark,.35f),rounding);
        const auto neutral=ImGui::GetColorU32(ImGuiCol_Text),border=ImGui::GetColorU32(ImGuiCol_Border);
        const float half=1.5f*scale,stroke=menuControlBorder*scale;
        // These diamonds are landmarks only. Keep the entire rail available for panning.
        const auto stopX=[&](const Json& stop){
            const int location=stop.at("location").get<int>();
            return position(reverse?end-location:location);
        };
        const float radius=railHeight*.5f;
        const auto ink=ImGui::GetColorU32(ImGuiCol_Text,.8f);
        for(int lane=0;lane<2;++lane){
            const auto& nodes=track(lane);
            const float y=lane?railB.y+stroke*.5f:railA.y-stroke*.5f;
            for(size_t i=1;i<nodes.size();++i){
                const float a=stopX(nodes[i-1]),b=stopX(nodes[i]);
                const float x=intervalMidpoint(a,b,nodes[i]);
                if(std::min(std::abs(x-a),std::abs(x-b))<half+radius+stroke)continue;
                draw->AddQuadFilled({x,y-radius},{x+radius,y},{x,y+radius},{x-radius,y},ink);
            }
        }
        for(const auto& stop:track(1)){
            const float x=stopX(stop);
            const ImVec2 a={x-half,railA.y-stroke},b={x+half,railB.y+stroke};
            draw->AddRectFilled(a,b,swatch(stop,neutral),stroke);
            draw->AddRect(a,b,border,stroke,0,stroke);
        }
        const auto handle=ImGui::GetColorU32(ImGuiCol_CheckMark);
        for(float x:{visibleA.x,visibleB.x})
            draw->AddRectFilled({x-1.5f*scale,at.y+scale},{x+1.5f*scale,at.y+height-scale},handle,scale);
    }
    std::string overlayName(int id) const {
        const auto& row=overlayStack.at(id);
        const auto source=row.at("source").get<size_t>();
        return row.value("name",source<overlayNames.size()?overlayNames.at(source).get<std::string>():std::string());
    }
    bool setOverlayName(int id,std::string name){
        if(id<0 || id>=int(overlayStack.size()) || !stackReady() || overlayNames.empty())return false;
        const auto first=name.find_first_not_of(' ');
        if(first==std::string::npos)return false;
        name=name.substr(first,name.find_last_not_of(' ')-first+1);
        if(name.size()>=sizeof(overlayNameBuffer) || name==overlayName(id))return false;
        auto& row=overlayStack.at(id);
        if(name==overlayNames.at(row.at("source").get<size_t>()))row.erase("name");
        else row["name"]=name;
        dirty=released=true;
        return true;
    }
    void drawOverlaySwatch(ImDrawList* draw,const Json& fill,ImVec2 a,ImVec2 b) const {
        const float rounding=std::min(ImGui::GetStyle().FrameRounding,2.f*scale);
        const auto& colors=fill.at("stops");
        const auto border=ImGui::GetColorU32(ImGuiCol_Border);
        if(!colors.empty() && colors.front().contains("rgb")){
            const Json empty=Json::array();
            const auto& alpha=fill.contains("opacity_stops")?fill.at("opacity_stops"):empty;
            const auto method=fill.value("method",std::string("classic"));
            const bool rev=fill.contains("options") && fill.at("options").value("reverse",false);
            ImGui::RenderColorRectWithAlphaCheckerboard(draw,a,b,0,std::max(3.f*scale,(b.y-a.y)*.5f),{0,0});
            constexpr int segs=12;
            ImU32 leftCol=rampColor(colors,alpha,rev?float(end):0.f,method);
            for(int s=1;s<=segs;++s){
                const float pos=float(s)*end/segs;
                const ImU32 rightCol=rampColor(colors,alpha,rev?end-pos:pos,method);
                const float x0=a.x+(b.x-a.x)*(s-1)/segs,x1=a.x+(b.x-a.x)*s/segs;
                draw->AddRectFilledMultiColor({x0,a.y},{x1,b.y},leftCol,rightCol,rightCol,leftCol);
                leftCol=rightCol;
            }
        }else if(!colors.empty()){
            const ImU32 c0=swatch(colors.front(),ImGui::GetColorU32(ImGuiCol_Text));
            const ImU32 c1=swatch(colors.back(),ImGui::GetColorU32(ImGuiCol_Text));
            draw->AddRectFilledMultiColor(a,b,c0,c1,c1,c0);
        }
        draw->AddRect(a,b,border,rounding,0,scale);
    }
    void styleRows(bool canEdit){
        const float gap=menuDenseGap*scale,h=menuShortcutHeight*scale;
        {
            MenuTextStyle headerFont(MenuTextRole::Secondary);
            char countText[24];
            std::snprintf(countText,sizeof(countText),"%d/%zu",overlayPosition()+1,overlays.size());
            const auto countSize=ImGui::CalcTextSize(countText);
            const auto rowPos=ImGui::GetCursorScreenPos();
            const float avail=ImGui::GetContentRegionAvail().x;
            const float titleH=ImGui::GetTextLineHeight();
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddText(rowPos,ImGui::GetColorU32(ImGuiCol_PlotLines),creatingOverlay?"新建渐变叠加":"渐变叠加");
            draw->AddText({rowPos.x+std::max(0.f,avail-countSize.x),rowPos.y},ImGui::GetColorU32(ImGuiCol_TextDisabled),countText);
            ImGui::Dummy({avail,titleH});
        }
        // Keep the layer-style toolbar pinned to the bottom like Photoshop's Layers panel.
        if(ImGui::BeginChild("##styles-list",{0,-h-gap},ImGuiChildFlags_None,ImGuiWindowFlags_AlwaysVerticalScrollbar)){
            int from=-1,to=-1;
            for(int pos=0;pos<int(overlayOrder.size());++pos){
                const int id=overlayOrder[pos];
                ImGui::PushID(id);
                auto& row=overlayStack.at(id);
                const bool visible=row.at("enabled").get<bool>();
                const bool enabled=canEdit && stackReady();
                ImGui::BeginDisabled(!enabled);
                if(MenuControls::iconButton("##visible",visible?123:124,scale,true,h,false,
                    visible?"点击隐藏此条渐变叠加":"点击显示此条渐变叠加")){
                    row["enabled"]=!visible;dirty=released=true;
                }
                ImGui::EndDisabled();
                ImGui::SameLine(0,gap);
                const float w=std::max(h,ImGui::GetContentRegionAvail().x);
                const bool selectable=canEdit && canSelectStyle();
                ImGui::BeginDisabled(renameOverlay==id?!enabled:!selectable);
                if(renameOverlay==id){
                    if(focusOverlayName)ImGui::SetKeyboardFocusHere();
                    const bool accepted=MenuControls::input("##name","叠加名称",overlayNameBuffer,sizeof(overlayNameBuffer),
                        MenuControls::Emphasis::Accent,w);
                    const bool cancel=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
                    if(accepted || cancel || (!focusOverlayName && ImGui::IsItemDeactivated())){
                        if(!cancel)setOverlayName(id,overlayNameBuffer);
                        renameOverlay=-1;
                    }
                    focusOverlayName=false;
                }else{
                    const auto label=overlayName(id);
                    const auto shown=label.empty() || label=="Menu gradient"?"叠加 "+std::to_string(pos+1):label;
                    requireText(shown);
                    const ImVec2 at=ImGui::GetCursorScreenPos();
                    const bool selected=id==overlayIndex;
                    if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_Header));
                    const bool clicked=MenuControls::button("##row",scale,true,h,w);
                    if(selected)ImGui::PopStyleColor();
                    if(ImGui::IsItemVisible()){
                        const auto& fill=selected?draft.at("fill"):overlayDrafts.at(id);
                        if(selectable && size_t(pos)<styleRowBounds.size()){
                            ImRect hit(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
                            hit.ClipWith(ImGui::GetCurrentWindow()->ClipRect);
                            const auto origin=ImGui::GetMainViewport()->Pos;
                            styleRowBounds[pos]={LONG(hit.Min.x-origin.x),LONG(hit.Min.y-origin.y),
                                LONG(hit.Max.x-origin.x),LONG(hit.Max.y-origin.y)};
                        }
                        auto* draw=ImGui::GetWindowDrawList();
                        const float swW=22.f*scale,swPad=3.f*scale;
                        drawOverlaySwatch(draw,fill,{at.x+swPad,at.y+swPad},{at.x+swPad+swW,at.y+h-swPad});
                        const auto measured=ImGui::CalcTextSize(shown.c_str());
                        const float right=at.x+w-gap;
                        const ImVec2 start{at.x+swPad+swW+menuCompactGap*scale,at.y+(h-measured.y)*.5f};
                        if(!visible)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                        ImGui::RenderTextEllipsis(draw,start,{right,at.y+h},right,shown.c_str(),nullptr,&measured);
                        if(!visible)ImGui::PopStyleColor();
                    }
                    if(clicked && !selected){
                        const int previous=overlayPosition();
                        if(selectStyle(id) && !dirty)
                            std::cout<<Json{{"type","gradient.slot"},{"previous",previous},{"index",pos}}.dump()<<std::endl;
                    }
                    if(enabled && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !overlayNames.empty()){
                        renameOverlay=id;focusOverlayName=true;
                        std::snprintf(overlayNameBuffer,sizeof(overlayNameBuffer),"%s",label.size()<sizeof(overlayNameBuffer)?label.c_str():"");
                    }
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                        MenuControls::tip(overlayNames.empty()?"单击切换此条叠加 · 拖动调整叠放顺序":"单击切换 · 双击改名 · 拖动调整顺序",scale);
                    if(enabled && canReorder && overlayOrder.size()>1){
                        if(ImGui::BeginDragDropSource()){
                            ImGui::SetDragDropPayload("GRADIENT_STYLE",&pos,sizeof(pos));
                            ImGui::TextUnformatted(shown.c_str());
                            ImGui::EndDragDropSource();
                        }
                        if(ImGui::BeginDragDropTarget()){
                            if(auto* payload=ImGui::AcceptDragDropPayload("GRADIENT_STYLE");payload && payload->DataSize==sizeof(pos)){
                                from=*static_cast<const int*>(payload->Data);to=pos;
                            }
                            ImGui::EndDragDropTarget();
                        }
                    }
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            if(from>=0)dropOverlay(from,to);
        }
        ImGui::EndChild();
        const int pos=overlayPosition();
        const bool listIdle=canEdit && renameOverlay<0 && stackReady();
        const bool canAdd=listIdle && overlays.size()<32;
        const bool canUp=listIdle && canReorder && overlays.size()>1 && pos>0;
        const bool canDown=listIdle && canReorder && overlays.size()>1 && pos+1<int(overlays.size());
        const bool last=overlays.size()==1;
        const bool canDel=canEdit && renameOverlay<0 && (last?canClearOverlays():stackReady());
        const char* delTip=!last?"移除当前渐变叠加（应用后生效）":canClearOverlays()?
            "清空全部渐变叠加并立即应用":creatingOverlay?"关闭编辑器可放弃新增":"保留最后一条，可点眼睛图标隐藏";
        const float cellLogical=std::max(menuShortcutHeight,std::floor(ImGui::GetContentRegionAvail().x/(4.f*scale)));
        bool askClear=false;
        MenuControls::shortcutIconStrip<4>("##styles-toolbar",scale,[&](int i){
            if(i==0)return MenuControls::ShortcutStripItem{"##add-overlay",125,nullptr,
                overlays.size()>=32?"最多 32 条渐变叠加":"新增渐变叠加（复制当前样式）",false,canAdd};
            if(i==1)return MenuControls::ShortcutStripItem{"##up-overlay",9,nullptr,"上移当前叠加",false,canUp};
            if(i==2)return MenuControls::ShortcutStripItem{"##down-overlay",10,nullptr,"下移当前叠加",false,canDown};
            return MenuControls::ShortcutStripItem{"##del-overlay",126,nullptr,delTip,false,canDel};
        },[&](int i){
            if(i==0)resizeOverlay(true);
            else if(i==1)moveOverlay(-1);
            else if(i==2)moveOverlay(1);
            else if(last)askClear=true;
            else resizeOverlay(false);
        },cellLogical);
        if(askClear)ImGui::OpenPopup("##confirm-clear-overlays");
        if(ImGui::BeginPopup("##confirm-clear-overlays")){
            MenuControls::PanelStyle popup(scale,true);
            ImGui::BeginDisabled(!canClearOverlays());
            if(MenuControls::button("删除全部渐变叠加并应用",scale,true)){
                ImGui::CloseCurrentPopup();
                finish(true,true);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if(MenuControls::button("取消",scale,true))ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    void overlayBlendAndOpacity(bool canEdit){
        auto& row=overlayStack.at(overlayIndex);
        static const char* const modes[]={"normal","dissolve","darken","multiply","colorBurn","linearBurn","darkerColor",
            "lighten","screen","colorDodge","linearDodge","lighterColor","overlay","softLight","hardLight","vividLight",
            "linearLight","pinLight","hardMix","difference","exclusion","subtract","divide","hue","saturation","color","luminosity"};
        static const char* const names[]={"正常","溶解","变暗","正片叠底","颜色加深","线性加深","深色","变亮","滤色","颜色减淡",
            "线性减淡","浅色","叠加","柔光","强光","亮光","线性光","点光","实色混合","差值","排除","减去","划分","色相","饱和度","颜色","明度"};
        static_assert(std::size(names)==std::size(modes));
        size_t selected=0;
        for(size_t i=0;i<std::size(modes);++i)if(row.at("mode")==modes[i])selected=i;
        ImGui::BeginDisabled(!canEdit || !stackReady());
        const float modeW=std::max(70.f*scale,ImGui::CalcTextSize("正片叠底").x+ImGui::GetFrameHeight()+2*ImGui::GetStyle().FramePadding.x);
        ImGui::SetNextItemWidth(modeW);
        if(MenuControls::choice("##overlay-mode",names,selected)){row["mode"]=modes[selected];dirty=released=true;}
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
            MenuControls::tip("当前渐变叠加的混合模式",scale);
        ImGui::EndDisabled();
        ImGui::SameLine(0,menuDenseGap*scale);
        double opacity=row.at("opacity").get<double>();
        ImGui::BeginDisabled(!canEdit || !stackReady());
        if(MenuControls::number("##overlay-opacity",opacity,62.f*scale,0.25f,0,100,"%.0f%%")){
            // Layer effects store whole percent opacity, unlike the gradient stops.
            const auto percent=std::round(opacity);
            if(percent!=row.at("opacity").get<double>()){row["opacity"]=percent;dirty=true;}
        }
        if(ImGui::IsItemDeactivatedAfterEdit())released=true;
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
            MenuControls::tip("当前渐变叠加的整体不透明度，拖动或双击输入",scale);
        ImGui::EndDisabled();
    }
    void interpolationChoice(const char* id,float width=54.f){
        static const char* const methods[]={"classic","linear","perceptual"};
        static const char* const names[]={"经典","线性","感知"};
        size_t index=0;
        auto& value=paint()["method"];
        while(index+1<std::size(methods) && value!=methods[index])++index;
        ImGui::SetNextItemWidth(std::max(width*scale,ImGui::CalcTextSize("感知").x+ImGui::GetFrameHeight()+2*ImGui::GetStyle().FramePadding.x));
        if(MenuControls::choice(id,names,index)){value=methods[index];paintChanged();}
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip("渐变颜色插值方式：经典 / 线性 / 感知",scale);
    }
    void opacityValue(){
        selectionValue("不透明度",0,0,100,.2f,"%.2f%%",[](const Json& stop){return stop.at("opacity").get<double>();},
            [](Json& stop,double value){stop["opacity"]=value;});
    }

    static double editedAngle(double angle,bool snap=false){
        const double rounded=snap?std::round(angle/15.)*15.:std::round(angle*100.)/100.;
        return rounded==0?0.:rounded;
    }
    static double angleAt(ImVec2 center,ImVec2 point,bool snap){
        constexpr double degrees=180./3.14159265358979323846;
        const double angle=std::atan2(center.y-point.y,point.x-center.x)*degrees;
        return editedAngle(angle,snap);
    }
    void direction(){
        const auto at=ImGui::GetCursorScreenPos();
        const float side=menuShortcutHeight*scale,radius=side*.5f;
        const ImVec2 center={at.x+radius,at.y+radius};
        ImGui::InvisibleButton("##gradient-direction",{side,side});
        auto& value=paint()["options"]["angle"];
        const auto& io=ImGui::GetIO();
        if(ImGui::IsItemActive() && ImGui::IsMouseDown(0) && std::hypot(io.MousePos.x-center.x,io.MousePos.y-center.y)>scale){
            const double next=angleAt(center,io.MousePos,io.KeyShift);
            if(next!=value){value=next;paintChanged(false);}
        }
        const double theta=value.get<double>()*(3.14159265358979323846/180.);
        const ImVec2 axis={float(std::cos(theta)),float(-std::sin(theta))};
        const ImVec2 tip={center.x+axis.x*radius*.72f,center.y+axis.y*radius*.72f};
        const ImVec2 tail={center.x-axis.x*radius*.52f,center.y-axis.y*radius*.52f};
        const ImVec2 base={tip.x-axis.x*4*scale,tip.y-axis.y*4*scale};
        auto* draw=ImGui::GetWindowDrawList();
        const auto ink=ImGui::GetColorU32(ImGuiCol_Text);
        draw->AddCircleFilled(center,radius,ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_ButtonActive:ImGui::IsItemHovered()?ImGuiCol_ButtonHovered:ImGuiCol_Button),32);
        draw->AddCircle(center,radius,ImGui::GetColorU32(ImGuiCol_Border),32,scale);
        draw->AddLine(tail,tip,ink,scale);
        draw->AddTriangleFilled(tip,{base.x-axis.y*3*scale,base.y+axis.x*3*scale},{base.x+axis.y*3*scale,base.y-axis.x*3*scale},ink);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("拖动调整角度，按 Shift 吸附到 15°",scale);
    }

    template<typename Read,typename Write>
    void selectionValue(const char* label,int onlyLane,double low,double high,float step,const char* format,Read read,Write write,int first=0,float maxWidth=fieldWidth){
        bool found=false,mixed=false;double value=0;
        for(int lane=0;lane<2;++lane)if(onlyLane<0 || lane==onlyLane)
            for(int i=first;i<int(track(lane).size());++i)if(selected(lane,i)){
                const double next=read(track(lane)[i]);if(found)mixed|=value!=next;else{value=next;found=true;}
            }
        ImGui::PushID(label);
        if(label[0]!='#')MenuControls::fieldLabel(label,ImGui::CalcTextSize("起始角度").x+menuDenseGap*scale);
        ImGui::BeginDisabled(!found);
        const float width=std::min(maxWidth*scale,ImGui::GetContentRegionAvail().x);
        const std::string placeholder=(label[0]=='#'?std::string(label+2)+" ":std::string())+(!found?"—":"混合");
        if(MenuControls::number("##value",value,width,step,low,high,!found || mixed?placeholder.c_str():format)){
            for(int lane=0;lane<2;++lane)if(onlyLane<0 || lane==onlyLane)
                for(int i=first;i<int(track(lane).size());++i)if(selected(lane,i))write(track(lane)[i],value);
            paintChanged();
        }
        ImGui::EndDisabled();ImGui::PopID();
    }
    void optionValue(const char* label,const char* key,double low,double high,float step,const char* format,float width=fieldWidth){
        auto& option=paint()["options"][key];double value=option;
        ImGui::PushID(label);
        if(label[0]!='#')MenuControls::fieldLabel(label,ImGui::CalcTextSize("起始角度").x+menuDenseGap*scale);
        const bool whole=wholeFillAngle && !embeddedPaint && !channel && std::strcmp(key,"angle")==0;
        if(MenuControls::number("##value",value,width*scale,whole?1.f:step,low,high,whole?"%.0f°":format)){
            if(std::strcmp(key,"angle")==0)value=editedAngle(value);
            if(value!=option){option=value;paintChanged(false);}
        }
        if(whole && ImGui::IsItemHovered())ImGui::SetTooltip("Photoshop 2022 形状填充按整度预览和保存");
        ImGui::PopID();
    }
    template<size_t N> void choice(const char* label,Json& value,const char* const (&keys)[N],const char* const (&names)[N]){
        size_t index=0;while(index+1<N && value!=keys[index])++index;
        ImGui::PushID(label);
        MenuControls::fieldLabel(label,ImGui::CalcTextSize("起始角度").x+menuDenseGap*scale);
        ImGui::SetNextItemWidth(fieldWidth*scale);
        if(MenuControls::choice("##value",names,index)){value=keys[index];paintChanged();}
        ImGui::PopID();
    }
    void types(){
        static const char* const styles[]={"linear","radial","angle","reflected","diamond"};
        static const char* const tips[]={"线性渐变","径向渐变","角度渐变","对称渐变","菱形渐变"};
        static constexpr int icons[]={110,111,112,113,114};
        auto& type=paint()["options"]["style"];int index=0;
        while(index+1<IM_ARRAYSIZE(styles) && type!=styles[index])++index;
        if(MenuControls::shortcutIconStrip<5>("##gradient-type",scale,[&](int i){
            return MenuControls::ShortcutStripItem{styles[i],icons[i],nullptr,tips[i],index==i,true};
        },[&](int i){
            if(index!=i){type=styles[i];paintChanged(false);}
        },22.f)){}
    }
    void parameters(){
        constexpr float paramW=64.f;
        if(ImGui::BeginTable("##gradient-parameters",3,ImGuiTableFlags_NoSavedSettings|ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_NoHostExtendX)){
            ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            const int lane=selection[activeLane]?activeLane:1-activeLane;
            int selectedIndex=0;while(selectedIndex<int(track(lane).size()) && !selected(lane,selectedIndex))++selectedIndex;
            const int location=selectedIndex<int(track(lane).size())?track(lane)[selectedIndex]["location"].get<int>():0;
            double position=location*100./end;
            ImGui::BeginDisabled(!selection[lane]);
            MenuControls::fieldLabel("位置",ImGui::CalcTextSize("起始角度").x+menuDenseGap*scale);
            if(MenuControls::number("##node-position",position,paramW*scale,.1f,0,100,"%.1f%%")){
                const Json base=paint();const int delta=shift(base,int(std::lround(position*end/100))-location);if(delta)moveBy(base,delta);
            }
            ImGui::EndDisabled();
            ImGui::TableSetColumnIndex(1);
            selectionValue("中点",-1,midpointMin,midpointMax,.2f,"%.0f%%",[](const Json& stop){return stop.at("midpoint").get<double>();},[](Json& stop,double value){stop["midpoint"]=editMidpoint(value);},1,paramW);
            ImGui::SameLine(0,menuDenseGap*scale);
            ImGui::BeginDisabled(!hasCustomMidpoint());
            if(MenuControls::iconButton("##param-reset-mid",118,scale,true,0,false,
                hasCustomMidpoint()?"将中点重置为 50%":"中点均为默认 50%"))resetMidpoints();
            ImGui::EndDisabled();
            ImGui::TableSetColumnIndex(2);
            auto& smoothness=paint()["options"]["smoothness"];double smooth=smoothness.get<double>()*100/end;
            MenuControls::fieldLabel("平滑度",ImGui::CalcTextSize("起始角度").x+menuDenseGap*scale);
            if(MenuControls::number("##smoothness",smooth,paramW*scale,.25f,0,100,"%.0f%%")){
                smoothness=int(std::lround(smooth*end/100));paintChanged();
            }
            ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            const char* methods[]={"classic","linear","perceptual"},*methodNames[]={"经典","线性","感知"};
            choice("插值",paint()["method"],methods,methodNames);
            const std::string type=paint()["options"]["style"];
            const bool radial=type=="radial",angular=type=="angle";
            ImGui::TableSetColumnIndex(1);
            if(!radial){optionValue(angular?"起始角度":"方向","angle",-360,360,.01f,"%.2f°",paramW);ImGui::SameLine(0,menuDenseGap*scale);direction();}
            ImGui::TableSetColumnIndex(2);
            if(!angular){scaleValue(radial?"半径缩放":"范围缩放",paramW);scaleResetButton();}
            ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            if(paint()["options"].contains("offset_x"))optionValue("中心 X","offset_x",-1000,1000,.25f,"%.1f%%",paramW);
            ImGui::TableSetColumnIndex(1);
            if(paint()["options"].contains("offset_y"))optionValue("中心 Y","offset_y",-1000,1000,.25f,"%.1f%%",paramW);
            ImGui::EndTable();
        }
        const char* names[]={"反向","仿色","与图层对齐"},*keys[]={"reverse","dither","align"};
        auto& options=paint()["options"];
        std::array<bool,3> flags={options["reverse"],options["dither"],options["align"]};
        if(MenuControls::toggles("##gradient-options",names,flags,scale,true)){
            for(size_t i=0;i<flags.size();++i)options[keys[i]]=flags[i];
            paintChanged();
        }
        ImGui::SameLine(0,menuPanelGap*scale);
        ImGui::BeginDisabled(!canDistributeStops());
        if(MenuControls::button("等距分布",scale,true))distributeStops();
        ImGui::EndDisabled();ImGui::SameLine(0,menuDenseGap*scale);
        if(MenuControls::button("反转色标",scale,true))reverseStops();
        ImGui::SameLine(0,menuDenseGap*scale);
        if(MenuControls::button("透明淡出",scale,true))fadeOpacity();
        if(canSwapChannels()){
            ImGui::SameLine(0,menuDenseGap*scale);
            if(MenuControls::button("互换填/描",scale,true))swapChannels();
        }
    }
    struct ToneDrag {
        Json baseline;
        uint32_t selected=0;
        int channel=-1,row=-1;
        float value=0;
    } toneDrag;
    bool batchTone() const{return (selection[1] & (selection[1]-1))!=0;}
    void adjustTones(const Json& baseline,int axis,double requested){
        auto& stops=track(1);
        std::vector<perceptual::Color> tones;
        const double referenceHue=perceptual::lch(baseline.at(colorTarget()).at("rgb").get<perceptual::Color>())[2];
        for(int i=0;i<int(baseline.size());++i)
            if(selected(1,i))tones.push_back(perceptual::lch(baseline[i].at("rgb").get<perceptual::Color>(),referenceHue));
        const double applied=perceptual::sharedToneShift(tones,axis,requested);
        size_t index=0;bool changed=false;
        for(int i=0;i<int(baseline.size());++i)if(selected(1,i)){
            auto tone=tones[index++];
            tone[axis]+=applied;
            auto color=baseline[i];
            if(std::abs(applied)>1e-10){
                color["rgb"]=perceptual::fromLch(tone[0],tone[1],perceptual::hue(tone[2]));
                color["source"]="userStop";
            }
            if(color!=stops[i]){stops[i]=std::move(color);changed=true;}
        }
        if(changed)paintChanged();
    }
    void drawBatchTone(float width){
        if(toneDrag.channel!=channel || toneDrag.selected!=selection[1])toneDrag={};
        constexpr float peaks[]={180.f,40.f,100.f};
        const char* labels[]={"色相","色度","明度"};
        const char* ids[]={"##gradient-tone-h","##gradient-tone-c","##gradient-tone-l"};
        const float labelWidth=ImGui::CalcTextSize("色相 +180.0°").x+menuDenseGap*scale;
        for(int row=0;row<3;++row){
            float value=toneDrag.row==row?toneDrag.value:0.f;
            char label[64];std::snprintf(label,sizeof(label),row==0?"%s %+.1f°":"%s %+.1f%%",labels[row],value);
            const auto field=ImGui::GetID(ids[row]);
            ImGui::SetNextItemWidth(width);
            ImRect rail;
            const bool changed=MenuControls::labeledSliderRail(label,ids[row],value,peaks[row],"%.1f",
                ImGuiSliderFlags_AlwaysClamp,menuGradientBarHeight*scale,labelWidth,rail,-peaks[row]);
            if(changed){
                if(toneDrag.row!=row)toneDrag={track(1),selection[1],channel,row,0.f};
                toneDrag.value=value;
                adjustTones(toneDrag.baseline,2-row,row==0?value:value/100.);
            }
            if(toneDrag.row==row && ImGui::GetActiveID()!=field)toneDrag={};
        }
    }
    void colorPicker(float width){
        auto& stops=track(1);
        const int index=colorTarget();
        Json rgb=stops[index<0?0:index].at("rgb");
        const auto identity=std::to_string(channel)+":"+std::to_string(index);
        ImGui::BeginDisabled(index<0);
        if(drawPerceptualPicker(picker,rgb,width,identity) && index>=0)applyRgb(rgb);
        if(picker.hoverPart>=0 && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            MenuControls::tip(perceptualPickerTips[picker.hoverPart],scale);
        ImGui::EndDisabled();
        if(!docked()){
            if(index<0){MenuTextStyle text(MenuTextRole::Secondary);ImGui::TextDisabled("选择色标后调色");}
            else ImGui::Dummy({0,0});
        }
    }
    void opacityPicker(float width){
        const auto at=ImGui::GetCursorScreenPos();
        const float height=perceptualSquareSide(width);
        ImGui::InvisibleButton("##gradient-opacity-picker",{width,height});
        auto* draw=ImGui::GetWindowDrawList();
        const ImVec2 bottom{at.x+width,at.y+height};
        const float rounding=ImGui::GetStyle().FrameRounding;
        ImGui::RenderColorRectWithAlphaCheckerboard(draw,at,bottom,0,2*menuPanelGap*scale,{0,0},rounding);
        const int first=draw->VtxBuffer.Size;
        draw->AddRectFilled(at,bottom,ImGui::GetColorU32(IM_COL32_WHITE),rounding);
        for(int i=first;i<draw->VtxBuffer.Size;++i){
            auto& vertex=draw->VtxBuffer[i];
            const float opacity=std::clamp((vertex.pos.x-at.x)/width,0.f,1.f);
            vertex.col=(vertex.col & ~IM_COL32_A_MASK) |
                (ImU32(std::lround((vertex.col>>IM_COL32_A_SHIFT)*opacity))<<IM_COL32_A_SHIFT);
        }
        if(ImGui::IsItemActive() && ImGui::IsMouseDown(0)){
            const double value=std::clamp(double((ImGui::GetIO().MousePos.x-at.x)/width),0.,1.)*100;
            for(int i=0;i<int(track(0).size());++i)if(selected(0,i) && track(0)[i]["opacity"]!=value){
                track(0)[i]["opacity"]=value;paintChanged();
            }
        }
        for(int mark:{0,50,100}){
            const float x=at.x+width*mark/100;
            draw->AddLine({x,bottom.y-2*menuCompactGap*scale},{x,bottom.y},ImGui::GetColorU32(ImGuiCol_TextDisabled),scale);
        }
        for(int i=0;i<int(track(0).size());++i)if(selected(0,i)){
            const float x=at.x+width*track(0)[i]["opacity"].get<float>()/100;
            draw->AddLine({x,at.y},{x,at.y+height},IM_COL32_BLACK,4*scale);
            draw->AddLine({x,at.y},{x,at.y+height},IM_COL32_WHITE,3*scale);
            draw->AddLine({x,at.y},{x,at.y+height},ImGui::GetColorU32(ImGuiCol_CheckMark),2*scale);
        }
        draw->AddRect(at,bottom,ImGui::GetColorU32(ImGuiCol_Border),rounding,0,scale);
        opacityValue();
    }
    void hexField(float width){
        const int index=colorTarget();if(index<0)return;
        const auto& rgb=track(1)[index].at("rgb");auto value=shapeHex(rgb);
        const float side=ImGui::GetFrameHeight(),spacing=ImGui::GetStyle().ItemSpacing.x;
        const auto& base=(baseDraft.is_object()?baseDraft:draft).at(channel==0?"fill":"stroke");
        const auto& node=track(1)[index];
        Json initial=sample(base.at("stops"),1,node.at("location").get<int>(),base.value("method",std::string("classic")));
        if(node.contains("origin"))for(const auto& saved:base.at("stops"))
            if(saved.contains("origin") && saved.at("origin")==node.at("origin")){initial=saved;break;}
        const auto at=ImGui::GetCursorScreenPos();ImGui::Dummy({side,side});auto* draw=ImGui::GetWindowDrawList();
        draw->AddRectFilled(at,{at.x+side*.5f,at.y+side},swatch(initial,ImGui::GetColorU32(ImGuiCol_Text)));
        draw->AddRectFilled({at.x+side*.5f,at.y},{at.x+side,at.y+side},swatch(node,ImGui::GetColorU32(ImGuiCol_Text)));
        draw->AddRect(at,{at.x+side,at.y+side},ImGui::GetColorU32(ImGuiCol_Border));
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("左为原色，右为当前色",scale);
        ImGui::SameLine();width-=side+spacing;
        const auto id=ImGui::GetID("##gradient-hex");
        if(hexIndex!=index || hexChannel!=channel || ImGui::GetActiveID()!=id){
            std::snprintf(hexBuffer,sizeof(hexBuffer),"%s",value.c_str());hexIndex=index;hexChannel=channel;
        }
        const float iconSide=menuShortcutHeight*scale;
        MenuControls::input("##gradient-hex","#RRGGBB",hexBuffer,sizeof(hexBuffer),MenuControls::Emphasis::Neutral,
            std::max(1.f,width-2*(iconSide+spacing)));
        Json parsed;
        if(ImGui::IsItemEdited() && parseShapeHex(hexBuffer,parsed) && parsed!=rgb)applyRgb(parsed);
        if(ImGui::IsItemActive() && !parseShapeHex(hexBuffer,parsed))MenuControls::tip("输入六位十六进制颜色",scale);
        ImGui::SameLine(0,spacing);
        if(MenuControls::iconButton("##copy-hex",16,scale,true,0,false,"复制当前色标 Hex 色值"))copyShapeHex(rgb);
        ImGui::SameLine(0,spacing);
        if(MenuControls::iconButton("##paste-hex",17,scale,true,0,false,"粘贴 Hex 色值到当前色标")){
            const char* text=ImGui::GetClipboardText();
            if(text && parseShapeHex(text,parsed))applyRgb(parsed);
            else showNotice("剪贴板需要六位十六进制颜色");
        }
    }
    void colorValues(){
        const auto& first=track(1).front();const bool native=first.contains("native");
        const std::string model=native?first.at("native").at("model").get<std::string>():"rgb";
        const char* const rgb[]={"R","G","B"},*const cmyk[]={"C","M","Y","K"},*const lab[]={"L*","a*","b*"},*const gray[]={"灰度"};
        const auto names=model=="cmyk"?cmyk:model=="lab"?lab:model=="gray"?gray:rgb;
        const int count=model=="cmyk"?4:model=="gray"?1:3;
        if(ImGui::BeginTable("##gradient-color-values",count,ImGuiTableFlags_NoSavedSettings|ImGuiTableFlags_SizingStretchSame)){
            ImGui::TableNextRow();
            for(int i=0;i<count;++i){
                ImGui::TableSetColumnIndex(i);
                const std::string id=std::string("##")+names[i];
                const std::string format=std::string(names[i])+(native?" %.2f":" %.0f");
                selectionValue(id.c_str(),1,model=="lab" && i>0?-128:0,!native?255:model=="lab" && i>0?127:100,.25f,format.c_str(),
                    [=](const Json& stop){return (native?stop.at("native").at("values"):stop.at("rgb"))[i].get<double>();},
                    [this,native,i](Json& stop,double value){if(native)stop["native"]["values"][i]=value;else stop["rgb"][i]=int(std::lround(value));if(!mapMode())stop["source"]="userStop";});
            }
            ImGui::EndTable();
        }
    }
    void drawMapControls(bool canEdit,HWND editor) {
        const auto header=ImGui::GetCursorScreenPos();
        const float closeX=header.x+ImGui::GetContentRegionAvail().x-menuShortcutHeight*scale;
        MenuControls::detailLine("渐变映射",scale);
        ImGui::SetCursorScreenPos({closeX,header.y});
        if(MenuControls::iconButton("关闭并保留草稿",41,scale,true))finish(false);
        ImGui::SetCursorScreenPos({closeX-2*menuPanelGap*scale-ImGui::CalcTextSize("应用").x-2*ImGui::GetStyle().FramePadding.x,header.y});
        ImGui::BeginDisabled(!canEdit);
        const auto& io=ImGui::GetIO();
        const bool idle=GetForegroundWindow()==editor && !ImGui::IsAnyItemActive() && !io.WantTextInput &&
            !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId);
        if(MenuControls::primaryButton("应用") || (idle && !io.KeyMods &&
                (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false))))finish(true);
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos({header.x,header.y+ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.y});
        MenuControls::detailLine("输入影调",scale);
        const float width=ImGui::GetContentRegionAvail().x,height=ImGui::GetFrameHeight()*.55f;
        auto* draw=ImGui::GetWindowDrawList();
        const auto tone=ImGui::GetCursorScreenPos();
        ImGui::Dummy({width,height});
        draw->AddRectFilledMultiColor(tone,{tone.x+width,tone.y+height},IM_COL32_BLACK,IM_COL32_WHITE,IM_COL32_WHITE,IM_COL32_BLACK);
        const auto border=ImGui::GetColorU32(ImGuiCol_Border);
        draw->AddRect(tone,{tone.x+width,tone.y+height},border);
        MenuControls::detailLine("映射颜色",scale);
        const auto mapped=ImGui::GetCursorScreenPos();
        ImGui::Dummy({width,height});
        const bool reversed=paint().value("reverse",false);
        const Json noOpacity=Json::array();
        const auto& colors=track(1);
        constexpr int segments=32;
        const auto sampleMap=[&](int i){return rampColor(colors,noOpacity,float(reversed?segments-i:i)*end/segments);};
        auto left=sampleMap(0);
        for(int i=0;i<segments;++i){
            const auto right=sampleMap(i+1);
            draw->AddRectFilledMultiColor({mapped.x+width*i/segments,mapped.y},
                {mapped.x+width*(i+1)/segments,mapped.y+height},left,right,right,left);
            left=right;
        }
        draw->AddRect(mapped,{mapped.x+width,mapped.y+height},border);
        ImGui::BeginDisabled(!canEdit);
        const char* labels[]={"暗部色标","亮部色标"};
        int endpoint=reversed?1-mapEndpoint:mapEndpoint;
        if(MenuControls::segments("##map-endpoint",labels,endpoint,scale,true))selectMapEndpoint(reversed?1-endpoint:endpoint);
        if(idle && io.KeyCtrl && !io.KeyAlt && !io.KeySuper){
            if(ImGui::IsKeyPressed(ImGuiKey_Z,false))undoDraft(io.KeyShift?1:-1);
            if(!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Y,false))undoDraft(1);
        }
        ImGui::EndDisabled();
        MenuControls::detailLine(phase=="error"?message.c_str():"应用后更新 Photoshop",scale,0,phase=="error");
    }
    void draw(bool checkLayout=false,bool viewBlocked=false,bool loading=false,bool awaitingPointer=false,HWND editor=window){
        moveGrip={};
        colorRailBounds=applyBounds={};
        styleRowBounds={};
        const bool canEdit=editable() && !viewBlocked;
        auto* viewport=ImGui::GetMainViewport();
        const ImVec2 origin=viewport->Pos;
        const RECT frame{0,0,LONG(viewport->Size.x),LONG(viewport->Size.y)};
        const UINT dpi=std::lround(96*scale);
        auto timelineRect=docked() || loading?dockTimeline(frame,dpi,loading):frame;
        const LONG styles=overlay && !loading && ready() && !overlayStack.empty()?styleListWidth(timelineRect,dpi):0;
        const bool naming=renameOverlay>=0;
        const LONG stylesLeft=timelineRect.left;
        if(styles)timelineRect.left+=styles+MulDiv(int(menuPanelGap),dpi,96);
        const auto pickerRect=dockPicker(frame,dpi);
        constexpr ImGuiWindowFlags flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|
            ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse;
        const ImVec2 at{origin.x+timelineRect.left,origin.y+timelineRect.top};
        const ImVec2 size{float(timelineRect.right-timelineRect.left),float(timelineRect.bottom-timelineRect.top)};
        MenuControls::PanelStyle style(scale,true,viewBlocked && editable());
        if(styles){
            const ImVec2 listAt{origin.x+stylesLeft,at.y};
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(listAt);
            ImGui::SetNextWindowSize({float(styles),size.y});
            ImGui::Begin("##gradient-styles",nullptr,flags);
            MenuControls::panelFrame(ImGui::GetBackgroundDrawList(viewport),listAt,{listAt.x+styles,at.y+size.y},scale);
            styleRows(canEdit);
            ImGui::End();
        }
        ImGui::SetNextWindowViewport(viewport->ID);
        ImGui::SetNextWindowPos(at);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("##gradient-dock",nullptr,flags);
        if(loading || (ready() && !docked())){
            MenuControls::panelFrame(ImGui::GetBackgroundDrawList(viewport),at,{at.x+size.x,at.y+size.y},scale);
            if(loading && !awaitingPointer){
                const auto pos=ImGui::GetCursorScreenPos();const float radius=menuCompactGap*scale;
                activity::draw(ImGui::GetWindowDrawList(),{pos.x+radius,pos.y+ImGui::GetTextLineHeight()*.5f},radius,scale,
                    ImGui::GetColorU32(ImGuiCol_Border),ImGui::GetColorU32(ImGuiCol_CheckMark),GetTickCount64());
                ImGui::SetCursorPosX(ImGui::GetCursorPosX()+2*radius+menuPanelGap*scale);
            }
            if(awaitingPointer){
                invitationBounds=timelineRect;
                if(invitation=="split" || invitation=="style"){
                    const int rows=invitation=="split"?2:1;
                    const float step=size.y/rows;
                    auto* draw=ImGui::GetWindowDrawList();
                    if(rows==2)draw->AddLine({at.x,at.y+step},{at.x+size.x,at.y+step},ImGui::GetColorU32(ImGuiCol_Border),scale);
                    for(int i=0;i<rows;++i){
                        MenuTextStyle text(MenuTextRole::Secondary);
                        const char* label=i==rows-1?"图层样式 · 移入编辑渐变叠加":"填充 · 移入编辑渐变";
                        ImGui::SetCursorScreenPos({at.x+menuPanelGap*scale,at.y+step*(i+.5f)-menuControlHeight*scale*.5f});
                        const float width=ImGui::CalcTextSize(label).x+2*menuPanelGap*scale;
                        MenuControls::countLabel(label,width,scale);
                        const auto& swatch=i==rows-1?offeredStyle:offeredPaint;
                        if(!swatch.is_object() || !swatch.contains("stops"))continue;
                        const auto& colors=swatch.at("stops");
                        if(colors.empty() || !std::all_of(colors.begin(),colors.end(),[](const Json& c){return c.contains("rgb");}))continue;
                        const float x=at.x+width+3*menuPanelGap*scale,y=at.y+step*(i+.5f);
                        const float w=at.x+size.x-menuPanelGap*scale-x,h=menuPanelGap*scale;
                        if(w<=0)continue;
                        std::array<ImU32,129> samples{};
                        offerRamp(samples,swatch);
                        for(int j=1;j<=128;++j){
                            draw->AddRectFilledMultiColor({x+w*(j-1)/128,y-h},{x+w*j/128,y+h},
                                samples[j-1],samples[j],samples[j],samples[j-1]);
                        }
                    }
                    ImGui::End();return;
                }
                MenuTextStyle text(MenuTextRole::Secondary);
                if(invitation=="convert"){
                    const auto pos=ImGui::GetCursorScreenPos();
                    const float h=menuControlHeight*scale;
                    const char* addLabel="转为图层样式";
                    const float w=MenuControls::iconTextButtonWidth(addLabel,scale,false);
                    auto* draw=ImGui::GetWindowDrawList();
                    MenuControls::surface(draw,pos,{pos.x+w,pos.y+h},scale,false);
                    MenuControls::outline(draw,pos,{pos.x+w,pos.y+h},scale);
                    const float pad=menuControlTextInset*scale,glyph=figmaBasicIconSize*scale,gap=menuCompactGap*scale;
                    const auto textSize=ImGui::CalcTextSize(addLabel);
                    const auto ink=ImGui::GetColorU32(ImGuiCol_Text);
                    MenuControls::drawControlIcon(draw,125,{pos.x+pad,pos.y+(h-glyph)*.5f},glyph,ink,ImGui::GetColorU32(ImGuiCol_Button));
                    draw->AddText({pos.x+pad+glyph+gap,pos.y+(h-textSize.y)*.5f},ink,addLabel);
                    plusBounds={LONG(pos.x-origin.x),LONG(pos.y-origin.y),LONG(pos.x-origin.x+w),LONG(pos.y-origin.y+h)};
                    ImGui::SetCursorScreenPos({pos.x+w+menuPanelGap*scale,pos.y});
                }
                const char* label=invitation=="convert"?"移入编辑填充渐变":"移入编辑渐变";
                MenuControls::countLabel(label,ImGui::CalcTextSize(label).x+2*menuPanelGap*scale,scale);
            }else MenuControls::detailLine("正在核对 Photoshop 画布…",scale);
            if(ready()){
                // The validated draft can arrive one or more frames before the
                // canvas view. Keep the rail painted and read-only across that gap.
                timeline(scale,false);
            }else if(loading && offeredPaint.is_object()){
                embeddedPaint=&offeredPaint;
                timeline(scale,false);
                embeddedPaint=nullptr;
            }
            if(!awaitingPointer && MenuControls::button("关闭",scale,true))PostMessageW(window,WM_CLOSE,0,0);
            ImGui::End();return;
        }
        if(!ready()){ImGui::End();return;}
        MenuControls::panelFrame(ImGui::GetBackgroundDrawList(viewport),at,{at.x+size.x,at.y+size.y},scale);
        if(mapMode())drawMapControls(canEdit,editor);
        else {
            const auto header=ImGui::GetCursorScreenPos();
            const float side=menuShortcutHeight*scale,closeX=header.x+ImGui::GetContentRegionAvail().x-side;
            const auto actions=ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({closeX,header.y});
            if(MenuControls::iconButton("关闭并保留草稿",41,scale,true))finish(false);
            ImGui::SetCursorScreenPos({closeX-menuDenseGap*scale-ImGui::CalcTextSize("应用").x-2*ImGui::GetStyle().FramePadding.x,header.y});
            if(!naming && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())finish(false);
            ImGui::BeginDisabled(!canEdit);
            const auto& keys=ImGui::GetIO();
            const bool enter=overlay && canEdit && !naming && GetForegroundWindow()==window && !viewWaiting &&
                gesture==none && !ImGui::IsAnyItemActive() && !keys.WantTextInput && !keys.KeyMods &&
                !GradientNavigation::sampling(window) && !GradientNavigation::held() && !GetCapture() &&
                !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) &&
                (ImGui::IsKeyPressed(ImGuiKey_Enter,false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false));
            if(MenuControls::primaryButton("应用") || enter)finish(true);
            const auto applyMin=ImGui::GetItemRectMin(),applyMax=ImGui::GetItemRectMax();
            applyBounds={LONG(applyMin.x-origin.x),LONG(applyMin.y-origin.y),
                LONG(applyMax.x-origin.x),LONG(applyMax.y-origin.y)};
            const float applyLeft=ImGui::GetItemRectMin().x;
            const float copyLeft=clipboardButtons(scale,applyLeft,header.y,{at,{at.x+size.x,at.y+size.y}},window);
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(actions);
            ImGui::BeginDisabled(!canEdit);
            types();
            const auto timelineZoom=[&]{
                char fit[16];std::snprintf(fit,sizeof(fit),"%.0f%%",end*100.f/span);
                MenuControls::shortcutIconStrip<3>("##gradient-zoom",scale,[&](int i){
                    if(i==0)return MenuControls::ShortcutStripItem{"##zoom-out",75,nullptr,"缩小时间轴视图（不影响画布渐变范围）",false,span<end-.5f};
                    if(i==1)return MenuControls::ShortcutStripItem{"##zoom-fit",-1,fit,"点击恢复时间轴全览 100%",false,true,36.f};
                    return MenuControls::ShortcutStripItem{"##zoom-in",76,nullptr,"放大时间轴视图（便于精细调整色标）",false,span>minSpan+.5f};
                },[&](int i){
                    if(i==1){start=0;span=end;}
                    else zoom(i==0?1.f/1.5f:1.5f,.5f);
                });
            };
            const bool bothChannels=draft["fill"]["kind"]=="gradient" && draft["stroke"]["kind"]=="gradient";
            const auto channels=[&]{
                MenuControls::shortcutIconStrip<2>("##gradient-channel",scale,[&](int i){
                    return MenuControls::ShortcutStripItem{i==0?"##ch-fill":"##ch-stroke",i==0?11:12,nullptr,
                        i==0?"编辑填充渐变":"编辑描边渐变",channel==i,true};
                },[&](int i){
                    if(channel!=i){channel=i;selection={};anchorLane=primaryColor=-1;gesture=none;refreshBar=true;}
                },22.f);
            };
            if(bothChannels){ImGui::SameLine(0,menuPanelGap*scale);channels();}
            ImGui::SameLine(0,menuPanelGap*scale);
            const char* displayModes[]={"时间轴","参数"};int mode=showParameters?1:0;
            if(MenuControls::segments("##gradient-display",displayModes,mode,scale,true))showParameters=mode==1;
            if(checkLayout && ImGui::GetItemRectMax().x+menuCompactGap*scale>=copyLeft)
                throw std::runtime_error("Gradient clipboard overlaps the type and parameters controls");
            moveGrip={LONG(ImGui::GetItemRectMax().x-origin.x+menuPanelGap*scale),LONG(header.y-origin.y),
                LONG(copyLeft-origin.x-menuPanelGap*scale),LONG(ImGui::GetItemRectMax().y-origin.y)};
            if(moveGrip.right>moveGrip.left+8*scale){
                const float x=origin.x+(moveGrip.left+moveGrip.right)*.5f,y=origin.y+(moveGrip.top+moveGrip.bottom)*.5f;
                for(int row=-1;row<=1;++row)for(int col:{-1,1})
                    ImGui::GetWindowDrawList()->AddCircleFilled({x+col*2*scale,y+row*3*scale},scale,ImGui::GetColorU32(ImGuiCol_TextDisabled));
            }
            if(!showParameters){
                const auto& style=paint().at("options").at("style");
                const bool hasAngle=style!="radial",hasScale=style!="angle";
                const float dense=menuDenseGap*scale,panelGap=menuPanelGap*scale;
                const float numW=68.f;
                const float labelWidth=ImGui::CalcTextSize("范围").x+dense;
                const float rightEdge=closeX+side;
                const float angleGroupW=hasAngle?(side+dense+numW*scale):0.f;
                const float scaleGroupW=hasScale?(labelWidth+numW*scale+dense+side):0.f;
                const float controlsX=rightEdge-angleGroupW-(hasAngle && hasScale?panelGap:0.f)-scaleGroupW;
                const bool stacked=overlays.size()>1 || !overlayStack.empty();
                const auto quickTools=[&](bool full){
                    auto& opts=paint()["options"];
                    const bool rev=opts.value("reverse",false);
                    if(full){
                        MenuControls::shortcutIconStrip<4>("##gradient-quick",scale,[&](int i){
                            if(i==0)return MenuControls::ShortcutStripItem{"##q-rev",115,nullptr,rev?"已启用反向渐变（点击关闭）":"反向渐变方向",rev,true};
                            if(i==1)return MenuControls::ShortcutStripItem{"##q-dist",116,nullptr,canDistributeStops()?"等距分布色标":"等距分布（至少需要 3 个节点）",false,canDistributeStops()};
                            if(i==2)return MenuControls::ShortcutStripItem{"##q-fade",117,nullptr,"切换透明淡出（100% → 0%）",false,true};
                            return MenuControls::ShortcutStripItem{"##q-mid",118,nullptr,hasCustomMidpoint()?"重置中点为 50%":"中点均为默认 50%",false,hasCustomMidpoint()};
                        },[&](int i){
                            if(i==0){opts["reverse"]=!rev;paintChanged();}
                            else if(i==1)distributeStops();
                            else if(i==2)fadeOpacity();
                            else resetMidpoints();
                        });
                    }else{
                        MenuControls::shortcutIconStrip<2>("##gradient-quick-min",scale,[&](int i){
                            if(i==0)return MenuControls::ShortcutStripItem{"##q-rev",115,nullptr,rev?"已启用反向渐变（点击关闭）":"反向渐变方向",rev,true};
                            return MenuControls::ShortcutStripItem{"##q-mid",118,nullptr,hasCustomMidpoint()?"重置中点为 50%":"中点均为默认 50%",false,hasCustomMidpoint()};
                        },[&](int i){
                            if(i==0){opts["reverse"]=!rev;paintChanged();}
                            else resetMidpoints();
                        });
                    }
                };
                if(!stacked){
                    quickTools(true);
                    ImGui::SameLine(0,panelGap);
                    interpolationChoice("##timeline-method");
                }else{
                    bool placedLeft=false;
                    if(!styles){
                        const std::string slotLabel=std::to_string(overlayPosition()+1)+"/"+std::to_string(overlays.size());
                        if(!overlayStack.empty()){
                            if(MenuControls::iconTextButton((slotLabel+"##styles-toggle").c_str(),127,scale,true,
                                ImGui::IsPopupOpen("##styles-compact"),"展开渐变叠加列表（显隐 / 新增 / 排序 / 删除）"))
                                ImGui::OpenPopup("##styles-compact");
                            ImGui::SetNextWindowSize({stylesWidth*scale,size.y});
                            if(ImGui::BeginPopup("##styles-compact")){
                                styleRows(canEdit);
                                ImGui::EndPopup();
                            }
                        }else{
                            ImGui::BeginDisabled(!canEdit || !stackReady() || overlays.size()==1);
                            const int previous=overlayIndex;
                            if(MenuControls::iconTextButton((slotLabel+"##styles-next").c_str(),127,scale,true,false,
                                multiEdit?"点击切换渐变叠加，应用时一起保存各条修改":"点击切换可编辑的渐变叠加") && selectNextOverlay()){
                                std::cout<<Json{{"type","gradient.slot"},{"previous",previous},{"index",overlayIndex}}.dump()<<std::endl;
                            }
                            ImGui::EndDisabled();
                            if(canReorder && overlays.size()>1){
                                ImGui::SameLine(0,dense);
                                const int pos=overlayPosition();
                                MenuControls::shortcutIconStrip<2>("##legacy-order",scale,[&](int i){
                                    const int dest=pos+(i==0?-1:1);
                                    return MenuControls::ShortcutStripItem{i==0?"##up":"##down",i==0?9:10,nullptr,
                                        i==0?"上移当前叠加":"下移当前叠加",false,canEdit && stackReady() && dest>=0 && dest<int(overlays.size())};
                                },[&](int i){moveOverlay(i==0?-1:1);});
                            }
                        }
                        placedLeft=true;
                    }
                    if(!overlayStack.empty()){
                        if(placedLeft)ImGui::SameLine(0,dense);
                        overlayBlendAndOpacity(canEdit);
                        placedLeft=true;
                    }
                    if(placedLeft)ImGui::SameLine(0,panelGap);
                    const float leftRoom=controlsX-panelGap-ImGui::GetCursorScreenPos().x;
                    const bool fullTools=leftRoom>=4*side;
                    quickTools(fullTools);
                    const float methodW=std::max(54.f*scale,ImGui::CalcTextSize("感知").x+ImGui::GetFrameHeight()+2*ImGui::GetStyle().FramePadding.x);
                    if(fullTools && leftRoom>=4*side+panelGap+methodW){
                        ImGui::SameLine(0,panelGap);
                        interpolationChoice("##timeline-method");
                    }
                }
                if(checkLayout && ImGui::GetItemRectMax().x+panelGap>controlsX+1.f)
                    throw std::runtime_error("Gradient stop actions overlap the scale or angle controls");
                ImGui::SameLine(0,std::max(panelGap,controlsX-ImGui::GetItemRectMax().x));
                if(hasScale){
                    MenuControls::fieldLabel("范围",labelWidth);
                    scaleValue("##timeline-scale",numW);
                    scaleResetButton();
                    if(hasAngle)ImGui::SameLine(0,panelGap);
                }
                if(hasAngle){
                    direction();ImGui::SameLine(0,dense);
                    optionValue("##timeline-angle","angle",-360,360,.01f,"%.2f°",numW);
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                        MenuControls::tip("拖动或双击输入角度，按 Enter 确认",scale);
                }
                if(checkLayout && ImGui::GetItemRectMax().x>closeX+side+1.f)
                    throw std::runtime_error("Gradient dock toolbar overlaps its close button");
                ImGui::SetCursorPosY(ImGui::GetCursorPosY()+menuCompactGap*scale);
                timeline(scale);
                overview();
            }
            if(canEdit && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()){
                const auto& io=ImGui::GetIO();
                if(!io.WantTextInput && !io.KeyMods && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId) && ImGui::IsKeyPressed(ImGuiKey_Delete,false))remove();
                if(!io.WantTextInput && !io.KeyAlt && !io.KeySuper){
                    if(io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A,false))selectAll();
                    if(io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z,false))undoDraft(io.KeyShift?1:-1);
                    if(io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Y,false))undoDraft(1);
                    if(!io.KeyMods && ImGui::IsKeyPressed(ImGuiKey_Backslash,false))compare(true);
                }
                for(int sign:{-1,1})if((selection[0] || selection[1]) && ImGui::IsKeyPressed(sign<0?ImGuiKey_LeftArrow:ImGuiKey_RightArrow)){
                    const Json base=paint();const int delta=shift(base,sign*(io.KeyShift?41:4));if(delta)moveBy(base,delta);
                }
            }
            if(showParameters)parameters();
            ImGui::EndDisabled();
            {
                const ImRect dockArea{at,{at.x+size.x,at.y+size.y}};
                ImGui::BeginDisabled(!canEdit);
                if(PaintHistory::drawInlineStrip(paint(),scale,rampColor,10,2,16.f,&dockArea,true,(menuGradientHandleSize+menuPanelGap*2)*scale)){
                    selection={};primaryColor=anchorLane=anchorIndex=-1;gesture=none;picker.key.clear();
                    released=true;paintChanged();checkpoint();flush(true);
                }
                ImGui::EndDisabled();
            }
            // Keep the action row stationary even with fewer than two rows of presets.
            const float footerY=at.y+size.y-ImGui::GetStyle().WindowPadding.y-menuShortcutHeight*scale;
            ImGui::SetCursorScreenPos({header.x,std::max(ImGui::GetCursorScreenPos().y,footerY)});
            bool footerStarted=false;
            if(!showParameters){
                ImGui::BeginDisabled(!canEdit);
                timelineZoom();
                ImGui::EndDisabled();
                if(checkLayout && ImGui::GetItemRectMax().x+2*menuPanelGap*scale>=closeX)
                    throw std::runtime_error("Gradient timeline zoom exceeds footer");
                footerStarted=true;
            }
            if(footerStarted)ImGui::SameLine(0,menuPanelGap*scale);
            ImGui::BeginDisabled(!canEdit || !live);
            MenuControls::iconTextButton("对比##compare",120,scale,true,comparing,"按住或按 \\ 对比原图");
            if(ImGui::IsItemActivated())compare(true);
            if(ImGui::IsItemDeactivated())compare(false);
            ImGui::EndDisabled();
            ImGui::SameLine(0,menuDenseGap*scale);
            ImGui::BeginDisabled(!canEdit || draft==baseDraft);
            if(MenuControls::iconTextButton("还原##reset",121,scale,true,false,"还原到打开时的初始状态"))resetDraft();
            ImGui::EndDisabled();
            const auto hint=phase=="error"?message.c_str():fitArmed?"拖线拟合渐变 · Esc 取消":
                GradientNavigation::sampling(window)?"点击画布取色 · Esc 取消":
                viewBlocked?"等待 Photoshop 更新画布位置":GetTickCount64()<noticeUntil?noticeText.c_str():
                !live?"草稿模式 · Enter 应用到 Photoshop · Esc 取消":
                !handleHint.empty()?handleHint.c_str():"空格平移 · Z 缩放 · R 旋转 · Enter 应用 · Esc 取消";
            {
                MenuTextStyle secondary(MenuTextRole::Secondary);
                const float width=ImGui::CalcTextSize(hint).x;
                const float x=std::max(ImGui::GetItemRectMax().x+2*menuPanelGap*scale,closeX+side-width);
                ImGui::SetCursorScreenPos({x,ImGui::GetItemRectMin().y+std::max(0.f,(side-ImGui::GetTextLineHeight())*.5f)});
            }
            MenuControls::detailLine(hint,scale,0,phase=="error");
            if(checkLayout && (ImGui::GetCursorPosY()-ImGui::GetStyle().ItemSpacing.y+ImGui::GetStyle().WindowPadding.y>size.y ||
                ImGui::GetScrollMaxY()>0 || ImGui::GetScrollMaxX()>0))
                throw std::runtime_error("Gradient controls exceeded the minimum client size: bottom="+std::to_string(ImGui::GetCursorPosY())+
                    ", height="+std::to_string(size.y)+", scroll="+std::to_string(ImGui::GetScrollMaxX())+","+std::to_string(ImGui::GetScrollMaxY()));
        }
        ImGui::End();
        if(docked()){
            const ImVec2 pickerAt{origin.x+pickerRect.left,origin.y+pickerRect.top};
            const ImVec2 pickerSize{float(pickerRect.right-pickerRect.left),float(pickerRect.bottom-pickerRect.top)};
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(pickerAt);
            ImGui::SetNextWindowSize(pickerSize);
            ImGui::Begin("##gradient-docked-picker",nullptr,flags);
            MenuControls::panelFrame(ImGui::GetBackgroundDrawList(viewport),pickerAt,{pickerAt.x+pickerSize.x,pickerAt.y+pickerSize.y},scale);
            {
                ImGui::BeginDisabled(!canEdit);
                if(mapMode()){
                    colorPicker(pickerBodyWidth*scale);
                    colorValues();
                }
                else if(editingOpacity())opacityPicker(pickerBodyWidth*scale);
                else if(hasRgbPicker() && batchTone())drawBatchTone(pickerBodyWidth*scale);
                else if(hasRgbPicker())colorPicker(pickerBodyWidth*scale);
                if(!mapMode() && !editingOpacity()){colorValues();if(hasRgbPicker())hexField(pickerBodyWidth*scale);}
                ImGui::EndDisabled();
                if(checkLayout && (ImGui::GetCursorPosY()-ImGui::GetStyle().ItemSpacing.y+ImGui::GetStyle().WindowPadding.y>pickerSize.y ||
                    ImGui::GetScrollMaxY()>0 || ImGui::GetScrollMaxX()>0))
                    throw std::runtime_error("Docked gradient picker exceeded its bounds: bottom="+std::to_string(ImGui::GetCursorPosY())+
                        ", height="+std::to_string(pickerSize.y)+", scroll="+std::to_string(ImGui::GetScrollMaxX())+","+
                        std::to_string(ImGui::GetScrollMaxY())+", opacity="+std::to_string(editingOpacity()));
            }
            ImGui::End();
        }
        if(comparing && !(GetAsyncKeyState(VK_OEM_5)&0x8000) && !(GetAsyncKeyState(VK_LBUTTON)&0x8000))compare(false);
        if(canEdit){
            if(!(GetAsyncKeyState(VK_LBUTTON)&0x8000) && !ImGui::IsAnyItemActive())checkpoint();
            const bool up=ImGui::IsMouseReleased(ImGuiMouseButton_Left);
            if(up || !queuedNumericInput(*GImGui))flush(up);
        }
    }
};
