#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <imm.h>
#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <shellapi.h>
#include <array>
#include <string>
#include <string_view>
#include <cstdlib>
#include <map>
#include <thread>
#include <iostream>
#include <memory>
#include <algorithm>
#include <cmath>
#include <vector>
#include <functional>
#include <sstream>
#include <regex>
#include <fstream>
#include <filesystem>
#include <chrono>
#include "vendor/json/json.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"
#include "MenuGlyphs.h"
#include "FigmaMenuIcons.h"
#include "StyledMenuIcons.h"
#include "MenuUiMetrics.h"
#include "GradientNavigation.h"
#include "InputContextTsf.h"
#include "CapsMenuKeys.h"
#include "MenuShadow.h"
static constexpr int pieRightInset=int(menuQuickGroupOffset+menuQuickGroupMaxCount*figmaDisplayIconWidth+menuShadow::extent);
static std::string uiFontSize="small";
static bool managerAppearance=false;
#include "MenuTypography.h"
static void requireText(const std::string& text);
#include "MenuControls.h"
#include "ActivityIndicator.h"

using Json=nlohmann::json;
#include "ManagerPanel.h"
#include "LegacyListGlyphs.h"
#include "GlyphOutlines.h"
#include "DiagnosticHint.h"
#include "IsolationHintPanel.h"
#include "ShortcutCornerTip.h"
#include "PreviewPendingHint.h"
#include "HostState.h"

#include "PerceptualPicker.h"
#include "PaintHistoryPanel.h"
static std::string shapeHex(const Json& rgb);
static bool parseShapeHex(const std::string& text,Json& rgb);
static void copyShapeHex(const Json& rgb);
#include "GradientPanel.h"
#include "GradientCanvasPanel.h"
#include "GradientLayerTint.h"
#include "LayerMovePanel.h"
#include "GradientHost.h"

static bool capsDividerAt(int i,POINT point) {
    if(i>=9)return layerCount>1 && (i==9?point.y<capsRows[i].top+scale:point.y>=capsRows[i].bottom-scale);
    const int first=i>=9?9:i>=7?7:panelKind==2 && i>=5?5:0;
    const int last=i>=9?10:i>=7?8:panelKind==2 && i>=5?6:capsBottomCount()-1;
    return ((i>first || panelKind==2 && i==5) && point.x<capsRows[i].left+scale) ||
           (i<last && point.x>=capsRows[i].right-scale);
}

static bool fontDirty=false;
static bool selfTest=false,selfTestAllowMissingIme=false;
static ImFontGlyphRangesBuilder requiredGlyphs;

static unsigned fontBuilds=0;
static void requireText(const std::string& text) {
    const char* p=text.c_str();
    while (*p) {
        unsigned int c=0;int n=ImTextCharFromUtf8(&c,p,nullptr);
        if (n<=0) break;p+=n;
        if (c<=IM_UNICODE_CODEPOINT_MAX && !requiredGlyphs.GetBit(c)) {
            requiredGlyphs.AddChar(static_cast<ImWchar>(c));
            if (selfTest || c>0xffff) fontDirty=true;
        }
    }
}
static void theme();
static ImU32 tint(ImGuiCol role) {return ImGui::GetColorU32(role);}
static bool knownTheme(const std::string& value) {
    return value=="light" || value=="light-gray" || value=="dark-gray" || value=="dark";
}
static unsigned renderedFrames=0;
static std::wstring preview;
static std::string previewKind="menu";
static int previewRecentHover=-1;
static int previewQuickHover=-1,previewActionHover=-1,previewCapsHover=-1,previewShapeHover=-1;
static bool previewOwningEditor=false,previewOrdinary=false,previewExitEditor=false;
static float previewShapeHeight=0;
static bool previewLifecycle=false;
static bool previewLive=false;
static bool previewShape=false;
static std::string previewTool;
static int previewTextTab=0;
static std::string previewProgressStage;
static std::wstring shapeBenchmarkOutput;
static std::vector<std::string> testedActions;
static Json testedMenuToolRequest;
static Json testedGradientOpen;
static size_t labelTestActionCount=0;
static ImVec2 bottomRow;
#include "HostProtocolOutput.h"

static std::string normalized(std::string value) {
    std::string result;
    for (unsigned char c:value) if (!isspace(c)) result+=static_cast<char>(tolower(c));
    return result;
}
static ImVec2 basicLabelExtent(int index);
static float basicTextOffset();
static void setOpacity(float opacity);
#include "ShapeColorEditor.h"
static void drawMenuRingBackground(ImDrawList* draw,ImVec2 center,float scale) {
    draw->AddCircle(center,15.5f*scale,tint(ImGuiCol_WindowBg),40,7*scale);
}
static void drawMenuRingDirection(ImDrawList* draw,ImVec2 center,float scale,POINT cursor,bool selected) {
    const float dx=float(cursor.x)-center.x,dy=float(cursor.y)-center.y;
    if(dx*dx+dy*dy<12*12*scale*scale)return;
    const float desired=atan2f(dy,dx);
    ringAngle=ringAngleReady?followAngle(ringAngle,desired,ImGui::GetIO().DeltaTime):desired;
    ringAngleReady=true;
    draw->PathArcTo(center,15.5f*scale,ringAngle-.785398f,ringAngle+.785398f,10);
    draw->PathStroke(tint(selected?ImGuiCol_CheckMark:ImGuiCol_PlotLines),0,7*scale);
}
static void drawMenuRingOutline(ImDrawList* draw,ImVec2 center,float scale) {
    const float radius=19*scale;
    menuShadow::draw(draw,{center.x-radius,center.y-radius},{center.x+radius,center.y+radius},radius,scale);
    draw->AddCircle(center,12*scale,tint(ImGuiCol_Border),40,scale);
    draw->AddCircle(center,radius,tint(ImGuiCol_Border),40,scale);
}
#include "PointerSeam.h"
#include "ClipboardChoicePanel.h"
static ClipboardChoicePanel clipboardChoice;
#include "GlobalSettingsPanel.h"
static GlobalSettingsPanel globalSettings;
static void publishCapsMenuKeys(bool enabled) {
    static bool published=false;
    if(enabled==published)return;
    if(enabled)published=SetPropW(window,capsMenuKeysProperty,window)!=FALSE;
    else {RemovePropW(window,capsMenuKeysProperty);published=false;}
}
static void updateCapsMenuKeys() {
    publishCapsMenuKeys(!gradientWindow && holdMode && !canvasShapeEditing() && !holdFinished && !clipboardChoice.waiting && !clipboardChoice.active &&
        !globalSettings.visible && !shapeEyedropActive && !gradientLaunching && !shapeEditor.dirty &&
        !stabilityInspection && panelKind!=4 && canExecute() && GImGui &&
        !ImGui::IsAnyItemActive() && !GImGui->IO.WantTextInput && !GImGui->PlatformImeData.WantTextInput &&
        GImGui->OpenPopupStack.empty());
}
static void stopGradientSample(){
    if(!GradientNavigation::sampling(window))return;
    RemovePropW(window,GradientNavigation::sampleProperty);
    gradientPanel.fitArmed=false;
    if(gradientPanel.message=="点击画布取色，Esc 取消")gradientPanel.message.clear();
}
static void sendMenuTool(const char* action,const Json& params) {
    if(stabilityInspection)return;
    if(selfTest){testedActions.emplace_back(action);if(std::strcmp(action,"menu.tools.request")==0)testedMenuToolRequest=params;return;}
    if(backendParent)AllowSetForegroundWindow(backendParent);
    std::cout<<Json{{"type","action"},{"action",action},{"session",menuEpoch},{"params",params}}.dump()<<std::endl;
}
#include "MenuToolsPanel.h"
static bool menuToolsVisible(){return menuTools.active || menuTools.opening;}
static bool showingTextProof(){return menuTools.active && menuTools.pending && menuTools.pendingAction=="text.proof";}
static bool matches(int i,const std::string& query) {
    std::string haystack=normalized(std::string(rowLabel(i))+" "+(panelKind==4?"新建 文档 new document create":keywords[i])+" "+rowShortcut(i));
    std::istringstream words(query);std::string word;
    while (words>>word) if (haystack.find(normalized(word))==std::string::npos) return false;
    return true;
}
#include "HostGraphics.h"
#include "CanvasShapePanel.h"
static bool canvasShapeEditing(){return canvasShape.active();}

