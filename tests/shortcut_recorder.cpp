#include <windows.h>
#include <cassert>
#include "../native/ShortcutRecorder.h"

int main(){
    ManagerPanel::ShortcutRecorder r;
    for(int vk:{VK_CAPITAL,VK_TAB,VK_OEM_3,VK_SPACE,VK_XBUTTON1,VK_XBUTTON2,VK_F1,VK_F24}){
        r.begin("shortcuts.toggle","capslock");
        assert(r.key(vk,true));
        r.key(vk,false);
        assert(!r.active() && !r.candidate.empty() && r.candidate==r.token(vk));
    }
    for(int vk=VK_F1;vk<=VK_F24;vk++){
        r.begin("shortcut_prefix","capslock");
        assert(r.key(vk,true) && r.candidate=="f"+std::to_string(vk-VK_F1+1));
    }
    r.begin("shortcuts.collapseGroups","capslock");
    assert(r.key(VK_CAPITAL,true) && r.active());
    assert(r.key(VK_CAPITAL,true,true) && r.active());
    assert(r.key('G',true) && r.candidate=="capslock+g" && !r.active());
    assert(!r.key('W',true));
    r.begin("shortcuts.extendAbove","space");
    r.key(VK_SHIFT,true);r.key(VK_SPACE,true);r.key('W',true);
    assert(r.candidate=="shift+space+w");
    r.begin("shortcuts.toggle","capslock");
    assert(r.key('A',true) && r.invalid && r.candidate.empty());
    r.begin("shortcuts.toggle","capslock");
    r.key(VK_MENU,true);
    assert(!r.key(VK_TAB,true) && !r.active() && r.candidate.empty());
    r.begin("shortcuts.toggle","capslock");
    assert(r.key(VK_ESCAPE,true) && !r.active() && r.candidate.empty());
    r.begin("shortcuts.hide","capslock");
    assert(r.key(VK_ESCAPE,true) && r.candidate=="esc");
    r.begin("shortcuts.toggle","capslock");
    r.clear();
    assert(!r.key('G',true) && r.field.empty() && r.candidate.empty());
}
