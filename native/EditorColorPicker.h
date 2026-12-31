#pragma once
#include "ScreenSample.h"
#include <optional>

// Each result belongs to the control and selection that requested it.
// Recent colours are shared by the text, table and background controls.
struct EditorColorPicker {
    struct Target {
        ImGuiID id=0;
        LPARAM epoch=0;
        std::string revision;
        std::array<int,2> range{};
        bool operator==(const Target& other) const {
            return id==other.id && epoch==other.epoch && revision==other.revision && range==other.range;
        }
    };
    using RGB=std::array<int,3>;
    static RGB fromFloat(const float* value){
        RGB out{};
        for(int i=0;i<3;++i)out[i]=int(std::lround(255*std::clamp(value[i],0.f,1.f)));
        return out;
    }
    static ImU32 ink(RGB c){return IM_COL32(c[0],c[1],c[2],255);}
    static void format(char* text,RGB c){std::snprintf(text,8,"#%02X%02X%02X",c[0],c[1],c[2]);}
    static std::optional<RGB> parse(const char* text){
        if(*text=='#')++text;
        if(std::strlen(text)!=6)return {};
        int n=0;
        for(int i=0;i<6;++i){
            const char c=text[i];
            if(c>='0' && c<='9')n=16*n+c-'0';
            else if(c>='A' && c<='F')n=16*n+c-'A'+10;
            else if(c>='a' && c<='f')n=16*n+c-'a'+10;
            else return {};
        }
        return RGB{n>>16,(n>>8)&255,n&255};
    }
    void remember(RGB rgb){
        const auto end=recent.begin()+recentCount;
        const auto existing=std::find(recent.begin(),end,rgb);
        const int offset=existing==end?std::min(recentCount,7):int(existing-recent.begin());
        std::move_backward(recent.begin(),recent.begin()+offset,recent.begin()+offset+1);
        recent[0]=rgb;
        if(existing==end && recentCount<8)++recentCount;
    }
    void stopSampling(){
        const HWND owned=sampleWindow;sampleWindow=nullptr;sampleDown=false;
        if(!owned)return;
        RemovePropW(owned,screenSampleProperty);
        if(GetCapture()==owned)ReleaseCapture();
    }
    void discard(){
        stopSampling();sampled.reset();dragColor.reset();popupTarget={};inlineTarget={};inlineActive=false;
    }
    bool arm(HWND owner,const Target& target){
        if(!owner || GetForegroundWindow()!=owner || !IsWindowVisible(owner))return false;
        stopSampling();sampled.reset();sampleWindow=owner;sampleTarget=target;
        SetCapture(owner);
        if(GetCapture()!=owner || !SetPropW(owner,screenSampleProperty,owner)){stopSampling();return false;}
        SetCursor(gradientCanvas.sampleCursor());
        return true;
    }
    bool message(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,bool valid){
        if(!sampleWindow || hwnd!=sampleWindow)return false;
        if(!valid || msg==WM_CANCELMODE || msg==WM_CAPTURECHANGED || msg==WM_KILLFOCUS ||
           msg==WM_DESTROY || (msg==WM_SHOWWINDOW && !wp) || !screenSampleCaptured(hwnd,GetForegroundWindow())){
            stopSampling();return false;
        }
        if(msg==WM_KEYDOWN && wp==VK_ESCAPE){stopSampling();return true;}
        if(msg==WM_RBUTTONDOWN){stopSampling();return true;}
        if(msg==WM_SETCURSOR || msg==WM_MOUSEMOVE){SetCursor(gradientCanvas.sampleCursor());return true;}
        if(msg==WM_LBUTTONDOWN){sampleDown=true;return true;}
        if(msg==WM_LBUTTONUP){
            POINT at={LONG(short(LOWORD(lp))),LONG(short(HIWORD(lp)))};
            const auto pixel=sampleDown && ClientToScreen(hwnd,&at)?readScreenSample(at):CLR_INVALID;
            stopSampling();
            if(pixel!=CLR_INVALID){
                sampled=RGB{GetRValue(pixel),GetGValue(pixel),GetBValue(pixel)};
                sampleFrame=ImGui::GetFrameCount();
            }
            return true;
        }
        return (msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST) || (msg>=WM_KEYFIRST && msg<=WM_CHAR);
    }
    std::optional<RGB> takeSample(const Target& target,bool enabled,int frame){
        if(sampled && frame>sampleFrame+1)sampled.reset();
        if(sampleTarget.id!=target.id)return {};
        if(!(sampleTarget==target) || !enabled){stopSampling();sampled.reset();return {};}
        const auto result=sampled;
        sampled.reset();
        return result;
    }
    float hexWidth() const {
        return ImGui::CalcTextSize("#FFFFFF").x+2*ImGui::GetStyle().FramePadding.x;
    }
    bool draw(const char* id,float* rgb,const Target& scope,const char* mixed=nullptr,float hexWidthOverride=0.f,std::optional<RGB>* preview=nullptr,float dockWidth=0.f,const char* swatchTip=nullptr){
        if(preview)preview->reset();
        ImGui::PushID(id);
        Target target=scope;target.id=ImGui::GetID("swatch");
        const bool enabled=!(GImGui->CurrentItemFlags&ImGuiItemFlags_Disabled);
        const auto current=fromFloat(rgb);
        auto accepted=takeSample(target,enabled,ImGui::GetFrameCount());
        if(dockWidth>0 && preview){
            const auto frame=ImGui::GetFrameCount();
            if(!enabled || !(dragTarget==target) || dragFrame+1!=frame)dragColor.reset();
            dragFrame=frame;
            // Recent swatches live above the picker so adding a colour never moves the drag surface.
            if(recentCount){
                const auto gap=ImGui::GetStyle().ItemSpacing.x;
                const float w=std::floor((ImGui::GetContentRegionAvail().x-7*gap)/8);
                for(int i=0;i<recentCount;++i){
                    if(i)ImGui::SameLine();
                    ImGui::PushID(i);
                    if(MenuControls::colorButton("recent",ink(recent[i]),{w,ImGui::GetFrameHeight()}))accepted=recent[i];
                    ImGui::PopID();
                }
            }
            const auto base=dragColor.value_or(current);
            Json channels=Json::array({base[0],base[1],base[2]});
            if(drawPerceptualPicker(dockWheel,channels,dockWidth,std::to_string(target.id)) && enabled){
                dragTarget=target;
                dragColor=channels.get<RGB>();
            }
            if(dragColor){
                if(ImGui::IsKeyPressed(ImGuiKey_Escape,false) || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)){
                    dragColor.reset();
                }else if(ImGui::IsMouseReleased(0)){
                    accepted=dragColor;
                    dragColor.reset();
                }else if(!ImGui::IsItemActive())dragColor.reset();
                else if(*dragColor!=current || mixed)*preview=dragColor;
            }
            if(MenuControls::colorButton("swatch",ink(preview->value_or(current))))ImGui::SetKeyboardFocusHere();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("文字颜色 · 点击输入色值",scale);
        }else{
            const bool selecting=preview && popupTarget==target && ImGui::IsPopupOpen("选择颜色");
            if(MenuControls::colorButton("swatch",ink(selecting?draft:current))){
                popupTarget=target;draft=current;format(popupHex,draft);
                ImGui::OpenPopup("选择颜色");
            }
            if(swatchTip && *swatchTip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|ImGuiHoveredFlags_AllowWhenDisabled))
                MenuControls::tip(swatchTip,scale);
            if(ImGui::BeginPopup("选择颜色")){
                if(!(popupTarget==target)||!enabled)ImGui::CloseCurrentPopup();
                else{
                    const auto wheelWidth=std::max(8*(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.x),
                        GradientPanel::pickerBodyWidth*scale);
                    Json channels=Json::array({draft[0],draft[1],draft[2]});
                    if(drawPerceptualPicker(wheel,channels,wheelWidth,std::to_string(target.id))){
                        for(int c=0;c<3;++c)draft[c]=channels[c].get<int>();
                        format(popupHex,draft);
                    }
                    const bool hexEnter=MenuControls::input("##popup-hex","#RRGGBB",popupHex,sizeof(popupHex),MenuControls::Emphasis::Neutral,hexWidth());
                    const auto parsed=parse(popupHex);
                    if(parsed)draft=*parsed;
                    ImGui::SameLine();
                    if(MenuControls::iconButton("吸取画布或屏幕颜色",34,scale) && arm(window,target))ImGui::CloseCurrentPopup();
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))MenuControls::tip("点击画布或屏幕取色，Esc 取消",scale);
                    for(int i=0;i<recentCount;++i){
                        if(i)ImGui::SameLine();
                        ImGui::PushID(i);
                        if(MenuControls::colorButton("recent",ink(recent[i]))){
                            draft=recent[i];format(popupHex,draft);
                        }
                        ImGui::PopID();
                    }
                    ImGui::BeginDisabled(!parse(popupHex));
                    if(MenuControls::button("确定",scale) || (hexEnter && parsed)){
                        accepted=draft;ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndDisabled();ImGui::SameLine();
                    if(MenuControls::button("取消",scale))ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
                if(preview && enabled && popupTarget==target && ImGui::IsPopupOpen("选择颜色") && draft!=current && !sampleWindow)
                    *preview=draft;
            }
        }
        if(hexWidthOverride>=0.f){
        ImGui::SameLine();
        if(inlineActive && inlineTarget.id==target.id && !(inlineTarget==target)){
            if(ImGui::GetActiveID()==ImGui::GetID("##hex"))ImGui::ClearActiveID();
            inlineActive=false;
        }
        const bool editing=inlineActive && inlineTarget==target;
        char display[16]{};
        if(editing)std::copy_n(inlineHex,sizeof(display),display);
        else if(preview && *preview)format(display,**preview);
        else if(!mixed)format(display,current);
        const float fieldWidth=hexWidthOverride!=0.f?hexWidthOverride:hexWidth();
        const bool entered=MenuControls::input("##hex",mixed?mixed:"#RRGGBB",display,sizeof(display),MenuControls::Emphasis::Neutral,fieldWidth);
        if(ImGui::IsItemActive()){
            inlineActive=true;inlineTarget=target;std::copy_n(display,sizeof(display),inlineHex);
            if(preview && enabled && !entered){
                const auto value=parse(display);
                if(value && *value!=current)*preview=*value;
            }
        }else if(editing)inlineActive=false;
        if(entered || (editing && ImGui::IsItemDeactivatedAfterEdit() && !ImGui::IsKeyPressed(ImGuiKey_Escape,false))){
            const auto value=parse(display);if(value)accepted=value;
        }
        }
        if(dockWidth>0){
            ImGui::SameLine();
            if(MenuControls::iconButton("吸取画布或屏幕颜色",34,scale))arm(window,target);
        }
        ImGui::PopID();
        if(!enabled || !accepted)return false;
        if(preview)preview->reset();
        remember(*accepted);
        if(*accepted==current && !mixed)return false;
        for(int c=0;c<3;++c)rgb[c]=(*accepted)[c]/255.f;
        return true;
    }
    std::array<RGB,8> recent{};
    int recentCount=0,sampleFrame=0;
    HWND sampleWindow=nullptr;
    bool sampleDown=false,inlineActive=false;
    Target sampleTarget,popupTarget,inlineTarget;
    std::optional<RGB> sampled;
    RGB draft{};
    char inlineHex[16]{},popupHex[16]{};
    PerceptualPickerState wheel,dockWheel;
    Target dragTarget;
    std::optional<RGB> dragColor;
    int dragFrame=-1;
};
static EditorColorPicker editorColors;