static void resetMenu() {
    canvasShape={};
    if(window){
        RemovePropW(window,canvasShapeProperty);
        RemovePropW(window,shapeExitEpoch);
        RemovePropW(window,shapeExitMin);
        RemovePropW(window,shapeExitMax);
    }
    hoverTip.reset();tipVisual.reset();
    interactionError.clear();
    menuSyncPhase.clear();menuSyncMessage.clear();menuSyncRetryable=false;menuSyncRetryBounds={};
    busyFeedback=taskBusy;
    retainTypesetOnCompletion=false;
    feedbackStarted=0;
    renderedHit=pendingHit=-1;
    search[0]=0;selection=0;focusSearch=!contextMode;
    capsRows={};
    holdRows={};
    labelRows={};
    quickRows={};
    shapeToolRows={};
    toolRow={};tableToolRow={};newTextToolRow={};dimensionToolRow={};gradientMapToolRow={};menuTools.reset();
    recentRows.clear();
    pieReady=false;
    if (ImGui::GetCurrentContext()) { ImGui::GetCurrentContext()->OpenPopupStack.clear(); }
}
static void closePopups() {
    hoverTip.reset();tipVisual.reset();
    if (!ImGui::GetCurrentContext()) return;
    ImGui::GetCurrentContext()->OpenPopupStack.clear();
    // Destroy only secondary viewports. Their handles must be recreated when
    // the same submenu is opened again; preserve the main Win32 backend data.
    auto& platform=ImGui::GetPlatformIO();
    for (int i=1;i<platform.Viewports.Size;++i) {
        ImGui::DestroyPlatformWindow(static_cast<ImGuiViewportP*>(platform.Viewports[i]));
    }
}
static void finishPlatformFrame(bool present=true) {
    // This is mandatory for EVERY ended frame, even if ShowWindow hid the
    // main HWND during Present. Skipping it asserts on the next NewFrame.
    ImGui::UpdatePlatformWindows();
    // Keep the preheated PS sizes alive under the upstream baked-font cache.
    for(auto* cached:menuFonts)if(cached)cached->GetFontBaked(cached->LegacySize);
    if (present && IsWindowVisible(window)) ImGui::RenderPlatformWindowsDefault();
    if (!IsWindowVisible(window)) closePopups();
}
#include "SharedGradientOffer.h"
#include "HostProtocol.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
#include "CapsPieInput.h"

#include "HostWindow.h"

#include "HostTheme.h"
#include "HostFonts.h"

#include "HostManagerWindow.h"

#include "CapsPieView.h"

#include "HostDiagnostics.h"

// This test exits before creating a window, taking capture or connecting to Photoshop.
static bool editorColorSelfTest() {
    using Picker=EditorColorPicker;
    using RGB=Picker::RGB;
    const RGB known{0xa0,0x05,0xff};
    char canonical[8]{};
    Picker::format(canonical,known);
    if(std::string(canonical)!="#A005FF" || Picker::parse(canonical)!=known || Picker::parse("a005ff")!=known)return false;
    for(const auto* invalid:{"", "#000", " #123456", "#12345G", "1234567", "-12345"})
        if(Picker::parse(invalid))return false;

    Picker picker;
    for(int i=0;i<9;++i)picker.remember(RGB{i,0,0});
    if(picker.recentCount!=8 || picker.recent.front()[0]!=8 || picker.recent.back()[0]!=1)return false;
    picker.remember(RGB{3,0,0});
    const std::array<int,8> expected{3,8,7,6,5,4,2,1};
    for(int i=0;i<8;++i)if(picker.recent[i][0]!=expected[i])return false;
    const Picker::Target source{1,2,"rev1",{4,8}};
    auto staged=[&](){picker.sampleTarget=source;picker.sampled=known;picker.sampleFrame=5;};
    staged();
    auto other=source;other.id=2;
    if(picker.takeSample(other,true,6) || picker.takeSample(source,true,6)!=known || picker.takeSample(source,true,6))return false;
    for(int change=0;change<3;++change){
        auto updated=source;
        if(change==0)++updated.epoch;
        if(change==1)updated.revision="rev2";
        if(change==2)++updated.range[1];
        staged();
        if(picker.takeSample(updated,true,6) || picker.takeSample(source,true,6))return false;
    }
    staged();if(picker.takeSample(source,false,6) || picker.takeSample(source,true,6))return false;
    staged();if(picker.takeSample(source,true,7))return false;
    staged();picker.discard();
    return !picker.takeSample(source,true,6) && picker.recentCount==8;
}
#include "HostInteractionSelfTest.h"
#include "HostFrames.h"
#include "HostSurfaceTrial.h"
#include "HostMapPipeTrial.h"

