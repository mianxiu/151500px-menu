#pragma once
#include <array>
#include <string>

// Manager-only, foreground window messages. No global hook or keystroke log.
namespace ManagerPanel {
struct ShortcutRecorder {
    std::string field, role, candidate;
    std::array<bool,256> held{};
    bool invalid=false;

    void clear(){*this={};}
    void begin(std::string key,std::string prefix){
        clear();field=std::move(key);role=std::move(prefix);
    }
    bool active()const{return !field.empty() && candidate.empty() && !invalid;}
    static std::string token(int vk){
        if(vk>=VK_F1 && vk<=VK_F24)return "f"+std::to_string(vk-VK_F1+1);
        if(vk>='A' && vk<='Z')return std::string(1,char(vk-'A'+'a'));
        if(vk>='0' && vk<='9')return std::string(1,char(vk));
        switch(vk){
        case VK_CONTROL:return "ctrl";
        case VK_MENU:return "alt";
        case VK_SHIFT:return "shift";
        case VK_TAB:return "tab";
        case VK_CAPITAL:return "capslock";
        case VK_SPACE:return "space";
        case VK_OEM_3:return "`";
        case VK_XBUTTON1:return "xbutton1";
        case VK_XBUTTON2:return "xbutton2";
        default:return {};
        }
    }
    bool key(int vk,bool down,bool repeat=false){
        if(!active() || vk<0 || vk>=256)return false;
        if(vk==VK_LWIN || vk==VK_RWIN || (held[VK_MENU] && (vk==VK_TAB || vk==VK_F4))){
            clear();return false;
        }
        if(vk==VK_ESCAPE){
            if(field=="shortcuts.hide" && down && !held[VK_MENU] && !held[VK_CONTROL] && !held[VK_SHIFT])candidate="esc";
            else clear();
            return true;
        }
        if(repeat)return true;
        const auto next=token(vk);
        if(next.empty()){invalid=true;return true;}
        const bool wasDown=held[vk];
        held[vk]=down;
        if(vk==VK_CONTROL || vk==VK_MENU || vk==VK_SHIFT)return true;
        const bool leader=next==role || vk==VK_TAB;
        if(!down && (!leader || !wasDown))return true;
        if(down && leader && field!="shortcut_prefix" && !held[VK_CONTROL] && !held[VK_MENU])return true;
        std::string chord;
        for(int mod:{VK_CONTROL,VK_MENU,VK_SHIFT})if(held[mod])chord+=token(mod)+"+";
        for(int k=0;k<256;k++)if(k!=vk && held[k] && (k==VK_TAB || token(k)==role))chord+=token(k)+"+";
        const bool letter=(vk>='A' && vk<='Z') || (vk>='0' && vk<='9');
        const bool side=vk==VK_XBUTTON1 || vk==VK_XBUTTON2;
        if((letter && chord.empty()) || (field=="shortcut_prefix" && !chord.empty()) ||
           (side && field!="shortcuts.toggle" && field!="shortcut_prefix") ||
           (vk==VK_CAPITAL && !chord.empty())){invalid=true;return true;}
        candidate=chord+next;
        return true;
    }
};
inline ShortcutRecorder shortcutRecorder;
}
