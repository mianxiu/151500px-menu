#pragma once

#include <charconv>

// State shared by the host frame loop, protocol, and Caps views.
static HWND window;
static void (*platformShowWindow)(ImGuiViewport*)=nullptr;
static void showPopupWindow(ImGuiViewport* viewport) {
    if (IsWindowVisible(window)) platformShowWindow(viewport);
}
static DWORD backendParent=0;
static ID3D11Device* device;
static ID3D11DeviceContext* context;
static std::string renderMode="cpu",activeRenderMode="",renderAdapter,benchmarkRenderMode="cpu";
static bool rendererDirty=false;
static bool benchmarkRenderCompletion=false,benchmarkMenuOnly=false;
static Json graphicsInfo(){return Json{{"requested",renderMode},{"active",activeRenderMode},{"adapter",renderAdapter}};}
static float pieFrameOpacity=0;
static bool running=true,opened=false,contextMode=false,focusSearch=false;
static bool allowed=false,capable=false,rightHide=false;
static std::string document="连接中…",notice,interactionError;
static int renderedHit=-1,pendingHit=-1;
static bool stabilityInspection=false,stabilityObserveBusy=false;
static int lastVisibleVertices=0;
static bool taskBusy=false,taskFailed=false,taskHasResult=false;
static bool maskPreviewStarted=false,shapeDraftOnly=false;
static bool busyFeedback=false;
static bool retainTypesetOnCompletion=false;
static bool showingTextProof();
// Only a Caps menu explicitly opened while a task was running requests wakeup.
// Ordinary submitted-action feedback keeps its existing close behavior.
static bool busyMenuWake=false;
static bool hoverReturnConfirmed=false;
static ULONGLONG feedbackStarted=0;
static ULONGLONG completionStarted=0;
static ULONGLONG taskStarted=0;
static std::string taskName,taskError,taskRecovery;
static std::string menuSyncPhase,menuSyncMessage;
static bool menuSyncRetryable=false;
static ULONGLONG menuOpenedAt=0;
static RECT menuSyncRetryBounds{};
static int taskQueueCount=0;
struct PreviewProgress {
    bool active=false;std::string stage,phase,operation;int done=0,total=0,frame=0;float displayed=0;
    ULONGLONG changedAt=0;
    void clear(){*this=PreviewProgress{};}
    void update(const Json& v){
        const auto next=v.value("stage",std::string());const int f=v.value("frame",0),n=v.value("total",0);
        if(stage!=next || frame!=f || total!=n)displayed=0;
        active=true;stage=next;phase=v.value("phase",std::string());operation=v.value("operation",std::string());frame=f;total=n;done=v.value("done",0);changedAt=GetTickCount64();
    }
    std::string label() const {
        std::string text=stage=="read"?"读取图层":stage=="write"?"写入调整":stage=="verify"?"核验图层":
            stage=="redraw"?"正在刷新画布":stage=="restore"?"正在恢复原值":stage=="restore-verify"?"核验恢复结果":
            stage=="restore-redraw"?"正在刷新恢复后的画布":stage=="cancel-wait"?"已请求取消 · 等待当前步骤返回":
            stage=="move"?"正在移动图层":stage=="latest"?"正在应用最新调整":stage=="commit"?"正在确认调整":stage=="ready"?"当前预览已更新":"正在准备预览";
        if(total>0)text+=" · "+std::to_string(done)+"/"+std::to_string(total);
        if(stage!="ready" && GetTickCount64()-changedAt>3000)text+=" · 等待 Photoshop";
        return operation.empty()?text:operation+" · "+text;
    }
    float advance(float dt){
        float actual=total>0?std::min(1.f,float(done)/total):0.f;
        displayed=std::min(actual,displayed+(actual-displayed)*std::min(1.f,dt/0.09f));return displayed;
    }
};
static PreviewProgress previewProgress;
static std::string taskStatus() {
    if(previewProgress.active && taskRecovery.empty())return previewProgress.label();
    if(maskPreviewStarted && !taskBusy)return "预览中：填充／描边／蒙版";
    if (!taskRecovery.empty()) return taskRecovery;
    if (taskBusy) return "执行中："+(taskName.empty()?std::string("Photoshop 操作"):taskName)+
        " · "+std::to_string((GetTickCount64()-taskStarted)/1000)+" 秒"+
        (taskQueueCount>0?" · 等待 "+std::to_string(taskQueueCount)+" 项":"");
    if(shapeDraftOnly)return "本地草稿 · 确认后生效（兼容模式）";
    if (taskHasResult && taskFailed && taskError.find("背景图层")!=std::string::npos)
        return "背景图层请先解锁，再设置标签";
    if (taskHasResult && taskFailed) return std::string("操作失败：")+
        (taskName.empty()?std::string("Photoshop 操作"):taskName);
    return "";
}
static void updateBusy(bool busy,bool queueReady=false,int queueCount=0) {
    if(stabilityInspection && !stabilityObserveBusy)busy=false;
    if (busy && !taskBusy) taskStarted=GetTickCount64();
    if (busy && window && IsWindowVisible(window) && !showingTextProof()) busyFeedback=true;
    if(!busy && taskBusy && taskHasResult && !taskFailed)completionStarted=GetTickCount64();
    taskBusy=busy;taskQueueCount=0;allowed=capable&&!busy;
}
static std::array<std::string,4> shortcuts={"CapsLock + A","CapsLock + C","CapsLock + W","CapsLock + S"};
static const char* actions[]={"select","color","moveToTop","moveToBottom"};
static const char* labels[]={"选择组内图层","橙色图层标签","移到顶部","移到底部"};
static const char* keywords[]={"select group layers","orange color tag","move top","move bottom"};
static char search[256]{};
static int selection=0;
static bool holdMode=false;
static bool holdFinished=false;
static bool completionReady() {
    return busyFeedback && !retainTypesetOnCompletion && !taskBusy && taskHasResult && !taskFailed && taskRecovery.empty() &&
        completionStarted && GetTickCount64()-completionStarted>=450;
}
static std::array<RECT,4> holdRows{};
static POINT holdOrigin{};
static bool holdMoved=false;
static ImVec2 pieCenter{};
static int pieAnchorX=-1;
static bool shapePanelRight=false;
static bool pieReady=false;
static bool pinned=false;
static bool capsTrigger=false;
static bool showHeldShortcuts(){return holdMode && capsTrigger && !pinned && !holdFinished;}
static LPARAM menuEpoch=0;
// An owned popup shares Photoshop's input queue. Keep the verified workspace
// for the dimension editor without making its mouse/keyboard depend on PS
// draining the same queue after an application switch.
struct DimensionWorkspace {
    HWND owner=nullptr;
    DWORD pid=0,thread=0;
    LPARAM epoch=0;
    HWND current() const {
        DWORD actual=0;
        if(!owner || epoch!=menuEpoch || GetWindowThreadProcessId(owner,&actual)!=thread || actual!=pid)return nullptr;
        wchar_t name[32]{};
        return GetClassNameW(owner,name,32) && !wcscmp(name,L"Photoshop")?owner:nullptr;
    }
    // PS can raise its workspace without activating it after a document
    // read. The detached editor then owns the keyboard but loses all hits.
    static bool coveredByWorkspace(HWND editor,HWND workspace){
        RECT a{},b{},overlap{};
        if(!workspace || !IsWindowVisible(workspace) || IsIconic(workspace) ||
           !IsWindowEnabled(workspace) || (GetWindowLongPtrW(workspace,GWL_EXSTYLE)&WS_EX_TOPMOST) ||
           !GetWindowRect(editor,&a) || !GetWindowRect(workspace,&b) ||
           !IntersectRect(&overlap,&a,&b))return false;
        HWND above=editor;
        for(int i=0;i<64 && (above=GetWindow(above,GW_HWNDPREV));++i)
            if(above==workspace)return true;
        return false;
    }
    bool repairOrder() const {
        if(GetFocus()!=window || GetCapture() || GetWindow(window,GW_OWNER) ||
           !IsWindowEnabled(window) || IsIconic(window) || !IsWindowVisible(window))return false;
        const HWND workspace=current();
        if(!coveredByWorkspace(window,workspace) || GetForegroundWindow()!=window ||
           GetFocus()!=window || current()!=workspace)return false;
        return SetWindowPos(window,HWND_TOP,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE;
    }
    void separate(){
        if(owner)return;
        // A hidden shortcut tip still has a cross-thread Photoshop owner.
        // Release it too or both input queues remain attached after detaching
        // the main window, and unprocessed PS input can stall the editor.
        ShortcutCornerTip::clear();
        owner=GetWindow(window,GW_OWNER);epoch=menuEpoch;
        thread=GetWindowThreadProcessId(owner,&pid);
        if(!owner || !thread || !current() ||
           !SetWindowLongPtrW(window,GWLP_HWNDPARENT,0) || GetWindow(window,GW_OWNER))
            *this={};
    }
    void restore(){
        if(!owner)return;
        if(current() && !GetWindow(window,GW_OWNER))
            SetWindowLongPtrW(window,GWLP_HWNDPARENT,reinterpret_cast<LONG_PTR>(owner));
        *this={};
    }
};
static DimensionWorkspace dimensionWorkspace;
static HWND menuWorkspace(){
    const auto owner=GetWindow(window,GW_OWNER);
    return owner?owner:dimensionWorkspace.current();
}
struct ShapeExpansion {
    LPARAM epoch=0;
    int entry=-1;
    RECT bounds{};
    bool left=false;
};
static ShapeExpansion shapeExpansion;
static ULONGLONG pieStarted=0;
static bool pieAnimating=false;
static bool frameDirty=true;
static ULONGLONG inputAnimationUntil=0;
// A queue can stay signalled across a desktop switch even after the pump
// finds no dispatchable messages. Limit only repeated wakes without a frame.
struct IdleQueueGuard {
    ULONGLONG start=0;
    unsigned count=0;
    bool burst(ULONGLONG now){
        if(!count || now-start>=32){start=now;count=1;return false;}
        return ++count>8;
    }
    void reset(){count=0;}
};
// Presentation-only timing: never participates in hover hits or dispatch.
struct HoverTipState {
    int shown=-1,group=-1,pending=-1;
    ULONGLONG pendingSince=0,lastSeen=0;
    void reset() {*this=HoverTipState{};}
    int update(int action,int family,ULONGLONG now,bool inGap,bool enabled) {
        if(!enabled) {reset();return -1;}
        if(action<0) {
            pending=-1;
            if(inGap && shown>=0 && now-lastSeen<=90)return shown;
            reset();return -1;
        }
        if(group!=family) {reset();group=family;}
        lastSeen=now;
        if(action==shown) {pending=action;pendingSince=now;return shown;}
        if(pending!=action) {pending=action;pendingSince=now;}
        if(now-pendingSince>=ULONGLONG(shown<0?150:60))shown=action;
        return shown;
    }
};
static HoverTipState hoverTip;
// Continuous backdrop and crossfaded text; no widgets or hit rectangles.
struct TipVisual {
    bool ready=false;int family=-1;
    ImVec4 bounds{},from{},to{};
    std::string text,previous;
    ULONGLONG began=0;
    float blend=1;
    void reset() {*this=TipVisual{};}
    void sample(ULONGLONG now) {
        if(!ready)return;
        const float t=std::clamp(float(now-began)/120.f,0.f,1.f);
        blend=1.f-(1.f-t)*(1.f-t)*(1.f-t);
        bounds={from.x+(to.x-from.x)*blend,from.y+(to.y-from.y)*blend,
            from.z+(to.z-from.z)*blend,from.w+(to.w-from.w)*blend};
        if(t>=1)previous.clear();
    }
    void update(const std::string& next,ImVec4 target,int nextFamily,ULONGLONG now) {
        sample(now);
        if(!ready || family!=nextFamily) {
            ready=true;family=nextFamily;bounds=from=to=target;
            text=next;previous.clear();began=now>=120?now-120:0;blend=1;
        } else if(next!=text || target.x!=to.x || target.y!=to.y || target.z!=to.z || target.w!=to.w) {
            from=bounds;to=target;previous=text;text=next;began=now;blend=0;
        }
    }
};
static TipVisual tipVisual;


static float ringAngle=0;
static bool ringAngleReady=false;
static float followAngle(float current,float desired,float seconds) {
    constexpr float tau=6.28318530718f;
    return current+std::remainder(desired-current,tau)*(1.f-std::exp(-std::max(0.f,seconds)/.032f));
}
static float previewAnimationMs=-1;
static float pieAnimation(float elapsedMs,bool reduced=false) {
    return reduced?1.f:std::clamp(elapsedMs/60.f,0.f,1.f);
}
struct LabelColor {const char* id;const char* name;ImU32 color;ImU32 disabled=0;};
static const std::array<LabelColor,12> defaultLabelColors={{{"none","无颜色 / 清除标签",IM_COL32(105,109,117,255)},
    {"red","红色",IM_COL32(224,91,88,255)},{"orange","橙色",IM_COL32(229,151,63,255)},
    {"yellowColor","黄色",IM_COL32(226,201,83,255)},{"grain","绿色",IM_COL32(110,176,99,255)},
    {"blue","蓝色",IM_COL32(88,144,213,255)},{"violet","紫色",IM_COL32(169,125,207,255)},
    {"gray","灰色",IM_COL32(169,172,180,255)},
    {"seafoam","海沫色",IM_COL32(93,171,164,255)},{"indigo","靛蓝",IM_COL32(112,111,188,255)},
    {"magenta","洋红",IM_COL32(189,91,157,255)},{"fuchsia","紫红",IM_COL32(211,120,184,255)}}};
static auto labelColors=defaultLabelColors;
static bool applyLabelColors(const Json& values) {
    labelColors=defaultLabelColors;
    if(!values.is_array() || (values.size()!=8 && values.size()!=12))return false;
    auto next=defaultLabelColors;
    for(size_t i=0;i<values.size();++i) {
        const auto& value=values[i];
        if(!value.is_object() || !value.contains("id") || !value["id"].is_string() || value["id"]!=next[i].id)return false;
        for(const char* field:{"rgb","disabled_rgb"}) {
            if(!value.contains(field)){if(std::string(field)=="disabled_rgb")continue;return false;}
            const auto& rgb=value[field];
            if(!rgb.is_array() || rgb.size()!=3)return false;
            for(const auto& channel:rgb)if(!channel.is_number_integer() || channel.get<int64_t>()<0 || channel.get<int64_t>()>255)return false;
            auto color=IM_COL32(rgb[0].get<int>(),rgb[1].get<int>(),rgb[2].get<int>(),255);
            if(std::string(field)=="rgb")next[i].color=color;else next[i].disabled=color;
        }
    }
    labelColors=next;return true;
}
static std::array<RECT,12> labelRows{};
static int labelCount=8;
static int labelColumns(){return 4;}
static int labelRowCount(){return labelCount/labelColumns();}
static int supportedLabelCount(const Json& ps) {
    if(const auto capabilities=ps.find("capabilities");capabilities!=ps.end()){
        const auto ready=ps.find("uxp_ready");
        if(!capabilities->is_object() || ready==ps.end() || !ready->is_boolean() || !ready->get<bool>())return 8;
        const auto extended=capabilities->find("extended_label_colors");
        return extended!=capabilities->end() && extended->is_boolean() && extended->get<bool>()?12:8;
    }
    // Older service status and recorded preview fixtures predate the matrix.
    int major=0,minor=0,patch=0;
    std::sscanf(ps.value("uxp_version",std::string()).c_str(),"%d.%d.%d",&major,&minor,&patch);
    return ps.value("uxp_ready",false) && ps.value("extended_label_colors",false) && (major>0 || minor>3 || minor==3 && patch>=79)?12:8;
}
static bool layerPixelPreviewReady(const Json& ps) {
    const auto ready=ps.find("uxp_ready");
    if(ready==ps.end() || !ready->is_boolean() || !ready->get<bool>())return false;
    if(const auto capabilities=ps.find("capabilities");capabilities!=ps.end()){
        if(!capabilities->is_object())return false;
        const auto available=capabilities->find("layer_pixel_preview");
        return available!=capabilities->end() && available->is_boolean() && available->get<bool>();
    }
    // Old status streams only publish the observed API. Require their proven transport floor.
    const auto available=ps.find("layer_preview_available"),version=ps.find("uxp_version");
    if(available==ps.end() || !available->is_boolean() || !available->get<bool>() ||
       version==ps.end() || !version->is_string())return false;
    const std::string_view text=version->get_ref<const std::string&>();
    constexpr std::string_view protocol="0.3.";
    if(text.substr(0,protocol.size())!=protocol)return false;
    const auto patchText=text.substr(protocol.size());
    unsigned patch=0;
    const auto end=patchText.data()+patchText.size();
    const auto parsed=std::from_chars(patchText.data(),end,patch);
    return parsed.ec==std::errc{} && parsed.ptr==end && patch>=70;
}
static constexpr int recentActionBase=16;
struct RecentPreset {std::string id,name,size,detail;bool available=true;};
static std::vector<RecentPreset> recentPresets,shownPresets;
static std::vector<RECT> recentRows;
static std::vector<std::string> recentTips;
static RECT recentPanelBounds{};
static std::string recentMessage="等待读取最近预设";
static bool recentReady=false;

// Backend resolves editor identity outside the hook and sends it synchronously
// before showing the popup: 0 generic, 1 canvas, 2 layers, 3 text input, 4 Home.
static int panelKind=0;
// Home is authorized by the fresh Win32 workspace/context check at popup
// preparation. COM can reject status reads while New Document is closing;
// that cached connection result must not disable the native Ctrl+N entry.
static bool homepageCapable=true;
static bool layerAware=false,layerBackground=false,layerLocked=false,layerCrossParents=false;
static unsigned layerMask=15;
static int layerKind=0,layerCount=0;
static bool textSourceLayer=false;
static bool tableSourceLayer=false;
static LPARAM gradientMapMenuEpoch=0;
static unsigned quickMask=0;
static constexpr int collapseQuickIndex=7;
static const std::array<const char*,8> quickActions={"layer.new","layer.solid","layer.group","adjustment.curves","adjustment.hueSaturation","adjustment.colorBalance","adjustment.blackWhite","collapseGroups"};
static const std::array<const char*,8> quickLabels={"新建空白图层","新建纯色填充图层","选中图层打组","新建曲线调整图层","新建色相饱和度调整图层","新建色彩平衡调整图层","新建黑白调整图层","折叠所在组"};
static std::array<RECT,quickActions.size()> quickRows{};
static std::array<RECT,11> capsRows{};
static const char* capsActions[]={"copyStyle","pasteStyle","editStyle","selectAbove","selectBelow","moveUp","moveDown","moveDocumentTop","moveDocumentBottom","convertSmartObjectsIndividually","convertSmartObject"};
static const char* capsKeys[]={"c","v","f","w","s","上移","下移","文档顶","文档底","多层智能对象","单层智能对象"};
static const char* capsLabels[]={"复制图层样式","粘贴图层样式","打开图层样式","单选上一个图层（Shift扩展多选）","单选下一个图层（Shift扩展多选）","上移一层","下移一层","移到文档顶部（移出当前组）","移到文档底部（移出当前组）","各自转为智能对象（一次撤销整批）","转换为一个智能对象（多选合并）"};
static bool capsReady=false;
static bool documentSortReady=false;
static bool individualSmartReady=false;
static bool layerSearchReady=false,textSplitReady=false,layerPreviewReady=false;
static RECT toolRow{},tableToolRow{},newTextToolRow{},dimensionToolRow{},arrangeToolRow{},gradientMapToolRow{};
static constexpr int tableToolAction=102;
static constexpr int gradientMapToolAction=104;
static constexpr int gradientStyleToolAction=105;
static constexpr int dimensionToolAction=106;
static constexpr int arrangeToolAction=107;
static RECT gradientStyleRow{},gradientStyleGroup{};
static constexpr int shapeToolFirst=72;
static constexpr std::array<const char*,6> shapeToolActions={"tool.rectangle","tool.ellipse","tool.triangle","tool.polygon","tool.line","tool.pen"};
static constexpr std::array<const char*,6> shapeToolLabels={"矩形工具","椭圆工具","三角形工具","多边形工具","直线工具","形状钢笔"};
static constexpr std::array<int,shapeToolActions.size()> shapeToolIcons={42,43,44,45,46,109};
static std::array<RECT,shapeToolActions.size()> shapeToolRows{};
static constexpr int canvasPieRightInset=int(menuQuickGroupOffset+shapeToolRows.size()*figmaDisplayIconWidth+menuShadow::extent);
static Json canvasPatterns=Json::array();
static bool shapeToolsReady=false,shapeStyleReady=false;
static bool canvasShapeEditing();
static bool menuToolsVisible();
static int capsCount() {return panelKind==2?9:5;}
static int capsBottomCount() {return 5;}

static constexpr float quickGroupGap=4;
static float quickGroupY(bool lower);
static const char* rowAction(int i) {return panelKind==4?"document.new":actions[i];}
static const char* rowLabel(int i) {return panelKind==4?"新建文档":i==2?"置顶":i==3?"置底":i==0 && layerAware && layerKind!=3?"选择相邻图层":labels[i];}
static const char* rowShortcut(int i) {return panelKind==4?"Ctrl + N":shortcuts[i].c_str();}
static bool inputFocused=false;
static bool supportsBusyWake() {return !inputFocused && (panelKind==1 || panelKind==2);}
static bool returnInputsIdle() {
    return supportsBusyWake() && !maskPreviewStarted &&
        !(GetAsyncKeyState(VK_CAPITAL)&0x8000) && !(GetAsyncKeyState(VK_LBUTTON)&0x8000) &&
        !(GetAsyncKeyState(VK_RBUTTON)&0x8000) && !(GetAsyncKeyState(VK_MBUTTON)&0x8000);
}
static bool canExecute() {return !menuToolsVisible() && !maskPreviewStarted && (panelKind==4?homepageCapable && !taskBusy:allowed) && !busyFeedback && !inputFocused && panelKind!=3;}
static bool menuLayerSyncWaiting() {
    return holdMode && panelKind==2 && layerAware && layerKind==0 && layerMask==0 && quickMask==0 &&
        canExecute() && taskRecovery.empty() && !holdFinished && !menuToolsVisible();
}
static bool hasTextToolTarget(){return layerAware && ((layerKind==4 && layerCount>=1 && layerCount<=64) || (layerKind==5 && textSourceLayer && layerCount==1));}
static bool gradientMapMenuTarget(){return gradientMapMenuEpoch!=0 && gradientMapMenuEpoch==menuEpoch &&
    panelKind==2 && capsReady && layerAware && layerKind==7 && layerCount==1 && !layerLocked && !layerBackground && canExecute();}
static const char* textToolLabel(){return layerKind==5?(tableSourceLayer?"编辑表格":"文字源"):(layerCount>1?"批量文字排版":"文字排版");}
static bool toolEnabled(int i) {return canExecute() && panelKind!=4 && (i==0?layerSearchReady:textSplitReady && hasTextToolTarget() && !layerLocked);}
static bool emptyCanvasReady=false,emptyCanvasSelection=false;
static bool shapeToolsVisible() {
    return panelKind==1 && shapeToolsReady && layerAware &&
        ((layerCount && layerKind) || (emptyCanvasReady && emptyCanvasSelection && !layerCount && !layerKind));
}
static bool shapeToolsEnabled() {return shapeToolsVisible() && canExecute();}
static bool capsEnabled(int i) {
    if(i==9 || i==10)return (i!=9 || layerCount>1) && (i==9 || !layerCrossParents) && individualSmartReady && capsReady && canExecute() && panelKind!=3 && panelKind!=4 && layerAware && layerCount && layerKind && !layerLocked && !layerBackground;
    if(i>=capsCount() || i>=7 && !documentSortReady)return false;
    if(!capsReady || !canExecute() || panelKind==4 || !layerAware || !layerCount || !layerKind)return false;
    if((i==0 || i==2) && layerCount!=1)return false;
    return !(i==1 || i==2 || i>=5) || (!layerLocked && !layerBackground && !layerCrossParents);
}

static bool rowEnabled(int i) {return !((panelKind==0 || panelKind==1) && i>=2) && canExecute() && (panelKind==4 || !layerAware || (layerMask & (1u<<i)));}
static bool quickEnabled(int i) {
    if(i==collapseQuickIndex && (panelKind!=2 || !layerCount || !layerKind))return false;
    return layerAware && panelKind!=4 && canExecute() && (quickMask & (1u<<i));
}
static std::string layerTitle() {
    const char* names[]={"图层识别待更新","背景图层","像素图层","图层组","文字图层","智能对象","形状／填充图层","调整图层","混合类型","其他图层"};
    std::string name=names[std::clamp(layerKind,0,9)];
    if(layerCount>1)name="多选 "+std::to_string(layerCount)+" · "+name;
    if(layerLocked)name+="（位置锁定）";
    return name;
}
static const char* panelTitle() {
    return panelKind==4?"Photoshop 首页":panelKind==1?"画布操作":panelKind==2?"图层操作":panelKind==3?"输入控件":"通用操作";
}
static bool rowVisible(int i) {return panelKind==4?i==0:panelKind!=3 && ((panelKind!=1 && panelKind!=0) || i<2);}
static float scale=1;
static std::string uiTheme="dark";
static bool shapeToolHit(int index,POINT point) {
    const auto& rect=shapeToolRows[index];
    return PtInRect(&rect,point) && (index==0 || point.x>=rect.left+scale) &&
        (index+1==int(shapeToolRows.size()) || point.x<rect.right-scale);
}
