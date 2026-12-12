// Shared native control metrics; design geometry is imported before this header.
static constexpr float menuControlHeight=figmaWidgetHeight;
static constexpr float menuScrollbarSize=8.f;
static constexpr float menuShortcutHeight=20.f;
static constexpr float menuShortcutMinWidth=14.f;
static constexpr float menuShortcutTextInset=2.f;
static constexpr float menuControlPadding=figmaPadding;
static constexpr float menuCompactGap=4.f;
static constexpr float menuDenseGap=3.f;
static constexpr float menuProgressHeight=2.f;
static constexpr float menuProgressMaxWidth=140.f;
static constexpr ULONGLONG menuProgressPulseMs=2800;
static constexpr float menuCheckSize=figmaBasicIconSize;
static constexpr float menuPanelWidth=204.f;
static constexpr float menuMaskPreferredRailWidth=160.f;
static constexpr float menuMaskMinRailWidth=48.f;
static constexpr float menuMaskSliderHeight=18.f;
static constexpr float menuMaskRailHeight=10.8f;
static constexpr float menuPanelGap=figmaGap;
static constexpr float menuControlTextInset=figmaBasicLeftPadding;
static constexpr float menuControlBorder=figmaBorder;
static constexpr float menuFloatingInset=22.f;
static constexpr float menuRadialRadius=100.f;
static constexpr float menuQuickGroupOffset=65.f;
static constexpr int menuQuickGroupMaxCount=4;
static constexpr float menuGradientBarHeight=menuControlHeight;
static constexpr float menuGradientHandleSize=menuCheckSize;
static constexpr float menuGradientDirectionRadius=10.f;
static constexpr float menuIconContentForDisplay(int pixelWidth,int pixelHeight) {
    return std::min(pixelWidth,pixelHeight)<=1080?figmaDisplayIconSize-2.f:figmaDisplayIconSize;
}
static_assert(menuIconContentForDisplay(1920,1080)==14.f && menuIconContentForDisplay(3840,2160)==16.f);
static float menuIconContent=figmaDisplayIconSize;
static void updateMenuIconContent(HWND window) {
    MONITORINFO info{sizeof(info)};
    if(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info))
        menuIconContent=menuIconContentForDisplay(info.rcMonitor.right-info.rcMonitor.left,info.rcMonitor.bottom-info.rcMonitor.top);
}
static constexpr float menuGradientOverviewRailHeight=4.f;
static constexpr float menuGradientEditorHeight=menuGradientBarHeight+menuCompactGap+menuGradientHandleSize;

static constexpr float menuShapeWindowHeight=620.f;
static constexpr float menuSearchRowHeight=menuControlHeight;
static constexpr float menuLayerPreviewSize=128.f;
static constexpr ImU32 menuTipBackground=IM_COL32(255,230,137,255);
static constexpr ImU32 menuTipText=IM_COL32(48,37,14,255);
static constexpr ImU32 menuTipProgressTrack=IM_COL32(190,148,61,255);
static int menuTipPaddingPixels(int dpi) {return MulDiv(int(menuControlPadding),dpi,96);}
static constexpr ULONGLONG menuFeedbackDurationMs=2000;
static RECT menuFeedbackBounds(POINT anchor,RECT work,int width,int height,int dpi) {
    const int offset=MulDiv(int(menuCheckSize),dpi,96);
    width=std::min(width,int(work.right-work.left));
    height=std::min(height,int(work.bottom-work.top));
    const LONG x=std::clamp(anchor.x+offset,work.left,work.right-width);
    const LONG y=std::clamp(anchor.y+offset,work.top,work.bottom-height);
    return {x,y,x+width,y+height};
}

static constexpr float menuHueBarWidth=14.f;
static constexpr float menuHarmonyLaneWidth=24.f;
