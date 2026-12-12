// Semantic text roles. DPI is applied once when the font atlas is built.
enum class MenuTextRole { Body, Control, Secondary, Shortcut, Ruler, PresetDimension, PresetTag, PresetUnit };
static constexpr float menuFontEms[]={11.f,12.f,13.f,10.f,10.75f,11.5f,8.5f,8.5f,
    11.f*figmaBasicTextScale,12.f*figmaBasicTextScale,13.f*figmaBasicTextScale,9.f,7.f,8.f};
static ImFont* menuFonts[std::size(menuFontEms)]{};
static int fontIndex() {return uiFontSize=="large"?2:uiFontSize=="medium"?1:0;}
static int menuFontIndex(MenuTextRole role) {
    switch(role) {
    case MenuTextRole::Control:return 8+fontIndex();
    case MenuTextRole::Secondary:return fontIndex()?fontIndex()-1:3;
    case MenuTextRole::Shortcut:return fontIndex()==0?11:fontIndex()==1?3:0;
    case MenuTextRole::Ruler:return fontIndex()==2?11:12+fontIndex();
    case MenuTextRole::PresetDimension:return 3+fontIndex();
    case MenuTextRole::PresetTag:return 6;
    case MenuTextRole::PresetUnit:return 7;
    default:return fontIndex();
    }
}
static ImFont* menuFont(MenuTextRole role) {
    auto* font=menuFonts[menuFontIndex(role)];return font?font:ImGui::GetFont();
}
static int menuTipFontPixels(int dpi) {
    return MulDiv(int(menuFontEms[menuFontIndex(MenuTextRole::Secondary)]),dpi,96);
}
static int menuShortcutTipFontPixels(int dpi) {
    return MulDiv(int(menuFontEms[menuFontIndex(MenuTextRole::Shortcut)]),dpi,96);
}
static HFONT createMenuTipFont(int pixels) {
    return CreateFontW(-pixels,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
}
struct MenuTextStyle {
    explicit MenuTextStyle(MenuTextRole role){ImGui::PushFont(menuFont(role));}
    ~MenuTextStyle(){ImGui::PopFont();}
};