static int runMenuHostImpl(int argc, wchar_t** argv) {
    // Report CRT assertions to overlay.log rather than a blocking OS dialog.
    _set_error_mode(_OUT_TO_STDERR);
    if(argv && argc==2 && std::wstring(argv[1])==L"--self-test-editor-color"){
        return editorColorSelfTest()?0:1;
    }
    if(argv && argc==2 && std::wstring_view(argv[1])==L"--legacy-list-glyphs"){
        const HRESULT apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if(FAILED(apartment))return 2;
        const int code=LegacyListGlyphs::run();
        CoUninitialize();return code;
    }
    if(argv && argc==2 && (std::wstring_view(argv[1])==L"--glyph-outlines" ||
                           std::wstring_view(argv[1])==L"--glyph-outlines-daemon")){
        const bool daemon=std::wstring_view(argv[1])==L"--glyph-outlines-daemon";
        const HRESULT apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if(FAILED(apartment))return 1;
        const int code=GlyphOutlines::run(daemon);
        CoUninitialize();return code;
    }
    std::wstring iconPath;DWORD parent=0;POINT testOrigin{100,100};bool managerWindow=false,sharedSurfaceTrial=false;
    std::string sharedMapPipeSession;
    for (int i=1;i<argc;++i) {
        std::wstring arg=argv[i];
        if (arg==L"--gradient-window") gradientWindow=true;
        else if (arg==L"--manager-window") managerWindow=true;
        else if (arg==L"--self-test-shared-surfaces") sharedSurfaceTrial=true;
        else if (arg==L"--shared-map-pipe"){
            if(i+1>=argc || !sharedMapPipeSession.empty()){return 2;}
            const std::wstring token=argv[++i];
            if(token.find_first_not_of(L"0123456789abcdef")!=std::wstring::npos || token.size()!=32){
                return 2;
            }
            sharedMapPipeSession.assign(token.begin(),token.end());
        }
        else if(i+1<argc && arg==L"--paint-history")PaintHistory::path=argv[++i];
        else if (i+1<argc && arg==L"--gradient-anchor") gradientAnchor=reinterpret_cast<HWND>(std::stoull(argv[++i]));
        else if (i+1<argc && arg==L"--gradient-owner") gradientOwner.hwnd=reinterpret_cast<HWND>(std::stoull(argv[++i]));
        else if (arg==L"--preview-lifecycle") previewLifecycle=true;
        else if (arg==L"--preview-live") previewLive=true;
        else if (arg==L"--self-test") selfTest=true;
        else if (arg==L"--self-test-allow-missing-ime") selfTestAllowMissingIme=true;
        else if (i+2<argc && arg==L"--self-test-origin") {
            testOrigin.x=std::stol(argv[++i]);testOrigin.y=std::stol(argv[++i]);
        }
        else if (arg==L"--benchmark-menu-only") benchmarkMenuOnly=true;
        else if (arg==L"--benchmark-no-menu-shadow") menuShadow::enabled=false;
        else if (arg==L"--benchmark-render-completion") benchmarkRenderCompletion=true;
        else if (i+1<argc && arg==L"--render-mode") {
            std::wstring value=argv[++i];std::string mode(value.begin(),value.end());
            if(mode=="auto" || mode=="gpu" || mode=="cpu")renderMode=benchmarkRenderMode=mode;
        }
        else if (i+1<argc && arg==L"--benchmark-shape-output") {shapeBenchmarkOutput=argv[++i];selfTest=true;}
        else if (i+1<argc && arg==L"--preview-output") preview=argv[++i];
        else if (i+1<argc && arg==L"--preview-kind") {
            std::wstring kind=argv[++i];previewKind=kind==L"context"?"context":kind==L"hold"?"hold":kind==L"busy"?"busy":"menu";
        }
        else if(i+1<argc && arg==L"--preview-text-tab") {std::wstring value=argv[++i];previewTextTab=value==L"replace"?1:value==L"tidy"?2:value==L"split"?3:value==L"list"?4:0;}
        else if(i+1<argc && arg==L"--preview-tool") {std::wstring value=argv[++i];if(value==L"search" || value==L"split")previewTool=std::string(value.begin(),value.end());}
        else if (i+1<argc && arg==L"--preview-theme") {
            std::wstring value=argv[++i];std::string name(value.begin(),value.end());
            if (knownTheme(name)) uiTheme=name;
        }
        else if (i+1<argc && arg==L"--preview-animation-ms") previewAnimationMs=std::stof(argv[++i]);
        else if (i+1<argc && arg==L"--preview-recent-hover") previewRecentHover=std::stoi(argv[++i]);
        else if (i+1<argc && arg==L"--preview-action-hover") previewActionHover=std::stoi(argv[++i]);
        else if (i+1<argc && arg==L"--preview-caps-hover") previewCapsHover=std::stoi(argv[++i]);
        else if (i+1<argc && arg==L"--preview-quick-hover") previewQuickHover=std::stoi(argv[++i]);
        else if (i+1<argc && arg==L"--preview-progress") previewProgressStage=std::filesystem::path(argv[++i]).u8string();
        else if (i+1<argc && arg==L"--preview-shape-hover") previewShapeHover=std::stoi(argv[++i]);
        else if (arg==L"--preview-owning-editor") previewOwningEditor=true;
        else if (arg==L"--preview-ordinary") previewOrdinary=true;
        else if (arg==L"--preview-exit-editor") previewExitEditor=true;
        else if (i+1<argc && arg==L"--preview-shape-height") previewShapeHeight=std::clamp(std::stof(argv[++i]),440.f,620.f);
        else if (i+1<argc && arg==L"--preview-shape") {
            std::ifstream source(std::filesystem::path(argv[++i]));Json data;source>>data;
            shapeEditor.prepare(data);previewShape=true;previewKind="hold";
            layerAware=true;layerKind=6;layerCount=shapeEditor.batchMask?shapeEditor.batchCount:1;layerMask=15;quickMask=127;panelKind=2;
        }
        else if (i+1<argc && arg==L"--preview-layer-context") {
            std::ifstream source(std::filesystem::path(argv[++i]));Json data;source>>data;
            if(data.contains("photoshop"))labelCount=supportedLabelCount(data.at("photoshop"));
            if(data.contains("label_colors"))applyLabelColors(data["label_colors"]);
            capsReady=data.value("caps_ready",false);
            individualSmartReady=data.value("individual_smart_ready",false);
            layerSearchReady=textSplitReady=data.value("tools_ready",false);
            shapeToolsReady=data.value("shape_tools_ready",false);
            layerAware=true;layerMask=data.value("mask",0);
            quickMask=data.value("quick_mask",0);
            const std::string kind=data.value("kind","unknown");
            const char* names[]={"unknown","background","pixel","group","text","smart","shape-fill","adjustment","mixed","other"};
            layerKind=0;for(int n=0;n<10;++n)if(kind==names[n])layerKind=n;
            layerCount=int(data.value("layer_ids",Json::array()).size());
            layerBackground=data.value("background",false);layerLocked=data.value("locked",false);
            layerCrossParents=!data.value("same_parent",true);
        }
        else if (i+1<argc && arg==L"--preview-font-size") {
            std::wstring value=argv[++i];
            if (value==L"small" || value==L"medium" || value==L"large") uiFontSize=std::string(value.begin(),value.end());
        }
        else if (i+1<argc && arg==L"--preview-panel") {
            std::wstring kind=argv[++i];panelKind=kind==L"canvas"?1:kind==L"layers"?2:kind==L"text"?3:kind==L"home"?4:0;
        }
        else if (i+1<argc && arg==L"--preview-recents") {
            std::ifstream source(std::filesystem::path(argv[++i]));Json data;source>>data;
            for(const auto& item:data.at("items")) {
                recentPresets.push_back({item.at("id"),item.at("name"),item.at("size"),item.at("detail")});
                requireText(recentPresets.back().name);requireText(recentPresets.back().size);requireText(recentPresets.back().detail);
            }
            recentReady=true;
        }
        else if (i+1<argc && arg==L"--icon") iconPath=argv[++i];
        else if (i+1<argc && arg==L"--parent") parent=std::stoul(argv[++i]);
    }
    if(!sharedMapPipeSession.empty() && !sharedSurfaceTrial)return 2;
    if(sharedSurfaceTrial && (parent || managerWindow || gradientWindow || gradientAnchor || gradientOwner.hwnd || selfTest || !preview.empty()))return 2;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    backendParent=parent;
    managerAppearance=managerWindow;
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};wc.style=CS_CLASSDC;
    wc.lpfnWndProc=managerWindow?managerWindowProcedure:procedure;wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=managerWindow?L"151500pxMenuManagerImGui":gradientWindow?L"PhotoshopGradientImGui":L"PhotoshopMenuImGui";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    HICON iconHandle=iconPath.empty()?nullptr:static_cast<HICON>(LoadImageW(nullptr,iconPath.c_str(),IMAGE_ICON,32,32,LR_LOADFROMFILE));
    wc.hIcon=wc.hIconSm=iconHandle;RegisterClassExW(&wc);
    contextMode=previewKind=="context";
    RECT bounds={100,100,100+(contextMode?260:360),100+(contextMode?240:300)};
    if(managerWindow){
        if(gradientWindow || selfTest || !preview.empty() || !parent)return 2;
        managerParent=OpenProcess(SYNCHRONIZE,FALSE,parent);
        if(!managerParent || WaitForSingleObject(managerParent,0)!=WAIT_TIMEOUT)return 2;
        POINT cursor{};GetCursorPos(&cursor);
        const auto monitor=MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        if(!GetMonitorInfoW(monitor,&info))return 2;
        const float dpi=ImGui_ImplWin32_GetDpiScaleForMonitor(monitor);
        const auto& work=info.rcWork;
        const LONG width=std::min<LONG>(work.right-work.left,LONG(760*dpi));
        const LONG height=std::min<LONG>(work.bottom-work.top,LONG(520*dpi));
        const LONG x=work.left+(work.right-work.left-width)/2,y=work.top+(work.bottom-work.top-height)/2;
        bounds={x,y,x+width,y+height};
    }else if(gradientWindow){
        if(!gradientOwner.bind()){std::cerr<<"Photoshop gradient owner unavailable\n";return 1;}
        POINT cursor{};GetCursorPos(&cursor);
        const auto monitor=gradientAnchor?MonitorFromWindow(gradientAnchor,MONITOR_DEFAULTTONEAREST):MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if(!GetMonitorInfoW(monitor,&info))return 1;
        bounds=gradientWindowBounds(info.rcWork,UINT(std::lround(96*ImGui_ImplWin32_GetDpiScaleForMonitor(monitor))));
    }
    window=CreateWindowExW(managerWindow?WS_EX_APPWINDOW|WS_EX_NOREDIRECTIONBITMAP:gradientWindow?gradientExStyle:WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,
        wc.lpszClassName,managerWindow?L"":gradientWindow?L"151500px-menu — 渐变编辑":preview.empty()?L"151500px-menu - Actions":L"151500px-menu - Preview",
        managerWindow?WS_OVERLAPPEDWINDOW:gradientWindow?gradientStyle:WS_POPUP,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,nullptr,nullptr,wc.hInstance,nullptr);
    if(window && gradientWindow){
        const COLORREF border=DWMWA_COLOR_NONE;
        const DWM_WINDOW_CORNER_PREFERENCE corners=DWMWCP_DONOTROUND;
        DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&border,sizeof(border));
        DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&corners,sizeof(corners));
        SetWindowPos(window,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    if (!window || !createDevice(window)) {std::cerr<<"DirectX 11 initialization failed\n";return 1;}
    IMGUI_CHECKVERSION();ImGui::CreateContext();auto& io=ImGui::GetIO();
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    if(!managerWindow)io.ConfigFlags|=ImGuiConfigFlags_ViewportsEnable;
    io.IniFilename=nullptr;io.LogFilename=nullptr;
    // Photoshop owns its tool cursor. The visible overlay must never replace
    // the desktop cursor during renderer frames/status updates. Our window
    // class supplies its arrow on ordinary client WM_SETCURSOR messages.
    // The standalone typeset editor handles its resize cursor inside its HWND.
    io.ConfigFlags|=ImGuiConfigFlags_NoMouseCursorChange;
    updateMenuIconContent(window);scale=ImGui_ImplWin32_GetDpiScaleForHwnd(window);theme();
    if (!preview.empty() || selfTest) SetWindowPos(window,nullptr,testOrigin.x,testOrigin.y,
        static_cast<int>((previewShape?920:contextMode?260:360)*scale),static_cast<int>((previewShape?menuShapeWindowHeight:contextMode?240:300)*scale),SWP_NOZORDER|SWP_NOACTIVATE);
    io.ConfigViewportsNoTaskBarIcon=true;
    HostFontAtlas fontAtlas(io);
    auto loadFont=[&fontAtlas]{fontAtlas.load();};
    ImGui_ImplWin32_Init(window);ImGui_ImplDX11_Init(device,context);
    loadFont();
    if(managerWindow){
        const int result=prepareRendererResources()?runManagerWindow(parent,loadFont):1;
        if(IsWindow(window))DestroyWindow(window);
        ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();
        releaseDevice();CloseHandle(managerParent);if(iconHandle)DestroyIcon(iconHandle);
        UnregisterClassW(wc.lpszClassName,wc.hInstance);CoUninitialize();
        return result;
    }
    platformShowWindow=ImGui::GetPlatformIO().Platform_ShowWindow;
    ImGui::GetPlatformIO().Platform_ShowWindow=showPopupWindow;
    if (!prepareRendererResources()) {
        std::cerr<<"Unable to initialize menu renderer resources\n";return 1;
    }
    if(sharedSurfaceTrial){
        const bool passed=sharedMapPipeSession.empty()?runSharedSurfaceTrial():runSharedMapPipeTrial(sharedMapPipeSession);
        ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();
        releaseDevice();
        if(IsWindow(window))DestroyWindow(window);
        UnregisterClassW(wc.lpszClassName,wc.hInstance);
        if(iconHandle)DestroyIcon(iconHandle);
        CoUninitialize();
        return passed?0:1;
    }
    if (preview.empty() && !selfTest) {
        Json ready{{"type","ready"},{"hwnd",reinterpret_cast<uintptr_t>(window)},{"pid",GetCurrentProcessId()},
            {"graphics",graphicsInfo()},{"pie_right_inset",pieRightInset},{"canvas_pie_right_inset",canvasPieRightInset},
            {"shared_gradient_offer",!gradientWindow}};
        if(!gradientWindow && parent){
            const auto session=sharedMapPipeSessionId();
            if(!session.empty()){
                sharedMapPipe.emplace(window,session,false);
                ready["shared_gradient_map"]={{"protocol",1},{"session",session}};
            }
        }
        std::cout<<ready.dump()<<std::endl;
        std::thread(readEvents,GetCurrentThreadId()).detach();
        if (parent) std::thread([parent]{HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,parent);if (process){WaitForSingleObject(process,INFINITE);CloseHandle(process);}PostMessageW(window,gradientWindow?WM_APP+32:WM_CLOSE,0,0);}).detach();
    } else {
        allowed=true;document="示例文档.psd";
        if (selfTest) {
            {
                Json row={{"id","task"},{"state","running"},{"pre_dispatch",true},{"elapsed_ms",25},
                    {"timeline",Json::array({{{"state_label","reading"},{"start_elapsed_ms",0},{"duration_ms",18}}})},
                    {"predecessor_issue",{{"reason","changed target"}}},
                    {"completed_step_count",3},{"completed_steps",Json::array({{{"message","kept operation"}}})}};
                const auto details=ManagerPanel::taskReport(row,true);
                if(!ManagerPanel::canCancelTask(row) || details.find("18 ms")==std::string::npos ||
                   details.find("changed target")==std::string::npos || details.find("kept operation")==std::string::npos ||
                   details.find("most recent steps")==std::string::npos)return 1;
                row["pre_dispatch"]=false;
                if(ManagerPanel::canCancelTask(row))return 1;
                row["state"]="queued";row["restored"]=true;row.erase("timeline");
                if(ManagerPanel::canCancelTask(row) || ManagerPanel::taskReport(row,false).find("未采集")==std::string::npos)return 1;
            }
            const auto focusPacket=[](uint32_t epoch,DWORD expires){return LPARAM((uint64_t(epoch)<<32)|expires);};
            const HWND menu=reinterpret_cast<HWND>(1),other=reinterpret_cast<HWND>(2);
            const auto packet=focusPacket(7,1500);
            if(!cutMoveFocusCurrent(packet,7,1000,menu,menu,false,false) ||
               cutMoveFocusCurrent(packet,7,1000,menu,other,false,false) ||
               cutMoveFocusCurrent(packet,7,1000,menu,menu,true,false) ||
               cutMoveFocusCurrent(packet,7,1000,menu,menu,false,true) ||
               cutMoveFocusCurrent(packet,8,1000,menu,menu,false,false) ||
               cutMoveFocusCurrent(packet,7,1500,menu,menu,false,false))
                throw std::runtime_error("Cut move restored an expired, visible, editing or foreign popup");
            if(!focusRequestCurrent(focusPacket(7,1500),7,1000) || !focusRequestCurrent(focusPacket(7,1001),7,1000) ||
               !focusRequestCurrent(focusPacket(7,32),7,0xfffffff0) || focusRequestCurrent(focusPacket(7,1000),7,1000) ||
               focusRequestCurrent(focusPacket(7,999),7,1000) || focusRequestCurrent(focusPacket(7,1501),7,1000) ||
               focusRequestCurrent(focusPacket(7,1500),8,1000) || focusRequestCurrent(0,7,1000))
                throw std::runtime_error("Focus request epoch/expiry/wrap validation failed");
            if(!menuShadow::texture)throw std::runtime_error("Prewarmed shadow atlas missing");
            for(double radius:{double(figmaCornerRadius),19.}){
                if(menuShadow::alpha(0,0,radius) || menuShadow::alpha(0,radius+1+menuShadow::extent,radius) || !menuShadow::alpha(0,radius+2,radius))
                    throw std::runtime_error("Shadow atlas lost transparent centre, fade or lower shadow");
                auto previous=menuShadow::alpha(0,radius+2,radius);
                for(double d=2.125;d<=1+menuShadow::extent;d+=.125){
                    const auto next=menuShadow::alpha(0,radius+d,radius);
                    if(next>previous || previous-next>2)throw std::runtime_error("Shadow profile contains contour bands");
                    previous=next;
                }
            }
            DiagnosticHint::selfTest();
            for(int themeIndex=0;themeIndex<4;++themeIndex) {
                Json palette=Json::array();
                for(const auto& color:defaultLabelColors)
                    palette.push_back({{"id",color.id},{"rgb",{11+themeIndex,31+themeIndex,51}},
                                       {"disabled_rgb",{41+themeIndex,61+themeIndex,81}}});
                if(!applyLabelColors(palette) || labelColors[1].color!=IM_COL32(11+themeIndex,31+themeIndex,51,255) ||
                   labelColors[1].disabled!=IM_COL32(41+themeIndex,61+themeIndex,81,255))
                    throw std::runtime_error("Host theme label colors lost normal/disabled state");
                palette[1]["rgb"][0]=256;
                if(applyLabelColors(palette) || labelColors[0].color!=defaultLabelColors[0].color)
                    throw std::runtime_error("Invalid host label colors partly applied");
                palette[1]["id"]=1;
                if(applyLabelColors(palette))throw std::runtime_error("Invalid label identity accepted");
            }
            applyLabelColors(Json());
            std::cout<<"Host label palette passed: four themes, normal/disabled, enum order and atomic invalid fallback\n";
            for(const char* name:{"light","light-gray","dark-gray","dark"}) {
                uiTheme=name;theme();PreviewPendingHint::selfTest(name);
            }
            SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
            SetCapture(window);
            if(GetCapture()!=window)throw std::runtime_error("Capture-close regression did not acquire test capture");
            ShowWindow(window,SW_HIDE);
            if(GetCapture()==window)throw std::runtime_error("Hidden menu retained mouse capture");
            if (!(io.ConfigFlags&ImGuiConfigFlags_NoMouseCursorChange))
                throw std::runtime_error("Menu renderer must preserve the Photoshop tool cursor");
            for (int kind=0;kind<5;++kind) for (int input=0;input<2;++input) {
                procedure(window,WM_APP+17,(kind==4?32:kind)|(input<<2)|16,73);
                if (panelKind!=kind || inputFocused!=bool(input) || !holdMode || contextMode || menuEpoch!=73)
                    throw std::runtime_error("Atomic pie preparation lost context/input/session");
            }
            auto openPacket=[&](const Json& value){
                auto bytes=value.dump();
                COPYDATASTRUCT packet{0x4d4f504e,static_cast<DWORD>(bytes.size()+1),bytes.data()};
                return SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&packet));
            };
            Json menuOpen={{"epoch",74},{"flags",uint64_t(16|2|4)|(uint64_t(250)<<40)},
                           {"origin",{-120,640}},{"shape",{{"available",false}}}};
            if(!openPacket(menuOpen) || menuEpoch!=74 || panelKind!=2 || !inputFocused || !holdMode ||
               holdOrigin.x!=-120 || holdOrigin.y!=640 || pieAnchorX!=249 || clipboardChoice.waiting)
                throw std::runtime_error("Packaged open lost origin, context, input or layout");
            menuOpen["flags"]=0;
            if(openPacket(menuOpen) || !holdMode || menuEpoch!=74)
                throw std::runtime_error("Duplicate packaged open changed the active menu");
            menuOpen["epoch"]=75;menuOpen["flags"]=16;menuOpen["origin"][0]=UINT64_MAX;
            if(openPacket(menuOpen) || menuEpoch!=74 || holdOrigin.x!=-120)
                throw std::runtime_error("Out-of-range origin changed the active menu");
            if(!openPacket(Json{{"epoch",75},{"flags",(1ull<<59)|16}}) || !clipboardChoice.waiting ||
               menuEpoch!=75 || !holdMode || inputFocused)
                throw std::runtime_error("Clipboard-only open retained a stale context");
            // Start with a stale fully opaque surface, as on a repeated tap.
            // Each prepare/show must stay transparent until its new animation.
            for (int cycle=0;cycle<100;++cycle) {
                setOpacity(1.f);
                procedure(window,WM_APP+17,16,cycle);
                if (hostSurface.opacity!=0.f) throw std::runtime_error("Pie prepare exposed previous frame");
                procedure(window,WM_SHOWWINDOW,TRUE,0);
                if (hostSurface.opacity!=0.f) throw std::runtime_error("Pie show exposed previous frame");
                procedure(window,WM_SHOWWINDOW,FALSE,0);
                if (hostSurface.opacity!=0.f || !holdFinished)
                    throw std::runtime_error("Pie hide retained visible content");
            }
            procedure(window,WM_APP+17,8,74);
            if (holdMode || !contextMode || inputFocused || panelKind || menuEpoch!=74)
                throw std::runtime_error("Atomic regular preparation retained pie state");
            procedure(window,WM_APP+17,0,0);
            // Capabilities share the existing prepare message, keeping slots fixed.
            procedure(window,WM_APP+17,16|2|64|(1u<<8)|(1u<<12)|(1u<<16)|(1u<<17),75);
            if(!layerAware || layerKind!=1 || !rowEnabled(0) || rowEnabled(1) || rowEnabled(2) || rowEnabled(3) || !rowVisible(3))
                throw std::runtime_error("Background capabilities removed slots or enabled writes");
            auto disabledCount=testedActions.size();send("label.red");send("moveToTop");
            if(testedActions.size()!=disabledCount)throw std::runtime_error("Disabled layer action dispatched");
            procedure(window,WM_APP+17,16|2|64|(15u<<8)|(4u<<12)|(1u<<17),76);
            if(layerTitle()!="文字图层" || !rowEnabled(1) || !rowEnabled(3) || std::string(rowLabel(0))!="选择相邻图层")
                throw std::runtime_error("Text type/common capabilities lost");
            procedure(window,WM_APP+17,16|2|64,77);
            if(rowEnabled(0) || rowEnabled(1) || rowEnabled(2) || rowEnabled(3))
                throw std::runtime_error("Unknown layer metadata enabled actions");
            procedure(window,WM_APP+17,16|32|64,78);
            if(!rowEnabled(0))throw std::runtime_error("Layer metadata disabled Home New");
            procedure(window,WM_APP+17,0,0);
            if (pieAnimation(0)!=0 || pieAnimation(30)!=.5f || pieAnimation(60)!=1 || pieAnimation(120)!=1 || pieAnimation(0,true)!=1)
                throw std::runtime_error("Blender pie animation timing failed");
            const float savedScale=scale;const float padding=ImGui::GetStyle().WindowPadding.x;
            const struct { const char* name; int fill; } themeCases[]={
                {"dark",83},{"dark-gray",184},{"light-gray",240},{"light",184},
            };
            for (const auto& preset:themeCases) {
                const char* name=preset.name;
                Json testSettings={{"enabled",true},{"shortcuts",Json::object()}};
                accept({{"type","status"},{"data",{{"photoshop",{{"ui_theme",name}}},{"settings",testSettings}}}});
                const auto& c=ImGui::GetStyle().Colors;
                const auto expected=IM_COL32(preset.fill,preset.fill,preset.fill,255);
                for(const ImGuiCol role:{ImGuiCol_WindowBg,ImGuiCol_PopupBg,ImGuiCol_Button}) {
                    if(ImGui::ColorConvertFloat4ToU32(c[role])!=expected)
                        throw std::runtime_error("Menu panel and button fills must match the next Photoshop swatch");
                }
                auto luminance=[](const ImVec4& color) {
                    auto linear=[](float channel){return channel<=.04045f?channel/12.92f:powf((channel+.055f)/1.055f,2.4f);};
                    return .2126f*linear(color.x)+.7152f*linear(color.y)+.0722f*linear(color.z);
                };
                auto contrast=[&](const ImVec4& foreground,const ImVec4& background) {
                    float a=luminance(foreground),b=luminance(background);
                    return (std::max(a,b)+.05f)/(std::min(a,b)+.05f);
                };
                if(contrast(c[ImGuiCol_Text],c[ImGuiCol_Header])<4.5f ||
                   contrast(c[ImGuiCol_Text],c[ImGuiCol_HeaderActive])<4.5f ||
                   contrast(c[ImGuiCol_Text],c[ImGuiCol_ButtonActive])<4.5f ||
                   contrast(c[ImGuiCol_Text],c[ImGuiCol_WindowBg])<4.5f ||
                   contrast(c[ImGuiCol_Text],c[ImGuiCol_HeaderHovered])<4.5f ||
                   contrast(c[ImGuiCol_PlotLines],c[ImGuiCol_Button])<4.5f)
                    throw std::runtime_error("Theme preset text contrast failed");
                for(const ImGuiCol fill:{MenuControls::primaryFill,MenuControls::primaryHover,MenuControls::primaryActive})
                    if(contrast(c[MenuControls::primaryText],c[fill])<4.5f)
                        throw std::runtime_error("Primary button contrast failed");
                if(contrast(c[MenuControls::warningText],c[ImGuiCol_WindowBg])<4.5f ||
                   ImGui::GetStyle().ScrollbarSize!=std::floor(menuScrollbarSize*scale))
                    throw std::runtime_error("Warning contrast or scrollbar DPI metric failed");
                const bool light=uiTheme=="dark-gray" || uiTheme=="light-gray" || uiTheme=="light";
                if (uiTheme!=name || (c[ImGuiCol_Text].x<c[ImGuiCol_WindowBg].x)!=light ||
                    scale!=savedScale || ImGui::GetStyle().WindowPadding.x!=padding)
                    throw std::runtime_error("Theme update lost contrast or accumulated DPI scale");
            }
            Json settings={{"enabled",true},{"shortcuts",Json::object()}};
            settings["shortcuts"]={{"select","capslock+a"},{"color","capslock+c"},{"moveToTop","capslock+w"},{"moveToBottom","capslock+s"}};
            accept({{"type","status"},{"data",{{"photoshop",{{"connected",true},{"document","test.psd"}}},{"settings",settings}}}});
            accept({{"type","status"},{"data",{{"photoshop",{{"busy",true}}},{"settings",settings}}}});
            accept({{"type","operation"},{"busy",false}});
            resetMenu();
            if (!canExecute()) throw std::runtime_error("Menu readiness lost after busy status");
            accept({{"type","operation"},{"busy",true},{"action","select"}});
            auto started=taskStarted;resetMenu();
            accept({{"type","status"},{"data",{{"photoshop",{{"busy",true}}},{"settings",settings}}}});
            { PreviewProgress progress;progress.update({{"stage","write"},{"done",12},{"total",32},{"frame",1}});
              for(int n=0;n<40;n++){float x=progress.advance(.016f);if(x<0 || x>12.f/32)throw std::runtime_error("Progress invented unverified work");}
              if(progress.displayed<.37f)throw std::runtime_error("Progress failed to approach evidence");
              progress.update({{"stage","verify"},{"done",0},{"total",32},{"frame",1}});
              if(progress.displayed!=0)throw std::runtime_error("Progress phase was not reset");
              progress.update({{"stage","restore"},{"done",0},{"total",0},{"frame",1}});
              if(progress.label().find("恢复")==std::string::npos)throw std::runtime_error("Missing restoration status");
              accept({{"type","preview.progress"},{"epoch",menuEpoch+1},{"stage","write"}});
              if(previewProgress.active)throw std::runtime_error("Stale menu progress accepted"); }
            if (canExecute() || taskStarted!=started || taskStatus().find("选择组内图层")==std::string::npos)
                throw std::runtime_error("Running task status lost on reopen/status refresh");
            accept({{"type","operation"},{"busy",true},{"queue_ready",true},{"queue_count",2}});
            if (canExecute())
                throw std::runtime_error("Busy actions accepted despite deterministic policy");
            accept({{"type","operation"},{"busy",true},{"queue_ready",false},{"queue_count",0}});
            if (canExecute()) throw std::runtime_error("Unknown target bypassed busy protection");
            accept({{"type","notice"},{"scope","operation"},{"ok",false},{"message","Operation timed out"}});
            if (taskStatus().find("执行中")==std::string::npos)
                throw std::runtime_error("Timeout must not imply COM task stopped");
            accept({{"type","operation"},{"busy",false}});resetMenu();
            if (taskStatus().find("失败")==std::string::npos || notice.empty())
                throw std::runtime_error("Failure status lost after reopening");
            accept({{"type","operation"},{"busy",true},{"action","select"}});
            accept({{"type","notice"},{"scope","operation"},{"ok",true},{"message","Completed"}});
            accept({{"type","operation"},{"busy",false}});resetMenu();
            if (!canExecute() || !taskStatus().empty() || !taskHasResult || taskFailed)
                throw std::runtime_error("Completion state failed");
            notice.clear();taskFailed=false;taskHasResult=false;
            accept({{"type","notice"},{"scope","interaction"},{"ok",false},{"message","Focus changed"}});
            if (taskStatus().find("失败")!=std::string::npos || taskHasResult)
                throw std::runtime_error("Menu interaction error must not become a task failure");
            accept({{"type","operation"},{"busy",true},{"action","label.gray"}});
            accept({{"type","notice"},{"scope","operation"},{"ok",false},{"message","Verification failed"}});
            accept({{"type","operation"},{"busy",false}});resetMenu();
            if (taskStatus().find("操作失败：灰色标签")==std::string::npos)
                throw std::runtime_error("Historical failure must identify its action");
            auto previousResult=taskStatus();
            accept({{"type","notice"},{"scope","interaction"},{"ok",false},{"message","Menu cancelled"}});
            if (taskStatus()!=previousResult) throw std::runtime_error("Interaction overwrote task result");
            accept({{"type","notice"},{"scope","operation"},{"ok",false},{"message","背景图层不支持颜色标签"}});
            if (taskStatus().find("请先解锁")==std::string::npos)
                throw std::runtime_error("Background rejection must have an actionable menu message");
            previousResult=taskStatus();
            accept({{"type","notice"},{"scope","interaction"},{"ok",false},{"message","Menu cancelled"}});
            if (taskStatus()!=previousResult) throw std::runtime_error("Background rejection overwritten by cancel");
            notice.clear();taskFailed=false;taskHasResult=false;
            panelKind=1;if (!rowVisible(0) || rowVisible(2)) throw std::runtime_error("Canvas panel routing failed");
            panelKind=3;if (rowVisible(0)) throw std::runtime_error("Text panel routing failed");
            panelKind=2;if (!rowVisible(3)) throw std::runtime_error("Layer panel routing failed");
            panelKind=2;
            {
                const auto p=menuSplitPreview("猫😀\r第二\r末","1,2,3");
                if(!p.error.empty() || p.breaks!=Json({4,7,8}) || p.count!=3 || p.text.find("猫😀")==std::string::npos)
                    throw std::runtime_error("Caps text split lost UTF-16 offsets");
                const auto blank=menuSplitPreview("A\r\rB\r","1,2,3,4");
                if(!blank.error.empty() || blank.count!=2 || blank.breaks!=Json({2,3,5}))throw std::runtime_error("Caps split blank-line preservation failed");
                for(const char* invalid:{"", "1,3", "1,2,", "2,3", "1-4", "1,1,2", "999999999999999999999"})
                    if(menuSplitPreview("a\rb\rc",invalid).error.empty())throw std::runtime_error("Invalid Caps split grouping accepted");
                const auto comma=menuSplitPreview("a\rb\rc","1-2，3");
                if(!comma.error.empty() || comma.breaks!=Json({4,5}) || comma.count!=2)throw std::runtime_error("Caps split merged lines failed");
                std::string many="a";for(int i=1;i<200;++i)many+="\ra";
                const auto bounded=menuSplitPreview(many,menuDefaultGroups(many));
                if(!bounded.error.empty() || bounded.count>64)throw std::runtime_error("Caps split default exceeded group limit");
                const std::string words="甲乙，Test_12!\nA😀B";
                auto pick=[&](int at,int clicks){
                    const auto range=MenuToolsPanel::canvasClickRange(words,at,clicks);
                    return words.substr(range[0],range[1]-range[0]);
                };
                if(pick(3,2)!="甲乙" || pick(6,2)!="，" || pick(12,2)!="Test_12" ||
                   pick(19,2)!="😀" || pick(12,3)!="甲乙，Test_12!" || pick(19,3)!="A😀B")
                    throw std::runtime_error("Canvas word and paragraph selection failed");
                const auto nested=menuIndentLines("甲\n乙😀\n丙",4,15,15,1);
                if(!nested.error.empty() || nested.text!="甲\n\t乙😀\n\t丙" || nested.start!=5 || nested.end!=17)
                    throw std::runtime_error("List indentation lost selected UTF-8 lines or selection");
                const auto reduced=menuIndentLines(nested.text,nested.end,nested.start,nested.start,-1);
                if(reduced.text!="甲\n乙😀\n丙")throw std::runtime_error("Reverse list selection did not outdent the same lines");
                const auto boundary=menuIndentLines("a\nb\nc",0,4,4,1);
                if(boundary.text!="\ta\n\tb\nc")throw std::runtime_error("List indentation included the unselected next line");
                const auto maximum=menuIndentLines("a\n\t\t\t\t\tb",0,8,8,1);
                if(maximum.error.empty() || maximum.text!="a\n\t\t\t\t\tb")throw std::runtime_error("List depth limit partly changed selected text");
            }
            if (!matches(2,"CapsLock+w") || !matches(0,"组内") || !matches(1,"orange color") || matches(3,"top") || matches(0,"missing"))
                throw std::runtime_error("Search self-test failed");
        }
        if (previewLifecycle) {
            ShowWindow(window,SW_MINIMIZE);ShowWindow(window,SW_HIDE);
            for (int i=0;i<3;++i) {ShowWindow(window,SW_RESTORE);ShowWindow(window,SW_HIDE);}
        }
    if (!selfTest && !gradientWindow) {ShowWindow(window,preview.empty()?SW_SHOWNORMAL:SW_SHOWNOACTIVATE);UpdateWindow(window);}
        resetMenu();
        if (previewKind=="hold" || previewKind=="busy") {
            SetWindowPos(window,nullptr,testOrigin.x,testOrigin.y,static_cast<int>((!previewTool.empty()?(previewTool=="search"?432:632):previewShape?920:panelKind==4?820:620)*scale),static_cast<int>((!previewTool.empty()?(previewTool=="search"?304:780):previewShape?(previewShapeHeight>0?previewShapeHeight:menuShapeWindowHeight):500)*scale),SWP_NOZORDER|SWP_NOACTIVATE);
            setHoldMode(true);shapePanelOpen=previewShape && !previewOrdinary;
            if(!previewTool.empty()) {
                layerSearchReady=textSplitReady=true;holdFinished=false;pinned=true;capable=allowed=true;
                menuTools.receive(Json{{"type","menu.tools.opened"},{"epoch",menuEpoch},{"mode",previewTool}});
                if(previewTool=="split")menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.read"},{"ok",true},
                    {"result",{{"name","标题与说明"},{"text","作品标题\r第一段说明文字。这是一段用于核对自动折行与中文显示的长文字，不需要先手动换行，修改后自动预览。Lorem ipsum dolor sit amet, consectetur adipiscing elit.\r第二段说明文字"},{"revision","preview"}}}});
                if(previewTool=="split"){
                    menuTools.textTab=previewTextTab;std::snprintf(menuTools.find,sizeof(menuTools.find),"文字");std::snprintf(menuTools.replacement,sizeof(menuTools.replacement),"内容");
                    if(previewTextTab==1){
                        Json matches=Json::array();std::string output=menuTools.sourceDisplay;size_t offset=0;
                        while((offset=output.find("文字",offset))!=std::string::npos){matches.push_back(Json::array({offset,offset+strlen("文字")}));output.replace(offset,strlen("文字"),"内容");offset+=strlen("内容");}
                        menuTools.textDirty=false;menuTools.submit("text.preview",menuTools.textParams());
                        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.preview"},{"ok",true},{"result",{{"plan_id","preview-only"},{"value",output},{"preview",output},{"kind","replace"},{"count",matches.size()},{"matches",matches}}}});
                    }
                    if(previewTextTab==4){
                        std::string output="• "+menuTools.sourceDisplay;size_t offset=0;
                        while((offset=output.find('\n',offset))!=std::string::npos){output.insert(++offset,"• ");offset+=strlen("• ");}
                        menuTools.textDirty=false;menuTools.submit("text.preview",menuTools.textParams());
                        menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","text.preview"},{"ok",true},{"result",{{"plan_id","preview-only"},{"value",output},{"preview",output},{"kind","replace"},{"count",1},{"matches",Json::array()}}}});
                    }
                }
                else {menuTools.searchDirty=false;menuTools.submit("layers.search",Json::object());menuTools.receive(Json{{"type","menu.tools.result"},{"epoch",menuEpoch},{"request",menuTools.request},{"action","layers.search"},{"ok",true},
                    {"result",{{"search_id","preview"},{"scanned",24},{"items",Json::array({Json{{"name","产品标题"},{"type","text"},{"document_name","商品详情.psd"}},Json{{"name","产品说明"},{"type","smart-object"},{"document_name","商品详情.psd"}}})}}}});}
            }
            if (previewKind=="busy") accept({{"type","operation"},{"busy",true},{"action","select"}});
            if(!previewProgressStage.empty())accept({{"type","preview.progress"},{"epoch",menuEpoch},{"phase","preview"},{"stage",previewProgressStage},{"done",12},{"total",previewProgressStage=="redraw"?0:32},{"frame",2}});
        }
    }
    const int frameResult=runHostFrames(io,testOrigin,fontAtlas);
    stopSharedMapPipe();
    sharedGradientOffer.close();
    // A DLL's static destructors can run after Windows has stopped its other
    // threads. Release GDI+ and join font workers while the UI thread still
    // owns the windows, including when a self-test frame returned an error.
    gradientCanvas.shutdown();
    // Failed frames still own the renderer and windows. Tear those down on
    // the UI thread before the unified launcher unloads the menu component.
    ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();releaseTarget();
    releaseDevice();
    DiagnosticHint::shutdown();
    LayerMovePanel::clear();
    IsolationHintPanel::clear();
    ShortcutCornerTip::clear();
    PreviewPendingHint::shutdown();
    if (IsWindow(window)) DestroyWindow(window);UnregisterClassW(wc.lpszClassName,wc.hInstance);
    fontSampleOwner().reset();
    canvasCursorOwner().reset();
    if (iconHandle) DestroyIcon(iconHandle);CoUninitialize();return frameResult;
}

#ifdef MENU_HOST_DLL
extern "C" __declspec(dllexport) int __cdecl RunMenuHostW(int argc, wchar_t** argv) {
    return runMenuHostImpl(argc, argv);
}
#else
int main() {
    int argc=0;
    LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    const int code=runMenuHostImpl(argc, argv);
    if(argv) LocalFree(argv);
    return code;
}
#endif
