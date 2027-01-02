// Win32 hooks: no allocation, pipe I/O or PS calls; transitions use one bounded decision.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include <array>
#include <atomic>
#include <cwchar>
#include <string>
#include <regex>
#include "vendor/json/json.hpp"
#include <thread>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#include "ScreenSample.h"
#include "FrameKeyProtocol.h"
#include "CapsMenuKeys.h"
#include "GradientNavigation.h"
#include "ShapeDrawInput.h"
#include "TextThumbnailObserver.h"

enum Action { None, Toggle, Hide, Select, Color, Top, Bottom, Context, Dismiss, Ready, Error, Configured, PanelClick, HoldBegin, HoldRelease, HoldCancel, HoldPin, CapsTrace, HookHealth, CapsState, ActivationTrace, SelectAbove, SelectBelow, MoveUp, MoveDown, CopyShapeFill, CopyStyle, CopyFillStyle, PasteStyle, EditStyle, TriggerTrace, ExtendAbove, ExtendBelow, ConvertSmartObject, HoldReveal, SearchLayers, LanguageProtect, LanguageActivity, LanguageEditEnd, SearchTrace, FrameLayers, FrameCommit, FrameRestore, CycleScreenMode, TextThumbnail, TextThumbnailTrace, CutMove, CancelLayerMove, CapsTipShow, CapsTipHide, HookReconciled, HookDeaf, HookMissedInPs, RenameLayer, RecoverTab, LayerTab, TabChromeCheck, CollapseGroups };
static const char* names[] = {"", "toggle", "hide", "select", "color", "moveToTop", "moveToBottom", "context", "dismiss", "hooks", "configuration", "settings", "panel.click", "hold_begin", "hold_release", "hold_cancel", "hold_pin", "caps.trace", "hook.health", "caps.state", "activation.trace", "selectAbove", "selectBelow", "moveUp", "moveDown", "copyShapeFill", "copyStyle", "copyFillStyle", "pasteStyle", "editStyle", "trigger.trace", "extendAbove", "extendBelow", "convertSmartObject", "hold_reveal", "tools.search", "input.language.protect", "input.language.activity", "input.language.edit_end", "search.trace", "layer.frame", "layer.frame.commit", "layer.frame.restore", "view.screenMode", "text.thumbnail", "text.thumbnail.trace", "cutMove", "layer.move.cancel", "caps.tip.show", "caps.tip.hide", "hook.reconciled", "hook.deaf", "hook.missed_in_ps", "renameLayer", "recover_tab", "layer.tab", "tab.chrome_check", "collapseGroups"};
static_assert(std::size(names) == static_cast<size_t>(CollapseGroups) + 1, "Action enum and names[] must stay aligned");
struct Binding { Action action=None; std::array<int,6> keys{}; int count=0; };
static ShapeDrawInput shapeDraw;
// Compiled by the settings reader, never by the low-level callback. A custom
// chord ending in either key must still use the ordinary longest-match logic.
struct PrimaryBindings {
    // A chord's last key needs the same focus/scope checks. Keep it out of
    // the single-key fast path and the PS-thread bare-key fallback.
    int toggle=0,chordEnd=0;
    bool triggers(int key) const {return key && (key==toggle || key==chordEnd);}
    bool capsPrefix=false,customTab=false,customCaps=false,customToggle=false;
    void compile(const std::array<Binding,20>& bindings,int prefix=VK_CAPITAL) {
        *this={};
        for(const auto& b:bindings){
            if(!b.count)continue;
            if(b.action==Toggle && b.count>1)chordEnd=b.keys[b.count-1];
            if(b.action==Toggle && b.count==1)toggle=b.keys[0];
            else if(b.keys[b.count-1]==VK_TAB)customTab=true;
            else if(b.keys[b.count-1]==VK_CAPITAL)customCaps=true;
            for(int i=0;i+1<b.count;++i)if(b.keys[i]==prefix)capsPrefix=true;
        }
        if(toggle && toggle!=VK_TAB && toggle!=VK_CAPITAL){
            for(const auto& b:bindings)
                if(b.count && !(b.action==Toggle && b.count==1) && b.keys[b.count-1]==toggle)
                    customToggle=true;
        }
    }
};
struct Config {
    PrimaryBindings primary;
    int prefix=VK_CAPITAL;
    // One local decision on the first down. Never published as a setting.
    bool reserveTab=false,directEdit=false;
    // A real input control may own capture while selecting text. This is
    // enough to preserve navigation, never permission to toggle Caps Lock.
    bool editorNavigation() const { return editorInput && (directEdit || capsTextInput); }
    bool focusInput=false;
    HWND shapeDrawOwner=nullptr;
    ULONGLONG shapeDrawEpoch=0;
    bool shapeDrawReady=false;
    bool transformTab=false,capsTextInput=false,dimensionOpen=false;
    bool enabled=false, textInput=false,colorEditor=false,menuTools=false,diagnostic=false,remoteCompatibility=false,searchAllowed=false,editorInput=false,typesetOpen=false,imeHook=true,shortcutCornerTip=true; HWND overlay=nullptr,gradient=nullptr,gradientOwner=nullptr,textToolOwner=nullptr,guardOwner=nullptr,guardPanel=nullptr,searchRoot=nullptr,searchFocus=nullptr; ULONGLONG sequence=0,searchEpoch=0,menuAck=0; bool openingEscape=false; std::array<Binding,20> bindings{}; bool layerMoveActive=false; HWND layerMoveOwner=nullptr; ULONGLONG layerMoveEpoch=0; bool evidenceFresh=true,frameThread=false,capsMenuKeys=false; TextThumbnailObserver::Request thumbnail{}; };
static TextThumbnailGesture::Clicks thumbnailClicks;
static TextThumbnailObserver::Observer thumbnailObserver;
// Opt-in remote clicks qualify only on a matching release in the same verified
// PS workspace. No hover, taskbar or injected Alt+Tab activation is added.
struct RemoteClickIntent {
    uintptr_t workspace=0; ULONGLONG tick=0;
    bool event(bool down,bool enabled,uintptr_t clicked,uintptr_t foreground,ULONGLONG now) {
        if(down) {workspace=enabled?clicked:0;tick=now;return false;}
        auto previous=std::exchange(workspace,0);
        return enabled && previous && clicked==previous && foreground==previous && now-tick<=2000;
    }
};
static RemoteClickIntent remoteClick;
static int alias(int key) {
    if (key==160 || key==161) return 16;
    if (key==162 || key==163) return 17;
    if (key==164 || key==165) return 18;
    return key;
}
static bool typingKey(int key) {
    return (key>='0' && key<='9') || (key>='A' && key<='Z') ||
        (key>=VK_NUMPAD0 && key<=VK_DIVIDE) || (key>=VK_OEM_1 && key<=VK_OEM_3) ||
        (key>=VK_OEM_4 && key<=VK_OEM_8) || key==VK_OEM_102 || key==VK_PACKET ||
        key==VK_PROCESSKEY || key==VK_SPACE || key==VK_RETURN || key==VK_BACK || key==VK_TAB;
}
static bool sideButton(int vk){return vk==VK_XBUTTON1 || vk==VK_XBUTTON2;}
static bool rolePrefixKey(int vk){
    return vk==VK_TAB || vk==VK_CAPITAL || vk==VK_OEM_3 || vk==VK_SPACE ||
        (vk>=VK_F1 && vk<=VK_F24) || sideButton(vk);
}
struct KeyMachine {
    // Retain physical ownership across a binding change until the matching up.
    int prefix=VK_CAPITAL,menuKey=VK_TAB;
    std::array<bool,256> physical{}, held{}, consumed{};
    std::array<ULONGLONG,256> downTick{};
    int pending=-1; bool used=false,searchConsumed=false,frameNative=false,frameSolo=false,nativeCaps=false;
    bool capsCopyD=false,capsCopyC=false,capsTipActive=false;
    bool shiftCapsPending=false,shiftCapsReleased=false;
    ULONGLONG pressTime=0,frameId=0,frameStart=0; int framePhase=2;
    DWORD menuDownStamp=0;
    struct ReconcileResult { int count=0; int firstKey=0; ULONGLONG maxAgeMs=0; bool hadPending=false; bool hadCapsTip=false; };
    void cancelGesture() { pending=-1; used=true; capsCopyD=false; capsCopyC=false; shiftCapsPending=false; }
    void seed(int raw,ULONGLONG now=0) { physical[raw]=held[alias(raw)]=true; downTick[raw]=now; }
    // A missing release is cancellation only. Never feed it to event(), where
    // a prefix release could pin a menu or complete an operation.
    ReconcileResult releaseChord(int key,ULONGLONG now) {
        if((key!=menuKey && key!=prefix && key!=VK_TAB && key!=VK_CAPITAL && key!=VK_OEM_3 && key!='X') || !physical[key] || !consumed[key])return {};
        ReconcileResult result{1,key,now>=downTick[key]?now-downTick[key]:0,pending==key,false};
        if(result.hadPending)cancelGesture();
        if(key==prefix){
            capsCopyD=capsCopyC=false;
            shiftCapsPending=false;
            result.hadCapsTip=std::exchange(capsTipActive,false);
        }
        physical[key]=held[key]=consumed[key]=false;
        downTick[key]=0;
        return result;
    }
    ReconcileResult resetAll(ULONGLONG now) {
        ReconcileResult res{};
        for(int k=0;k<256;++k) {
            if(physical[k] || held[k] || consumed[k]) {
                if(!res.firstKey) res.firstKey=k;
                ++res.count;
                if(downTick[k] && now>=downTick[k]) {
                    const ULONGLONG age=now-downTick[k];
                    if(age>res.maxAgeMs) res.maxAgeMs=age;
                }
            }
            physical[k]=held[k]=consumed[k]=false;
            downTick[k]=0;
        }
        res.hadPending=pending!=-1;
        res.hadCapsTip=capsTipActive;
        pending=-1; used=false; searchConsumed=false; nativeCaps=false;
        capsCopyD=false; capsCopyC=false; capsTipActive=false;
        shiftCapsPending=shiftCapsReleased=false;
        frameSolo=frameNative=false;framePhase=2;frameStart=pressTime=0;
        return res;
    }
    ReconcileResult reconcileTracked(ULONGLONG now,const std::array<bool,256>& rawDown,
                                     const std::array<ULONGLONG,256>& rawUpTick,
                                     const std::array<bool,256>& asyncDown,bool idleLong) {
        ReconcileResult res{};
        auto recordCleared=[&](int k) {
            if(!res.firstKey) res.firstKey=k;
            ++res.count;
            if(downTick[k] && now>=downTick[k]) {
                const ULONGLONG age=now-downTick[k];
                if(age>res.maxAgeMs) res.maxAgeMs=age;
            }
            downTick[k]=0;
        };
        for(int k=0;k<256;++k) {
            if(!physical[k]) continue;
            const int key=alias(k);
            const bool isConsumed=consumed[key];
            bool released=false;
            if(!isConsumed) {
                released=!asyncDown[k] && !rawDown[k];
            } else {
                const bool primary=key==menuKey || key==prefix || key==VK_TAB || key==VK_CAPITAL || key==VK_OEM_3;
                const bool rawSawUp=!rawDown[k] && rawUpTick[k]>0 &&
                    (primary?rawUpTick[k]>downTick[k]:rawUpTick[k]>=downTick[k]);
                const bool rawAliasUp=key!=k && !rawDown[key] && rawUpTick[key]>0 && rawUpTick[key]>=downTick[k];
                released=rawSawUp || rawAliasUp || (idleLong && !rawDown[k] && !rawDown[key] && !asyncDown[k]);
            }
            if(released) {
                physical[k]=false;
                // These keys have no aliases. Retire both flags together
                // so reconciliation reports one release, not two.
                if(key==menuKey || key==prefix || key==VK_CAPITAL || key==VK_TAB || key==VK_OEM_3)consumed[key]=false;
                recordCleared(k);
            }
        }
        // Recompute aliased held states from physical keys.
        for(int group=0;group<3;++group) {
            const int key=VK_SHIFT+group,left=VK_LSHIFT+2*group;
            held[key]=physical[key] || physical[left] || physical[left+1];
            if(!held[key] && consumed[key]) consumed[key]=false;
        }
        for(int k=0;k<256;++k) {
            const int key=alias(k);
            if(key==16 || key==17 || key==18) continue;
            held[k]=physical[k];
            if(!held[k] && consumed[k]) {
                const bool rawSawUp=!rawDown[k] && rawUpTick[k]>0 && rawUpTick[k]>=downTick[k];
                if(rawSawUp || idleLong || !asyncDown[k]) {
                    consumed[k]=false;
                    recordCleared(k);
                }
            }
        }
        if(!physical[prefix] && !consumed[prefix]) {
            nativeCaps=false; capsCopyD=false; capsCopyC=false; shiftCapsPending=false;
            if(capsTipActive) { capsTipActive=false; res.hadCapsTip=true; }
        }
        if(pending!=-1 && !physical[pending] && !consumed[alias(pending)]) {
            res.hadPending=true;
            cancelGesture();
        }
        return res;
    }
    void reconcileModifiers(unsigned down) {
        for(int group=0;group<3;++group) {
            const int key=VK_SHIFT+group,left=VK_LSHIFT+2*group;
            // A consumed modifier may not reach Windows' async state.
            if(consumed[key])continue;
            physical[key]=false;physical[left]=(down&(1u<<(group*2)))!=0;physical[left+1]=(down&(2u<<(group*2)))!=0;
            held[key]=physical[left] || physical[left+1];
        }
    }
    bool modified() const { return held[16] || held[17] || held[18] || held[91] || held[92]; }
    bool onlyShift() const {return held[VK_SHIFT] && !held[VK_CONTROL] && !held[VK_MENU] && !held[VK_LWIN] && !held[VK_RWIN];}
    bool screenChord() const {return held[VK_CONTROL] && held[VK_SHIFT] && !held[VK_MENU] && !held[VK_LWIN] && !held[VK_RWIN] && !held[prefix];}
    bool frameChord() const {return !held[VK_CONTROL] && !held[VK_MENU] && !held[VK_LWIN] && !held[VK_RWIN] && !held[prefix];}
    bool nativeCapsRequested(const Config& cfg) const {
        if(!held[VK_CONTROL] || !held[VK_MENU] || physical[VK_RMENU] || held[VK_SHIFT] || held[VK_LWIN] || held[VK_RWIN])return false;
        for(const auto& binding:cfg.bindings){
            const auto end=binding.keys.begin()+binding.count;
            if(std::find(binding.keys.begin(),end,VK_CAPITAL)!=end &&
               std::find(binding.keys.begin(),end,VK_CONTROL)!=end && std::find(binding.keys.begin(),end,VK_MENU)!=end &&
               std::find(binding.keys.begin(),end,VK_SHIFT)==end)return false;
        }
        return true;
    }
    void toggleMenu(int key,bool visible,bool colorEditor,Action& action,ULONGLONG now,DWORD stamp) {
        if(visible){pending=-1;action=colorEditor?Toggle:Hide;}
        else {menuKey=pending=key;used=false;pressTime=now;menuDownStamp=stamp;action=HoldBegin;}
    }
    bool menuTap(ULONGLONG now,DWORD upStamp) const {
        // A delayed hook callback must not turn a tap into a release over a
        // button. Only compare a fresh pair from this press, modulo DWORD wrap.
        if(!now || now<pressTime)return false;
        const DWORD downAge=DWORD(pressTime)-menuDownStamp;
        if(menuDownStamp && upStamp && downAge<=tabQueueDeadlineMs &&
           DWORD(now)-upStamp<=tabQueueDeadlineMs && now-pressTime<=tabQueueDeadlineMs+220){
            const DWORD duration=upStamp-menuDownStamp;
            if(duration<=now-pressTime+downAge)return duration<=220;
        }
        return now-pressTime<=220;
    }
    bool event(int raw,bool down,bool scope,const Config& cfg,bool visible,Action& action,ULONGLONG now=0,bool reserveOnly=false,DWORD stamp=0) {
        action=None; if (raw<0 || raw>=256) return false;
        if(!physical[prefix] && !consumed[prefix])prefix=cfg.prefix;
        if(pending==-1)menuKey=cfg.primary.toggle;
        int key=alias(raw); bool repeated=physical[raw]; physical[raw]=down;
        shiftCapsReleased=false;
        if(down && (key!=prefix || !repeated))shiftCapsPending=false;
        if(down && !repeated) downTick[raw]=now?now:GetTickCount64();
        else if(!down) downTick[raw]=0;
        held[key]=false;
        // At most two physical keys share an alias; bounded, stack-only work.
        if (key==16 || key==17 || key==18) {
            int left=160+(key==17?2:key==18?4:0);
            held[key]=physical[key] || physical[left] || physical[left+1];
        } else held[key]=physical[raw];
        if(key==prefix && nativeCaps){
            if(!down)nativeCaps=false;
            return false;
        }
        // Deliberate native Caps toggle. The original down, repeats and up
        // retain the same owner even if a modifier, focus or settings change.
        if(key==prefix && down && !repeated && scope && !reserveOnly && cfg.enabled && !visible &&
           ((prefix==VK_CAPITAL && !cfg.textInput && nativeCapsRequested(cfg)) ||
            (cfg.capsTextInput && (!modified() || onlyShift())) ||
            (prefix!=VK_CAPITAL && (cfg.editorInput || (modified() && !onlyShift()))))){
            nativeCaps=true;
            return false;
        }
        if (!down && consumed[key]) {
            consumed[key]=false;
            if(key==prefix){
                capsCopyD=false;capsCopyC=false;
                shiftCapsReleased=std::exchange(shiftCapsPending,false) && key==VK_CAPITAL && repeated && scope && !reserveOnly &&
                    cfg.enabled && !visible && !cfg.editorInput;
            }
            if(key=='F'){
                if(!searchConsumed && frameId && framePhase==0){framePhase=scope && !reserveOnly && now-frameStart<250?1:2;action=framePhase==1?FrameCommit:FrameRestore;}
                searchConsumed=false;
            }
            if (key==pending) {
                action=scope && !reserveOnly && !used?(menuTap(now,stamp)?HoldPin:HoldRelease):HoldCancel;
                pending=-1;
            }
            if(key==prefix && capsTipActive){
                capsTipActive=false;
                if(action==None)action=CapsTipHide;
            }
            return true;
        }
        // A duplicate/orphan CapsLock up is not an outside-owned press. Never
        // leak it in reserved PS scope or let it submit a gesture. A known
        // outside down still owns its matching up (repeated=true) unchanged.
        if (!down && !repeated && scope && key==VK_CAPITAL) {
            for (const auto& b:cfg.bindings) for (int i=0;i<b.count;++i)
                if (b.keys[i]==VK_CAPITAL) return true;
        }
        // A physical press owns its whole repeat/release sequence. Never
        // reinterpret it after focus, modifiers or configuration changes.
        if (down && repeated) return consumed[key];
        if (!scope || !down) return down && consumed[key];
        if(key==VK_ESCAPE && (consumed['F'] || frameNative) && !searchConsumed && framePhase==0){framePhase=2;consumed[key]=true;action=FrameRestore;return true;}
        // PS-owned dialogs reserve CapsLock without launching commands or
        // interfering with Tab/navigation/input in the dialog.
        if (reserveOnly) {
            if (key==VK_CAPITAL) for (const auto& b:cfg.bindings) for (int i=0;i<b.count;++i)
                if (b.keys[i]==VK_CAPITAL) {consumed[key]=true;return true;}
            return false;
        }
        if(key==VK_ESCAPE && cfg.layerMoveActive && cfg.searchAllowed && cfg.evidenceFresh && !cfg.textInput &&
           !cfg.editorInput && !visible && !modified() && !held[prefix]){
            consumed[key]=true;action=CancelLayerMove;return true;
        }
        // A live editor wins even when a missing delegate reserves the bare
        // shortcut. textInput alone can mean the focus monitor timed out.
        if((key==VK_TAB || (key!=VK_CAPITAL && key==cfg.primary.toggle)) &&
           (!modified() || onlyShift()) && (key==prefix || !held[prefix]) &&
           (visible ? cfg.menuTools : cfg.editorNavigation()))return false;
        // Decide the first plain press once. Repeats and releases above keep
        // that decision independent of later focus and binding publications.
        const bool nonCapsToggle=key && key!=VK_TAB && key!=VK_CAPITAL && key==cfg.primary.toggle && !cfg.primary.customToggle;
        if(!modified() && (key==VK_TAB || key==VK_CAPITAL || key==prefix || nonCapsToggle)){
            const auto& map=cfg.primary;
            if(map.toggle==key && !(key==VK_TAB?map.customTab:key==VK_CAPITAL?map.customCaps:map.customToggle)){
                if(key!=VK_CAPITAL || prefix!=key){
                    if(!visible && cfg.reserveTab)return consumed[key]=true;
                    if(visible?cfg.menuTools:cfg.editorInput)return false;
                }
                consumed[key]=true;
                toggleMenu(key,visible,cfg.colorEditor,action,now,stamp);
                return true;
            }
            if(key==prefix && map.capsPrefix && !map.customCaps){
                consumed[key]=true;
                if(cfg.enabled && cfg.shortcutCornerTip && !visible && !cfg.editorInput){
                    capsTipActive=true;action=CapsTipShow;
                }
                return true;
            }
        }
        const bool menuKeys=cfg.capsMenuKeys && visible;
        if(key=='F' && cfg.imeHook && cfg.frameThread && (frameChord() || screenChord()) && !visible)return false;
        if(key=='F' && ((!visible && frameChord()) || (held[VK_CONTROL] && (!held[VK_SHIFT] || !visible) && !held[VK_MENU] && !held[VK_LWIN] && !held[VK_RWIN] && !held[prefix]))) {
            if(!cfg.searchAllowed || cfg.textInput || !cfg.evidenceFresh || (cfg.colorEditor && visible))return false;
            consumed[key]=true;searchConsumed=held[VK_CONTROL];action=searchConsumed?(held[VK_SHIFT]?CycleScreenMode:SearchLayers):FrameLayers;
            if(!searchConsumed){frameId=now>frameId?now:frameId+1;frameStart=now;framePhase=0;frameNative=false;frameSolo=held[VK_SHIFT];}return true;
        }
        const Binding* match=nullptr;
        bool tabPrefix=false;
        for (const auto& b:cfg.bindings) {
            if(b.action==Toggle && b.count>1 &&
               (visible ? cfg.menuTools : (cfg.editorInput || cfg.capsTextInput || cfg.textInput ||
                                         cfg.focusInput || cfg.typesetOpen || cfg.guardOwner)))continue;
            if (b.action==Toggle && b.count==1 && b.keys[0]!=prefix &&
                ((!visible && cfg.editorInput) || (visible && cfg.menuTools))) continue;
            bool hasCapsPrefix=false;
            for (int i=0;i+1<b.count;++i) if (b.keys[i]==prefix) hasCapsPrefix=true;
            if(hasCapsPrefix && (nativeCaps || (held[prefix] && !consumed[prefix])))continue; // Windows owns this press even after editing ends.
            if (!menuKeys && ((hasCapsPrefix ? cfg.editorInput : cfg.textInput) || (cfg.colorEditor && visible)) &&
                ((b.action>=Select && b.action<=Bottom) || b.action>=SelectAbove)) continue;
            if (b.action==CutMove && !menuKeys && (!cfg.searchAllowed || !cfg.evidenceFresh || cfg.textInput || cfg.editorInput))continue;
            // The dimension canvas has its own Esc hierarchy. Only its foreground
            // window may own the plain key. Keep custom closing chords intact.
            if (visible && cfg.dimensionOpen && b.action==Hide && b.count==1 && key==VK_ESCAPE) continue;
            if (!b.count || (!visible && b.action==Hide &&
                !(cfg.openingEscape && key==VK_ESCAPE && b.count==1))) continue;
            for (int i=0;i<b.count-1;++i) if (b.keys[i]==9) tabPrefix=true;
            if (b.keys[b.count-1]!=key) continue;
            bool matches=true;
            for (int i=0;i<b.count;++i) if (!held[b.keys[i]] && !(b.keys[i]==prefix && visible &&
                (menuKeys || (cfg.evidenceFresh && !cfg.textInput && !cfg.colorEditor)))) matches=false;
            for (int m:{16,17,18,91,92}) {
                bool requested=false;
                for (int i=0;i<b.count;++i) if (b.keys[i]==m) requested=true;
                if (held[m]!=requested) matches=false;
            }
            if (matches && (!match || b.count>match->count)) match=&b;
        }
        if (match) {
            consumed[key]=true;
            if (match->action==Toggle)toggleMenu(key,visible,cfg.colorEditor,action,now,stamp);
            else {
                if (pending!=-1) used=true;
                if (!repeated) {
                    Action resolved=match->action;
                    if (held[prefix] && !modified()) {
                        if (resolved==CopyShapeFill) {
                            if (capsCopyC) { capsCopyD=true; resolved=CopyFillStyle; }
                            else capsCopyD=true;
                        } else if (resolved==CopyStyle) {
                            if (capsCopyD) { capsCopyC=true; resolved=CopyFillStyle; }
                            else capsCopyC=true;
                        }
                    }
                    action=resolved;
                }
            }
            return true;
        }
        if(menuKeys && !held[VK_CONTROL] && !held[VK_MENU] && !held[VK_LWIN] && !held[VK_RWIN]){
            const bool shift=held[VK_SHIFT];
            if(key=='W' || key=='S')action=key=='W'?(shift?ExtendAbove:SelectAbove):(shift?ExtendBelow:SelectBelow);
            else if(!shift)action=key=='D'?CopyShapeFill:key=='C'?CopyStyle:key=='V'?PasteStyle:key=='F'?EditStyle:None;
            if(action!=None){
                consumed[key]=true;
                if(pending!=-1)used=true;
                return true;
            }
        }
        // An unmatched letter in an owned Caps chord must not reach either
        // IME while the popup is taking focus. Editors retain their input.
        if(held[prefix] && consumed[prefix] && key>='A' && key<='Z' && !modified() &&
           (menuKeys || (!cfg.textInput && !cfg.editorInput && !cfg.colorEditor))){
            consumed[key]=true;return true;
        }
        if (key==9 && !modified() && tabPrefix) { consumed[key]=true; return true; }
        // Wait for release to distinguish Shift+Caps from Shift+Caps+W/S.
        // Explicit bindings above win. A lost release always cancels the tap.
        if (key==prefix) {
            for (const auto& b:cfg.bindings) for (int i=0;i<b.count;++i)
                if (b.keys[i]==prefix) {
                    consumed[key]=true;
                    shiftCapsPending=cfg.enabled && onlyShift() && !visible && !cfg.editorInput;
                    if(cfg.enabled && cfg.shortcutCornerTip && !visible && !cfg.editorInput && !modified()){
                        capsTipActive=true;action=CapsTipShow;
                    }
                    return true;
                }
        }
        if (pending!=-1 && key!=pending && !(cfg.colorEditor && visible)) used=true;
        return consumed[key];
    }
};
struct WinRightMachine {
    bool physical=false,mapped=false;
    bool event(bool down,bool scoped,DWORD& mouse) {
        mouse=0;
        if (down) {
            if (physical) return mapped;
            physical=true;mapped=scoped;
            if (mapped) mouse=MOUSEEVENTF_RIGHTDOWN;
            return mapped;
        }
        physical=false;
        bool consumed=mapped;mapped=false;
        if (consumed) mouse=MOUSEEVENTF_RIGHTUP;
        return consumed;
    }
};
static WinRightMachine winRight;
static bool rightInjected=false;
static constexpr UINT winRightMessage=WM_APP+20;
static constexpr UINT resetAndRenewMessage=WM_APP+21;
static constexpr UINT gradientFocusMessage=WM_APP+22;
static constexpr UINT explicitRenewMessage=WM_APP+23;
static constexpr UINT shiftCapsMessage=WM_APP+24;
static constexpr UINT applyHookConfigMessage=WM_APP+30;
static constexpr UINT reconcileKeysMessage=WM_APP+31;
static constexpr UINT renewHooksMessage=WM_APP+32;
static constexpr UINT frameActionMessage=WM_APP+33;
static constexpr UINT activationSyncMessage=WM_APP+34;
static constexpr UINT frameSetActiveMessage=WM_APP+35;
static constexpr UINT rawChordReleaseMessage=WM_APP+36;
static constexpr WPARAM RenewDeaf=1, RenewMissedInPs=2, RenewExplicit=3, RenewRetry=4;
static std::array<bool,256> gradientBlocked{};
static HWND liveKeyEditor=nullptr;
static GradientNavigation::ZoomPress nativeZoom;
static HWND rotationEditor=nullptr;
static unsigned rotationSerial=0;
static int rotationKey=-1;
static bool rotationDown=false,rotationSuppressed=false;
static void endLiveRotation(){
    if(rotationEditor)PostMessageW(rotationEditor,GradientNavigation::liveRotate,rotationSerial,0);
    rotationEditor=nullptr;rotationKey=-1;
}
static int liveKey=0,livePhysicalKey=0;
static void releaseNavigationKey(int key){
    if(key=='Z')nativeZoom={};
    if(key==rotationKey){
        rotationKey=-1;
        if(!rotationDown)endLiveRotation();
    }
    if(key==livePhysicalKey)liveKeyEditor=nullptr;
}
static std::array<bool,256> keyPressed{};
static std::array<ULONGLONG,256> keyPressedAt{};
static bool releaseObserved(int key,ULONGLONG rawUp,ULONGLONG rawDown,bool idleLong,bool navigating){
    // Swallowed navigation keys need not show up in GetAsyncKeyState.
    // An earlier raw release must not cancel the next press of the same key.
    return (idleLong && !navigating) || (rawUp && rawUp>=rawDown && rawUp>keyPressedAt[key]);
}
static std::array<bool,256> rawKeyDown{};
static std::array<ULONGLONG,256> rawKeyUpTick{};
static std::array<ULONGLONG,256> rawKeyDownTick{};
// H-9: Per-VK atomic press counters for count-based deafness detection.
static std::array<std::atomic<uint64_t>,256> hookDownCount{};
static std::array<std::atomic<uint64_t>,256> rawDownCount{};
static std::atomic<uint64_t> hookAnySeq{0};
static std::array<std::atomic<DWORD>,256> lastRoleStamp{};
// A delayed WM_INPUT must not be dated at dispatch time. In particular an
// old key-up queued behind a slow control thread cannot end the next hold.
static ULONGLONG rawEventTick(ULONGLONG now,DWORD stamp) {
    const DWORD elapsed=DWORD(now)-stamp;
    return elapsed<=now && elapsed<=INT32_MAX?now-elapsed:0;
}
// WM_INPUT and the LL callback use the same 32-bit Windows message clock.
// Ignore delayed raw packets already covered by a more recent callback.
static bool missingPrimaryCallback(DWORD rawStamp,DWORD hookStamp) {
    return static_cast<int32_t>(rawStamp-hookStamp)>100;
}
// Includes injected events, unlike the physical hook health counter. A
// queued idle snapshot must never clear a newer press.
static std::atomic<uint64_t> keyboardEpoch{1},settledEpoch{0};
struct ChordRelease {
    // The hook publishes only presses it owns. The control thread pairs
    // physical make/break from the same keyboard with that exact press.
    std::atomic<uint64_t> owned{0},released{0};
    HANDLE device=nullptr;
    uint64_t matched=0;
    DWORD downStamp=0;
    bool deferred=false;
    static bool stampNear(DWORD rawStamp,DWORD hookStamp){
        const auto delta=int32_t(rawStamp-hookStamp);
        return delta>=0 && delta<=80;
    }
    void press(DWORD stamp,uint64_t epoch){
        owned.store((epoch<<32)|stamp,std::memory_order_release);
    }
    uint64_t observe(HANDLE source,DWORD stamp,bool up){
        const auto current=owned.load(std::memory_order_acquire);
        if(!up){
            if(!device){
                device=source;
                downStamp=stamp;
                if(current){
                    matched=stampNear(stamp,DWORD(current))?current:0;
                    deferred=false;
                }else{
                    matched=0;
                    deferred=true;
                }
            }else if(device!=source){
                matched=0;
                deferred=false;
            }
            return 0;
        }
        if(!source || source!=device)return 0;
        device=nullptr;
        const auto pressStamp=std::exchange(downStamp,0);
        const bool wasDeferred=std::exchange(deferred,false);
        auto seen=std::exchange(matched,0);
        if(!seen && wasDeferred && current && stampNear(pressStamp,DWORD(current)))seen=current;
        if(!seen || seen!=current || int32_t(stamp-pressStamp)<0 || int32_t(stamp-DWORD(seen))<0)return 0;
        // The next LL callback can run before our posted message. Retire
        // only the matching press, never a later generation of this key.
        released.store(seen,std::memory_order_release);
        return seen;
    }
    bool take(uint64_t token=0){
        const auto current=owned.load(std::memory_order_acquire);
        if(!current || (token && token!=current) || released.load(std::memory_order_acquire)!=current)return false;
        clear(); // Only the hook thread writes owned.
        return true;
    }
    void clear(){owned.store(0,std::memory_order_release);}
    void resetObserver(){device=nullptr;matched=0;downStamp=0;deferred=false;}
};
static ChordRelease capsRelease,tabRelease,graveRelease,xRelease;
static std::array<ChordRelease,256> roleRelease;
static ChordRelease* chordRelease(int key){
    return key==VK_CAPITAL?&capsRelease:key==VK_TAB?&tabRelease:key==VK_OEM_3?&graveRelease:key=='X'?&xRelease:rolePrefixKey(key)?&roleRelease[key]:nullptr;
}
static std::atomic<ULONGLONG> hookThreadGapPeakMs{0},hookGapInNextPeakMs{0},hookGapOtherPeakMs{0};
static std::atomic<ULONGLONG> nextHookIntervalUs{0};
static std::atomic<bool> powerThrottlingDisabled{false};
static ULONGLONG controlThreadGapPeakMs=0;
static std::atomic<ULONGLONG> lastRenewTickMs{0};
static std::atomic<ULONGLONG> hookPumpTickMs{0};
// An occupied hook thread can miss the entire low-level delivery window.
// The control thread still runs and may have no physical Raw Input evidence.
static constexpr ULONGLONG hookTimeoutMs=1000;
static bool pumpTimedOut(ULONGLONG now,ULONGLONG previous,ULONGLONG renewed){
    return previous && now>=previous && now-previous>=hookTimeoutMs && renewed<=previous;
}
static std::atomic<ULONGLONG> lastRenewUs{0};
static std::atomic<bool> lastRenewOk{true};
static std::atomic<bool> lastRenewAttempted{false};
static std::atomic<unsigned> renewalFailures{0};
static int exitCodeOverride=0;
static HANDLE capsClaimMapping=nullptr,tabHostMapping=nullptr;
static CapsClaimShared* capsClaimShared=nullptr;
static TabHostShared* tabHostShared=nullptr;
static UINT capsMissedMessage=0,keyMissedMessage=0,tabFallbackMessage=0;

static void disableProcessPowerThrottling() {
    struct PowerThrottlingState { ULONG Version; ULONG ControlMask; ULONG StateMask; };
    constexpr ULONG kVersion = 1;
    constexpr ULONG kExecSpeed = 0x1;
    constexpr ULONG kIgnoreTimerRes = 0x4;
    constexpr int kProcessPowerThrottling = 4;
    using SetProcInfoFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    auto fn = reinterpret_cast<SetProcInfoFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"));
    if (!fn) return;
    PowerThrottlingState state{kVersion, kExecSpeed | kIgnoreTimerRes, 0};
    if (fn(GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof(state))) {
        powerThrottlingDisabled.store(true, std::memory_order_release);
        return;
    }
    state.ControlMask = kExecSpeed;
    if (fn(GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof(state))) {
        powerThrottlingDisabled.store(true, std::memory_order_release);
    }
}

static void updateAtomicMax(std::atomic<ULONGLONG>& targetMax,ULONGLONG value) {
    ULONGLONG prev=targetMax.load(std::memory_order_relaxed);
    while(value>prev && !targetMax.compare_exchange_weak(prev,value,std::memory_order_relaxed,std::memory_order_relaxed)){}
}

// H-9: Count-based deafness detection (replaces time-based H-2).
// Compares physical RIDEV_INPUTSINK keydowns (rawDown[vk]) against non-injected
// WH_KEYBOARD_LL keydowns (hookDown[vk], including swallowed keys). As long as
// hookAnySeq advances, the hook is provably alive and baselines resync, so
// arrival order, WM_INPUT delay, auto-repeat, rapid typing, and swallowed keys
// never trigger false positives.
struct CountDeafnessDetector {
    std::array<uint64_t,256> rawBaseline{};
    bool pending=false;
    bool pendingPrimary=false;
    uint64_t pendingHookSeq=0;
    ULONGLONG pendingSince=0;
    ULONGLONG lastDurationMs=0;
    int lastUnmatchedCount=0;
    std::array<ULONGLONG,4> level1Ticks{};
    int level1Count=0;

    void syncBaselines(const std::array<uint64_t,256>& raw,const std::array<uint64_t,256>& hook) {
        for(int k=0;k<256;++k) {
            rawBaseline[k]=raw[k]>hook[k]?(raw[k]-hook[k]):0;
        }
        pending=pendingPrimary=false;
        pendingHookSeq=0;
        pendingSince=0;
    }

    void onRawKeyDown(int vk,uint64_t rawCount,uint64_t hookCount,uint64_t currentHookSeq,ULONGLONG now,bool missedPrimary=false) {
        if(vk<=0 || vk>=255)return;
        // Swallowed Tab and Caps presses may never produce WM_INPUT. Their lifetime
        // hook surplus must not hide a new raw press after hook removal.
        if(missedPrimary)pendingPrimary=true;
        const uint64_t adjusted=rawCount>rawBaseline[vk]?(rawCount-rawBaseline[vk]):0;
        if((pendingPrimary || adjusted>hookCount) && !pending) {
            pending=true;
            pendingHookSeq=currentHookSeq;
            pendingSince=now;
        }
    }

    int evaluate(const std::array<uint64_t,256>& raw,const std::array<uint64_t,256>& hook,
                 uint64_t currentHookSeq,ULONGLONG now,bool psForeground) {
        uint64_t totalUnmatched=0;
        for(int k=1;k<255;++k) {
            const uint64_t adjusted=raw[k]>rawBaseline[k]?(raw[k]-rawBaseline[k]):0;
            if(adjusted>hook[k]) totalUnmatched+=(adjusted-hook[k]);
        }
        if(!totalUnmatched && pendingPrimary)totalUnmatched=1;
        if(totalUnmatched==0) {
            pending=false;
            pendingHookSeq=0;
            pendingSince=0;
            return 0;
        }
        if(!pending) {
            pending=true;
            pendingHookSeq=currentHookSeq;
            pendingSince=now;
            return 0;
        }
        if(currentHookSeq!=pendingHookSeq) {
            syncBaselines(raw,hook);
            return 0;
        }
        if(now<pendingSince || now-pendingSince<300)return 0;
        lastDurationMs=now-pendingSince;
        lastUnmatchedCount=totalUnmatched>1000000?1000000:static_cast<int>(totalUnmatched);
        syncBaselines(raw,hook);
        int kept=0;
        for(int i=0;i<level1Count;++i) {
            if(now>=level1Ticks[i] && now-level1Ticks[i]<=10000) level1Ticks[kept++]=level1Ticks[i];
        }
        level1Count=kept;
        // Level 2: 2 prior Level-1 renews within 10s, still deaf, AND Photoshop foreground.
        if(level1Count>=2 && psForeground) {
            level1Count=0;
            return 2;
        }
        if(level1Count<static_cast<int>(level1Ticks.size())) {
            level1Ticks[level1Count++]=now;
        } else {
            level1Ticks[0]=level1Ticks[1];
            level1Ticks[1]=now;
            level1Count=2;
        }
        return 1;
    }

    void reset(const std::array<uint64_t,256>& raw,const std::array<uint64_t,256>& hook) {
        syncBaselines(raw,hook);
        level1Count=0;
    }
};
static CountDeafnessDetector deafness;

static std::array<uint64_t,256> snapshotAtomicCounts(const std::array<std::atomic<uint64_t>,256>& src) {
    std::array<uint64_t,256> out{};
    for(int k=0;k<256;++k) out[k]=src[k].load(std::memory_order_relaxed);
    return out;
}

static int resolveRawVKey(const RAWKEYBOARD& kb) {
    int vk=kb.VKey;
    const bool e0=(kb.Flags&RI_KEY_E0)!=0;
    if(vk==VK_SHIFT) vk=MapVirtualKeyW(kb.MakeCode,MAPVK_VSC_TO_VK_EX);
    else if(vk==VK_CONTROL) vk=e0?VK_RCONTROL:VK_LCONTROL;
    else if(vk==VK_MENU) vk=e0?VK_RMENU:VK_LMENU;
    return (vk>=0 && vk<256)?vk:0;
}
static std::array<bool,256> sampleAsyncKeys() {
    std::array<bool,256> state{};
    for(int k=1;k<255;++k) state[k]=(GetAsyncKeyState(k)&0x8000)!=0;
    return state;
}
static bool injectRight(DWORD flags) {
    INPUT input{};input.type=INPUT_MOUSE;input.mi.dwFlags=flags;
    return SendInput(1,&input,sizeof(input))==1;
}
static Config config;        // Owned by Hook Thread (or single thread in self-tests).
static Config controlConfig; // Owned by Control Thread.
static_assert(std::is_trivially_copyable_v<Config>, "Config must stay trivially copyable for lock-free snapshot");
struct EvidenceBuffer {
    std::atomic<uint64_t> seq{0};
    Config slots[2]{};
    void write(const Config& value) {
        const auto next=seq.load(std::memory_order_relaxed)+1;
        slots[next&1u]=value;
        seq.store(next,std::memory_order_release);
    }
    bool read(Config& out) const {
        for(int attempt=0;attempt<4;++attempt) {
            const auto s1=seq.load(std::memory_order_acquire);
            if(!s1)return false;
            out=slots[s1&1u];
            const auto s2=seq.load(std::memory_order_acquire);
            if(s1==s2)return true;
        }
        return false;
    }
};
static EvidenceBuffer evidenceBuffer;
struct PsInputReader {
    HWND cachedRoot=nullptr;
    HANDLE mapping=nullptr;
    const PsInputShared* view=nullptr;
    ULONGLONG retryAt=0;
    void close() {
        if(view){UnmapViewOfFile(view);view=nullptr;}
        if(mapping){CloseHandle(mapping);mapping=nullptr;}
        cachedRoot=nullptr;retryAt=0;
    }
    PsInputSnapshot sample(HWND root,DWORD parent,ULONGLONG now) {
        if(!root || !parent)return {};
        if(root!=cachedRoot) {
            close();
            cachedRoot=root;
        }
        if(!view && now>=retryAt) {
            wchar_t name[128]{};
            std::swprintf(name,128,L"%ls%lu.%llx",psInputMapPrefix,static_cast<unsigned long>(parent),
                          static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(root)));
            HANDLE map=OpenFileMappingW(FILE_MAP_READ,FALSE,name);
            if(map) {
                const auto* mapped=static_cast<const PsInputShared*>(MapViewOfFile(map,FILE_MAP_READ,0,0,sizeof(PsInputShared)));
                if(mapped){mapping=map;view=mapped;}
                else CloseHandle(map);
            }
            if(!view)retryAt=now+1000;
        }
        if(!view)return {};
        auto snap=readPsInputState(view);
        if(!snap.valid || snap.rootHwnd!=reinterpret_cast<uint64_t>(root))return {};
        return snap;
    }
};
static PsInputReader psInputReader; // Owned exclusively by Hook Thread.
static std::atomic<ULONGLONG> diagnosticUntil{0};
static KeyMachine keys; // Owned exclusively by Hook Thread.
// Diagnostics only. The control thread can see the toggle after key-up,
// when the state of the current press can no longer explain the change.
struct NativeCapsPass {
    std::atomic<uint64_t> last{0};
    void record(DWORD pid,DWORD tick){
        last.store((uint64_t(pid)<<32)|tick,std::memory_order_release);
    }
    bool consume(DWORD pid,DWORD tick){
        const auto token=last.exchange(0,std::memory_order_acq_rel);
        return pid && (token>>32)==pid && DWORD(tick-DWORD(token))<=750;
    }
};
static NativeCapsPass nativeCapsPass;
static std::atomic<bool> capsPhysicalDown{false};
static std::atomic<bool> capsConsumedState{false};
static std::atomic<ULONGLONG> activeFrameId{0};
static std::atomic<ULONGLONG> activeFrameStart{0};
static std::atomic<int> activeFramePhase{2};
static std::atomic<bool> frameConsumedF{false};
static HWND frameEndpoint=nullptr,nativeFrameControl=nullptr;
static DWORD frameParent=0;
static ULONGLONG nativeFrameId=0,nativeFrameCommonId=0;
static UINT frameBeginMessage=0,frameCommitMessage=0,frameRestoreMessage=0,frameReleaseMessage=0;
static bool frameRawReleased=false,frameLastUpKnown=false;
static DWORD frameLastUpTime=0;
struct PassedFrameKey {
    std::atomic<uint32_t> state{0}; // 0=empty, 1=writing, 2=ready
    DWORD time=0;HWND root=nullptr;bool allowed=false,solo=false,screen=false;
};
static std::array<PassedFrameKey,64> passedFrameKeys{};static unsigned passedFrameCursor=0;
static void recordPassedFrame(DWORD time,HWND root,bool allowed,bool solo,bool screen) {
    auto& slot=passedFrameKeys[passedFrameCursor++%passedFrameKeys.size()];
    slot.state.store(1,std::memory_order_relaxed);
    slot.time=time;slot.root=root;slot.allowed=allowed;slot.solo=solo;slot.screen=screen;
    slot.state.store(2,std::memory_order_release);
}
static bool claimPassedFrame(DWORD time,HWND root,bool* solo=nullptr,bool* screen=nullptr) {
    for(auto& value:passedFrameKeys) {
        uint32_t expected=2;
        if(value.state.load(std::memory_order_acquire)==2 && value.time==time && value.root==root &&
           value.state.compare_exchange_strong(expected,0,std::memory_order_acq_rel)) {
            if(solo) *solo=value.solo;
            if(screen) *screen=value.screen;
            return value.allowed;
        }
    }
    return false;
}
struct ReconcileRequest {
    uint64_t epoch=0;
    std::array<bool,256> asyncDown{};
    std::array<bool,256> rawDown{};
    std::array<ULONGLONG,256> rawUpTick{};
    std::array<ULONGLONG,256> rawDownTick{};
    bool idleLong=false;
    bool alsoRenewDeaf=false;
    char reason[32]{};
};
struct FrameAction {
    enum Kind { ObservedRelease, Begin, Commit, Restore } kind=ObservedRelease;
    HWND control=nullptr,root=nullptr,focus=nullptr;
    ULONGLONG frameId=0,pressTick=0;
    bool solo=false,released=false;
};
static std::atomic<HWND> target{nullptr};
static std::atomic<HWND> overlayWindow{nullptr};
static std::atomic<bool> hooksEnabled{false};
static bool dismissPending=false;
static std::array<bool,3> mouseConsumed{};
static ScreenSampleClicks sampleClicks;
static bool previewPointer(int index,bool up,bool hit) {
    if(index<0 || index>=3)return false;
    if(up){bool owned=mouseConsumed[index];mouseConsumed[index]=false;return owned;}
    if(hit){mouseConsumed[index]=true;return true;}return false;
}
static std::atomic<bool> closing{false};
static DWORD controlThread=0;
static DWORD hookThread=0;
static HANDLE available=nullptr;
static std::atomic<ULONGLONG> lastInputTick{0};
static std::atomic<ULONGLONG> lastScanUs{0};
static std::atomic<ULONGLONG> inputEpoch{0};
// A second shortcut can be consumed here and never reach the PS message pump.
static std::atomic<ULONGLONG> tabInterruptedAt{0};
// The hook only reads the last published input state. It never waits for a
// host answer: a publication that predates the newest input generation cannot
// authorise a single-key action, and an unknown state never disables chords.
static void advanceInput(){inputEpoch.fetch_add(1,std::memory_order_acq_rel);}
struct ActivationGate {
    bool active=false,allowed=false,switching=false,taskbarSwitching=false,directSwitching=false;
    ULONGLONG clicked=0;
    void observe(bool scoped,ULONGLONG now) {
        if (!scoped) {active=false;allowed=false;return;}
        if (!active) {allowed=clicked && now-clicked<=2000;active=true;clicked=0;}
    }
    bool mayClearIntent(bool scoped,bool sameOrigin) const {
        return !scoped && !sameOrigin && clicked && !switching && !taskbarSwitching && !directSwitching;
    }
    void observeForeground(bool scoped,bool sameOrigin,bool taskbar,ULONGLONG now,bool transition=false) {
        // GetForegroundWindow can temporarily return NULL during activation.
        // That is no foreign application and must not consume a real click.
        // Qualification still requires a scoped HWND and bounded click age.
        if (transition) return;
        if (mayClearIntent(scoped,sameOrigin) && !taskbar)
            clicked=0;
        observe(scoped,now);
    }
    void click(bool photoshop,ULONGLONG now) {
        if (photoshop) {clicked=active?0:now;if (active) allowed=true;}
        else {clicked=0;allowed=false;}
    }
    void switchIntent(ULONGLONG now) {clicked=now;}
    void beginSwitch(ULONGLONG now) {switching=true;switchIntent(now);}
    void beginTaskbar(ULONGLONG now) {taskbarSwitching=true;switchIntent(now);}
    void beginDirect(ULONGLONG now) {directSwitching=true;click(true,now);switchIntent(now);}
    void clickTarget(bool photoshop,bool ownedMenu,ULONGLONG now) {
        if (photoshop) beginDirect(now);
        // Clicking our own menu belongs to the existing PS session. It must
        // neither revoke that session nor grant a new one from outside PS.
        else if (!ownedMenu) click(false,now);
    }
    void finishDirect(bool scoped,ULONGLONG now) {
        directSwitching=false;
        if (scoped) {active=true;allowed=true;clicked=0;}
        else switchIntent(now);
    }
    void finishTaskbar(bool scoped,ULONGLONG now) {
        taskbarSwitching=false;
        if (scoped) {active=true;allowed=true;clicked=0;}
        else switchIntent(now);
    }
    void finishSwitch(bool scoped,ULONGLONG now) {
        switching=false;
        if (scoped) {active=true;allowed=true;clicked=0;}
        else switchIntent(now);
    }
};
static ActivationGate activation;
static HWND activationOrigin=nullptr;
static LONGLONG counterFrequency=1;
static std::atomic<ULONGLONG> droppedEvents{0};
// Peaks are recorded atomically on the hook thread and drained on the control thread.
static std::atomic<ULONGLONG> keyboardPeakUs{0},pointerPeakUs{0},nextHookPeakUs{0};
static ULONGLONG microseconds() {
    LARGE_INTEGER value{};QueryPerformanceCounter(&value);
    return static_cast<ULONGLONG>((value.QuadPart/counterFrequency)*1000000+
        (value.QuadPart%counterFrequency)*1000000/counterFrequency);
}
#ifdef HOTKEY_MEASURE
// Measurement harness only (tools/measure-hook-scope.cpp). Never defined in the
// shipped HotkeyHost.exe.
extern void measureHookSample(unsigned long long,int);
static int measurementKind=0;
static bool measureDirectMode=false;
#endif
struct CallbackTiming {
    std::atomic<ULONGLONG>& peak;
    ULONGLONG start=microseconds();
    ULONGLONG forwardedUs=0;
    bool finished=false;
    ULONGLONG elapsed() const {return microseconds()-start-forwardedUs;}
    void finish(ULONGLONG end) {
        const auto duration=end-start-forwardedUs;
        updateAtomicMax(peak,duration);
        finished=true;
    }
    LRESULT next(int code,WPARAM message,LPARAM data,bool terminal=true) {
        const auto before=microseconds();
        if(terminal)finish(before);
        const auto result=CallNextHookEx(nullptr,code,message,data);
        const auto duration=microseconds()-before;
        if(!terminal)forwardedUs+=duration;
        updateAtomicMax(nextHookPeakUs,duration);
        nextHookIntervalUs.fetch_add(duration,std::memory_order_relaxed);
        return result;
    }
    ~CallbackTiming() {if(!finished)finish(microseconds());}
};
// Lock-free MPSC queue: Hook Thread + Control Thread producers, pipe writer consumer.
struct HookEvent {
    HWND pasteOwner=nullptr;
    unsigned tabDecisionCode=0;
    bool tabDirect=false,tabCanvas=false,tabReserved=false,tabRoot=false;
    ULONGLONG tabEpoch=0;
    ULONGLONG pumpAgeMs=0;
    Action action=None; HWND hwnd=nullptr,root=nullptr; POINT cursor{};
    DWORD pid=0,flags=0,time=0;UINT message=0; int key=0,modifiers=0,matched=0,unmatchedCount=0;
    bool command=false,process=false,enabled=false,repeat=false,owned=false,blocked=false;
    ULONGLONG decisionUs=0,scanUs=0,renewUs=0,gapMs=0,dropped=0;
    ULONGLONG keyboardPeakUs=0,pointerPeakUs=0,nextHookPeakUs=0,threadGapMs=0,threadGapInNextMs=0,threadGapOtherMs=0,controlThreadGapMs=0,sinceLastRenewMs=0;
    DWORD ageMs=0;
    bool attempted=false,toggleOn=false,previousToggle=false,intentional=false;
    bool activationAllowed=false,activationActive=false,taskbarSwitching=false,directSwitching=false;
    ULONGLONG activationIntent=0,inputEpoch=0,guardEpoch=0,frameId=0,menuRequest=0; int framePhase=2;
    bool guardAllowed=false,frameSolo=false;
    wchar_t windowClass[64]{};
    char reason[32]{};
};
struct QueueSlot {
    std::atomic<uint32_t> ready{0};
    HookEvent event{};
};
static constexpr uint32_t queueCapacity=1024;
// A diagnostic burst must not take the last slots from a gesture or its release.
static constexpr uint32_t queueLimit(Action action) {
    return action==TriggerTrace || action==CapsTrace || action==SearchTrace ||
           action==ActivationTrace || action==TextThumbnailTrace ? queueCapacity-16 : queueCapacity;
}
static std::array<QueueSlot,queueCapacity> queueSlots{};
static std::atomic<uint32_t> head{0}, tail{0};
static bool queueHasSpace() {
    return (head.load(std::memory_order_relaxed)-tail.load(std::memory_order_acquire))<queueCapacity;
}
static bool pushEvent(const HookEvent& ev) {
    uint32_t pos=head.load(std::memory_order_relaxed);
    for(;;) {
        const uint32_t t=tail.load(std::memory_order_acquire);
        if(pos-t>=queueLimit(ev.action)) {
            droppedEvents.fetch_add(1,std::memory_order_relaxed);
            return false;
        }
        if(head.compare_exchange_weak(pos,pos+1,std::memory_order_acq_rel,std::memory_order_relaxed)) {
            auto& slot=queueSlots[pos&(queueCapacity-1)];
            slot.event=ev;
            slot.ready.store(1,std::memory_order_release);
            if(available) SetEvent(available);
            return true;
        }
    }
}
static POINT intentOrigin{};
static bool intentRevealed=false;
static bool directCommand(Action a) {
    return a==Select || a==Color || a==Top || a==Bottom || a==SelectAbove || a==SelectBelow ||
        a==ExtendAbove || a==ExtendBelow || a==MoveUp || a==MoveDown || a==CopyShapeFill || a==CopyStyle || a==CopyFillStyle || a==PasteStyle || a==EditStyle || a==ConvertSmartObject || a==CutMove || a==RenameLayer || a==CollapseGroups;
}
// Coalesce only input already queued together; never wait for a future chord.
// Drain the queue before revealing the prefix so Caps alone opens immediately.
struct InvocationGate {
    bool active=false,shown=false;
    HookEvent begin{};
    std::vector<HookEvent> feed(const HookEvent& e) {
        if(e.action==HoldBegin){active=true;shown=false;begin=e;return {};}
        if(e.action==HoldReveal){if(active && !shown){shown=true;return {begin};}return {};}
        if(e.action==HoldPin || e.action==HoldRelease){
            if(!active)return {};
            active=false;if(!shown)return {begin,e};return {e};
        }
        if(e.action==HoldCancel){bool close=active && shown;active=false;return close?std::vector<HookEvent>{e}:std::vector<HookEvent>{};}
        if(directCommand(e.action)){
            bool close=active && shown;active=false;
            // The command owns the transient popup for these routes.
            // Only a physical Caps tap may turn it into a pinned window.
            if(close && e.action!=CopyShapeFill && e.action!=CopyStyle && e.action!=CopyFillStyle && e.action!=PasteStyle && e.action!=CutMove){
                HookEvent transition{};
                transition.action=HoldCancel;
                return {transition,e};
            }
        }
        if(e.action==Hide && e.menuRequest && active && !shown && e.menuRequest==begin.menuRequest){
            active=false;return {}; // Esc arrived before we sent the opening.
        }
        if(e.action==Hide || e.action==Dismiss)active=false;
        return {e};
    }
    bool due() const {return active && !shown;}
    HookEvent reveal(){shown=true;return begin;}
    DWORD wait() const {return due()?0:250;}
};
static ULONGLONG eventIdentity(Action action,ULONGLONG pressId,ULONGLONG frame,ULONGLONG moveEpoch) {
    // Esc cancels the current move. A previous F press can outlive its frame.
    return action==CancelLayerMove?moveEpoch:(pressId?pressId:frame);
}
static bool directLayerCommand(Action action){
    return action==PasteStyle || action==SelectAbove || action==SelectBelow ||
           action==ExtendAbove || action==ExtendBelow;
}
static void emit(Action action,HWND hwnd=nullptr,HWND root=nullptr,bool nativeFrame=false,ULONGLONG pressId=0,ULONGLONG configSequence=0,ULONGLONG menuRequest=0,ULONGLONG editEpoch=0,HWND pasteOwner=nullptr) {
    if (action==None) return;
    POINT cursor{};
    if (action==HoldRelease && !GetCursorPos(&cursor)) action=HoldCancel;
    HookEvent ev{};
    ev.action=action;ev.hwnd=hwnd;ev.root=root;ev.cursor=cursor;ev.menuRequest=menuRequest;
    ev.inputEpoch=inputEpoch.load(std::memory_order_acquire);
    ev.frameId=eventIdentity(action,pressId,activeFrameId.load(std::memory_order_relaxed),
                             action==CancelLayerMove?config.layerMoveEpoch:0);
    ev.frameSolo=(GetCurrentThreadId()==hookThread)?keys.frameSolo:false;
    ev.guardAllowed=nativeFrame;
    if(action==FrameLayers && frameEndpoint){
        PostMessageW(frameEndpoint,frameSetActiveMessage,static_cast<WPARAM>(ev.frameId),reinterpret_cast<LPARAM>(root));
    }
    if(action==Configured)ev.gapMs=configSequence?configSequence:controlConfig.sequence;
    if(action==TextThumbnail)ev.gapMs=GetTickCount64();
    if((directLayerCommand(action) || action==HoldBegin) && pasteOwner){ev.pasteOwner=pasteOwner;ev.gapMs=GetTickCount64();}
    if(action==HoldBegin){ev.guardEpoch=editEpoch;ev.gapMs=GetTickCount64();GetCursorPos(&intentOrigin);ev.cursor=intentOrigin;intentRevealed=false;}
    pushEvent(ev);
}
static bool photoshop(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd) || !IsWindowVisible(hwnd)) return false;
    wchar_t name[64]{}; GetClassNameW(hwnd,name,64);
    bool main=wcscmp(name,L"Photoshop")==0;
    if (!main && wcscmp(name,L"OWL.DocumentWindow")!=0 && wcscmp(name,L"OWL.Dock")!=0 &&
        wcscmp(name,L"OWL.FrameDrawer")!=0) return false;
    HWND root=main?hwnd:GetAncestor(hwnd,GA_ROOTOWNER);
    wchar_t rootName[64]{};GetClassNameW(root,rootName,64);
    if (wcscmp(rootName,L"Photoshop")!=0 || IsIconic(root) || !IsWindowVisible(root) ||
        !IsWindowEnabled(root) || !IsWindowEnabled(hwnd)) return false;
    DWORD pid=0,owner=0;GetWindowThreadProcessId(hwnd,&pid);GetWindowThreadProcessId(root,&owner);
    return pid && pid==owner;
}
static bool menuWindow(HWND hwnd);
static bool scope(HWND foreground=GetForegroundWindow()) {
    if (!config.enabled) return false;
    if (photoshop(foreground)) { target.store(foreground,std::memory_order_release); return true; }
    // Hide and foreground restoration are separate operations. A just-hidden
    // menu may still own foreground; it remains part of this PS key scope.
    return menuWindow(foreground) && photoshop(target.load(std::memory_order_acquire));
}
struct ProcessIdentity { DWORD pid=0;HANDLE handle=nullptr; };
static std::array<ProcessIdentity,32> photoshopProcesses{};
static std::array<std::atomic<DWORD>,32> verifiedPsPids{};
static void syncVerifiedPsPids() {
    for(size_t i=0;i<photoshopProcesses.size();++i) {
        const bool alive=photoshopProcesses[i].handle && WaitForSingleObject(photoshopProcesses[i].handle,0)==WAIT_TIMEOUT;
        verifiedPsPids[i].store(alive?photoshopProcesses[i].pid:0,std::memory_order_release);
    }
}
// Non-Photoshop foregrounds are cached with a held handle: a live handle
// proves the same process (PID reuse exits the old object), so the message
// thread does not reopen the process on every WinEvent/focus notification.
static std::array<ProcessIdentity,32> nonPhotoshopProcesses{};
static std::atomic<ULONG> processQueries{0};
// Foreground identity snapshot. The low-level hooks only compare the current
// foreground HWND with this snapshot; they never open a process or build a
// process image path. A mismatch is conservative (not PS) and wakes the
// message thread to recompute.
static std::atomic<HWND> scopeForeground{nullptr};
static std::atomic<bool> scopeIsPhotoshop{false};
static std::atomic<bool> scopeKnown{false};
static std::atomic<bool> foregroundRefreshPosted{false};
static constexpr UINT foregroundMessage=WM_APP+8;
static bool processAlive(HANDLE handle) {return handle && WaitForSingleObject(handle,0)==WAIT_TIMEOUT;}
static bool namedImage(HANDLE process,const wchar_t* expected) {
    static wchar_t path[32768];
    DWORD length=32768;
    if(!QueryFullProcessImageNameW(process,0,path,&length))return false;
    const wchar_t* name=wcsrchr(path,L'\\');name=name?name+1:path;
    return _wcsicmp(name,expected)==0;
}
struct ProcessSnapshot {
    std::array<ProcessIdentity,32> entries{};
    ULONGLONG scanUs=0;
    ~ProcessSnapshot() {for (auto& p:entries) if (p.handle) CloseHandle(p.handle);}
};
static std::unique_ptr<ProcessSnapshot> scanPhotoshopProcesses() {
    auto result=std::make_unique<ProcessSnapshot>();
    auto started=microseconds();
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if (snapshot==INVALID_HANDLE_VALUE) return nullptr;
    PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);
    if (Process32FirstW(snapshot,&entry)) do {
        if (_wcsicmp(entry.szExeFile,L"Photoshop.exe")!=0) continue;
        processQueries.fetch_add(1,std::memory_order_relaxed);
        HANDLE handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,entry.th32ProcessID);
        if (!handle) continue;
        bool valid=namedImage(handle,L"Photoshop.exe") && processAlive(handle);
        bool stored=false;
        if (valid) for (auto& p:result->entries) if (!p.handle) {p={entry.th32ProcessID,handle};stored=true;break;}
        if (!stored) CloseHandle(handle);
    } while (Process32NextW(snapshot,&entry));
    CloseHandle(snapshot);
    result->scanUs=microseconds()-started;
    return result;
}
static void applyProcesses(ProcessSnapshot& snapshot) {
    // Only this bounded handle exchange runs on the control thread. Worker
    // snapshots own their handles until the control thread takes ownership.
    for (auto& p:photoshopProcesses) if (p.handle) CloseHandle(p.handle);
    for (size_t i=0;i<photoshopProcesses.size();++i) photoshopProcesses[i]=std::exchange(snapshot.entries[i],{});
    syncVerifiedPsPids();
    lastScanUs.store(snapshot.scanUs,std::memory_order_relaxed);
}
static void refreshPhotoshopProcesses() {
    auto snapshot=scanPhotoshopProcesses();
    if (snapshot) applyProcesses(*snapshot);
}
static bool photoshopProcessWindow(HWND hwnd) {
    DWORD pid=0;GetWindowThreadProcessId(hwnd,&pid);
    if(!pid)return false;
    // A held handle keeps the process object alive, so a verified PID entry
    // cannot be a recycled PID and needs no time-based revalidation.
    for (auto& p:photoshopProcesses)
        if (p.pid==pid) {
            if(processAlive(p.handle))return true;
            if(p.handle){CloseHandle(p.handle);p={};syncVerifiedPsPids();}
            break;
        }
    for (auto& p:nonPhotoshopProcesses)
        if (p.pid==pid) {
            if(processAlive(p.handle))return false;
            CloseHandle(p.handle);p={};
        }
    // A miss verifies exactly one process: no full system enumeration, no
    // background scanner, no time window in which a running Photoshop is
    // unknown after it starts or restarts. The negative entry intentionally
    // keeps the handle so a repeated non-PS foreground costs no query.
    processQueries.fetch_add(1,std::memory_order_relaxed);
    HANDLE handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
    if(!handle)return false;
    const bool valid=namedImage(handle,L"Photoshop.exe") && processAlive(handle);
    if(!valid) {
        for (auto& p:nonPhotoshopProcesses) if (!p.handle) {p={pid,handle};return false;}
        for (auto& p:nonPhotoshopProcesses) if (!processAlive(p.handle)) {CloseHandle(p.handle);p={pid,handle};return false;}
        CloseHandle(nonPhotoshopProcesses[0].handle);nonPhotoshopProcesses[0]={pid,handle};
        return false;
    }
    for (auto& p:photoshopProcesses) if (!p.handle) {p={pid,handle};syncVerifiedPsPids();return true;}
    for (auto& p:photoshopProcesses)
        if (!processAlive(p.handle)) {CloseHandle(p.handle);p={pid,handle};syncVerifiedPsPids();return true;}
    CloseHandle(photoshopProcesses[0].handle);photoshopProcesses[0]={pid,handle};syncVerifiedPsPids();
    return true;
}
// Hook-safe identity: only the lock-free verified positive PID snapshot is consulted.
// No OpenProcess, QueryFullProcessImageNameW, handle WaitForSingleObject, or allocation.
static bool photoshopProcessWindowFast(HWND hwnd) {
    if(!hwnd)return false;
    DWORD pid=0;GetWindowThreadProcessId(hwnd,&pid);
    if(!pid)return false;
    for (const auto& slot:verifiedPsPids)
        if (slot.load(std::memory_order_acquire)==pid) return true;
    return false;
}
static void publishForegroundScope(HWND foreground,bool photoshop) {
    // Store order matters: a reader that observes a new HWND before the new
    // verdict must see the conservative older false, never a stale true.
    if(photoshop) {
        scopeForeground.store(foreground,std::memory_order_release);
        scopeIsPhotoshop.store(true,std::memory_order_release);
    } else {
        scopeIsPhotoshop.store(false,std::memory_order_release);
        scopeForeground.store(foreground,std::memory_order_release);
    }
    scopeKnown.store(true,std::memory_order_release);
}
static bool photoshopKeyScopeSlow(HWND foreground) {
    return hooksEnabled.load(std::memory_order_acquire) && (photoshopProcessWindow(foreground) ||
        (menuWindow(foreground) && photoshopProcessWindow(target.load(std::memory_order_acquire))));
}
static void updateForegroundScope(HWND foreground,bool force=false) {
    if(!foreground)return;
    if(!force && scopeKnown.load(std::memory_order_acquire) &&
       scopeForeground.load(std::memory_order_acquire)==foreground)return;
    publishForegroundScope(foreground,photoshopKeyScopeSlow(foreground));
}
static void requestForegroundRefresh(HWND foreground) {
    const DWORD dest=controlThread?controlThread:hookThread;
    if(!foreground || !dest)return;
    if(foregroundRefreshPosted.exchange(true,std::memory_order_acq_rel))return;
    if(!PostThreadMessageW(dest,foregroundMessage,0,reinterpret_cast<LPARAM>(foreground)))
        foregroundRefreshPosted.store(false,std::memory_order_release);
}
// Called only from the low-level hooks. Never opens a process.
static bool photoshopKeyScope(HWND foreground=GetForegroundWindow()) {
    if(!hooksEnabled.load(std::memory_order_acquire) || !foreground)return false;
    if(scopeForeground.load(std::memory_order_acquire)!=foreground) {
        requestForegroundRefresh(foreground);
        // H-5: Zero-blocking fast-path against the verified Photoshop PID
        // cache so the first key after Alt+Tab or switching between PS
        // main/floating windows is not leaked before WinEvent arrives.
        if(photoshopProcessWindowFast(foreground) ||
           (menuWindow(foreground) && photoshopProcessWindowFast(target.load(std::memory_order_acquire)))) {
            return true;
        }
        return false;
    }
    return scopeIsPhotoshop.load(std::memory_order_acquire);
}
// Only the frozen, process-verified Layers list. No tree enumeration, COM,
// UIA, filesystem, allocations or blocking messages in the mouse hook.
static bool previewGuardWindow(HWND clicked) {
    HWND owner=config.guardOwner,panel=config.guardPanel;
    if(!owner || !panel || !clicked || IsWindowVisible(config.overlay) ||
       !IsWindow(owner) || IsIconic(owner) || !IsWindowVisible(owner) ||
       !IsWindow(panel) || !IsWindowVisible(panel) ||
       (clicked!=panel && !IsChild(panel,clicked)) || !photoshopProcessWindowFast(owner))return false;
    DWORD ownerPid=0,panelPid=0,clickPid=0;
    GetWindowThreadProcessId(owner,&ownerPid);GetWindowThreadProcessId(panel,&panelPid);GetWindowThreadProcessId(clicked,&clickPid);
    wchar_t ownerClass[32]{},panelClass[32]{};GetClassNameW(owner,ownerClass,32);GetClassNameW(panel,panelClass,32);
    return ownerPid && ownerPid==panelPid && ownerPid==clickPid && wcscmp(ownerClass,L"Photoshop")==0 &&
        wcscmp(panelClass,L"PSViewC")==0 && GetDlgCtrlID(panel)==0 && GetAncestor(panel,GA_ROOTOWNER)==owner;
}
static HWND remoteWorkspace(HWND child) {
    if(!child || !IsWindowVisible(child) || !IsWindowEnabled(child))return nullptr;
    HWND root=GetAncestor(child,GA_ROOT);
    if(!photoshop(root) || !photoshopProcessWindowFast(root))return nullptr;
    DWORD childPid=0,rootPid=0;
    GetWindowThreadProcessId(child,&childPid);GetWindowThreadProcessId(root,&rootPid);
    return childPid && childPid==rootPid?GetAncestor(root,GA_ROOTOWNER):nullptr;
}
static bool textToolAllowsClick(const Config& settings,int index,HWND workspace) {
    return settings.enabled && settings.textToolOwner && (settings.typesetOpen || (index==0 && workspace==settings.textToolOwner));
}
static bool gradientWorkspace(HWND hwnd,const Config& settings) {
    if(!hwnd || !settings.gradientOwner || GetAncestor(hwnd,GA_ROOTOWNER)!=settings.gradientOwner)return false;
    const HWND root=GetAncestor(hwnd,GA_ROOT);
    if(root!=settings.gradientOwner && !GradientNavigation::windowClass(root,L"OWL.DocumentWindow") &&
        !GradientNavigation::windowClass(root,L"OWL.Dock"))return false;
    DWORD pid=0,ownerPid=0;
    GetWindowThreadProcessId(hwnd,&pid);
    GetWindowThreadProcessId(settings.gradientOwner,&ownerPid);
    return pid && pid==ownerPid;
}
// F owns its view through the frame transaction. An extra navigationDown
// would schedule a second, independent view read while F is still dispatching.
static bool gradientToolGesture(int key,bool modified){
    return key!='F' && GradientNavigation::navigationIntent(key,modified);
}
static bool gradientCanvasFocused(HWND foreground,const Config& settings){
    if(settings.editorInput || !gradientWorkspace(foreground,settings) ||
        GetPropW(settings.gradient,GradientNavigation::editorIdleProperty)!=settings.gradientOwner)return false;
    const HWND canvas=GradientNavigation::keyboardCanvas(settings.gradient,settings.gradientOwner);
    if(!canvas || GetAncestor(canvas,GA_ROOT)!=foreground)return false;
    GUITHREADINFO focus{};focus.cbSize=sizeof(focus);
    return GetGUIThreadInfo(GetWindowThreadProcessId(foreground,nullptr),&focus) &&
        focus.hwndActive==foreground && !(focus.flags&0x1e) &&
        (focus.hwndFocus==canvas || focus.hwndFocus==GetPropW(settings.gradient,GradientNavigation::imageProperty)) &&
        !focus.hwndCaret && !focus.hwndMenuOwner && !focus.hwndCapture && !focus.hwndMoveSize;
}
static bool gradientCanvasKeys(HWND foreground,const Config& settings){
    return !settings.textInput && gradientCanvasFocused(foreground,settings);
}
static bool gradientPointerScope(HWND foreground,HWND pointed,const Config& settings,bool beganInCanvas) {
    return (foreground==settings.gradient || gradientWorkspace(foreground,settings)) &&
           (beganInCanvas || gradientWorkspace(pointed,settings));
}
static bool gradientNavigationLocked(const Config& settings) {
    return settings.gradient && settings.gradientOwner &&
        GetPropW(settings.gradient,GradientNavigation::ownerProperty)==settings.gradientOwner;
}
static bool gradientNavigationPointer(HWND pointed,const Config& settings,int button,bool firstZoom=false) {
    const auto image=static_cast<HWND>(GetPropW(settings.gradient,GradientNavigation::imageProperty));
    const HWND canvas=image?GetParent(image):nullptr;
    if(!canvas || !IsWindowVisible(image) || !gradientWorkspace(image,settings))return false;
    const bool onImage=pointed==image || IsChild(image,pointed);
    const bool onScrollbar=GradientNavigation::scrollbar(pointed,canvas,image);
    const bool wheelZoom=button<0 && onImage && (GetAsyncKeyState(VK_LMENU)&0x8000) &&
        !GradientNavigation::sampling(settings.gradient);
    return GradientNavigation::pointer(button,onImage,onScrollbar,firstZoom || wheelZoom || GradientNavigation::held());
}
static bool taskbarWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t name[64]{};GetClassNameW(GetAncestor(hwnd,GA_ROOT),name,64);
    return wcscmp(name,L"Shell_TrayWnd")==0 || wcscmp(name,L"Shell_SecondaryTrayWnd")==0 ||
           wcscmp(name,L"TaskListThumbnailWnd")==0;
}
static void observeActivation(HWND foreground,bool scoped,ULONGLONG now) {
    // If a taskbar/Alt+Tab intent activates some other application, consume
    // it there; a subsequent hover into PS must not inherit that intent.
    const bool sameOrigin=foreground==activationOrigin;
    const bool checkTaskbar=foreground && activation.mayClearIntent(scoped,sameOrigin);
    const bool taskbar=checkTaskbar && taskbarWindow(foreground);
    ULONGLONG before=activation.clicked;
    activation.observeForeground(scoped,sameOrigin,taskbar,now,!foreground);
    static HWND previous=reinterpret_cast<HWND>(-1);
    static bool previousAllowed=false,previousActive=false;
    static ULONGLONG previousIntent=0;
    if (foreground!=previous || activation.allowed!=previousAllowed || activation.active!=previousActive || activation.clicked!=previousIntent) {
        HookEvent event{};event.action=ActivationTrace;event.hwnd=foreground;event.root=activationOrigin;
        event.time=static_cast<DWORD>(now);event.process=scoped;event.command=checkTaskbar?taskbar:taskbarWindow(foreground);event.gapMs=before;
        GetWindowThreadProcessId(foreground,&event.pid);GetClassNameW(foreground,event.windowClass,64);
        event.activationAllowed=activation.allowed;event.activationActive=activation.active;
        event.taskbarSwitching=activation.taskbarSwitching;event.directSwitching=activation.directSwitching;
        event.activationIntent=activation.clicked;
        pushEvent(event);
        previous=foreground;previousAllowed=activation.allowed;previousActive=activation.active;previousIntent=activation.clicked;
    }
}
static bool inside(HWND hwnd,POINT point) {
    RECT rect{}; return GetWindowRect(hwnd,&rect) && PtInRect(&rect,point);
}
static bool menuWindow(HWND hwnd) {
    const HWND overlay=overlayWindow.load(std::memory_order_acquire);
    if (!hwnd || !overlay || !IsWindow(hwnd) || !IsWindow(overlay)) return false;
    DWORD pid=0,owner=0;
    GetWindowThreadProcessId(hwnd,&pid);GetWindowThreadProcessId(overlay,&owner);
    return pid && pid==owner;
}
static bool textLanguageIntent(int key,const KeyMachine& state) {
    return key==VK_F2 && !state.held[VK_CONTROL] && !state.held[VK_MENU] &&
        !state.held[state.prefix] && !state.held[VK_LWIN] && !state.held[VK_RWIN];
}
// A consumed key starts editing only when it actually dispatched RenameLayer.
// Photoshop still owns a passed-through F2, independently of the shortcut map.
static bool renameInputIntent(int key,bool down,bool repeat,bool blocked,Action action,const KeyMachine& state) {
    return down && !repeat && (blocked ? action==RenameLayer : textLanguageIntent(key,state));
}
static bool languageActivityKey(int key,const KeyMachine& state) {
    return (key==VK_RETURN || key==VK_ESCAPE || key==VK_TAB) &&
        !state.held[VK_CONTROL] && !state.held[VK_MENU] && !state.held[state.prefix] &&
        !state.held[VK_LWIN] && !state.held[VK_RWIN];
}
static bool languageEditEndKey(int key,const KeyMachine& state) {
    return (key==VK_ESCAPE || (key==VK_RETURN && state.held[VK_CONTROL])) && !state.held[VK_MENU] &&
        !state.held[state.prefix] && !state.held[VK_LWIN] && !state.held[VK_RWIN];
}
static bool languageEditEndEvent(int key,bool down,const KeyMachine& state,int& pending) {
    if(down && languageEditEndKey(key,state)){pending=key;return true;}
    if(!down && key==pending){pending=0;return true;}
    return false;
}
static bool resumeSearchContext(bool fromMenu,const Config& cfg,HWND foreground);
static void CALLBACK languageFocusEvent(HWINEVENTHOOK,DWORD event,HWND hwnd,LONG,LONG,DWORD,DWORD) {
    if(!hwnd)return;
    if(event==EVENT_SYSTEM_FOREGROUND) {
        static HWND previous=nullptr;
        const HWND prior=std::exchange(previous,hwnd);
        const bool fromMenu=menuWindow(prior);
        // Foreground identity is decided here, on the control thread, so the
        // low-level hooks can answer from the snapshot without OpenProcess.
        updateForegroundScope(hwnd,true);
        if(hookThread) PostThreadMessageW(hookThread,activationSyncMessage,scopeIsPhotoshop.load(std::memory_order_acquire)?1:0,reinterpret_cast<LPARAM>(hwnd));
        if(!menuWindow(hwnd)) {
            const bool advanced=!resumeSearchContext(fromMenu,controlConfig,hwnd);
            if(advanced)advanceInput();
            const bool ownReturn=advanced && fromMenu && prior==controlConfig.overlay &&
                !IsWindowVisible(prior) && GetWindow(prior,GW_OWNER)==hwnd && photoshopProcessWindow(hwnd);
            emit(LanguageActivity,hwnd,ownReturn?prior:nullptr);
        }
        return;
    }
    if(event==EVENT_SYSTEM_DESKTOPSWITCH) {
        if(controlThread) PostThreadMessageW(controlThread,resetAndRenewMessage,3,0);
        return;
    }
    if(!photoshopProcessWindowFast(hwnd) && !scopeIsPhotoshop.load(std::memory_order_acquire)) return;
    if(photoshopProcessWindow(hwnd))emit(LanguageActivity,hwnd);
}
static bool searchContextMatches(const Config& cfg,HWND root,HWND focus,ULONGLONG epoch) {
    return cfg.searchAllowed && root && focus && root==cfg.searchRoot && focus==cfg.searchFocus &&
        cfg.searchEpoch==epoch;
}
static bool transformTabMatches(const Config& cfg,HWND root,const GUITHREADINFO& info,const wchar_t* name,ULONGLONG epoch) {
    return cfg.transformTab && cfg.searchEpoch==epoch && root && cfg.searchRoot==root &&
        info.hwndFocus && cfg.searchFocus==info.hwndFocus && wcscmp(name,L"PSViewC")==0 &&
        !info.hwndCaret && !info.hwndMenuOwner && !info.hwndMoveSize && !info.hwndCapture;
}
static bool capsEditorMatches(const Config& cfg,HWND root,const GUITHREADINFO& info,ULONGLONG epoch) {
    return cfg.capsTextInput && cfg.editorInput && !cfg.transformTab && !cfg.searchAllowed &&
        cfg.searchEpoch==epoch && root && root==cfg.searchRoot && info.hwndFocus && info.hwndFocus==cfg.searchFocus &&
        !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize;
}
// Panel hover and "unknown" search evidence are not proof of editing.
// Only the current keyboard focus can grant an exception to the mapping.
static void primaryInput(Config& out,const Config& evidence,HWND root,const GUITHREADINFO& info,
                         const wchar_t* name,ULONGLONG epoch,bool bareTab){
    const bool editing=info.hwndCaret || wcscmp(name,L"Edit")==0 || wcscmp(name,L"RichEdit20W")==0 ||
        wcscmp(name,L"RichEdit50W")==0 || wcscmp(name,L"ComboBox")==0;
    const bool busy=info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize;
    const bool focused=evidence.focusInput && root && root==evidence.searchRoot &&
        info.hwndFocus && info.hwndFocus==evidence.searchFocus && evidence.searchEpoch==epoch;
    out.directEdit=editing;
    out.capsTextInput=!busy && (editing || capsEditorMatches(evidence,root,info,epoch));
    out.editorInput=out.colorEditor || busy || editing ||
        (focused && !(bareTab && transformTabMatches(evidence,root,info,name,epoch)));
}
static bool shiftCapsContinuation(const KeyMachine& state,int key,bool down,bool repeat,HWND owner,HWND foreground){
    if(!owner || owner!=foreground || !state.shiftCapsPending || !state.consumed[state.prefix])return false;
    return down ? !repeat && state.onlyShift() && (key=='W' || key=='S') : key==state.prefix;
}
static bool tabInputBlocked(const Config& cfg,HWND foreground,bool bareTab=false) {
    if(cfg.colorEditor || (cfg.editorInput && !(bareTab && cfg.transformTab)))return true;
    const auto thread=GetWindowThreadProcessId(foreground,nullptr);
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!thread || !GetGUIThreadInfo(thread,&info))return cfg.editorInput;
    if(info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize || info.hwndCaret)return true;
    if(info.hwndFocus) {
        wchar_t name[32]{};GetClassNameW(info.hwndFocus,name,32);
        if(cfg.editorInput)return !transformTabMatches(cfg,GetAncestor(foreground,GA_ROOTOWNER),info,name,inputEpoch.load(std::memory_order_acquire));
        if(wcscmp(name,L"Edit")==0 || wcscmp(name,L"RichEdit20W")==0 || wcscmp(name,L"RichEdit50W")==0 || wcscmp(name,L"ComboBox")==0)return true;
    }
    return cfg.editorInput;
}
static bool searchInputAllowed(const Config& cfg,HWND foreground) {
    if(cfg.textInput || cfg.colorEditor)return false;
    const auto thread=GetWindowThreadProcessId(foreground,nullptr);
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!thread || !GetGUIThreadInfo(thread,&info) || !info.hwndFocus || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize ||
       info.hwndCaret)return false;
    HWND focus=info.hwndFocus;
    const HWND root=GetAncestor(foreground,GA_ROOTOWNER);
    // Windows can report our hidden menu's focus while activation returns to PS.
    if(cfg.overlay && !IsWindowVisible(cfg.overlay) &&
       (focus==cfg.overlay || IsChild(cfg.overlay,focus)) && IsWindow(cfg.searchFocus) &&
       GetAncestor(cfg.searchFocus,GA_ROOTOWNER)==root)focus=cfg.searchFocus;
    wchar_t name[32]{};GetClassNameW(focus,name,32);
    if(wcscmp(name,L"Edit")==0 || wcscmp(name,L"RichEdit20W")==0 || wcscmp(name,L"RichEdit50W")==0 || wcscmp(name,L"ComboBox")==0)return false;
    return searchContextMatches(cfg,root,focus,inputEpoch);
}
// The control thread is the only writer. A PS notification alone cannot
// request input: require a matching hardware press/release and a toggle edge.
static constexpr ULONG_PTR capsRestoreTag=0x50584352u;
static std::atomic<bool> sendingCapsRestore{false};
struct CapsTarget {
    HWND root=nullptr,focus=nullptr,control=nullptr;
    ULONGLONG epoch=0;
    bool matches(const CapsTarget& other) const {
        return root && root==other.root && focus==other.focus && control==other.control && epoch==other.epoch;
    }
};
struct CapsRecovery {
    CapsTarget target{};
    ULONGLONG sampled=0,started=0,release=0;
    HANDLE device=nullptr;
    DWORD stamp=0;
    bool before=false,missed=false;
    void reset(){*this={};}
    void sample(CapsTarget here,ULONGLONG now,bool on) {
        if(started)return;
        target=here;sampled=now;before=on;
    }
    void press(CapsTarget here,ULONGLONG now,DWORD time,HANDLE hardware) {
        if(!target.matches(here) || !sampled || now-sampled>600 || !time ||
           DWORD(now)-time>200 || time-DWORD(sampled)>600 || (started && DWORD(time-stamp)>8 && DWORD(stamp-time)>8)) {
            reset();return;
        }
        if(!started){started=now;stamp=time;}
        if(hardware) {
            if(device){reset();return;}
            device=hardware;
        } else missed=true;
    }
    void lift(HANDLE hardware,ULONGLONG now) {
        if(!device || hardware!=device || release){reset();return;}
        release=now;
    }
    bool take(CapsTarget here,ULONGLONG now,bool on,bool held) {
        if(!started)return false;
        if(!target.matches(here) || now-started>2000 || (release && now-release>250)) {
            reset();return false;
        }
        if(!device || !missed || !release || held || on==before)return false;
        reset();return true; // consume before SendInput, including partial/failing sends
    }
};
static CapsRecovery capsRecovery;
static bool tabRequestCurrent(ULONGLONG now,ULONGLONG press,ULONGLONG posted,
                              ULONGLONG interruption,bool layer,bool prepared=false){
    return press && press<=posted && posted<=now && now-posted<=250 &&
        now-press<=(layer && !prepared?tabLayerDeadlineMs:tabQueueDeadlineMs) && interruption<=press;
}
static bool tabEpochCurrent(ULONG_PTR captured,ULONG_PTR current,ULONG_PTR route){
    // Shift+Tab is the only observed (not consumed) Tab. Its own WM_KEYDOWN
    // advances frameInputEpoch once between dequeue and the host's receipt.
    return captured && current && (captured==current ||
        (route==TabChromeOnly && current==captured+1));
}
static bool tabFallbackBound(const Config& cfg) {
    return cfg.enabled && cfg.searchAllowed && cfg.searchRoot && cfg.searchFocus &&
        !cfg.focusInput && !cfg.textInput && !cfg.colorEditor && !cfg.menuTools &&
        !cfg.typesetOpen && !cfg.layerMoveActive && !cfg.guardOwner &&
        std::any_of(cfg.bindings.begin(),cfg.bindings.end(),[&](const Binding& b){
            return b.action==Toggle && b.count==1 && b.keys[0]==cfg.primary.toggle && rolePrefixKey(b.keys[0]);
        });
}
static bool capsBound(const Config& cfg) {
    if(!cfg.enabled || !cfg.imeHook || cfg.textInput || cfg.editorInput || cfg.colorEditor ||
       cfg.menuTools || !cfg.searchAllowed || cfg.typesetOpen)return false;
    for(const auto& b:cfg.bindings)
        for(int i=0;i<b.count;++i)if(b.keys[i]==VK_CAPITAL)return true;
    return false;
}
static CapsTarget capsTarget() {
    HWND fg=GetForegroundWindow();
    if(!fg || fg!=controlConfig.searchRoot || !capsBound(controlConfig) ||
       !photoshopProcessWindow(fg) || IsWindowVisible(controlConfig.overlay))return {};
    Config latest=controlConfig;
    evidenceBuffer.read(latest);
    if(!capsBound(latest) || latest.searchRoot!=fg || latest.searchFocus!=controlConfig.searchFocus ||
       latest.searchEpoch!=controlConfig.searchEpoch || !searchInputAllowed(latest,fg))return {};
    for(int key:{VK_CONTROL,VK_MENU,VK_SHIFT,VK_LWIN,VK_RWIN})
        if(rawKeyDown[key] || (GetAsyncKeyState(key)&0x8000))return {};
    HWND ctrl=static_cast<HWND>(GetPropW(fg,L"PhotoshopMenu.InputContext.Window.v1"));
    DWORD pid=0,owner=0,focusPid=0;
    const auto thread=GetWindowThreadProcessId(fg,&pid);
    GetWindowThreadProcessId(ctrl,&owner);
    GetWindowThreadProcessId(latest.searchFocus,&focusPid);
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!ctrl || !thread || pid!=owner || pid!=focusPid || !GetGUIThreadInfo(thread,&info) ||
       info.hwndFocus!=latest.searchFocus || GetPropW(ctrl,frameHostProp)!=frameEndpoint ||
       reinterpret_cast<ULONG_PTR>(GetPropW(ctrl,L"PhotoshopMenu.InputContext.Owner.v1"))!=frameParent)return {};
    return {fg,latest.searchFocus,ctrl,latest.searchEpoch};
}
static void pollCapsRecovery(ULONGLONG now) {
    const auto here=capsTarget();
    const bool held=rawKeyDown[VK_CAPITAL] || (GetAsyncKeyState(VK_CAPITAL)&0x8000);
    const bool on=(GetKeyState(VK_CAPITAL)&1)!=0;
    if(!capsRecovery.take(here,now,on,held)) {
        if(!held)capsRecovery.sample(here,now,on);
        return;
    }
    INPUT pair[2]{};
    for(auto& event:pair) {
        event.type=INPUT_KEYBOARD;
        event.ki.wVk=VK_CAPITAL;
        event.ki.dwExtraInfo=capsRestoreTag;
    }
    pair[1].ki.dwFlags=KEYEVENTF_KEYUP;
    if(here.matches(capsTarget()) && (GetKeyState(VK_CAPITAL)&1)==int(on) &&
       !(GetAsyncKeyState(VK_CAPITAL)&0x8000) && GetForegroundWindow()==here.root) {
        sendingCapsRestore.store(true,std::memory_order_release);
        const auto sent=SendInput(2,pair,sizeof(INPUT));
        sendingCapsRestore.store(false,std::memory_order_release);
        HookEvent ev{};ev.action=CapsState;ev.hwnd=here.root;ev.gapMs=GetTickCount64();
        ev.attempted=true;ev.key=sent;ev.toggleOn=on;
        GetWindowThreadProcessId(here.root,&ev.pid);
        pushEvent(ev);
    }
}
static void syncKeyAtomics() {
    capsPhysicalDown.store(keys.physical[VK_CAPITAL],std::memory_order_relaxed);
    capsConsumedState.store(keys.consumed[VK_CAPITAL],std::memory_order_relaxed);
    activeFrameId.store(keys.frameId,std::memory_order_relaxed);
    activeFrameStart.store(keys.frameStart,std::memory_order_relaxed);
    activeFramePhase.store(keys.framePhase,std::memory_order_relaxed);
    frameConsumedF.store(keys.consumed['F'],std::memory_order_relaxed);
}
static void emitReconciledEvent(const KeyMachine::ReconcileResult&,const char*);
static void retireObservedPress(int key,ChordRelease& chord,uint64_t token=0){
    if(!chord.take(token))return;
    const auto cleared=keys.releaseChord(key,GetTickCount64());
    if(!cleared.count)return;
    keyPressed[key]=false;
    syncKeyAtomics();
    emitReconciledEvent(cleared,"raw-chord-up");
}
static void finishNativeFrame() {
    if(nativeFrameControl && IsWindow(nativeFrameControl)) {
        const auto nonce=reinterpret_cast<ULONG_PTR>(GetPropW(nativeFrameControl,L"PhotoshopMenu.InputContext.Nonce.v1"));
        const auto message=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Control.v1");
        if(nonce && message)PostMessageW(nativeFrameControl,message,(nonce<<8)|10,LPARAM(nativeFrameId));
    }
    nativeFrameControl=nullptr;nativeFrameId=nativeFrameCommonId=0;keys.frameNative=false;
    syncKeyAtomics();
}
static void observedFrameReleaseOnHook() {
    if(keys.framePhase!=0 || !keys.frameId)return;
    frameRawReleased=true;keys.physical['F']=keys.held['F']=false;
    keys.framePhase=photoshopKeyScope(GetForegroundWindow()) && GetTickCount64()-keys.frameStart<250?1:2;
    finishNativeFrame();emit(keys.framePhase==1?FrameCommit:FrameRestore);
}
static void postFrameAction(std::unique_ptr<FrameAction> action) {
    if(!hookThread)return;
    if(PostThreadMessageW(hookThread,frameActionMessage,0,reinterpret_cast<LPARAM>(action.get()))) {
        action.release();
    }
}
// The hook can identify a numeric edit before PS drains preceding keystrokes.
// This token may stage a disabled surface. Only the PS thread can commit it.
static constexpr UINT prepareLayerTabMessage=WM_APP+37;
static std::atomic<ULONGLONG> layerPress{0};
static std::atomic<uint64_t> nextDelegationId{0},activeDelegationId{0};
static std::atomic<HWND> activeDelegationPanel{nullptr};
static HWND layerPanel=nullptr; // control thread only
static ULONGLONG layerStamp=0;
static bool interactiveMenu(HWND hwnd) {
    return IsWindowVisible(hwnd) && IsWindowEnabled(hwnd);
}
static bool tabGuardBound(const Config& cfg) {
    return cfg.enabled && rolePrefixKey(cfg.primary.toggle) &&
        !(cfg.primary.toggle==VK_TAB?cfg.primary.customTab:cfg.primary.toggle==VK_CAPITAL?cfg.primary.customCaps:cfg.primary.customToggle) &&
        !cfg.typesetOpen && !cfg.menuTools && !cfg.colorEditor && !cfg.guardOwner && !cfg.layerMoveActive &&
        !interactiveMenu(cfg.overlay) && !IsWindowVisible(cfg.gradient);
}
static bool layerMapping(const Config& cfg) {
    return cfg.primary.toggle==VK_TAB && cfg.imeHook && tabGuardBound(cfg);
}
static bool sameLayerTab(ULONGLONG now,ULONGLONG press,ULONGLONG active,ULONGLONG prepared,
                         HWND panel,HWND expected){
    return press && press==active && press==prepared && now>=press && now-press<=tabQueueDeadlineMs &&
        panel && panel==expected;
}
static void updateTabFocus(){
    const bool mapped=layerMapping(controlConfig);
    if(mapped)SetPropW(frameEndpoint,tabLayerClickProp,frameEndpoint);
    else RemovePropW(frameEndpoint,tabLayerClickProp);
    HWND focus=nullptr;
    const bool prepared=mapped && layerPanel && layerStamp && layerStamp==layerPress.load() &&
        GetTickCount64()-layerStamp<=tabQueueDeadlineMs;
    const bool allowRecover=tabFallbackBound(controlConfig) && !interactiveMenu(controlConfig.overlay) &&
        !IsWindowVisible(controlConfig.gradient);
    if(prepared)focus=layerPanel;
    else if(allowRecover)focus=controlConfig.searchFocus;
    if(tabFallbackMessage && focus)SetPropW(frameEndpoint,tabFallbackFocusProp,focus);
    else RemovePropW(frameEndpoint,tabFallbackFocusProp);
    if(prepared)SetPropW(frameEndpoint,tabPreparedTickProp,reinterpret_cast<HANDLE>(layerStamp));
    else RemovePropW(frameEndpoint,tabPreparedTickProp);
    std::uint32_t flags=tabRoleFlags(controlConfig.primary.toggle,controlConfig.prefix);
    if(controlConfig.enabled)flags|=TabHostEnabled;
    if(mapped)flags|=TabHostLayerMapped;
    if(tabGuardBound(controlConfig)){
        flags|=TabHostMapped|TabHostGuardActive;
        if(controlConfig.primary.capsPrefix)flags|=TabHostPrefixActive;
    }
    if(controlConfig.focusInput && !controlConfig.transformTab)flags|=TabHostInputActive;
    if(allowRecover)flags|=TabHostAllowRecover;
    publishTabHostState(tabHostShared,flags,reinterpret_cast<std::uint64_t>(controlConfig.searchRoot),
                        reinterpret_cast<std::uint64_t>(focus),GetTickCount64());
}
static void interruptLayerTab(){
    const auto activeId=activeDelegationId.exchange(0,std::memory_order_acq_rel);
    if(activeId) {
        activeDelegationPanel.store(nullptr,std::memory_order_release);
        publishTabDelegation(tabHostShared,0,0,0,0,0,0);
    }
    if(const auto press=layerPress.exchange(0)){
        HookEvent ev{};ev.action=LayerTab;ev.gapMs=press;ev.framePhase=0;pushEvent(ev);
        PostMessageW(frameEndpoint,prepareLayerTabMessage,0,0);
    }
}
static LRESULT CALLBACK frameProcedure(HWND window,UINT message,WPARAM wParam,LPARAM lParam) {
    if(message==prepareLayerTabMessage){
        if(wParam && wParam==layerPress.load()){
            layerStamp=wParam;layerPanel=reinterpret_cast<HWND>(lParam);
            SetTimer(window,prepareLayerTabMessage,tabQueueDeadlineMs+1,nullptr);
        }
        updateTabFocus();
        return 0;
    }
    if(message==WM_TIMER && wParam==prepareLayerTabMessage){
        if(GetTickCount64()-layerStamp>tabQueueDeadlineMs){
            KillTimer(window,prepareLayerTabMessage);
            auto expected=layerStamp;layerPress.compare_exchange_strong(expected,0);
            layerPanel=nullptr;layerStamp=0;updateTabFocus();
        }
        return 0;
    }
    if(message==frameSetActiveMessage) {
        SetPropW(window,frameActiveProp,reinterpret_cast<HANDLE>(wParam));
        SetPropW(window,frameActiveRootProp,reinterpret_cast<HANDLE>(lParam));
        return 0;
    }
    if(message==WM_WTSSESSION_CHANGE) {
        if(controlThread && (wParam==WTS_SESSION_LOCK || wParam==WTS_SESSION_UNLOCK ||
                             wParam==WTS_REMOTE_CONNECT || wParam==WTS_REMOTE_DISCONNECT ||
                             wParam==WTS_CONSOLE_CONNECT || wParam==WTS_CONSOLE_DISCONNECT)) {
            PostThreadMessageW(controlThread,resetAndRenewMessage,1,static_cast<LPARAM>(wParam));
        }
        return 0;
    }
    if(message==WM_POWERBROADCAST) {
        if(controlThread && (wParam==PBT_APMRESUMEAUTOMATIC || wParam==PBT_APMRESUMESUSPEND)) {
            PostThreadMessageW(controlThread,resetAndRenewMessage,2,static_cast<LPARAM>(wParam));
        }
        return TRUE;
    }
    if(message==WM_INPUT) {
        RAWINPUT input{};UINT bytes=sizeof(input);
        if(GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam),RID_INPUT,&input,&bytes,sizeof(RAWINPUTHEADER))!=UINT(-1) &&
           input.header.dwType==RIM_TYPEKEYBOARD) {
            const bool isUp=(input.data.keyboard.Flags&RI_KEY_BREAK)!=0;
            const auto now=GetTickCount64();
            const auto stamp=DWORD(GetMessageTime());
            const int exactVk=resolveRawVKey(input.data.keyboard);
            if(exactVk==controlConfig.primary.toggle && !isUp && input.header.hDevice && tabHostShared)
                tabHostShared->rawTabTime.store(stamp,std::memory_order_release);
            const auto observed=rolePrefixKey(exactVk)?rawEventTick(now,stamp):now;
            const int rawVk=input.data.keyboard.VKey<256?int(input.data.keyboard.VKey):0;
            if(auto* chord=chordRelease(exactVk);chord && input.header.hDevice){
                const auto token=chord->observe(input.header.hDevice,stamp,isUp);
                if(token && hookThread)PostThreadMessageW(hookThread,rawChordReleaseMessage,exactVk,LPARAM(token));
            }
            if(exactVk==VK_CAPITAL && input.header.hDevice) {
                if(isUp)capsRecovery.lift(input.header.hDevice,now);
                else capsRecovery.press(capsTarget(),now,DWORD(GetMessageTime()),input.header.hDevice);
            } else if(!isUp && (rawVk==VK_CONTROL || rawVk==VK_MENU || rawVk==VK_SHIFT ||
                       exactVk==VK_LWIN || exactVk==VK_RWIN))capsRecovery.reset();
            if(exactVk>0 && exactVk<255) {
                rawKeyDown[exactVk]=!isUp;
                if(isUp) rawKeyUpTick[exactVk]=observed; else rawKeyDownTick[exactVk]=observed;
            }
            if(rawVk>0 && rawVk<255 && rawVk!=exactVk) {
                rawKeyDown[rawVk]=!isUp;
                if(isUp) rawKeyUpTick[rawVk]=now; else rawKeyDownTick[rawVk]=now;
            }
            // H-9: Record every physical keydown (non-0xFF fake prefix) with device handle.
            if(!isUp && input.header.hDevice!=nullptr && exactVk>0 && exactVk<255 && input.data.keyboard.VKey!=0xFF) {
                const uint64_t rCount=rawDownCount[exactVk].fetch_add(1,std::memory_order_relaxed)+1;
                const uint64_t hCount=hookDownCount[exactVk].load(std::memory_order_relaxed);
                const auto seq=hookAnySeq.load(std::memory_order_acquire);
                const bool missedPrimary=(exactVk==controlConfig.primary.toggle || exactVk==controlConfig.prefix) &&
                    missingPrimaryCallback(stamp,lastRoleStamp[exactVk].load(std::memory_order_relaxed));
                deafness.onRawKeyDown(exactVk,rCount,hCount,seq,now,missedPrimary);
            }
            if(input.data.keyboard.VKey=='F' && isUp && activeFramePhase.load(std::memory_order_relaxed)==0 &&
               activeFrameId.load(std::memory_order_relaxed)!=0 &&
               static_cast<int32_t>(DWORD(GetMessageTime())-DWORD(activeFrameStart.load(std::memory_order_relaxed)))>=0) {
                auto act=std::make_unique<FrameAction>();
                act->kind=FrameAction::ObservedRelease;
                postFrameAction(std::move(act));
            }
        }
        return DefWindowProcW(window,message,wParam,lParam);
    }
    if(tabFallbackMessage && message==tabFallbackMessage) {
        // PS removed this down. Send one guarded radial open, not a
        // toggle that could close a newer menu or wait for a lost key-up.
        const auto ctrl=reinterpret_cast<HWND>(lParam);
        const auto fg=GetForegroundWindow();
        const auto fgRoot=fg?GetAncestor(fg,GA_ROOTOWNER):nullptr;
        static HWND lastCtrl=nullptr;
        static ULONG_PTR handled=0;
        if(!ctrl || !wParam || (ctrl==lastCtrl && wParam<=handled) ||
           !fg || !fgRoot || !photoshop(fg) || !photoshopProcessWindow(fg) ||
           GetPropW(fgRoot,L"PhotoshopMenu.InputContext.Window.v1")!=ctrl ||
           GetPropW(ctrl,frameHostProp)!=frameEndpoint || GetPropW(ctrl,frameRootProp)!=fgRoot ||
           reinterpret_cast<ULONG_PTR>(GetPropW(ctrl,L"PhotoshopMenu.InputContext.Owner.v1"))!=frameParent ||
           reinterpret_cast<ULONG_PTR>(GetPropW(ctrl,tabPressIdProp))!=wParam)return 0;
        const auto prop=[ctrl](const wchar_t* key){return reinterpret_cast<ULONG_PTR>(GetPropW(ctrl,key));};
        const auto stamp=prop(tabFallbackTickProp),press=prop(tabPressTimeProp);
        const auto x=prop(tabPressXProp),y=prop(tabPressYProp),epoch=prop(tabPressEpochProp);
        const bool layer=prop(tabLayerTickProp)==wParam;
        const auto delegationId=static_cast<uint64_t>(prop(tabPressDelegationProp));
        const auto panel=static_cast<HWND>(GetPropW(ctrl,tabPressFocusProp));
        const auto nowTick=GetTickCount64();
        const bool preparedByDelegation=layer && delegationId!=0 &&
            delegationId==activeDelegationId.load(std::memory_order_acquire) &&
            panel && panel==activeDelegationPanel.load(std::memory_order_acquire) &&
            press && nowTick>=press && nowTick-press<=tabQueueDeadlineMs;
        const bool prepared=preparedByDelegation ||
            (layer && sameLayerTab(nowTick,press,layerPress.load(),layerStamp,panel,layerPanel));
        const auto route=prop(tabRouteProp);
        if(!x || !y || !tabEpochCurrent(epoch,prop(frameCurrentProp),route) ||
           !tabRequestCurrent(nowTick,press,stamp,tabInterruptedAt.load(),layer,prepared) ||
           prop(tabPressIdProp)!=wParam)return 0;
        lastCtrl=ctrl;handled=wParam;
        if(route==TabChromeOnly){
            // Shift+Tab belongs to PS. This receipt can only request a live
            // check of the two bars, never an open or a hook renewal.
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            const auto tid=GetWindowThreadProcessId(ctrl,nullptr);
            if(controlConfig.primary.toggle==VK_TAB && !layer && tabGuardBound(controlConfig) && !controlConfig.focusInput &&
               panel && GetAncestor(panel,GA_ROOTOWNER)==fgRoot &&
               tid && tid==GetWindowThreadProcessId(fg,nullptr) && GetGUIThreadInfo(tid,&info) &&
               info.hwndFocus==panel && !info.hwndCaret && !info.hwndMenuOwner &&
               !info.hwndMoveSize && !info.hwndCapture && prop(tabPressIdProp)==wParam &&
               tabEpochCurrent(epoch,prop(frameCurrentProp),route))emit(TabChromeCheck);
            return 0;
        }
        if(hookThread && !layer && route!=TabReclassified)
            PostThreadMessageW(hookThread,renewHooksMessage,RenewMissedInPs,0);
        Config latest=controlConfig;
        evidenceBuffer.read(latest);
        if(prepared){
            // The DLL validated the actual list, composition and focus after
            // SetFocus. Recheck that exact edit transition, independently of
            // UIA/UXP's delayed general-purpose shortcut classification.
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            const auto tid=GetWindowThreadProcessId(ctrl,nullptr);
            auto expectedPress=press;
            auto expectedDelegation=delegationId;
            if(layerMapping(controlConfig) && layerMapping(latest) && tid &&
               GetWindowThreadProcessId(fg,nullptr)==tid && GetWindowThreadProcessId(panel,nullptr)==tid &&
               GetAncestor(panel,GA_ROOTOWNER)==fgRoot && GetGUIThreadInfo(tid,&info) &&
               info.hwndFocus==panel && !info.hwndCaret && !info.hwndMenuOwner && !info.hwndCapture &&
               !info.hwndMoveSize && prop(tabPressIdProp)==wParam && epoch==prop(frameCurrentProp) &&
               (preparedByDelegation
                   ? activeDelegationId.compare_exchange_strong(expectedDelegation,0,std::memory_order_acq_rel)
                   : layerPress.compare_exchange_strong(expectedPress,0))){
                if(preparedByDelegation){
                    activeDelegationPanel.store(nullptr,std::memory_order_release);
                    layerPress.store(0);
                }
                HookEvent ev{};ev.action=LayerTab;ev.framePhase=2;ev.root=fgRoot;ev.hwnd=panel;
                ev.inputEpoch=inputEpoch.load();ev.gapMs=press;ev.frameId=wParam;
                ev.cursor={LONG(DWORD(x-1)),LONG(DWORD(y-1))};pushEvent(ev);
            }
            updateTabFocus();
            return 0;
        }
        if(layer)return 0;
        if(fgRoot==controlConfig.searchRoot && panel==controlConfig.searchFocus &&
           tabFallbackBound(controlConfig) && tabFallbackBound(latest) &&
           latest.searchRoot==fgRoot && latest.searchFocus==controlConfig.searchFocus &&
           latest.searchEpoch==controlConfig.searchEpoch && !IsWindowVisible(latest.overlay) &&
           !IsWindowVisible(latest.gradient) && searchInputAllowed(latest,fg)) {
            HookEvent ev{};
            ev.action=RecoverTab;ev.root=fgRoot;ev.hwnd=latest.searchFocus;
            ev.inputEpoch=latest.searchEpoch;ev.gapMs=stamp;ev.flags=DWORD(route);
            ev.cursor={LONG(DWORD(x-1)),LONG(DWORD(y-1))};
            if(prop(tabPressIdProp)==wParam && epoch==prop(frameCurrentProp) &&
               tabInterruptedAt.load()<=press)pushEvent(ev);
            return 0;
        }
        // True LL miss during a brief InputFocus refresh window: if PS thread
        // confirmed non-input workspace focus and no input mode is active, still
        // emit RecoverTab with the live focus/epoch rather than dropping it.
        if(tabGuardBound(controlConfig) && tabGuardBound(latest) && !latest.focusInput &&
           !latest.colorEditor && !IsWindowVisible(latest.overlay) && !IsWindowVisible(latest.gradient)) {
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            const auto tid=GetWindowThreadProcessId(ctrl,nullptr);
            wchar_t focusClass[32]{};
            if(tid && GetWindowThreadProcessId(fg,nullptr)==tid && GetGUIThreadInfo(tid,&info) &&
               info.hwndFocus==panel && panel && !info.hwndCaret && !info.hwndMenuOwner &&
               !info.hwndCapture && !info.hwndMoveSize && GetClassNameW(panel,focusClass,32)>0 &&
               wcscmp(focusClass,L"Edit")!=0 && wcscmp(focusClass,L"RichEdit20W")!=0 &&
               wcscmp(focusClass,L"RichEdit50W")!=0 && wcscmp(focusClass,L"ComboBox")!=0 &&
               prop(tabPressIdProp)==wParam && epoch==prop(frameCurrentProp) &&
               tabInterruptedAt.load()<=press) {
                HookEvent ev{};
                ev.action=RecoverTab;ev.root=fgRoot;ev.hwnd=panel;
                ev.inputEpoch=inputEpoch.load(std::memory_order_acquire);ev.gapMs=stamp;ev.flags=DWORD(route);
                ev.cursor={LONG(DWORD(x-1)),LONG(DWORD(y-1))};
                pushEvent(ev);
            }
        }
        return 0;
    }
    // H-10 / D-1: Observe-only missed key notification from Photoshop UI threads.
    if((capsMissedMessage && message==capsMissedMessage) || (keyMissedMessage && message==keyMissedMessage)) {
        const HWND control=reinterpret_cast<HWND>(lParam);
        wchar_t name[64]{};GetClassNameW(control,name,64);
        if(controlConfig.enabled && wcscmp(name,L"PhotoshopMenu.InputContext.v1")==0 &&
           reinterpret_cast<ULONG_PTR>(GetPropW(control,L"PhotoshopMenu.InputContext.Owner.v1"))==frameParent &&
           GetPropW(control,frameHostProp)==frameEndpoint) {
            HWND fg=GetForegroundWindow();
            HookEvent ev{};
            ev.action=HookMissedInPs;
            ev.hwnd=fg;
            if(message==keyMissedMessage) {
                ev.key=static_cast<int>((wParam>>24)&0xFFu);
                ev.time=static_cast<DWORD>(wParam&0xFFFFFFu);
            } else {
                ev.key=VK_CAPITAL;
                ev.time=static_cast<DWORD>(wParam);
                const auto here=capsTarget();
                if(here.control==control)capsRecovery.press(here,GetTickCount64(),ev.time,nullptr);
            }
            GetWindowThreadProcessId(fg,&ev.pid);
            GetClassNameW(fg,ev.windowClass,64);
            ev.nextHookPeakUs=nextHookPeakUs.load(std::memory_order_relaxed);
            ev.blocked=true;
            pushEvent(ev);
            if(hookThread) PostThreadMessageW(hookThread,renewHooksMessage,RenewMissedInPs,0);
        }
        return 0;
    }
    if(message==frameReleaseMessage && wParam==activeFrameId.load(std::memory_order_relaxed) && activeFramePhase.load(std::memory_order_relaxed)==0) {
        const HWND control=reinterpret_cast<HWND>(lParam);wchar_t name[64]{};GetClassNameW(control,name,64);
        if(wcscmp(name,L"PhotoshopMenu.InputContext.v1")==0 && GetPropW(control,frameHostProp)==frameEndpoint && GetPropW(control,frameRootProp)==GetPropW(frameEndpoint,frameActiveRootProp) &&
           reinterpret_cast<ULONG_PTR>(GetPropW(control,L"PhotoshopMenu.InputContext.Owner.v1"))==frameParent &&
           static_cast<int32_t>(DWORD(reinterpret_cast<ULONG_PTR>(GetPropW(control,frameReleaseTimeProp)))-DWORD(activeFrameStart.load(std::memory_order_relaxed)))>=0) {
            auto act=std::make_unique<FrameAction>();
            act->kind=FrameAction::ObservedRelease;
            postFrameAction(std::move(act));
        }
        return 0;
    }
    if(message==frameBeginMessage || message==frameCommitMessage || message==frameRestoreMessage) {
        const HWND control=reinterpret_cast<HWND>(lParam);
        if(message!=frameBeginMessage) {
            auto act=std::make_unique<FrameAction>();
            act->kind=message==frameCommitMessage?FrameAction::Commit:FrameAction::Restore;
            act->control=control;
            act->frameId=wParam;
            act->released=reinterpret_cast<ULONGLONG>(GetPropW(control,frameReleasedProp))==wParam;
            postFrameAction(std::move(act));
            return 0;
        }
        wchar_t name[64]{};GetClassNameW(control,name,64);
        if(!controlConfig.enabled || frameConsumedF.load(std::memory_order_relaxed) || wcscmp(name,L"PhotoshopMenu.InputContext.v1")!=0 ||
           reinterpret_cast<ULONG_PTR>(GetPropW(control,L"PhotoshopMenu.InputContext.Owner.v1"))!=frameParent ||
           GetPropW(control,frameHostProp)!=frameEndpoint || reinterpret_cast<ULONGLONG>(GetPropW(control,frameIdProp))!=wParam ||
           GetPropW(control,frameEpochProp)!=GetPropW(control,frameCurrentProp))return 0;
        const HWND root=static_cast<HWND>(GetPropW(control,frameRootProp)),focus=static_cast<HWND>(GetPropW(control,frameFocusProp)),foreground=GetForegroundWindow();
        if(DWORD(GetTickCount64())-DWORD(reinterpret_cast<ULONG_PTR>(GetPropW(control,frameMessageTimeProp)))>2000)return 0;
        bool solo=false,screen=false;
        if(!claimPassedFrame(DWORD(reinterpret_cast<ULONG_PTR>(GetPropW(control,frameMessageTimeProp))),root,&solo,&screen))return 0;
        // claimPassedFrame captured Shift at key-down, even for a completed tap.
        if(GetAncestor(foreground,GA_ROOTOWNER)!=root)return 0;
        updateForegroundScope(foreground,true);
        DWORD pid=0,owner=0;const auto thread=GetWindowThreadProcessId(control,&pid);
        GUITHREADINFO info{};info.cbSize=sizeof(info);GetWindowThreadProcessId(root,&owner);
        if(!root || !focus || !photoshopKeyScopeSlow(foreground) || GetAncestor(foreground,GA_ROOTOWNER)!=root || pid!=owner ||
           !GetGUIThreadInfo(thread,&info) || info.hwndFocus!=focus || info.hwndCaret || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize)return 0;
        if(screen){emit(CycleScreenMode,focus,root,true,wParam);return 0;}
        auto act=std::make_unique<FrameAction>();
        act->kind=FrameAction::Begin;
        act->control=control;act->root=root;act->focus=focus;
        act->frameId=wParam;act->pressTick=reinterpret_cast<ULONGLONG>(GetPropW(control,frameTickProp));
        act->solo=solo;
        postFrameAction(std::move(act));
        return 0;
    }
    return DefWindowProcW(window,message,wParam,lParam);
}
static bool photoshopInputFocus(HWND foreground,const GUITHREADINFO* cached=nullptr) {
    // Hook path: the foreground snapshot, never a process query or handle wait.
    if(!photoshopKeyScope(foreground) || menuWindow(foreground))return false;
    DWORD pid=0,focusPid=0;const auto thread=GetWindowThreadProcessId(foreground,&pid);
    GUITHREADINFO info{};
    const GUITHREADINFO* active=cached;
    if(!active){
        info.cbSize=sizeof(info);
        if(!GetGUIThreadInfo(thread,&info))return false;
        active=&info;
    }
    if(!active->hwndFocus)return false;
    GetWindowThreadProcessId(active->hwndFocus,&focusPid);return pid && focusPid==pid;
}
static bool resumeSearchContext(bool fromMenu,const Config& cfg,HWND foreground) {
    if(!fromMenu || IsWindowVisible(cfg.overlay) || cfg.textInput || !cfg.searchAllowed ||
       cfg.searchEpoch!=inputEpoch || !cfg.searchFocus || !IsWindow(cfg.searchFocus) ||
       GetAncestor(foreground,GA_ROOTOWNER)!=cfg.searchRoot || !photoshopKeyScope(foreground))return false;
    wchar_t name[32]{};GetClassNameW(cfg.searchFocus,name,32);
    // Keep the generation during handoff; each key still checks the actual focus/caret.
    return wcscmp(name,L"Edit")!=0 && wcscmp(name,L"RichEdit20W")!=0 &&
        wcscmp(name,L"RichEdit50W")!=0 && wcscmp(name,L"ComboBox")!=0;
}
static bool routeKey(KeyMachine& state,int raw,bool down,bool commandScope,bool processScope,
                     const Config& cfg,bool visible,Action& action,ULONGLONG now,DWORD stamp=0) {
    // Reserve only CapsLock in PS-owned non-workspace windows. Other keys keep
    // their normal dialog/navigation behavior, and cannot launch scripts here.
    bool reserve=raw==VK_CAPITAL && cfg.prefix==VK_CAPITAL && processScope && !commandScope;
    return state.event(raw,down,commandScope || reserve,cfg,visible,action,now,reserve,stamp);
}
static unsigned physicalModifiers(bool altDown=false) {
    unsigned down=0;
    for(int i=0;i<6;++i)if(GetAsyncKeyState(VK_LSHIFT+i)&0x8000)down|=1u<<i;
    if(altDown && !(down&48))down|=16;
    return down;
}
// Only the hook thread owns this state. A tap may have already produced
// HoldPin while the renderer is still hidden. Keep the press identity across
// that release, but never through another input, focus or menu generation.
// A fast Enter, Tab can arrive before Photoshop dispatches the Enter.
// Only a verified Layers edit may hand its very next bare Tab to the menu.
struct LayerEditEnd {
    HWND root=nullptr,edit=nullptr,panel=nullptr;
    DWORD time=0;
    HWND control=nullptr;
    ULONG_PTR epoch=0;
    bool take(HWND owner,const GUITHREADINFO& info,DWORD stamp) {
        auto saved=std::exchange(*this,LayerEditEnd{});
        return saved.root && saved.root==owner && DWORD(stamp-saved.time)<=180 &&
            !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize &&
            (info.hwndFocus==saved.edit || (info.hwndFocus==saved.panel && !info.hwndCaret));
    }
    void observe(HWND owner,DWORD stamp){
        *this={};
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        const auto tid=GetWindowThreadProcessId(owner,nullptr);
        const auto ownerRoot=GetAncestor(owner,GA_ROOTOWNER);
        if(!tid || !ownerRoot || !GetGUIThreadInfo(tid,&info) || !info.hwndFocus || info.hwndCapture ||
           info.hwndMenuOwner || info.hwndMoveSize || GetAncestor(info.hwndFocus,GA_ROOTOWNER)!=ownerRoot)return;
        wchar_t name[32]{};
        GetClassNameW(info.hwndFocus,name,32);
        if(wcscmp(name,L"Edit")!=0)return;
        // Match the same complete control families as panel_context.py.
        HWND parent=GetParent(info.hwndFocus);
        for(int i=0;i<4 && parent && parent!=owner && parent!=ownerRoot;++i,parent=GetParent(parent)){
            if(!GetClassNameW(parent,name,32) || wcscmp(name,L"PSViewC")!=0 ||
               !GetDlgItem(parent,2490) || !GetDlgItem(parent,2493))continue;
            for(const auto& ids:std::array<std::array<int,3>,3>{{{6093,6097,6098},{6037,6038,6039},{6092,6093,6094}}})
                if(GetDlgItem(parent,ids[0]) && GetDlgItem(parent,ids[1]) && GetDlgItem(parent,ids[2])){
                    *this={owner,info.hwndFocus,parent,stamp};
                    control=static_cast<HWND>(GetPropW(ownerRoot,L"PhotoshopMenu.InputContext.Window.v1"));
                    if(control && GetPropW(control,frameHostProp)==frameEndpoint)
                        epoch=reinterpret_cast<ULONG_PTR>(GetPropW(control,frameCurrentProp));
                    return;
                }
        }
    }
};

struct OpeningMenu {
    ULONGLONG request=0,started=0,epoch=0;
    HWND owner=nullptr,focus=nullptr,overlay=nullptr;

    void clear(){*this={};}
    bool accepts(const Config& cfg,HWND foreground,HWND currentFocus,ULONGLONG currentEpoch,ULONGLONG now) const {
        return request && request!=cfg.menuAck && now-started<=1500 &&
            owner==foreground && focus && focus==currentFocus && epoch==currentEpoch &&
            overlay && overlay==cfg.overlay && cfg.enabled && !cfg.editorInput &&
            !cfg.menuTools && !cfg.typesetOpen && !cfg.guardOwner && !cfg.layerMoveActive;
    }
    static HWND inputFocus(const GUITHREADINFO& info){
        if(!info.hwndFocus || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize || info.hwndCaret)return nullptr;
        return info.hwndFocus;
    }
    static HWND inputFocus(HWND foreground){
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        const auto tid=GetWindowThreadProcessId(foreground,nullptr);
        if(!tid || !GetGUIThreadInfo(tid,&info))return nullptr;
        return inputFocus(info);
    }
};

// Owned by the hook thread. None of these gestures may cross a desktop switch.
static LayerEditEnd layerEnd;
static OpeningMenu opening;
static int pendingEditEnd=0;
// On activation Windows can report the PS root before its first focused child.
// A reserved Tab is already consumed, so neither PS thread hook will see it.
// Keep just that press until the next verified focus report, never re-inject it.
struct ReturningTab {
    HWND foreground=nullptr,root=nullptr,focus=nullptr;
    ULONGLONG press=0;
    POINT cursor{};
    bool released=false;
    bool current(HWND fg,ULONGLONG now)const{
        return press && fg && fg==foreground && now>=press && now-press<=220;
    }
    bool matches(const Config& cfg,ULONGLONG epoch)const{
        return released && root && root==cfg.searchRoot && (!focus || focus==cfg.searchFocus) &&
            cfg.searchEpoch==epoch && tabFallbackBound(cfg);
    }
    bool rootReady(const Config& cfg,ULONGLONG epoch,HWND active,ULONGLONG now)const{
        // Some PS builds keep keyboard focus on Photoshop itself after
        // restore. Require the focus worker to agree, not just a transient
        // WM_ACTIVATE root and never an earlier child's reserved press.
        return active==root && !focus && now>=press && now-press>=32 &&
            cfg.searchFocus==root && matches(cfg,epoch);
    }
    bool nativeReady(const PsInputSnapshot& snap,HWND active,ULONGLONG now)const{
        constexpr auto required=PsInputFocusPolicy|PsInputProtectedSurface|PsInputTypeToolKnown;
        constexpr auto editing=PsInputCanvasText|PsInputEntryPending|PsInputComposition|PsInputTypeToolActive;
        return released && active && active!=root && (!focus || focus==active) && snap.valid &&
            snap.rootHwnd==reinterpret_cast<ULONG_PTR>(root) && snap.focusHwnd==reinterpret_cast<ULONG_PTR>(active) &&
            snap.updatedTickMs>=press && snap.updatedTickMs<=now &&
            (snap.flags&required)==required && !(snap.flags&editing);
    }
};
static ReturningTab returningTab;
static void checkReturningTab(){
    if(!returningTab.press)return;
    const HWND fg=GetForegroundWindow();
    if(!returningTab.current(fg,GetTickCount64()) || !tabGuardBound(config) ||
       !photoshopProcessWindowFast(fg) || !scope(fg) || GetAncestor(fg,GA_ROOTOWNER)!=returningTab.root){
        returningTab={};return;
    }
    if(!returningTab.released)return;
    Config latest=config;
    evidenceBuffer.read(latest);
    const auto epoch=inputEpoch.load(std::memory_order_acquire);
    const bool current=latest.searchEpoch==epoch && latest.searchRoot==returningTab.root;
    const auto focus=OpeningMenu::inputFocus(fg);
    if(!tabGuardBound(latest) || (current && (latest.focusInput || latest.capsTextInput)) ||
       (focus && returningTab.focus && returningTab.focus!=focus)){
        returningTab={};return;
    }
    // During WM_ACTIVATE, the root can briefly own focus before the view or
    // an edit receives it. Do not pin that intermediate HWND as the target.
    if(!focus || GetAncestor(focus,GA_ROOTOWNER)!=returningTab.root)return;
    if(focus==returningTab.root){
        if(!returningTab.rootReady(latest,epoch,focus,GetTickCount64()))return;
    }else if(!returningTab.focus)returningTab.focus=focus;
    if(!returningTab.matches(latest,epoch) || !searchInputAllowed(latest,fg)){
        // The PS thread can confirm a new focus before UI Automation finishes.
        // Never reuse the previous foreground's sample, even on the same HWND.
        if(!latest.imeHook || (current && latest.searchFocus && latest.searchFocus!=focus))return;
        const auto now=GetTickCount64();
        const auto snap=psInputReader.sample(returningTab.root,frameParent,now);
        if(!returningTab.nativeReady(snap,focus,now))return;
    }
    HookEvent ev{};ev.action=RecoverTab;ev.root=returningTab.root;ev.hwnd=focus;
    ev.inputEpoch=epoch;ev.gapMs=returningTab.press;ev.cursor=returningTab.cursor;ev.flags=TabActivation;
    returningTab={};
    pushEvent(ev);
}
static LRESULT CALLBACK keyboard(int code,WPARAM message,LPARAM data) {
    CallbackTiming timing{keyboardPeakUs};
    if (code>=0) {
        const auto now=GetTickCount64();
        lastInputTick.store(now,std::memory_order_relaxed);
        const auto& input=*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const bool down=message==WM_KEYDOWN || message==WM_SYSKEYDOWN;
        const auto key=input.vkCode&255;
        if(down)returningTab={};
        else if(key==DWORD(config.primary.toggle) && returningTab.press)returningTab.released=true;
        if(shapeDraw.owner && down && key!=VK_LSHIFT && key!=VK_RSHIFT && key!=VK_SHIFT &&
           key!=VK_LMENU && key!=VK_RMENU && key!=VK_MENU)shapeDraw.cancel();
        const auto epoch=keyboardEpoch.fetch_add(1,std::memory_order_release)+1;
        if(key==VK_CAPITAL && (input.flags&LLKHF_INJECTED) && input.dwExtraInfo==capsRestoreTag &&
           sendingCapsRestore.load(std::memory_order_acquire)) {
            if(down)recordKeyClaim(capsClaimShared,VK_CAPITAL,input.time,now,2);
            return timing.next(code,message,data);
        }
        if(auto* chord=chordRelease(key)){
            if(!down)chord->clear();
            else if(!(input.flags&LLKHF_INJECTED) && keys.physical[key])retireObservedPress(key,*chord);
        }
        // H-9: Increment per-VK atomic counter for every non-injected keydown
        // (including swallowed keys) and advance hookAnySeq on every keyboard callback.
        if(!(input.flags&LLKHF_INJECTED)) {
            if(down && rolePrefixKey(key))lastRoleStamp[key].store(input.time,std::memory_order_relaxed);
            if(down && key>0 && key<255) hookDownCount[key].fetch_add(1,std::memory_order_relaxed);
            hookAnySeq.fetch_add(1,std::memory_order_release);
        }
        // H-10 Step 1: Stamp CapsLock claim in lock-free shared memory (zero syscalls)
        // whenever WH_KEYBOARD_LL receives VK_CAPITAL down in PS scope.
        if(down && key==VK_CAPITAL && capsClaimShared) {
            capsClaimShared->capsTimeMs.store(input.time,std::memory_order_relaxed);
            capsClaimShared->claimTickMs.store(now,std::memory_order_release);
            capsClaimShared->claimSeq.fetch_add(1,std::memory_order_release);
        }
        if(input.vkCode=='F' && (message==WM_KEYUP || message==WM_SYSKEYUP)){frameLastUpTime=input.time;frameLastUpKnown=true;}
        if(input.vkCode=='F' && down && frameRawReleased) {
            keys.consumed['F']=false;keys.physical['F']=keys.held['F']=false;frameRawReleased=false;
            syncKeyAtomics();
        }
        const int logical=alias(input.vkCode);
        // The current hook event has not updated async state yet.
        if(down && logical!=VK_SHIFT && logical!=VK_CONTROL && logical!=VK_MENU && logical!=VK_LWIN && logical!=VK_RWIN)
            keys.reconcileModifiers(physicalModifiers((input.flags&LLKHF_ALTDOWN)!=0));
        Action action;
        HWND foreground=GetForegroundWindow();
        const bool primary=logical==VK_TAB || logical==VK_CAPITAL || logical==config.prefix || config.primary.triggers(logical);
        // A WinEvent can be late, or an HWND can have been recycled. Use the
        // current foreground PID for every primary press, including key-up.
        bool processScope=photoshopKeyScope(foreground);
        if(primary && config.enabled && hooksEnabled.load(std::memory_order_acquire)){
            processScope=photoshopProcessWindowFast(foreground) ||
                (menuWindow(foreground) && photoshopProcessWindowFast(target.load(std::memory_order_acquire)));
        }
        if(down && thumbnailClicks.tracking())thumbnailClicks.cancel();
        if(down && config.thumbnail.panel && processScope)thumbnailObserver.invalidate();
        if(!down && logical==VK_SHIFT && keys.frameSolo && keys.framePhase==0 &&
           !(GetAsyncKeyState(input.vkCode==VK_LSHIFT?VK_RSHIFT:VK_LSHIFT)&0x8000)){
            keys.framePhase=processScope && GetTickCount64()-keys.frameStart<250?1:2;emit(keys.framePhase==1?FrameCommit:FrameRestore);finishNativeFrame();
        }
        const bool repeated=std::exchange(keyPressed[key],down);
        if(down && !repeated){
            if(logical!=config.primary.toggle){
                tabInterruptedAt.store(rawEventTick(now,input.time));
                interruptLayerTab();
            } else if(activeDelegationId.load(std::memory_order_relaxed) || layerPress.load(std::memory_order_relaxed)) {
                interruptLayerTab();
            }
        }
        if(down && !repeated)keyPressedAt[key]=now;
        // Alt is a prefix only. Keep both sides tracked for chords but never
        // claim the modifier itself, even while an overlay is changing focus.
        if(logical==VK_MENU){
            observeActivation(foreground,processScope,now);
            if(!down && activation.switching && !(input.flags&LLKHF_INJECTED)){
                activationOrigin=foreground;activation.finishSwitch(processScope,now);
            }
            keys.event(input.vkCode,down,false,config,false,action,now,false,input.time);
            if(down && !repeated && keys.pending!=-1 && !keys.used &&
               !(config.colorEditor && interactiveMenu(config.overlay))){
                keys.used=true;emit(HoldCancel);
            }
            return timing.next(code,message,data);
        }
        // Never start an action for typing outside our verified foreground.
        // Track the pass-through pair so an auto-repeat after switching to PS
        // cannot turn into a new shortcut. Finish already owned gestures below.
        if(typingKey(key) && !photoshopProcessWindowFast(foreground) &&
           !menuWindow(foreground) && (!config.gradient || foreground!=config.gradient) &&
           !keys.consumed[logical] && !gradientBlocked[key] && keys.pending<0 &&
           !keys.frameNative && !keys.capsTipActive && !config.diagnostic) {
            if(down && !repeated)layerEnd={};
            keys.event(input.vkCode,down,false,config,false,action,now,false,input.time);
            return timing.next(code,message,data);
        }
        static HWND compareEditor=nullptr,compareOwner=nullptr;
        if(gradientBlocked[key] && !down && logical==VK_OEM_5 && compareEditor){
            PostMessageW(compareEditor,GradientNavigation::editKeyFirst+GradientNavigation::CompareUp,
                reinterpret_cast<WPARAM>(compareOwner),reinterpret_cast<LPARAM>(foreground));
            compareEditor=compareOwner=nullptr;
        }
        const auto releasingZoom=nativeZoom;
        if(down && !repeated)nativeZoom={};
        if(!down)releaseNavigationKey(key);
        if(gradientBlocked[key]){
            if(!down)gradientBlocked[key]=false;
            return 1;
        }
        if(down && !repeated && foreground==config.gradient &&
           GradientNavigation::navigationIntent(logical,keys.modified() || (input.flags&LLKHF_ALTDOWN)) &&
           gradientNavigationLocked(config) && !GradientNavigation::sampling(foreground) &&
           GetPropW(foreground,GradientNavigation::editorIdleProperty)==config.gradientOwner){
            if(const auto canvas=GradientNavigation::keyboardCanvas(foreground,config.gradientOwner)){
                const auto workspace=GetAncestor(canvas,GA_ROOT);
                if(gradientWorkspace(workspace,config) && !IsHungAppWindow(workspace)){
                    // H-7 Step 4: Move SetForegroundWindow out of WH_KEYBOARD_LL onto Control Thread.
                    if(controlThread) PostThreadMessageW(controlThread,gradientFocusMessage,0,reinterpret_cast<LPARAM>(workspace));
                }
            }
        }
        if(down && !repeated && config.gradient && (logical=='Z' || logical==VK_SPACE || logical=='F' || logical=='R') &&
           !keys.modified() && !(input.flags&LLKHF_ALTDOWN) && !keys.held[config.prefix] &&
           GetPropW(config.gradient,GradientNavigation::liveProperty)==config.gradientOwner &&
           gradientNavigationLocked(config) && !GradientNavigation::sampling(config.gradient) &&
           (gradientCanvasFocused(foreground,config) || (foreground==config.gradient &&
            GetPropW(foreground,GradientNavigation::editorIdleProperty)==config.gradientOwner))){
            if(logical=='R'){
                if(!rotationEditor && !liveKeyEditor){
                    if(++rotationSerial==0)++rotationSerial;
                    if(PostMessageW(config.gradient,GradientNavigation::liveRotate,rotationSerial,1)){
                        rotationEditor=config.gradient;rotationKey=key;
                    }
                }
                gradientBlocked[key]=true;return 1;
            }
            if(rotationEditor){gradientBlocked[key]=true;return 1;}
            if(logical=='F'){
                if(PostMessageW(config.gradient,GradientNavigation::liveDrag,'F',0)){
                    gradientBlocked[key]=true;return 1;
                }
            }else{
                liveKeyEditor=config.gradient;liveKey=logical;livePhysicalKey=key;
                gradientBlocked[key]=true;return 1;
            }
        }
        const int localEdit=GradientNavigation::editKey(logical,(GetAsyncKeyState(VK_CONTROL)&0x8000)!=0,
            (GetAsyncKeyState(VK_SHIFT)&0x8000)!=0,(input.flags&LLKHF_ALTDOWN)!=0,
            ((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)!=0);
        if(down && !repeated && localEdit>=0 && !config.editorInput && config.gradient && !keys.consumed[logical] &&
           gradientNavigationLocked(config) && gradientCanvasKeys(foreground,config) && !GradientNavigation::sampling(config.gradient)){
            PostMessageW(config.gradient,GradientNavigation::editKeyFirst+localEdit,reinterpret_cast<WPARAM>(config.gradientOwner),
                         reinterpret_cast<LPARAM>(foreground));
            if(localEdit==GradientNavigation::CompareDown){compareEditor=config.gradient;compareOwner=config.gradientOwner;}
            gradientBlocked[key]=true;return 1;
        }
        const int configuredToggleKey=config.primary.toggle?config.primary.toggle:VK_CAPITAL;
        const bool gradientTabApply=rolePrefixKey(configuredToggleKey) &&
            logical==configuredToggleKey &&
            foreground==config.gradient && GetPropW(foreground,GradientNavigation::editorIdleProperty)==config.gradientOwner;
        if(down && !keys.consumed[logical] && !keys.modified() &&
           (logical==VK_RETURN || logical==VK_DELETE || logical==configuredToggleKey ||
            (logical==VK_CAPITAL && config.prefix==VK_CAPITAL)) &&
           config.gradient && gradientNavigationLocked(config) &&
           (gradientWorkspace(foreground,config) || (foreground==config.gradient && logical==VK_CAPITAL) || gradientTabApply)){
            if(!repeated)PostMessageW(config.gradient,logical==VK_DELETE?GradientNavigation::deleteStops:GradientNavigation::applyOverlay,
                reinterpret_cast<WPARAM>(config.gradientOwner),reinterpret_cast<LPARAM>(foreground));
            gradientBlocked[key]=true;
            return 1;
        }
        bool gradientFrame=false;
        if(config.gradient && gradientWorkspace(foreground,config)){
            const bool editing=gradientNavigationLocked(config);
            const bool frameActive=(keys.consumed['F'] || keys.frameNative) && !keys.searchConsumed && keys.framePhase==0;
            gradientFrame=editing && logical=='F' && (frameActive || keys.frameChord());
            // A legacy preview owns Photoshop's thread. Wake the editor on
            // key-down, before the first mouse gesture, without replaying input.
            // Background textInput also means "monitor timed out". Only allow
            // this notification on verified canvas focus, never a local edit.
            if(editing && down && !repeated && !keys.held[config.prefix] &&
               gradientToolGesture(logical,keys.modified() || (input.flags&LLKHF_ALTDOWN)) &&
               !GradientNavigation::sampling(config.gradient) && gradientCanvasFocused(foreground,config)){
                if(logical=='Z'){
                    nativeZoom={config.gradient,foreground,
                        static_cast<HWND>(GetPropW(config.gradient,GradientNavigation::imageProperty)),input.time};
                    // Ask Windows to retire the hit surface immediately. This
                    // posts to its owner thread without waiting for a frame.
                    if(HWND hit=GradientNavigation::ownedHit(config.gradient);hit && IsWindowVisible(hit))
                        ShowWindowAsync(hit,SW_HIDE);
                }
                PostMessageW(config.gradient,GradientNavigation::navigationDown,
                    reinterpret_cast<WPARAM>(config.gradientOwner),reinterpret_cast<LPARAM>(foreground));
            }
            if(editing && !down && gradientToolGesture(logical,false)){
                // After a rotation PS can retain Zoom even on a long scrub.
                // The same release packet lets PS verify the tool before acting.
                const bool zoomReleased=logical=='Z' && releasingZoom.matches(config.gradient,foreground,
                    static_cast<HWND>(GetPropW(config.gradient,GradientNavigation::imageProperty)),input.time,30000);
                PostMessageW(config.gradient,zoomReleased?GradientNavigation::zoomTapUp:GradientNavigation::navigationUp,
                    reinterpret_cast<WPARAM>(config.gradientOwner),reinterpret_cast<LPARAM>(foreground));
            }
            if(down && logical==VK_ESCAPE && !frameActive && !(GetAsyncKeyState(VK_CONTROL)&0x8000) &&
                !(input.flags&LLKHF_ALTDOWN) && !((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)){
                if(!repeated)PostMessageW(config.gradient,editing && GradientNavigation::sampling(config.gradient)?
                    GradientNavigation::cancelSample:WM_CLOSE,0,0);
                // Let the editor restore its preview; Photoshop's Esc would abort that script.
                gradientBlocked[key]=true;
                return 1;
            }
            if(editing && !gradientFrame && !(logical==VK_ESCAPE && frameActive) && !keys.consumed[logical]){
                const bool permitted=GradientNavigation::key(logical,(GetAsyncKeyState(VK_CONTROL)&0x8000)!=0,
                    (input.flags&LLKHF_ALTDOWN)!=0,
                    ((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)!=0);
                if(down && !permitted){
                    if(!repeated)gradientBlocked[key]=true;
                    return 1;
                }
                // The canvas yields to held navigation keys; pointer navigation invalidates the view.
                return timing.next(code,message,data);
            }
        }
        observeActivation(foreground,processScope,now);
        // An explicit task switch is activation intent, unlike mouse hover.
        if (!(input.flags&LLKHF_INJECTED) && down &&
            input.vkCode==VK_TAB && (keys.held[VK_MENU] || (input.flags&LLKHF_ALTDOWN))) {
            activationOrigin=foreground;activation.beginSwitch(now);
        }
        // A Photoshop workspace (or our own menu over it) is the only
        // qualification. The old activation heuristic is kept for diagnostics
        // and the optional remote path; it must never decide whether a key
        // works, because activation by Win+Tab, a taskbar thumbnail click, a
        // remote session or a service restart is indistinguishable to a hook.
        // Keep dialogs outside the workspace and never accept another
        // process just because its window class looks like Photoshop.
        bool commandScope=(!primary || processScope) && scope(foreground);
        bool repeat=input.vkCode<256 && keys.physical[input.vkCode];
        bool owned=input.vkCode<256 && keys.consumed[alias(input.vkCode)];
        if (input.vkCode==VK_LWIN && !(input.flags&LLKHF_INJECTED)) {
            DWORD mouse=0;
            if (winRight.event(down,processScope,mouse)) {
                // Inject from the control thread loop, never recursively in a hook.
                const DWORD dest=controlThread?controlThread:hookThread;
                if (mouse && !PostThreadMessageW(dest,winRightMessage,mouse,
                    reinterpret_cast<LPARAM>(GetForegroundWindow()))) emit(Error);
                return 1;
            }
        }
        const bool searchOwned=keys.searchConsumed;
        Config localConfig=config;
        Config evidence=config;
        evidenceBuffer.read(evidence);
        localConfig.textInput=evidence.textInput;localConfig.editorInput=evidence.editorInput;
        localConfig.focusInput=evidence.focusInput;
        localConfig.transformTab=evidence.transformTab;
        localConfig.capsTextInput=false;
        localConfig.searchAllowed=evidence.searchAllowed;localConfig.searchRoot=evidence.searchRoot;localConfig.searchFocus=evidence.searchFocus;localConfig.searchEpoch=evidence.searchEpoch;
        const bool visible=interactiveMenu(config.overlay);
        localConfig.colorEditor=evidence.colorEditor && (menuWindow(foreground) || visible);
        localConfig.menuTools=evidence.menuTools && visible;
        localConfig.dimensionOpen=localConfig.menuTools && evidence.dimensionOpen &&
            foreground==config.overlay && evidence.overlay==foreground;
        localConfig.capsMenuKeys=down && commandScope && foreground==config.overlay &&
            GetPropW(foreground,capsMenuKeysProperty)!=nullptr;
        // The hook never waits for the host. A publication authorises a
        // single-key action only when it was produced for this exact input
        // generation, workspace root and focus window; otherwise the key is
        // passed through and no command runs. Explicit Caps chords are not
        // gated by staleness (holding Caps is not typing).
        localConfig.evidenceFresh=false;
        const ULONGLONG currentEpoch=inputEpoch.load(std::memory_order_acquire);
        // Only menu-letter aliases use this focus snapshot. Physical Caps
        // chords have their own guards; F validates its own exact focus below.
        if(commandScope && visible && down && !repeated && !localConfig.capsMenuKeys && !keys.held[config.prefix] && logical!='F') {
            GUITHREADINFO evidenceFocus{};evidenceFocus.cbSize=sizeof(evidenceFocus);
            const auto thread=GetWindowThreadProcessId(foreground,nullptr);
            localConfig.evidenceFresh=thread!=0 && localConfig.searchEpoch==currentEpoch &&
                GetGUIThreadInfo(thread,&evidenceFocus) && evidenceFocus.hwndFocus &&
                evidenceFocus.hwndFocus==localConfig.searchFocus &&
                GetAncestor(foreground,GA_ROOTOWNER)==localConfig.searchRoot;
        }
        if(down && commandScope && ((config.layerMoveActive && logical==VK_ESCAPE) ||
            std::any_of(localConfig.bindings.begin(),localConfig.bindings.end(),[&](const Binding& b){
                return b.action==CutMove && b.count && b.keys[b.count-1]==logical;
            }))){
            localConfig.searchAllowed=searchInputAllowed(localConfig,foreground);
            localConfig.evidenceFresh=localConfig.searchAllowed;
        }
        if(input.vkCode=='F') {
            const HWND nativeControl=static_cast<HWND>(GetPropW(GetAncestor(foreground,GA_ROOTOWNER),L"PhotoshopMenu.InputContext.Window.v1"));
            localConfig.frameThread=localConfig.imeHook && processScope && nativeControl && GetPropW(nativeControl,frameHostProp)==frameEndpoint && reinterpret_cast<ULONG_PTR>(GetPropW(nativeControl,L"PhotoshopMenu.InputContext.Owner.v1"))==frameParent;
            localConfig.searchAllowed=searchInputAllowed(localConfig,foreground);
            localConfig.evidenceFresh=localConfig.searchAllowed;
        }
        const bool textToggle=rolePrefixKey(localConfig.primary.toggle);
        const bool isTextToggle=textToggle && logical==localConfig.primary.toggle;
        if(down && !repeated && !isTextToggle)layerEnd={};
        if(down && !repeated && (logical==VK_RETURN || logical==VK_ESCAPE) && commandScope && !visible && !keys.modified() &&
           !keys.held[config.prefix] && localConfig.enabled && textToggle)
            layerEnd.observe(foreground,input.time);
        static HWND shiftCapsOwner=nullptr;
        const bool chordEnd=logical && logical==config.primary.chordEnd;
        const bool checkPrimary=primary && down && !repeated && commandScope && !visible &&
            (logical==config.prefix || logical==VK_CAPITAL || isTextToggle || chordEnd);
        // Hovering a Layers field can keep editorInput set even after Enter.
        // Apply the same live focus test to the rest of an owned Shift+Caps
        // chord as to its first down. Never use a previous window's decision.
        const bool checkShiftCaps=commandScope && processScope && !visible &&
            shiftCapsContinuation(keys,logical,down,repeated,shiftCapsOwner,foreground);
        if(checkShiftCaps)localConfig.editorInput=true;
        GUITHREADINFO liveGui{};liveGui.cbSize=sizeof(liveGui);
        LayerEditEnd finishing{};
        bool hasLiveGui=false;
        bool nativeCanvasInput=false;
        if(checkPrimary || checkShiftCaps){
            const auto thread=GetWindowThreadProcessId(foreground,nullptr);
            hasLiveGui=thread && GetGUIThreadInfo(thread,&liveGui);
            if(hasLiveGui && (!checkShiftCaps || liveGui.hwndFocus)){
                const HWND fgRoot=GetAncestor(foreground,GA_ROOTOWNER);
                wchar_t name[32]{};
                if(liveGui.hwndFocus)GetClassNameW(liveGui.hwndFocus,name,32);
                primaryInput(localConfig,evidence,fgRoot,liveGui,name,currentEpoch,
                             isTextToggle && !keys.modified() && !keys.held[config.prefix]);
                // Live lock-free state published by InputContext.dll on the PS UI thread:
                // zero-latency protection for canvas text/IME, and avoids leaking bare Tab/`
                // during the 50-200ms Python InputFocus refresh window on verified surfaces.
                if(liveGui.hwndFocus && localConfig.imeHook && !menuWindow(foreground)) {
                    const auto psSnap=psInputReader.sample(fgRoot,frameParent,now);
                    if(psSnap.valid && (psSnap.flags&PsInputFocusPolicy) &&
                       psSnap.focusHwnd==reinterpret_cast<uint64_t>(liveGui.hwndFocus) &&
                       now>=psSnap.updatedTickMs && now-psSnap.updatedTickMs<=5000) {
                        if(psSnap.flags&(PsInputCanvasText|PsInputEntryPending|PsInputComposition)) {
                            nativeCanvasInput=true;
                            localConfig.editorInput=true;
                            localConfig.capsTextInput=true;
                        } else if(isTextToggle && !keys.modified() && !keys.held[config.prefix] &&
                                  !localConfig.colorEditor && !localConfig.typesetOpen && !localConfig.menuTools &&
                                  (psSnap.flags&PsInputProtectedSurface) &&
                                  !liveGui.hwndCaret && !liveGui.hwndCapture && !liveGui.hwndMenuOwner &&
                                  !liveGui.hwndMoveSize && wcscmp(name,L"Edit")!=0 &&
                                  wcscmp(name,L"RichEdit20W")!=0 && wcscmp(name,L"RichEdit50W")!=0 &&
                                  wcscmp(name,L"ComboBox")!=0) {
                            const bool explicitCurrentModal=evidence.focusInput &&
                                evidence.searchEpoch==currentEpoch && !evidence.transformTab;
                            if(!explicitCurrentModal) {
                                localConfig.editorInput=false;
                                localConfig.capsTextInput=false;
                            }
                        }
                    }
                }
                if(logical==config.prefix && down && liveGui.hwndFocus && !localConfig.editorInput &&
                   keys.nativeCapsRequested(localConfig))localConfig.textInput=false;
                const auto prior=layerEnd;
                if(isTextToggle && layerEnd.take(foreground,liveGui,input.time) && !keys.modified() &&
                   !keys.held[config.prefix] && !localConfig.colorEditor && !localConfig.typesetOpen){
                    localConfig.editorInput=false;
                    if(prior.edit==liveGui.hwndFocus && prior.epoch)finishing=prior;
                }
            }
        }
        if(checkPrimary && chordEnd && (!hasLiveGui ||
           !searchContextMatches(evidence,GetAncestor(foreground,GA_ROOTOWNER),liveGui.hwndFocus,currentEpoch)))
            localConfig.editorInput=true;
        static ULONGLONG nextRequest=ULONGLONG(GetCurrentProcessId())<<32;
        ULONGLONG menuRequest=0;
        if(opening.request) {
            if(!visible && commandScope && down && !repeated && logical==VK_ESCAPE &&
               !keys.modified() && opening.accepts(evidence,foreground,OpeningMenu::inputFocus(foreground),currentEpoch,now) &&
               !tabInputBlocked(localConfig,foreground)){
                localConfig.openingEscape=true;
                menuRequest=opening.request;
            }
            if(visible || !commandScope || (down && !repeated) || evidence.menuAck==opening.request)
                opening.clear();
        }
        // Decide before event() records the press. Never claim a repeat that
        // began in another window, under a modifier or with another binding.
        HWND delegatedPanel=nullptr;
        bool stageNumeric=false;
        if(checkPrimary && !repeat && isTextToggle && !localConfig.primary.customToggle && !localConfig.primary.customTab &&
           !keys.modified() && !keys.held[config.prefix] && !menuWindow(foreground) &&
           (localConfig.editorInput || !hasLiveGui || !liveGui.hwndFocus)){
            const HWND root=GetAncestor(foreground,GA_ROOTOWNER);
            const HWND ctrl=static_cast<HWND>(GetPropW(root,L"PhotoshopMenu.InputContext.Window.v1"));
            const bool delegated=logical==VK_TAB && hasLiveGui && liveGui.hwndFocus && localConfig.imeHook && frameEndpoint && ctrl &&
                GetPropW(ctrl,tabEditHostProp)==frameEndpoint &&
                GetPropW(frameEndpoint,tabLayerClickProp)==frameEndpoint &&
                GetPropW(ctrl,frameRootProp)==root &&
                reinterpret_cast<ULONG_PTR>(GetPropW(ctrl,L"PhotoshopMenu.InputContext.Owner.v1"))==frameParent &&
                GetWindowThreadProcessId(ctrl,nullptr)==GetWindowThreadProcessId(foreground,nullptr);
            // A binding to PS is not proof that its UI thread can service a
            // request now. A confirmed workspace retains the bare press even
            // while PS holds capture during a long action. Never wait on it.
            wchar_t focusClass[48]{};
            const bool canvas=hasLiveGui && liveGui.hwndFocus && !liveGui.hwndCaret &&
                !liveGui.hwndMenuOwner && !liveGui.hwndMoveSize &&
                GetClassNameW(liveGui.hwndFocus,focusClass,48) &&
                (wcscmp(focusClass,L"PSViewC")==0 || liveGui.hwndFocus==root) &&
                GetAncestor(liveGui.hwndFocus,GA_ROOTOWNER)==root;
            const bool proven=canvas && searchContextMatches(evidence,root,liveGui.hwndFocus,currentEpoch) &&
                !evidence.focusInput && !localConfig.capsTextInput && !localConfig.colorEditor &&
                !localConfig.typesetOpen && !localConfig.guardOwner && !localConfig.menuTools;
            const bool rootHandoff=logical==VK_TAB && canvas && liveGui.hwndFocus==root &&
                !localConfig.editorNavigation() && !proven && !liveGui.hwndCapture &&
                !(evidence.focusInput && evidence.searchRoot==root && evidence.searchEpoch==currentEpoch &&
                  evidence.searchFocus==root);
            localConfig.reserveTab=!localConfig.editorNavigation() &&
                (!delegated || rootHandoff || (proven && liveGui.hwndCapture));
            if(proven && !liveGui.hwndCapture){
                localConfig.reserveTab=false;localConfig.editorInput=false;
            }
            if(delegated && layerMapping(localConfig)){
                LayerEditEnd edit;
                edit.observe(foreground,input.time);
                if(edit.edit && edit.edit==liveGui.hwndFocus && GetParent(edit.edit)==edit.panel){
                    delegatedPanel=edit.panel;
                    const int id=GetDlgCtrlID(edit.edit);
                    stageNumeric=(id==6093 || id==6097 || id==6092 || id==6037 || id==6038) &&
                        GetDlgItem(edit.panel,id)==edit.edit;
                }
            }
        }
        bool unusedPrefix=keys.pending!=-1 && !keys.used;
        bool blocked=routeKey(keys,input.vkCode,down,
                     commandScope,processScope,localConfig,visible,action,GetTickCount64(),input.time);
        if(blocked && action==None && checkPrimary && isTextToggle && localConfig.reserveTab &&
           processScope && !liveGui.hwndCaret && !liveGui.hwndCapture && !liveGui.hwndMenuOwner &&
           !liveGui.hwndMoveSize && !localConfig.capsTextInput &&
           (!localConfig.focusInput || (logical==VK_TAB && evidence.searchEpoch!=currentEpoch)) &&
           tabGuardBound(localConfig)){
            POINT pt{};
            const auto root=GetAncestor(foreground,GA_ROOTOWNER);
            if(GetCursorPos(&pt))returningTab={foreground,root,
                liveGui.hwndFocus==root?nullptr:liveGui.hwndFocus,rawEventTick(now,input.time),pt,false};
        }
        if(key==DWORD(config.prefix) && down && !repeat)
            shiftCapsOwner=keys.shiftCapsPending ? foreground : nullptr;
        if(action==HoldBegin && commandScope && !visible && localConfig.overlay &&
           !localConfig.editorInput && (checkPrimary || !tabInputBlocked(localConfig,foreground))){
            if(auto focus=hasLiveGui?OpeningMenu::inputFocus(liveGui):OpeningMenu::inputFocus(foreground)){
                menuRequest=++nextRequest;
                opening={menuRequest,now,currentEpoch,foreground,focus,localConfig.overlay};
            }
        }else if(action!=Hide){
            menuRequest=0;
            if(action==HoldCancel || action==HoldRelease)opening.clear();
        }
        if(down && !repeated && blocked && !(input.flags&LLKHF_INJECTED) &&
           (rolePrefixKey(key) || (key=='X' && keys.consumed[config.prefix])))
            chordRelease(key)->press(input.time,epoch);
        syncKeyAtomics();
        if(keys.shiftCapsReleased && shiftCapsOwner==foreground && controlThread)
            PostThreadMessageW(controlThread,shiftCapsMessage,DWORD(now),reinterpret_cast<LPARAM>(foreground));
        if(keys.capsTipActive && (!commandScope || visible)){
            keys.capsTipActive=false;
            emit(CapsTipHide);
        }
        if(gradientFrame && down && !blocked && !localConfig.frameThread){
            keys.physical['F']=keys.held['F']=false;
            syncKeyAtomics();
            gradientBlocked[key]=true;
            return 1;
        }
        if(input.vkCode=='F' && !blocked && !repeat && down && commandScope) {
            recordPassedFrame(input.time,GetAncestor(foreground,GA_ROOTOWNER),(keys.frameChord() || keys.screenChord()) && (!keys.held[VK_SHIFT] || !IsWindowVisible(config.overlay)),keys.held[VK_SHIFT] && !keys.held[VK_CONTROL],keys.screenChord());
        }
        const bool chromeCheck=key==VK_TAB && config.primary.toggle==VK_TAB && down && !repeat && !blocked && commandScope && processScope &&
            !localConfig.textInput && !localConfig.editorInput && !localConfig.focusInput &&
            keys.onlyShift() && !keys.held[config.prefix] && tabGuardBound(localConfig);
        if(chromeCheck)emit(TabChromeCheck);
        if(!processScope)pendingEditEnd=0;
        const bool renameIntent=renameInputIntent(input.vkCode,down,repeat,blocked,action,keys);
        const bool inputEvent=renameIntent || input.vkCode=='F' || input.vkCode==VK_RETURN ||
            input.vkCode==VK_ESCAPE || input.vkCode==VK_TAB || input.vkCode==VK_F2;
        const bool psInput=inputEvent && photoshopInputFocus(foreground,hasLiveGui?&liveGui:nullptr);
        if(inputEvent && !psInput)pendingEditEnd=0;
        if(psInput && (!down || !repeat)) {
            if(renameIntent) {
                advanceInput();emit(LanguageProtect);
            } else if(!blocked) {
                if(languageEditEndEvent(input.vkCode,down,keys,pendingEditEnd)){advanceInput();emit(LanguageEditEnd);}
                else if(down && languageActivityKey(input.vkCode,keys)){
                    advanceInput();emit(LanguageActivity);
                }
                else if(down && input.vkCode=='F' && !keys.modified())emit(LanguageActivity,foreground);
            }
        }
        if(delegatedPanel && !blocked){
            const auto press=rawEventTick(now,input.time);
            const auto rootHwnd=GetAncestor(foreground,GA_ROOTOWNER);
            const auto id=nextDelegationId.fetch_add(1,std::memory_order_relaxed)+1;
            activeDelegationPanel.store(delegatedPanel,std::memory_order_release);
            activeDelegationId.store(id,std::memory_order_release);
            publishTabDelegation(tabHostShared,id,reinterpret_cast<uint64_t>(rootHwnd),
                                 reinterpret_cast<uint64_t>(liveGui.hwndFocus),
                                 reinterpret_cast<uint64_t>(delegatedPanel),press,input.time);
            layerPress.store(press);
            if(!PostMessageW(frameEndpoint,prepareLayerTabMessage,WPARAM(press),LPARAM(delegatedPanel)))layerPress.store(0);
            else if(press && stageNumeric){
                HookEvent ev{};ev.action=LayerTab;ev.framePhase=1;ev.root=rootHwnd;
                ev.hwnd=delegatedPanel;ev.gapMs=press;ev.inputEpoch=inputEpoch.load();
                ev.frameId=reinterpret_cast<ULONG_PTR>(liveGui.hwndFocus);
                if(GetCursorPos(&ev.cursor))pushEvent(ev);
            }
        }
        // An uncertain scope/editor classification isn't a decision to let
        // Photoshop hide its panels. Only the receiving PS thread can resolve it.
        // A cached PS-thread text snapshot is specific to the last
        // activation. If the guard has changed, let the bound PS queue
        // check its live canvas/IME flags before native Tab can hide panels.
        // An actual edit HWND, caret, or a current editor always wins.
        const bool recheckCanvas=checkPrimary && logical==VK_TAB && nativeCanvasInput &&
            !localConfig.directEdit && !visible && !delegatedPanel && !repeat &&
            evidence.searchEpoch!=currentEpoch && layerMapping(localConfig) &&
            liveGui.hwndFocus && !liveGui.hwndCapture && !liveGui.hwndMenuOwner && !liveGui.hwndMoveSize;
        const auto tabClaim=chromeCheck?TabChromeAnnounced:key==DWORD(config.primary.toggle) && down ? tabDecision(blocked,
            keys.modified() || (key!=DWORD(config.prefix) && keys.held[config.prefix]) || (input.flags&LLKHF_ALTDOWN) ||
            message==WM_SYSKEYDOWN || localConfig.primary.customTab,
            !localConfig.enabled || repeat ||
            (localConfig.editorNavigation() && !recheckCanvas) || delegatedPanel || localConfig.menuTools ||
            localConfig.colorEditor || visible || menuWindow(foreground)) : TabUnseen;
        // D-1: Record every plugin-relevant keydown decision in lock-free shared claim ring.
        if(down && processScope && capsClaimShared) {
            const bool pluginKey=(primary || input.vkCode==VK_CAPITAL || input.vkCode==VK_TAB || input.vkCode==VK_OEM_3 || input.vkCode==VK_ESCAPE ||
                                  input.vkCode==VK_F2 || input.vkCode==VK_F5 || input.vkCode=='F' ||
                                  keys.held[config.prefix] || blocked);
            if(pluginKey) recordKeyClaim(capsClaimShared,input.vkCode,input.time,GetTickCount64(),
                key==DWORD(config.primary.toggle)?unsigned(tabClaim):(blocked?1u:2u));
        }
        bool traceConfigured=false;
        const auto diagUntil=diagnosticUntil.load(std::memory_order_relaxed);
        if(config.diagnostic && GetTickCount64()<diagUntil && input.vkCode=='F')traceConfigured=true;
        for(const auto& b:config.bindings)
            if(b.action==Toggle && b.count && b.keys[b.count-1]==alias(input.vkCode) &&
               (processScope || (config.diagnostic && GetTickCount64()<diagUntil)))traceConfigured=true;
        if (input.vkCode==VK_CAPITAL || (logical==config.prefix && processScope) || traceConfigured) {
            HookEvent event{};event.action=traceConfigured?(input.vkCode=='F'?SearchTrace:TriggerTrace):CapsTrace;event.hwnd=foreground;
            event.key=alias(input.vkCode);event.matched=action;
            event.tabDecisionCode=tabClaim;
            event.tabEpoch=currentEpoch;event.tabDirect=localConfig.directEdit;
            event.tabCanvas=nativeCanvasInput;event.tabReserved=localConfig.reserveTab;
            event.tabRoot=liveGui.hwndFocus==foreground;
            event.modifiers=(keys.held[16]?1:0)|(keys.held[17]?2:0)|(keys.held[18]?4:0)|(keys.held[config.prefix]?8:0);
            event.attempted=localConfig.textInput;
            GetWindowThreadProcessId(foreground,&event.pid);
            if(key==VK_CAPITAL && down && !repeat)
                nativeCapsPass.record(keys.nativeCaps && !blocked?event.pid:0,DWORD(now));
            GetClassNameW(foreground,event.windowClass,64);
            event.flags=input.flags;event.time=input.time;event.message=static_cast<UINT>(message);
            event.command=commandScope;event.process=processScope;event.enabled=config.enabled;
            event.repeat=repeat;event.owned=owned;event.blocked=blocked;
            event.inputEpoch=inputEpoch.load(std::memory_order_acquire);event.guardEpoch=localConfig.searchEpoch;event.guardAllowed=localConfig.searchAllowed;
            event.activationAllowed=activation.allowed;event.activationActive=activation.active;
            event.taskbarSwitching=activation.taskbarSwitching;event.activationIntent=activation.clicked;
            event.decisionUs=timing.elapsed();
            event.ageMs=GetTickCount()-input.time;
            event.dropped=droppedEvents.load(std::memory_order_relaxed);
            pushEvent(event);
        }
        if (blocked) {
            // Other hooks need the F pair too, or they can mistake Ctrl+F for double Ctrl.
            if(input.vkCode=='F' && (searchOwned || keys.searchConsumed))timing.next(code,message,data,false);
            if((action==FrameCommit || action==FrameRestore) && nativeFrameCommonId==keys.frameId)finishNativeFrame();
            const bool guarded=action==SearchLayers || action==FrameLayers || action==CycleScreenMode;
            emit(action,guarded?localConfig.searchFocus:finishing.edit,guarded?localConfig.searchRoot:finishing.control,
                 false,0,0,menuRequest,finishing.epoch,
                 (directLayerCommand(action) || action==HoldBegin) && commandScope && !visible && localConfig.enabled && !localConfig.editorInput &&
                 !localConfig.textInput && localConfig.searchAllowed && !localConfig.guardOwner &&
                 !localConfig.layerMoveActive && !localConfig.gradient ? foreground:nullptr);return 1;
        }
        if(unusedPrefix && keys.used && action==None)emit(HoldCancel);
    }
#ifdef HOTKEY_MEASURE
    measureHookSample(timing.elapsed(),measurementKind);
    if(measureDirectMode)return 0;
#endif
    return timing.next(code,message,data);
}
static bool thumbnailFocusReady(HWND owner,HWND panel,bool release) {
    // The first click invalidates the keyboard sample even when the Layers
    // view keeps native focus. Read the exact Photoshop GUI thread here.
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    const auto thread=GetWindowThreadProcessId(owner,nullptr);
    if(!thread || !GetGUIThreadInfo(thread,&info) || !info.hwndFocus || info.hwndCaret ||
       (info.hwndCapture && (!release || info.hwndCapture!=panel)) ||
       info.hwndMenuOwner || info.hwndMoveSize || (info.flags&(GUI_INMENUMODE|GUI_INMOVESIZE|GUI_SYSTEMMENUMODE|GUI_POPUPMENUMODE)) ||
       GetAncestor(info.hwndFocus,GA_ROOTOWNER)!=owner)return false;
    wchar_t name[32]{};
    return GetClassNameW(info.hwndFocus,name,32)>0 &&
        (wcscmp(name,L"Photoshop")==0 || wcscmp(name,L"PSViewC")==0 || wcscmp(name,L"OWL.Palette")==0);
}

// Match Photoshop's image child, excluding palettes, rulers and other
// windows that happen to be owned by the same process.
static HWND shapeCanvasImage(HWND owner,POINT at,RECT& bounds,bool exiting=false){
    const auto fg=GetForegroundWindow();
    if(!owner || (fg!=owner && !(exiting && fg==config.overlay)) || !photoshopProcessWindowFast(owner) ||
       !photoshop(owner) || (!exiting && IsWindowVisible(config.overlay)) || !config.enabled ||
       config.editorInput || config.gradient)return nullptr;
    auto hit=WindowFromPoint(at);
    if(exiting && hit==config.overlay){
        // Resolve only children of the verified workspace, never click
        // through a palette. Recheck the exposed image after confirmation.
        hit=owner;
        for(int i=0;i<16 && hit;++i){
            if(GradientNavigation::windowClass(hit,L"PSViewC"))break;
            POINT local=at;
            if(!ScreenToClient(hit,&local))return nullptr;
            auto child=ChildWindowFromPointEx(hit,local,CWP_SKIPINVISIBLE|CWP_SKIPTRANSPARENT);
            if(!child || child==hit)return nullptr;
            hit=child;
        }
    }
    if(!hit || GetAncestor(hit,GA_ROOT)!=owner || !photoshopProcessWindowFast(hit))return nullptr;
    const auto view=GradientNavigation::windowClass(hit,L"PSViewC")?hit:GetParent(hit);
    RECT surface{};
    if(!GradientNavigation::windowClass(view,L"PSViewC") || !GetWindowRect(view,&surface))return nullptr;
    const auto image=GradientNavigation::findImage(view,surface,bounds);
    return image && (hit==view || hit==image) && PtInRect(&bounds,at)?image:nullptr;
}
static bool earlyShapePress(POINT at,ULONGLONG now){
    const auto menu=config.overlay;
    if(!menu || !IsWindowVisible(menu) || shapeDraw.ownsUp)return false;
    auto epoch=reinterpret_cast<ULONG_PTR>(GetPropW(menu,shapeExitEpoch));
    if(!epoch || (shapeDraw.owner && shapeDraw.serial!=epoch))return false;
    const auto lo=GetPropW(menu,shapeExitMin),hi=GetPropW(menu,shapeExitMax);
    if(!lo || !hi)return false;
    const auto a=reinterpret_cast<ULONG_PTR>(lo)-1,b=reinterpret_cast<ULONG_PTR>(hi)-1;
    RECT panel{short(LOWORD(a)),short(HIWORD(a)),short(LOWORD(b)),short(HIWORD(b))};
    if(IsRectEmpty(&panel) || PtInRect(&panel,at))return false;
    const auto owner=GetWindow(menu,GW_OWNER);
    RECT bounds{};
    auto image=shapeCanvasImage(owner,at,bounds,true);
    if(!image || GetPropW(menu,shapeExitEpoch)!=reinterpret_cast<HANDLE>(epoch))return false;
    shapeDraw.update(epoch,owner,false,now);
    if(!shapeDraw.press(image,at,bounds))return false;
    PostMessageW(menu,shapeExitPress,epoch,MAKELPARAM(at.x,at.y));
    return true;
}
// The PSViewC parent handles native shape drags. Address it directly so
// the real cursor never jumps and input cannot land on a different app.
static HWND shapeDragView=nullptr,shapeDragOwner=nullptr;
static POINT shapeDragStart{};
// Photoshop sizes a live rectangle on move, not on button-up. A coalesced
// last move must not leave the shape at the penultimate sample.
template<class Send> static bool finishShapeDrag(POINT start,POINT end,Send send){
    if((start.x!=end.x || start.y!=end.y) && !send(WM_MOUSEMOVE,end))return false;
    return send(WM_LBUTTONUP,end);
}
static bool shapeButton(HWND view,UINT message,POINT at){
    if(!ScreenToClient(view,&at))return false;
    WPARAM flags=message==WM_LBUTTONUP?0:MK_LBUTTON;
    if(GetAsyncKeyState(VK_SHIFT)&0x8000)flags|=MK_SHIFT;
    return PostMessageW(view,message,flags,MAKELPARAM(at.x,at.y))!=0;
}
static void stopShapeDrag(){
    if(shapeDragView && GetAncestor(shapeDragView,GA_ROOT)==shapeDragOwner &&
       photoshopProcessWindowFast(shapeDragView))PostMessageW(shapeDragView,WM_CANCELMODE,0,0);
    shapeDragOwner=shapeDragView=nullptr;
}
static void deliverShapePress(const ShapeDrawInput::Gesture& press) {
    RECT bounds{};
    POINT end=press.end;
    if(!press.released && !GetCursorPos(&end))return;
    if(shapeCanvasImage(press.owner,press.start,bounds)!=press.image ||
       !EqualRect(&bounds,&press.bounds) || shapeCanvasImage(press.owner,end,bounds)!=press.image)return;
    const auto view=GetParent(press.image);
    if(!GradientNavigation::windowClass(view,L"PSViewC") || !shapeButton(view,WM_LBUTTONDOWN,press.start))return;
    shapeDragView=view;
    shapeDragOwner=press.owner;
    shapeDragStart=press.start;
    // Photoshop can enter sizing on the first move. Give it both a
    // threshold crossing and the exact endpoint even for a short flick.
    if(press.released && (std::abs(end.x-press.start.x)>8 || std::abs(end.y-press.start.y)>8) &&
       !shapeButton(view,WM_MOUSEMOVE,{(press.start.x+end.x)/2,(press.start.y+end.y)/2})){
        stopShapeDrag();return;
    }
    if((end.x!=press.start.x || end.y!=press.start.y) && !shapeButton(view,WM_MOUSEMOVE,end)){
        stopShapeDrag();return;
    }
    if(press.released){
        if(!shapeButton(view,WM_LBUTTONUP,end))stopShapeDrag();
        shapeDragOwner=shapeDragView=nullptr;
    }
}
// Mouse roles feed the same gesture state without generating any keyboard input.
// Only an exact current workspace, or its own menu, can take a new press.
static bool buttonRole(int key,bool down,HWND fg,const MSLLHOOKSTRUCT& ev,ULONGLONG now){
    const bool tracked=keys.physical[key] || keys.consumed[key];
    const bool trigger=config.primary.triggers(key);
    if(key!=config.prefix && !trigger && !tracked)return false;
    if(!down && !tracked)return false;
    bool inScope=false;
    Config local=config;
    if(down && config.enabled && (key==config.prefix || trigger)){
        const auto root=GetAncestor(fg,GA_ROOTOWNER);
        const auto hit=WindowFromPoint(ev.pt);
        if(menuWindow(fg) && interactiveMenu(config.overlay) && menuWindow(GetAncestor(hit,GA_ROOT))){
            inScope=true;
        }else if(photoshopProcessWindowFast(fg) && photoshop(fg) && hit && GetAncestor(hit,GA_ROOTOWNER)==root){
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            const auto tid=GetWindowThreadProcessId(fg,nullptr);
            Config proof=local;evidenceBuffer.read(proof);
            wchar_t name[48]{};
            if(tid && GetGUIThreadInfo(tid,&info) && info.hwndFocus && GetClassNameW(info.hwndFocus,name,48) &&
               searchContextMatches(proof,root,info.hwndFocus,inputEpoch.load()) && !proof.focusInput){
                local.textInput=proof.textInput;
                local.focusInput=proof.focusInput;
                primaryInput(local,proof,root,info,name,inputEpoch.load(),key==config.primary.toggle);
                inScope=!local.editorInput && !local.capsTextInput && !local.typesetOpen && !local.guardOwner;
            }
        }
    }else if(!down && tracked && config.enabled){
        inScope=(photoshopProcessWindowFast(fg) && photoshop(fg)) || menuWindow(fg);
    }
    keys.reconcileModifiers(physicalModifiers());
    Action action=None;
    const auto owned=keys.event(key,down,inScope,local,interactiveMenu(config.overlay),action,now,false,ev.time);
    if(action!=None)emit(action);
    return owned;
}
static LRESULT CALLBACK pointer(int code,WPARAM message,LPARAM data) {
    CallbackTiming timing{pointerPeakUs};
    if (code>=0) {
        const auto now=GetTickCount64();
        lastInputTick.store(now,std::memory_order_relaxed);
        HWND foreground=GetForegroundWindow();
        observeActivation(foreground,photoshopKeyScope(foreground),now);
        int index=message==WM_LBUTTONUP || message==WM_LBUTTONDOWN?0:
                  message==WM_RBUTTONUP || message==WM_RBUTTONDOWN?1:
                  message==WM_MBUTTONUP || message==WM_MBUTTONDOWN?2:-1;
        bool up=message==WM_LBUTTONUP || message==WM_RBUTTONUP || message==WM_MBUTTONUP;
        if(index>=0 && !up){returningTab={};tabInterruptedAt.store(now);interruptLayerTab();}
        if(message==WM_MOUSEWHEEL || message==WM_MOUSEHWHEEL)returningTab={};
        const auto& mouse=*reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        if(message==WM_XBUTTONDOWN || message==WM_XBUTTONUP){
            const auto button=HIWORD(mouse.mouseData);
            if((button==XBUTTON1 || button==XBUTTON2) &&
               buttonRole(button==XBUTTON1?VK_XBUTTON1:VK_XBUTTON2,message==WM_XBUTTONDOWN,foreground,mouse,now))return 1;
        }
        if(shapeDragView){
            if(foreground!=shapeDragOwner || !IsWindowVisible(shapeDragView) ||
               GetAncestor(shapeDragView,GA_ROOT)!=shapeDragOwner || !photoshopProcessWindowFast(shapeDragView) ||
               message==WM_LBUTTONDOWN)stopShapeDrag();
            else if(message==WM_MOUSEMOVE || message==WM_LBUTTONUP){
                const auto send=[](UINT kind,POINT at){return shapeButton(shapeDragView,kind,at);};
                if(!(up?finishShapeDrag(shapeDragStart,mouse.pt,send):send(WM_MOUSEMOVE,mouse.pt)))stopShapeDrag();
                if(up)shapeDragOwner=shapeDragView=nullptr;
            }
        }
        if(message==WM_LBUTTONUP && shapeDraw.release(mouse.pt))return 1;
        if(message==WM_LBUTTONDOWN && earlyShapePress(mouse.pt,now))return 1;
        if(shapeDraw.owner){
            if(now>shapeDraw.deadline || (foreground!=shapeDraw.owner && foreground!=config.overlay) ||
               message==WM_MOUSEWHEEL || message==WM_MOUSEHWHEEL || (index>0 && !up))shapeDraw.cancel();
            else if(message==WM_LBUTTONDOWN){
                RECT bounds{};
                const auto image=shapeCanvasImage(shapeDraw.owner,mouse.pt,bounds);
                if(shapeDraw.press(image,mouse.pt,bounds))return 1;
            }
        }
        // The modal host cannot service its temporary tools. Own the full
        // click pair, even if the key, focus or preview changes before up.
        // Never give a pending rotation press to the underlying paint or
        // move tool. Route only a confirmed single-view rotation to MenuHost.
        if(message==WM_LBUTTONUP && rotationSuppressed){rotationSuppressed=false;return 1;}
        static ULONGLONG lastRotation=0;
        if(rotationDown && (message==WM_MOUSEMOVE || message==WM_LBUTTONUP)){
            if((up || now-lastRotation>=24) && rotationEditor && rotationEditor==config.gradient){
                PostMessageW(rotationEditor,up?GradientNavigation::rotationEnd:GradientNavigation::rotationMove,
                    rotationSerial,MAKELPARAM(mouse.pt.x,mouse.pt.y));
                lastRotation=now;
            }
            if(up){
                rotationDown=false;
                if(rotationKey<0)endLiveRotation();
                return 1;
            }
        }
        if(message==WM_LBUTTONDOWN && rotationEditor && rotationEditor==config.gradient &&
           gradientNavigationLocked(config) && gradientWorkspace(foreground,config)){
            const auto image=static_cast<HWND>(GetPropW(rotationEditor,GradientNavigation::imageProperty));
            const auto hit=WindowFromPoint(mouse.pt);
            if(image && (hit==image || IsChild(image,hit) || GradientNavigation::canvasInput(hit,rotationEditor))){
                // The matching cancellation and Rotate View selection have both
                // completed. Pass the actual mouse pair directly to Photoshop.
                if(hit==image && rotationKey>=0 && gradientCanvasFocused(foreground,config) &&
                   !GetPropW(rotationEditor,GradientNavigation::liveProperty) &&
                   reinterpret_cast<ULONG_PTR>(GetPropW(rotationEditor,GradientNavigation::rotationPause))==rotationSerial &&
                   reinterpret_cast<ULONG_PTR>(GetPropW(rotationEditor,GradientNavigation::nativeRotation))==rotationSerial)
                    return timing.next(code,message,data);
                if(hit==image && rotationKey>=0 && gradientCanvasFocused(foreground,config) &&
                   GetPropW(rotationEditor,GradientNavigation::liveProperty)==config.gradientOwner &&
                   reinterpret_cast<ULONG_PTR>(GetPropW(rotationEditor,GradientNavigation::rotationReady))==rotationSerial){
                    rotationDown=true;
                    PostMessageW(rotationEditor,GradientNavigation::rotationStart,rotationSerial,MAKELPARAM(mouse.pt.x,mouse.pt.y));
                    return 1;
                }
                rotationSuppressed=true;
                return 1;
            }
        }
        static HWND dragEditor=nullptr;
        static ULONGLONG lastDrag=0;
        if(dragEditor && (message==WM_MOUSEMOVE || message==WM_LBUTTONUP)){
            if((up || now-lastDrag>=16) && config.gradient==dragEditor &&
               GetPropW(dragEditor,GradientNavigation::liveProperty)==config.gradientOwner &&
               gradientWorkspace(foreground,config)){
                PostMessageW(dragEditor,GradientNavigation::liveDrag,up?1:0,MAKELPARAM(mouse.pt.x,mouse.pt.y));
                lastDrag=now;
            }
            if(up){dragEditor=nullptr;return 1;}
        }
        if(message==WM_LBUTTONDOWN && liveKeyEditor && liveKeyEditor==config.gradient &&
           gradientBlocked[livePhysicalKey] && gradientNavigationLocked(config) &&
           GetPropW(config.gradient,GradientNavigation::liveProperty)==config.gradientOwner &&
           gradientCanvasFocused(foreground,config) && !GradientNavigation::sampling(config.gradient)){
            const auto image=static_cast<HWND>(GetPropW(config.gradient,GradientNavigation::imageProperty));
            const auto pointed=WindowFromPoint(mouse.pt);
            if(image && (pointed==image || IsChild(image,pointed) || GradientNavigation::canvasInput(pointed,config.gradient))){
                if(PostMessageW(config.gradient,GradientNavigation::liveDrag,liveKey,MAKELPARAM(mouse.pt.x,mouse.pt.y))){
                    dragEditor=config.gradient;lastDrag=now;
                }
                return 1;
            }
        }
        if(config.thumbnail.panel || thumbnailClicks.ownsSecondClick()) {
            const auto& request=config.thumbnail;
            const TextThumbnailGesture::Point point{static_cast<int>(mouse.pt.x),static_cast<int>(mouse.pt.y)};
            if(message==WM_MOUSEMOVE) {
                if(thumbnailClicks.tracking())thumbnailClicks.move(point,GetSystemMetrics(SM_CXDOUBLECLK)/2,GetSystemMetrics(SM_CYDOUBLECLK)/2);
            } else if(index==0 && !(mouse.flags&LLMHF_INJECTED)) {
                const bool scoped=config.enabled && !config.editorInput && !keys.modified() && !config.guardPanel &&
                    TextThumbnailObserver::foregroundWorkspace(foreground,request.owner) && request.panel && !IsWindowVisible(config.overlay) &&
                    !IsWindowVisible(config.gradient) && WindowFromPoint(mouse.pt)==request.panel &&
                    thumbnailFocusReady(request.owner,request.panel,up);
                const auto panel=scoped?reinterpret_cast<std::uintptr_t>(request.panel):0;
                const auto targetRect=scoped?thumbnailObserver.current(request,now):TextThumbnailGesture::Target{};
                const auto timeout=GetDoubleClickTime();
                if(TextThumbnailObserver::foregroundWorkspace(foreground,request.owner) && WindowFromPoint(mouse.pt)==request.panel) {
                    HookEvent event{};event.action=TextThumbnailTrace;event.hwnd=request.panel;event.cursor=mouse.pt;
                    event.frameId=request.identity;event.guardAllowed=scoped;event.command=targetRect.contains(point);
                    event.repeat=thumbnailClicks.tracking();event.key=config.textInput;event.owned=up;
                    pushEvent(event);
                }
                if(up) {
                    std::uint64_t identity=0;
                    if(thumbnailClicks.up(panel,targetRect,point,now,timeout,identity)) {
                        if(identity)emit(TextThumbnail,request.panel,request.owner,false,identity);
                        return 1;
                    }
                } else {
                    if(thumbnailClicks.down(panel,targetRect,point,now,timeout,GetSystemMetrics(SM_CXDOUBLECLK)/2,
                        GetSystemMetrics(SM_CYDOUBLECLK)/2,queueHasSpace()))return 1;
                }
            } else if(message==WM_MOUSEWHEEL || message==WM_MOUSEHWHEEL || index>=0){
                thumbnailClicks.cancel();
                if(request.panel && WindowFromPoint(mouse.pt)==request.panel)thumbnailObserver.invalidate();
            }
        }
        static HWND gradientCanvasClick=nullptr,gradientClickEditor=nullptr;
        // There is no wheel binding. On an ordinary canvas leave the original
        // wheel packet (including high-resolution deltas) entirely to Windows.
        if((message==WM_MOUSEWHEEL || message==WM_MOUSEHWHEEL) && !config.gradient)
            return timing.next(code,message,data);
        if(gradientCanvasClick && (gradientClickEditor!=config.gradient || !IsWindowVisible(gradientCanvasClick) ||
           (foreground!=gradientClickEditor && !gradientWorkspace(foreground,config)))){
            if(GradientNavigation::canvasInput(gradientCanvasClick,gradientClickEditor))
                PostMessageW(gradientCanvasClick,WM_CANCELMODE,0,0);
            gradientCanvasClick=gradientClickEditor=nullptr;
        }
        if(message==WM_LBUTTONUP && gradientCanvasClick){
            const HWND target=gradientCanvasClick;
            gradientCanvasClick=gradientClickEditor=nullptr;
            if(GradientNavigation::canvasInput(target,config.gradient))
                GradientNavigation::postCanvasButton(target,WM_LBUTTONUP,mouse.pt);
            return 1;
        }
        const bool captured=index>=0 && index<2 && config.enabled && ((!config.textInput && config.colorEditor) || config.typesetOpen) &&
            screenSampleCaptured(config.overlay,foreground);
        const int sampleRoute=sampleClicks.route(index,up,captured);
        if(sampleRoute==2)return 1;
        if(sampleRoute==1)return timing.next(code,message,data);
        static unsigned gradientBlockedButtons=0;
        const unsigned button=index>=0?1u<<index:0;
        if(up && (gradientBlockedButtons&button)){
            gradientBlockedButtons&=~button;
            return 1;
        }
        if(config.gradient && (message==WM_MOUSEWHEEL || message==WM_MOUSEHWHEEL || index>=0)){
            static HWND editor=nullptr;
            static unsigned buttons=0;
            if(editor!=config.gradient){editor=config.gradient;buttons=0;}
            const bool startedHere=up && (buttons&button);
            if(up)buttons&=~button;
            // Windows can route an inactive window's wheel event under the pointer.
            const HWND pointed=startedHere?nullptr:WindowFromPoint(mouse.pt);
            const bool firstZoom=message==WM_LBUTTONDOWN && nativeZoom.editor && !keys.modified() &&
                nativeZoom.matches(editor,foreground,pointed,mouse.time,100) &&
                pointed==GetPropW(editor,GradientNavigation::imageProperty) && gradientNavigationLocked(config) &&
                !GradientNavigation::sampling(editor) && gradientCanvasFocused(foreground,config);
            // A globally held button delays legacy Photoshop redraw even when
            // the canvas overlay owns the drag. Deliver its private click pair.
            if(message==WM_LBUTTONDOWN && gradientNavigationLocked(config) &&
                gradientPointerScope(foreground,nullptr,config,true) &&
                GradientNavigation::canvasInput(pointed,editor) &&
                !GradientNavigation::held() &&
                GradientNavigation::postCanvasButton(pointed,WM_LBUTTONDOWN,mouse.pt)){
                gradientCanvasClick=pointed;
                gradientClickEditor=editor;
                return 1;
            }
            if(gradientPointerScope(foreground,pointed,config,startedHere)){
                if(!up && gradientNavigationLocked(config) && !gradientNavigationPointer(pointed,config,index,firstZoom)){
                    if(message==WM_RBUTTONDOWN && GradientNavigation::sampling(editor))
                        PostMessageW(editor,GradientNavigation::cancelSample,0,0);
                    gradientBlockedButtons|=button;
                    return 1;
                }
                if(!up)buttons|=button;
                PostMessageW(editor,WM_APP+33,up,0);
            }
        }
        if(message==WM_MOUSEMOVE && keys.pending!=-1 && !keys.used && !intentRevealed && !(mouse.flags&LLMHF_INJECTED)) {
            const long long dx=mouse.pt.x-intentOrigin.x,dy=mouse.pt.y-intentOrigin.y;
            if(dx*dx+dy*dy>=144){intentRevealed=true;emit(HoldReveal);}
        }
        if(index==0) {
            if(mouse.flags&LLMHF_INJECTED) {
                bool enabled=config.enabled && config.remoteCompatibility;
                HWND clicked=enabled?remoteWorkspace(WindowFromPoint(mouse.pt)):nullptr;
                HWND current=enabled && photoshop(foreground)?remoteWorkspace(foreground):nullptr;
                if(remoteClick.event(!up,enabled,reinterpret_cast<uintptr_t>(clicked),
                    reinterpret_cast<uintptr_t>(current),now)) {
                    activationOrigin=foreground;
                    activation.clickTarget(true,false,now);
                    activation.finishDirect(true,now);
                }
            } else remoteClick.workspace=0;
        }
        // Complete the physical taskbar click before cancellation can consume
        // its up. Win11 can change foreground between down and up; observing
        // only the down loses intent, or never grants an already-active PS.
        if (message==WM_LBUTTONUP && activation.taskbarSwitching &&
            !(reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->flags&LLMHF_INJECTED)) {
            activation.finishTaskbar(photoshopKeyScope(foreground),now);
            observeActivation(foreground,photoshopKeyScope(foreground),now);
        }
        if (message==WM_LBUTTONUP && activation.directSwitching &&
            !(reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->flags&LLMHF_INJECTED)) {
            activation.finishDirect(photoshopKeyScope(foreground),now);
        }
        if (up && previewPointer(index,true,false))return 1;
        if (index>=0 && !up) {
            POINT point=reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt;
            const HWND clicked=WindowFromPoint(point),root=GetAncestor(clicked,GA_ROOT);
            if(previewPointer(index,false,previewGuardWindow(clicked)))return 1;
            if (index==0 && !(reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->flags&LLMHF_INJECTED)) {
                activationOrigin=foreground;
                if (taskbarWindow(clicked)) activation.beginTaskbar(now);
                else activation.clickTarget(photoshopProcessWindowFast(clicked),
                    menuWindow(clicked) && photoshopProcessWindowFast(target.load(std::memory_order_acquire)),now);
            }
            bool visible=interactiveMenu(config.overlay);
            // The typeset HWND routes its own right-click. Editable text opens its
            // paste popup and blank Caps surfaces still cancel in the window procedure.
            const bool canvasMenu=clicked==config.overlay && clicked && GetPropW(clicked,canvasShapeProperty)==clicked;
            if (visible && index==1 && !config.typesetOpen && !canvasMenu && scope()) {
                // Explicit right-click cancellation owns the click, so return
                // focus through Hide rather than outside-click Dismiss.
                keys.cancelGesture();
                emit(Hide);mouseConsumed[index]=true;return 1;
            }
            const bool hostClick=config.enabled && photoshop(root) && photoshopProcessWindowFast(root);
            // Own the pair even if the backend clears the mode before button-up.
            // Keep native context menus in other workspaces, edits and dialogs.
            if(index==1 && config.layerMoveActive && config.layerMoveOwner && config.layerMoveEpoch &&
               !visible && !config.typesetOpen && !IsWindowVisible(config.gradient) &&
               hostClick && photoshop(foreground) && photoshopProcessWindowFast(foreground) &&
               GetAncestor(root,GA_ROOTOWNER)==config.layerMoveOwner &&
               GetAncestor(foreground,GA_ROOTOWNER)==config.layerMoveOwner &&
               !tabInputBlocked(config,foreground)){
                HookEvent cancel{};cancel.action=CancelLayerMove;cancel.frameId=config.layerMoveEpoch;
                if(pushEvent(cancel)){mouseConsumed[index]=true;return 1;}
            }
            if (hostClick){advanceInput();emit(PanelClick,clicked,root);}
            const bool keepText=visible && (config.typesetOpen || hostClick) &&
                textToolAllowsClick(config,index,hostClick?remoteWorkspace(clicked):nullptr);
            if (visible && !keepText && !inside(config.overlay,point) && !menuWindow(root)) {
                bool scoped=scope();
                if (!dismissPending) { dismissPending=true; emit(Dismiss); }
                if (scoped && index!=1) { mouseConsumed[index]=true; return 1; }
            }
        }
        if (message==WM_LBUTTONDOWN || message==WM_LBUTTONUP) {
            HookEvent event{};event.action=ActivationTrace;event.hwnd=foreground;
            event.root=WindowFromPoint(reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt);
            event.message=static_cast<UINT>(message);event.time=GetTickCount();
            event.flags=mouse.flags;
            event.process=photoshopProcessWindowFast(event.root);
            event.activationAllowed=activation.allowed;event.activationActive=activation.active;
            event.directSwitching=activation.directSwitching;event.taskbarSwitching=activation.taskbarSwitching;
            event.activationIntent=activation.clicked;
            pushEvent(event);
        }
    }
#ifdef HOTKEY_MEASURE
    measureHookSample(timing.elapsed(),measurementKind);
    if(measureDirectMode)return 0;
#endif
    return timing.next(code,message,data);
}
static void stop() {
    closing.store(true);
    if(controlThread) PostThreadMessageW(controlThread,WM_QUIT,0,0);
    if(hookThread && hookThread!=controlThread) PostThreadMessageW(hookThread,WM_QUIT,0,0);
    if(available) SetEvent(available);
}
// Restricted internal JSON schema, parsed on the pipe thread, never in a hook.
#include "DirectStyle.h"
static Config parse(const std::string& line) {
    const auto data = nlohmann::json::parse(line);
    Config next;
    next.enabled = data.at("enabled").get<bool>();
    auto number = [](const nlohmann::json& value) {
        if (!value.is_number_unsigned()) throw std::runtime_error("Invalid unsigned configuration field");
        return value.get<std::uint64_t>();
    };
    auto handle = [&](const char* key) -> HWND {
        return data.contains(key) ? reinterpret_cast<HWND>(number(data.at(key))) : nullptr;
    };
    next.overlay = reinterpret_cast<HWND>(number(data.at("hwnd")));
    if(data.contains("menu_ack"))next.menuAck=number(data.at("menu_ack"));
    next.shapeDrawOwner=handle("shape_draw_owner");
    if(data.contains("shape_draw_epoch"))next.shapeDrawEpoch=number(data.at("shape_draw_epoch"));
    next.shapeDrawReady=data.value("shape_draw_ready",false);
    next.layerMoveActive=data.value("layer_move_active",false);
    next.layerMoveOwner=handle("layer_move_owner");
    if(data.contains("layer_move_epoch"))next.layerMoveEpoch=number(data.at("layer_move_epoch"));
    next.imeHook = data.value("ime_hook",next.imeHook);
    next.shortcutCornerTip = data.value("shortcut_corner_tip",next.shortcutCornerTip);
    next.textInput = data.value("text_input",false);
    next.searchAllowed = data.value("search_non_input",false);
    next.editorInput = data.value("editor_input",false);
    next.focusInput = data.value("focus_input",next.editorInput);
    next.transformTab = data.value("transform_tab",false);
    next.capsTextInput = data.value("caps_text_input",false);
    next.colorEditor = data.value("color_editor",false);
    next.menuTools = data.value("menu_tools",false);
    next.dimensionOpen = next.menuTools && data.value("dimension_open",false);
    next.diagnostic = data.value("diagnostic_trace",false);
    next.remoteCompatibility = data.value("remote_compatibility",false);
    next.typesetOpen = data.value("typeset_open",false);
    next.searchRoot = handle("search_root");
    next.searchFocus = handle("search_focus");
    next.gradient = handle("gradient_window");
    next.gradientOwner = handle("gradient_owner");
    next.textToolOwner = handle("text_tool_owner");
    next.guardOwner = handle("preview_guard_owner");
    next.guardPanel = handle("preview_guard_panel");
    if (data.contains("configuration_sequence")) next.sequence = number(data.at("configuration_sequence"));
    if (data.contains("search_epoch")) next.searchEpoch = number(data.at("search_epoch"));
    if (data.contains("text_thumbnail")) {
        const auto& thumb = data.at("text_thumbnail");
        if (!thumb.is_array() || thumb.size()!=4) throw std::runtime_error("Invalid thumbnail binding");
        next.thumbnail = {reinterpret_cast<HWND>(number(thumb[0])), reinterpret_cast<HWND>(number(thumb[1])),
                          number(thumb[2]), number(thumb[3])};
    }
    const auto& bindings = data.at("bindings");
    const Action actions[]={Toggle,Hide,Select,Color,Top,Bottom,SelectAbove,SelectBelow,MoveUp,MoveDown,CopyShapeFill,CopyStyle,PasteStyle,EditStyle,ExtendAbove,ExtendBelow,ConvertSmartObject,CutMove,RenameLayer,CollapseGroups};
    static_assert(std::size(actions) <= std::tuple_size_v<decltype(next.bindings)>, "Config::bindings capacity too small");
    int index=0;
    for (Action a:actions) {
        Binding& binding=next.bindings[index++];
        binding.action=a;
        if (a>=SelectAbove && !bindings.contains(names[a])) continue;
        const auto& keys=bindings.at(names[a]);
        if (!keys.is_array() || keys.size()>binding.keys.size()) throw std::runtime_error("Invalid binding");
        for (const auto& value:keys) {
            const auto key=number(value);
            if (key>=256) throw std::runtime_error("Invalid binding key");
            binding.keys[binding.count++]=static_cast<int>(key);
        }
    }
    next.prefix=data.value("shortcut_prefix",int(VK_CAPITAL));
    if(!rolePrefixKey(next.prefix))throw std::runtime_error("Invalid shortcut prefix");
    next.primary.compile(next.bindings,next.prefix);
    DirectStyle::configure(data);
    return next;
}
static void readSettings() {
    std::string line;
    while (std::getline(std::cin,line)) {
        if (line.find("\"quit\"")!=std::string::npos) break;
        // Verification replies are no longer requested. Ignore legacy or late
        // lines instead of parsing them as configuration.
        if(line.find("\"verify_reply\"")!=std::string::npos)continue;
        // H-8: Explicit hook renewal request from Python backend.
        if(line.find("\"renew_hooks\"")!=std::string::npos) {
            const auto command=nlohmann::json::parse(line,nullptr,false);
            if(!command.is_object() || !command.contains("renew_hooks") || command["renew_hooks"]!=true)continue;
            const auto id=command.find("request_id");
            if(id!=command.end() && (!id->is_number_unsigned() || *id==0 || *id>0x7fffffff))continue;
            if(controlThread) PostThreadMessageW(controlThread,explicitRenewMessage,
                id==command.end()?0:id->get<unsigned>(),0);
            continue;
        }
        try {
            auto next=std::make_unique<Config>(parse(line));
            evidenceBuffer.write(*next);
            if (!PostThreadMessageW(controlThread,WM_APP,0,reinterpret_cast<LPARAM>(next.get()))) break;
            next.release();
        } catch (...) {
            // One malformed or partial line must not remove every hook. Keep
            // the last good configuration and report the failure.
            PostThreadMessageW(controlThread,WM_APP+1,0,0);
        }
    }
    stop();
}
static void writeActions() {
    DirectStyle::Worker style;
    HANDLE output=GetStdHandle(STD_OUTPUT_HANDLE);
    InvocationGate intent;
    std::vector<HookEvent> outgoing;size_t nextOutput=0;
    while (!closing.load() || tail.load(std::memory_order_relaxed)!=head.load(std::memory_order_acquire)) {
        uint32_t cursor=tail.load(std::memory_order_relaxed);
        while (cursor!=head.load(std::memory_order_acquire) || nextOutput<outgoing.size() || (!closing.load() && intent.due())) {
            if(nextOutput==outgoing.size()) {
                if(cursor!=head.load(std::memory_order_acquire)) {
                    auto& slot=queueSlots[cursor&(queueCapacity-1)];
                    while(slot.ready.load(std::memory_order_acquire)==0) SwitchToThread();
                    auto input=slot.event;
                    slot.ready.store(0,std::memory_order_relaxed);
                    cursor+=1;
                    tail.store(cursor,std::memory_order_release);
                    if(input.action==HoldBegin && input.pasteOwner && !closing.load())
                        style.prepare(input.pasteOwner,input.gapMs);
                    outgoing=intent.feed(input);nextOutput=0;continue;
                }
                outgoing={intent.reveal()};nextOutput=0;
            }
            auto event=outgoing[nextOutput++];Action action=event.action;
            if(action==CopyStyle || action==CopyShapeFill || action==CopyFillStyle)style.copying();
            if(directLayerCommand(action) && event.pasteOwner && !closing.load() &&
               style.submit(event.pasteOwner,event.gapMs,output,names[action]))continue;
            const char* type=action==Ready?"ready":action==Error?"error":action==Configured?"configured":"action";
            std::string line;
            if(action==Ready) {
                line="{\"type\":\"ready\",\"input_epoch\":"+std::to_string(event.inputEpoch)+",\"frame_hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(frameEndpoint))+"}\n";
                DWORD written=0;
                if(!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()){stop();return;}
                continue;
            }
            if (action==ActivationTrace) {
                std::wstring wideClass(event.windowClass);std::string windowClass(wideClass.begin(),wideClass.end());
                windowClass=std::regex_replace(windowClass,std::regex("[^A-Za-z0-9_.# -]"),"_");
                line=std::string("{\"type\":\"")+(event.message?"activation.trace":"activation.foreground")+"\",\"foreground\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+
                    ",\"clicked\":"+std::to_string(reinterpret_cast<uintptr_t>(event.root))+",\"message\":"+std::to_string(event.message)+
                    ",\"pid\":"+std::to_string(event.pid)+",\"window_class\":\""+windowClass+"\",\"taskbar\":"+(event.command?"true":"false")+
                    ",\"flags\":"+std::to_string(event.flags)+
                    ",\"intent_before\":"+std::to_string(event.gapMs)+
                    ",\"tick_ms\":"+std::to_string(event.time)+",\"clicked_ps\":"+(event.process?"true":"false")+
                    ",\"allowed\":"+(event.activationAllowed?"true":"false")+",\"active\":"+(event.activationActive?"true":"false")+
                    ",\"direct_switching\":"+(event.directSwitching?"true":"false")+
                    ",\"taskbar_switching\":"+(event.taskbarSwitching?"true":"false")+
                    ",\"intent_tick\":"+std::to_string(event.activationIntent)+"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==CapsState) {
                if(event.attempted) {
                    line="{\"type\":\"caps.restore\",\"tick_ms\":"+std::to_string(event.gapMs)+
                        ",\"pid\":"+std::to_string(event.pid)+",\"sent\":"+std::to_string(event.key)+
                        ",\"toggle_before_send\":"+(event.toggleOn?"true":"false")+"}\n";
                } else
                line="{\"type\":\"caps.state\",\"tick_ms\":"+std::to_string(event.gapMs)+
                    ",\"toggle_on\":"+(event.toggleOn?"true":"false")+",\"previous\":"+(event.previousToggle?"true":"false")+
                    ",\"baseline\":"+(event.enabled?"true":"false")+",\"hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+
                    ",\"pid\":"+std::to_string(event.pid)+",\"process_scope\":"+(event.process?"true":"false")+
                    ",\"tracked_down\":"+(event.repeat?"true":"false")+",\"owned\":"+(event.owned?"true":"false")+
                    ",\"intentional\":"+(event.intentional?"true":"false")+
                    ",\"dropped_total\":"+std::to_string(event.dropped)+",\"source\":\"GetKeyState; hook message queue\"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if(action==HookHealth && event.menuRequest){
                line="{\"type\":\"hook.renewed\",\"request_id\":"+std::to_string(event.menuRequest)+
                    ",\"attempted\":"+(event.attempted?"true":"false")+",\"ok\":"+(event.blocked?"true":"false")+"}\n";
                DWORD written=0;
                if(!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()){stop();return;}
                continue;
            }
            if (action==HookHealth) {
                line="{\"type\":\"hook.health\",\"scan_us\":"+std::to_string(event.scanUs)+
                    ",\"hook_pump_age_ms\":"+std::to_string(event.pumpAgeMs)+
                    ",\"renew_us\":"+std::to_string(event.renewUs)+",\"timer_gap_ms\":"+std::to_string(event.gapMs)+
                    ",\"hook_thread_gap_ms\":"+std::to_string(event.threadGapMs)+
                    ",\"hook_gap_in_next_ms\":"+std::to_string(event.threadGapInNextMs)+
                    ",\"hook_gap_other_ms\":"+std::to_string(event.threadGapOtherMs)+
                    ",\"control_thread_gap_ms\":"+std::to_string(event.controlThreadGapMs)+
                    ",\"since_last_renew_ms\":"+std::to_string(event.sinceLastRenewMs)+
                    ",\"callback_peak_us\":"+std::to_string((std::max)(event.keyboardPeakUs,event.pointerPeakUs))+
                    ",\"keyboard_peak_us\":"+std::to_string(event.keyboardPeakUs)+",\"pointer_peak_us\":"+std::to_string(event.pointerPeakUs)+
                    ",\"next_hook_peak_us\":"+std::to_string(event.nextHookPeakUs)+",\"dropped_total\":"+std::to_string(event.dropped)+
                    ",\"renew_ok\":"+(event.blocked?"true":"false")+",\"renew_attempted\":"+(event.attempted?"true":"false")+
                    ",\"power_throttling_disabled\":"+(powerThrottlingDisabled.load(std::memory_order_relaxed)?"true":"false")+
                    ",\"input_epoch\":"+std::to_string(event.inputEpoch)+",\"frame_id\":"+std::to_string(event.frameId)+",\"frame_phase\":"+std::to_string(event.framePhase)+",\"scan_on_worker\":true,\"dedicated_hook_thread\":true}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==HookReconciled) {
                line="{\"type\":\"hook.reconciled\",\"key\":"+std::to_string(event.key)+
                    ",\"count\":"+std::to_string(event.modifiers)+
                    ",\"duration_ms\":"+std::to_string(event.gapMs)+
                    ",\"reason\":\""+std::string(event.reason)+"\"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==HookDeaf) {
                std::string windowClass;
                for (wchar_t c:event.windowClass) {
                    if (!c) break;
                    if (c==L'"' || c==L'\\') windowClass+='\\';
                    windowClass+=c>=32 && c<=126?static_cast<char>(c):'?';
                }
                line="{\"type\":\"hook.deaf\",\"level\":"+std::to_string(event.modifiers)+
                    ",\"unmatched_count\":"+std::to_string(event.unmatchedCount)+
                    ",\"duration_ms\":"+std::to_string(event.gapMs)+
                    ",\"pid\":"+std::to_string(event.pid)+
                    ",\"window_class\":\""+windowClass+
                    "\",\"process_scope\":"+(event.process?"true":"false")+
                    ",\"next_hook_peak_us\":"+std::to_string(event.nextHookPeakUs)+
                    ",\"renew_ok\":"+(event.blocked?"true":"false")+"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==HookMissedInPs) {
                std::string windowClass;
                for (wchar_t c:event.windowClass) {
                    if (!c) break;
                    if (c==L'"' || c==L'\\') windowClass+='\\';
                    windowClass+=c>=32 && c<=126?static_cast<char>(c):'?';
                }
                line="{\"type\":\"hook.missed_in_ps\",\"vk\":"+std::to_string(event.key)+
                    ",\"key_time_ms\":"+std::to_string(event.time)+
                    ",\"hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+
                    ",\"pid\":"+std::to_string(event.pid)+
                    ",\"window_class\":\""+windowClass+
                    "\",\"next_hook_peak_us\":"+std::to_string(event.nextHookPeakUs)+
                    ",\"renew_requested\":"+(event.blocked?"true":"false")+"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==CapsTrace || action==TriggerTrace || action==SearchTrace) {
                std::string windowClass;
                for (wchar_t c:event.windowClass) {
                    if (!c) break;
                    if (c==L'"' || c==L'\\') windowClass+='\\';
                    windowClass+=c>=32 && c<=126?static_cast<char>(c):'?';
                }
                line=std::string("{\"type\":\"")+(action==SearchTrace?"search.trace":action==TriggerTrace?"trigger.trace":"caps.trace")+"\",\"key\":"+std::to_string(event.key)+",\"modifiers\":"+std::to_string(event.modifiers)+",\"matched_action\":\""+names[event.matched]+"\",\"text_input\":"+(event.attempted?"true":"false")+",\"input_epoch\":"+std::to_string(event.inputEpoch)+",\"guard_epoch\":"+std::to_string(event.guardEpoch)+",\"guard_allowed\":"+(event.guardAllowed?"true":"false")+",\"hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+
                    ",\"pid\":"+std::to_string(event.pid)+",\"window_class\":\""+windowClass+"\",\"message\":"+std::to_string(event.message)+
                    ",\"flags\":"+std::to_string(event.flags)+",\"key_time_ms\":"+std::to_string(event.time)+
                    ",\"command_scope\":"+(event.command?"true":"false")+",\"process_scope\":"+(event.process?"true":"false")+
                    ",\"enabled\":"+(event.enabled?"true":"false")+",\"repeat\":"+(event.repeat?"true":"false")+
                    ",\"owned_before\":"+(event.owned?"true":"false")+",\"blocked\":"+(event.blocked?"true":"false")+
                    ",\"tab_decision\":"+std::to_string(event.tabDecisionCode)+
                    ",\"decision_epoch\":"+std::to_string(event.tabEpoch)+
                    ",\"direct_edit\":"+(event.tabDirect?"true":"false")+
                    ",\"canvas_input\":"+(event.tabCanvas?"true":"false")+
                    ",\"reserved\":"+(event.tabReserved?"true":"false")+
                    ",\"root_focus\":"+(event.tabRoot?"true":"false")+
                    ",\"activation_allowed\":"+(event.activationAllowed?"true":"false")+
                    ",\"activation_active\":"+(event.activationActive?"true":"false")+
                    ",\"taskbar_switching\":"+(event.taskbarSwitching?"true":"false")+
                    ",\"activation_intent_tick\":"+std::to_string(event.activationIntent)+
                    ",\"decision_us\":"+std::to_string(event.decisionUs)+",\"delivery_age_ms\":"+std::to_string(event.ageMs)+
                    ",\"dropped_total\":"+std::to_string(event.dropped)+"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==CapsTipShow || action==CapsTipHide) {
                line=std::string("{\"type\":\"caps.tip\",\"visible\":")+(action==CapsTipShow?"true":"false")+"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if (action==TabChromeCheck) {
                line="{\"type\":\"tab.chrome_check\",\"reason\":\"shift_tab\"}\n";
                DWORD written=0;
                if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) {stop();return;}
                continue;
            }
            if(action==LayerTab)line="{\"type\":\"layer.tab\",\"phase\":"+std::to_string(event.framePhase)+
                ",\"root\":"+std::to_string(reinterpret_cast<ULONG_PTR>(event.root))+
                ",\"panel\":"+std::to_string(reinterpret_cast<ULONG_PTR>(event.hwnd))+
                ",\"identity\":"+std::to_string(event.frameId)+",\"epoch\":"+std::to_string(event.inputEpoch)+
                ",\"tick\":"+std::to_string(event.gapMs)+",\"cursor\":["+std::to_string(event.cursor.x)+","+std::to_string(event.cursor.y)+"]}\n";
            else if (action==LanguageProtect) line="{\"type\":\"input.language.protect\",\"input_epoch\":"+std::to_string(event.inputEpoch)+"}\n";
            else if (action==LanguageActivity) line="{\"type\":\"input.language.activity\",\"input_epoch\":"+std::to_string(event.inputEpoch)+",\"hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+",\"returned_from_menu\":"+std::to_string(reinterpret_cast<uintptr_t>(event.root))+"}\n";
            else if (action==LanguageEditEnd) line="{\"type\":\"input.language.edit_end\",\"input_epoch\":"+std::to_string(event.inputEpoch)+"}\n";
            else if (action==PanelClick) line="{\"type\":\"panel.click\",\"input_epoch\":"+std::to_string(event.inputEpoch)+",\"hwnd\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+",\"root\":"+std::to_string(reinterpret_cast<uintptr_t>(event.root))+"}\n";
            else if(action==TextThumbnail)line="{\"type\":\"text.thumbnail\",\"identity\":"+std::to_string(event.frameId)+
                ",\"hwnd\":"+std::to_string(reinterpret_cast<std::uintptr_t>(event.hwnd))+",\"root\":"+std::to_string(reinterpret_cast<std::uintptr_t>(event.root))+
                ",\"tick\":"+std::to_string(event.gapMs)+"}\n";
            else if(action==TextThumbnailTrace)line="{\"type\":\"text.thumbnail.trace\",\"identity\":"+std::to_string(event.frameId)+
                ",\"scope\":"+(event.guardAllowed?"true":"false")+",\"hit\":"+(event.command?"true":"false")+
                ",\"up\":"+(event.owned?"true":"false")+",\"tracking\":"+(event.repeat?"true":"false")+
                ",\"keyboard_gate\":"+(event.key?"true":"false")+"}\n";
            else {
                line=std::string("{\"type\":\"")+type+"\",\"action\":\""+names[action]+"\"";
                if(event.menuRequest)line+=",\"menu_request\":"+std::to_string(event.menuRequest);
                if(action==HoldBegin && event.guardEpoch)
                    line+=",\"input_guard\":{\"edit_epoch\":"+std::to_string(event.guardEpoch)+",\"control\":"+std::to_string(reinterpret_cast<uintptr_t>(event.root))+",\"edit\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+"}";
                if(action==Configured)line+=",\"configuration_sequence\":"+std::to_string(event.gapMs);
                if(action==SearchLayers || action==FrameLayers || action==CycleScreenMode || action==RecoverTab)line+=",\"input_guard\":{\"epoch\":"+std::to_string(event.inputEpoch)+",\"root\":"+std::to_string(reinterpret_cast<uintptr_t>(event.root))+",\"focus\":"+std::to_string(reinterpret_cast<uintptr_t>(event.hwnd))+"}";
                if(action==FrameLayers || action==CycleScreenMode)line+=",\"native_non_input\":"+std::string(event.guardAllowed?"true":"false");
                if(action==FrameLayers && event.frameSolo)line+=",\"frame_solo\":true";
                if(action==CancelLayerMove && event.frameId)line+=",\"move_epoch\":"+std::to_string(event.frameId);
                if(action==FrameLayers || action==FrameCommit || action==FrameRestore || (action==CycleScreenMode && event.guardAllowed))line+=",\"frame_id\":"+std::to_string(event.frameId);
                if (action==HoldRelease || action==HoldBegin || action==RecoverTab) line+=",\"cursor\":["+std::to_string(event.cursor.x)+","+std::to_string(event.cursor.y)+"]";
                if (action==RecoverTab || action==HoldBegin) line+=",\"event_tick_ms\":"+std::to_string(event.gapMs);
                if (action==RecoverTab) line+=",\"tab_route\":"+std::to_string(event.flags);
                if (action==Toggle) line+=",\"event_tick_ms\":"+std::to_string(GetTickCount64());
                line+="}\n";
            }
            DWORD written=0;
            if (!WriteFile(output,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) || written!=line.size()) { stop(); return; }
        }
        if (!closing.load()) WaitForSingleObject(available,intent.wait());
    }
}
static void checkAt(bool value,int line) { if (!value) throw std::runtime_error("Native hook self-test failed at line "+std::to_string(line)); }
#define check(value) checkAt(value,__LINE__)
static bool renewalAllowed(ULONGLONG now,ULONGLONG last,bool keyHeld,bool winHeld,bool mouseHeld) {
    return !keyHeld && !winHeld && !mouseHeld && now-last>=250;
}
static void sampleCapsState(bool force=false) {
    static bool sampled=false,previous=false;
    // The low bit is the toggle bit. GetAsyncKeyState's low bit is NOT a
    // toggle state. Sample only from the pumping control thread, not a hook.
    bool current=(GetKeyState(VK_CAPITAL)&1)!=0;
    if (sampled && current==previous && !force) return;
    HookEvent event{};event.action=CapsState;event.hwnd=GetForegroundWindow();
    GetWindowThreadProcessId(event.hwnd,&event.pid);
    event.toggleOn=current;event.previousToggle=previous;event.enabled=!sampled || force;
    event.process=photoshopKeyScopeSlow(event.hwnd);
    event.repeat=capsPhysicalDown.load(std::memory_order_relaxed);
    event.owned=capsConsumedState.load(std::memory_order_relaxed);
    event.intentional=nativeCapsPass.consume(event.pid,GetTickCount());
    event.gapMs=GetTickCount64();event.dropped=droppedEvents.load(std::memory_order_relaxed);
    if (pushEvent(event)) {
        sampled=true;previous=current;
    }
}
static int selfTest() {
    {
        for(auto a:{SelectAbove,SelectBelow,ExtendAbove,ExtendBelow}){
            check(directLayerCommand(a));
            auto script=DirectStyle::actionScript(names[a]);
            auto suffix=a==SelectAbove?L"true,false)":a==SelectBelow?L"false,false)":a==ExtendAbove?L"true,true)":L"false,true)";
            check(script.find(suffix)!=std::wstring::npos && script.find(L"__UP__")==std::wstring::npos);
        }
        check(!directLayerCommand(CopyStyle) && !directLayerCommand(MoveUp));
        DirectStyle::Json result;
        check(DirectStyle::receipt(result,L"verified|221|3|1,3,9|45|1|2|3"));
        check(result["layer_ids"].size()==3 && result["active_layer_id"]==3);
        for(auto msg:{L"unknown",L"",L"verified|1|2|1|3|1|2|3",L"legacy|1|2|2,2|0|1|2|3",L"verified|1|1|1,|3|1|2|3"})
            check(!DirectStyle::receipt(result,msg));
        auto now=GetTickCount64();DirectStyle::Lease lease;
        lease.owner=reinterpret_cast<HWND>(1);lease.pid=12;lease.until=now+500;
        check(lease.current(lease.owner,now) && !lease.current(nullptr,now) && !lease.current(lease.owner,now-600));
    }
    {
        const auto ps=reinterpret_cast<HWND>(1),image=reinterpret_cast<HWND>(2);
        ShapeDrawInput first;
        std::vector<UINT> finish;
        const auto collect=[&](UINT kind,POINT at){finish.push_back(kind);return at.x==80 && at.y==90;};
        check((finishShapeDrag({10,20},{80,90},collect) && finish==std::vector<UINT>{WM_MOUSEMOVE,WM_LBUTTONUP}));
        finish.clear();
        check(finishShapeDrag({80,90},{80,90},collect) && finish==std::vector<UINT>{WM_LBUTTONUP});
        check(!finishShapeDrag({10,20},{81,90},collect) && finish.size()==2);
        check(!first.press(image,{10,20},{}));
        first.update(3,ps,false,100);
        check(first.press(image,{10,20},{}) && first.release({80,90}));
        first.update(3,ps,false,200);
        auto ended=first.update(3,ps,true,300);
        check(ended.image==image && ended.start.x==10 && ended.end.y==90 && ended.released);
        check(!first.update(3,ps,true,301).image && !first.press(image,{},{}) && !first.release({}));
        for(int i=4;i<8;i++){
            first.update(i,ps,false,500);
            check(first.press(image,{},{}));
            if(i==4)first.cancel();
            if(i==5)first.update(0,nullptr,false,550);
            if(i==6)first.update(i,image,false,550);
            check(!first.update(i,ps,true,i==7?3300:600).image);
            check(first.release({}) && !first.release({}));
        }
        first.update(8,ps,false,700);
        check(first.press(image,{1,2},{}));
        auto held=first.update(8,ps,true,710);
        check(held.image==image && !held.released);
    }
    {
        keyPressedAt['R']=3100;
        check(!releaseObserved('R',3000,2900,false,true));
        check(!releaseObserved('R',3100,2900,false,true));
        check(!releaseObserved('R',3000,2900,true,true));
        check(releaseObserved('R',3150,3100,false,true));
        check(releaseObserved('R',0,0,true,false));
        keyPressedAt['R']=0;
        rotationKey='R';rotationDown=true;rotationEditor=HWND(1);
        releaseNavigationKey('R');
        check(rotationKey<0 && rotationEditor && rotationDown);
        rotationEditor=nullptr;rotationDown=false;
        livePhysicalKey='Z';liveKeyEditor=HWND(1);
        releaseNavigationKey('F');check(liveKeyEditor!=nullptr);
        releaseNavigationKey('Z');check(!liveKeyEditor);
        livePhysicalKey=0;
    }
    {
        Config cfg;cfg.enabled=cfg.searchAllowed=true;
        check(!capsBound(cfg));
        cfg.bindings[0]={CutMove,{VK_CAPITAL,'X'},2};
        check(capsBound(cfg));
        for(bool* field:{&cfg.textInput,&cfg.editorInput,&cfg.menuTools,&cfg.colorEditor,&cfg.typesetOpen}) {
            *field=true;check(!capsBound(cfg));*field=false;
        }
        cfg.imeHook=false;check(!capsBound(cfg));
        const CapsTarget ps{HWND(1),HWND(2),HWND(3),4};
        const HANDLE keyboardDevice=HANDLE(5);
        for(bool on:{false,true})for(bool rawFirst:{false,true}) {
            CapsRecovery r;
            r.sample(ps,1000,on);
            r.press(ps,1100,1100,rawFirst?keyboardDevice:nullptr);
            check(!r.take(ps,1101,!on,false));
            r.press(ps,1106,1102,rawFirst?nullptr:keyboardDevice);
            check(!r.take(ps,1108,!on,false));
            r.lift(keyboardDevice,1150);
            check(!r.take(ps,1151,!on,true) && !r.take(ps,1152,on,false));
            for(int i=0;i<4;i++) {
                auto moved=ps;
                if(i==0)moved.root=nullptr;
                if(i==1)moved.focus=nullptr;
                if(i==2)moved.control=nullptr;
                if(i==3)moved.epoch++;
                auto invalid=r;
                check(!invalid.take(moved,1160,!on,false) && !invalid.take(ps,1170,!on,false));
            }
            auto expired=r;check(!expired.take(ps,1500,!on,false));
            check(r.take(ps,1160,!on,false) && !r.take(ps,1170,!on,false));
        }
        for(int i=0;i<7;i++) {
            CapsRecovery r;r.sample(ps,i==0?100:1000,false);
            r.press(ps,1100,1100,keyboardDevice);
            if(i!=1)r.press(ps,1150,i==2?1149:1100,nullptr);
            if(i==3)r.press(ps,1150,1100,keyboardDevice);
            if(i==4)r.reset(); // modifier or desktop switch
            r.lift(i==5?HANDLE(6):keyboardDevice,i==6?3190:1160);
            check(!r.take(ps,i==6?3200:1180,true,false));
        }
        CapsRecovery delayed;delayed.sample(ps,0xfffffff0ull,true);
        delayed.press(ps,0x100000010ull,16,keyboardDevice);
        delayed.lift(keyboardDevice,0x100000030ull);
        delayed.press(ps,0x100000050ull,16,nullptr);
        check(delayed.take(ps,0x100000060ull,false,false));
    }
    using namespace GradientNavigation;
    check(editKey('Z',true,false,false,false)==Undo && editKey('Z',true,true,false,false)==Redo &&
          editKey('Y',true,false,false,false)==Redo && editKey('A',true,false,false,false)==SelectAll);
    check(editKey(VK_LEFT,false,true,false,false)==CoarseLeft && editKey(VK_RIGHT,false,false,false,false)==Right &&
          editKey(VK_OEM_5,false,false,false,false)==CompareDown && editKey('A',true,false,true,false)<0 &&
          editKey('Z',true,false,false,true)<0 && editKey(VK_LEFT,true,false,false,false)<0);

    {
        std::atomic<ULONGLONG> peak{0};
        CallbackTiming pass{peak};
        pass.forwardedUs=20;
        pass.finish(pass.start+23);
        check(peak.load()==3);
        CallbackTiming shorter{peak};
        shorter.finish(shorter.start+2);
        check(peak.load()==3);
    }
    {
        Config c;c.enabled=true;c.bindings[0]={Toggle,{VK_CAPITAL},1};Action action;
        Config moveCfg=c;moveCfg.searchAllowed=true;moveCfg.layerMoveActive=true;
        moveCfg.bindings[1]={CutMove,{VK_CAPITAL,'X'},2};
        KeyMachine move;
        check(move.event(VK_CAPITAL,true,true,moveCfg,false,action,1000));
        check(move.event('X',true,true,moveCfg,false,action,1020) && action==CutMove);
        KeyMachine cancel;
        check(cancel.event(VK_ESCAPE,true,true,moveCfg,false,action) && action==CancelLayerMove);
        check(eventIdentity(action,0,1700,3)==3);
        check(eventIdentity(FrameCommit,0,1700,3)==1700 && eventIdentity(FrameRestore,42,1700,3)==42);
        KeyMachine editing;moveCfg.editorInput=true;
        check(!editing.event(VK_ESCAPE,true,true,moveCfg,false,action));
        for(int side=0;side<6;++side) {
            KeyMachine state;state.seed(VK_LSHIFT+side);
            check(state.event(VK_CAPITAL,true,true,c,false,action,1000) && action==None);
            check(state.event(VK_CAPITAL,false,true,c,false,action,1010) && action==None);
            state.reconcileModifiers(0);
            check(!state.modified() && !state.physical[VK_LSHIFT+side]);
            check(state.event(VK_CAPITAL,true,true,c,false,action,1020) && action==HoldBegin);
            check(state.event(VK_CAPITAL,false,true,c,false,action,1030) && action==HoldPin);
            state.reconcileModifiers(1u<<side);
            check(state.modified() && state.physical[VK_LSHIFT+side]);
            check(state.event(VK_CAPITAL,true,true,c,false,action,1040) && action==None);
            check(state.event(VK_CAPITAL,false,true,c,false,action,1050) && action==None);
        }
        KeyMachine both;both.reconcileModifiers(48);both.event(VK_LMENU,false,false,c,false,action);
        check(both.held[VK_MENU] && both.physical[VK_RMENU]);both.reconcileModifiers(0);check(!both.modified());
        both.seed(VK_LMENU);both.consumed[VK_MENU]=true;both.reconcileModifiers(0);check(both.held[VK_MENU]);
        check(both.event(VK_LMENU,false,false,c,false,action) && !both.held[VK_MENU]);
        both.seed(VK_LWIN);both.reconcileModifiers(0);check(both.held[VK_LWIN]);
        KeyMachine real;real.seed(VK_LMENU);const auto sampled=physicalModifiers();real.reconcileModifiers(sampled);
        check(real.held[VK_MENU]==bool(sampled&48));
        std::cout<<"Modifier reconciliation passed: missed releases, real holds, left/right pairs, consumed modifiers, Caps recovery and OS sampling\n";
    }
    {
        Config c;c.enabled=true;c.bindings[0]={Toggle,{VK_CAPITAL},1};
        c.bindings[1]={CopyStyle,{VK_CAPITAL,'C'},2};
        Action action;
        KeyMachine state;state.seed(VK_LCONTROL);state.seed(VK_LMENU);
        check(!routeKey(state,VK_CAPITAL,true,true,true,c,false,action,1000) && action==None && state.nativeCaps);
        check(!state.event(VK_LMENU,false,true,c,false,action));
        check(!state.event(VK_CAPITAL,true,true,c,false,action) && action==None);
        check(!routeKey(state,VK_CAPITAL,false,false,false,c,true,action,1010) && !state.nativeCaps);
        check(!state.event(VK_LCONTROL,false,true,c,false,action));
        check(state.event(VK_CAPITAL,true,true,c,false,action,1020) && action==HoldBegin);
        check(state.event('C',true,true,c,false,action) && action==CopyStyle);
        for(int context:{0,1,2,3}){
            KeyMachine guarded;guarded.seed(VK_LCONTROL);guarded.seed(context==3?VK_RMENU:VK_LMENU);
            c.textInput=context==2;
            check(routeKey(guarded,VK_CAPITAL,true,context!=0,true,c,context==1,action,1000) && !guarded.nativeCaps && action==None);
        }
        KeyMachine custom;custom.seed(VK_LCONTROL);custom.seed(VK_LMENU);c.textInput=false;
        c.bindings[2]={PasteStyle,{VK_CONTROL,VK_MENU,VK_CAPITAL,'V'},4};
        check(custom.event(VK_CAPITAL,true,true,c,false,action) && !custom.nativeCaps && action==None);
        check(custom.event('V',true,true,c,false,action) && action==PasteStyle);
        Config shortcut;shortcut.enabled=true;
        shortcut.bindings[0]={ExtendAbove,{VK_SHIFT,VK_CAPITAL,'W'},3};
        shortcut.bindings[1]={ExtendBelow,{VK_SHIFT,VK_CAPITAL,'S'},3};
        for(int shift:{VK_LSHIFT,VK_RSHIFT}){
            KeyMachine tap;tap.seed(shift);
            check(tap.event(VK_CAPITAL,true,true,shortcut,false,action) && tap.shiftCapsPending);
            check(tap.event(VK_CAPITAL,true,true,shortcut,false,action) && !tap.shiftCapsReleased);
            tap.event(shift,false,true,shortcut,false,action);
            check(tap.event(VK_CAPITAL,false,true,shortcut,false,action) && tap.shiftCapsReleased);
            check(tap.event(VK_CAPITAL,false,true,shortcut,false,action) && !tap.shiftCapsReleased);
            for(int key:{'W','S'}){
                KeyMachine chord;chord.seed(shift);
                check(chord.event(VK_CAPITAL,true,true,shortcut,false,action));
                check(chord.event(key,true,true,shortcut,false,action) && action==(key=='W'?ExtendAbove:ExtendBelow));
                check(chord.event(VK_CAPITAL,false,true,shortcut,false,action) && !chord.shiftCapsReleased);
            }
            KeyMachine lost;lost.seed(shift);
            check(lost.event(VK_CAPITAL,true,true,shortcut,false,action));
            check(lost.releaseChord(VK_CAPITAL,1000).count && !lost.shiftCapsPending);
            check(lost.event(VK_CAPITAL,true,true,shortcut,false,action));
            check(lost.event(VK_CAPITAL,false,false,shortcut,false,action) && !lost.shiftCapsReleased);
        }
        LayerEditEnd saved{HWND(1),HWND(2),HWND(3),100};
        GUITHREADINFO info{};info.hwndFocus=info.hwndCaret=HWND(2);
        check(!LayerEditEnd(saved).take(HWND(4),info,105));
        check(!LayerEditEnd(saved).take(HWND(1),info,281));
        check(LayerEditEnd(saved).take(HWND(1),info,105));
        info.hwndFocus=HWND(5);
        check(!LayerEditEnd(saved).take(HWND(1),info,106));
        info.hwndFocus=HWND(3);info.hwndCaret=nullptr;
        check(saved.take(HWND(1),info,107) && !saved.take(HWND(1),info,108));
    }
    KeyMachine languageKeys;
    check(!textLanguageIntent('T',languageKeys) && textLanguageIntent(VK_F2,languageKeys) && !textLanguageIntent('A',languageKeys));
    check(!languageActivityKey('A',languageKeys) && !languageActivityKey('V',languageKeys) && languageActivityKey(VK_ESCAPE,languageKeys) && !languageActivityKey(VK_SHIFT,languageKeys));
    check(!languageActivityKey('F',languageKeys) && !languageActivityKey('F',languageKeys));
    check(!languageActivityKey('A',languageKeys) && !languageActivityKey('V',languageKeys));
    check(!textLanguageIntent('T',languageKeys) && languageActivityKey(VK_RETURN,languageKeys) && languageActivityKey(VK_TAB,languageKeys));
    check(languageEditEndKey(VK_ESCAPE,languageKeys) && !languageEditEndKey(VK_RETURN,languageKeys));
    languageKeys.held[VK_CONTROL]=true;check(languageEditEndKey(VK_RETURN,languageKeys) && !languageActivityKey(VK_RETURN,languageKeys));
    languageKeys.held[VK_MENU]=true;check(!languageEditEndKey(VK_RETURN,languageKeys));languageKeys.held[VK_MENU]=false;languageKeys.held[VK_CONTROL]=false;
    int pendingEdit=0;languageKeys.held[VK_CONTROL]=true;
    check(languageEditEndEvent(VK_RETURN,true,languageKeys,pendingEdit));
    languageKeys.held[VK_CONTROL]=false;
    check(!languageEditEndEvent(VK_CONTROL,false,languageKeys,pendingEdit));
    check(languageEditEndEvent(VK_RETURN,false,languageKeys,pendingEdit) && pendingEdit==0);
    check(!languageEditEndEvent(VK_RETURN,false,languageKeys,pendingEdit));
    for(int modifier:{VK_CONTROL,VK_MENU,VK_CAPITAL,VK_LWIN,VK_RWIN}) {
        languageKeys.held[modifier]=true;check(!textLanguageIntent('T',languageKeys));languageKeys.held[modifier]=false;
        languageKeys.held[modifier]=true;check(!languageActivityKey('A',languageKeys));languageKeys.held[modifier]=false;
    }
    {
        Config custom;custom.bindings[0]={Toggle,{VK_CAPITAL},1};custom.bindings[1]={Select,{VK_CONTROL,'T'},2};
        KeyMachine typing;typing.seed(VK_LCONTROL);
        Action action=None;
        check(typing.event('T',true,true,custom,false,action) && action==Select);
        custom.imeHook=false;
        check(typing.event('T',true,true,custom,false,action) && action==None);
        check(typing.event('T',false,false,custom,false,action) && action==None);
        check(typing.event('T',true,true,custom,false,action) && action==Select);
    }
    {
        Config browsing;browsing.enabled=true;browsing.bindings[0]={Toggle,{VK_CAPITAL},1};
        KeyMachine state;Action action=None;
        check(state.event(VK_CAPITAL,true,true,browsing,false,action,100) && action==HoldBegin);
        check(state.event('X',true,true,browsing,false,action,120) && action==None);
        check(state.event('X',true,true,browsing,true,action,131) && action==None);
        check(state.event('X',false,false,browsing,true,action,135));
        check(state.event(VK_CAPITAL,false,true,browsing,true,action,145) && action==HoldPin);
        check(!state.event('X',true,true,browsing,false,action));
        check(!state.event('X',false,true,browsing,false,action));
        browsing.textInput=true;
        check(state.event(VK_CAPITAL,true,true,browsing,false,action));
        check(!state.event('X',true,true,browsing,true,action));
        check(!state.event('X',false,true,browsing,true,action));
    }
    ScreenSampleClicks samples;
    for(int n=0;n<1000;++n){
        check(samples.route(0,false,false)==0); // Ordinary outside click still dismisses.
        check(samples.route(0,false,true)==1 && samples.route(0,true,true)==1);
        check(samples.route(0,true,true)==0); // No orphan release ownership.
        check(samples.route(0,false,true)==1 && samples.route(0,true,false)==2);
        check(samples.route(1,false,true)==1 && samples.route(1,true,false)==2);
        check(samples.route(1,false,true)==1 && samples.route(1,true,true)==2);
        check(samples.route(2,false,true)==0 && samples.route(-1,false,true)==0);
    }
    check(!screenSampleCaptured(nullptr,GetForegroundWindow()));
    std::cout<<"Screen sample hook routing passed: captured clicks bypass outside/right dismiss, lost capture and right-cancel releases consumed, ordinary outside unchanged\n";
    {
        using namespace TextThumbnailGesture;
        // Reopened portrait text object at 200%: shortened corners must
        // still have a matching lower edge and embedded-object badge.
        {
            constexpr int w=128,h=112,x=20,y=16,bottom=88;
            std::array<std::uint32_t,w*h> sample{};
            const TextThumbnailHit::Pixels pixels{sample.data(),w,h};
            const auto hit=[&](int at){return TextThumbnailHit::selectedSmartThumbnail(pixels,{at,38},2.);};
            for(int width:{40,42,72}){
                sample.fill(0x8a8a8a);
                const int right=x+width,leftArm=width==72?25:width/2-6,rightArm=width==72?25:12;
                for(int row:{y,bottom-1}){
                    const int step=row==y?1:-1;
                    for(int i=0;i<leftArm;++i)sample[row*w+x+i]=0;
                    for(int i=0;i<rightArm;++i)sample[row*w+right-1-i]=0;
                    for(int i=1;i<25;++i)sample[(row+i*step)*w+x]=sample[(row+i*step)*w+right-1]=0;
                }
                check(!hit(x+16));
                for(Point p:std::array<Point,12>{{{6,6},{6,11},{8,8},{10,6},{12,9},{15,7},
                    {13,12},{9,13},{11,15},{12,4},{8,12},{15,5}}})
                    sample[(bottom-2*p.y+1)*w+right-2*p.x]=0x222222;
                check(hit(x+16).has_value() && !hit(right+10) && !hit(x-7));
                sample[(bottom-1)*w+x]=0x8a8a8a;
                check(!hit(x+16));
            }
        }
        Clicks clicks;std::uint64_t identity=0;
        const Target source{7,120,20,30,60,70},another{8,120,20,30,60,70},unknown{};
        const Point thumb{30,40},name{73,40};
        const auto down=[&](const Target& target,Point pt,std::uint64_t time){return clicks.down(120,target,pt,time,500,4,4,true);};
        const auto up=[&](std::uintptr_t panel,const Target& target,Point pt,std::uint64_t time){return clicks.up(panel,target,pt,time,500,identity);};
        check(!down(unknown,thumb,10) && !up(120,source,thumb,20));
        check(down(source,thumb,60) && up(120,source,thumb,80) && identity==7);
        check(!down(source,thumb,100) && !up(120,source,thumb,120));
        check(!down(another,thumb,150) && !up(120,another,thumb,170));
        check(down(another,thumb,200) && up(0,unknown,thumb,220) && identity==0);
        check(!down(source,name,300) && !up(120,source,name,320));
        check(!down(source,thumb,340) && !up(120,source,thumb,360));
        check(!down(source,thumb,900) && !up(120,source,thumb,930));
        check(down(source,thumb,990));clicks.move(name,4,4);
        check(up(120,source,name,1000) && identity==0 && !clicks.tracking());
    }
    {
        Config text;const auto owner=reinterpret_cast<HWND>(1),foreign=reinterpret_cast<HWND>(2);
        text.enabled=true;check(!textToolAllowsClick(text,0,owner));
        text.textToolOwner=owner;
        check(textToolAllowsClick(text,0,owner) && !textToolAllowsClick(text,1,owner) &&
            !textToolAllowsClick(text,0,foreign) && !textToolAllowsClick(text,0,nullptr));
        text.typesetOpen=true;
        check(textToolAllowsClick(text,0,foreign) && textToolAllowsClick(text,1,owner) && textToolAllowsClick(text,0,nullptr));
        text.enabled=false;check(!textToolAllowsClick(text,0,owner));
    }
    for(int button=0;button<3;++button){
        check(!previewPointer(button,true,false));
        check(!previewPointer(button,false,false));
        check(previewPointer(button,false,true));
        // A known terminal/config change between down and up cannot leak a
        // half click. No replay and no synthetic release are needed.
        check(previewPointer(button,true,false));
        check(!previewPointer(button,true,false));
        check(!previewPointer(button,false,false));
    }
    for(Action command:{CopyStyle,PasteStyle,CutMove,EditStyle,SelectAbove,SelectBelow,ExtendAbove,ExtendBelow,ConvertSmartObject,RenameLayer,CollapseGroups}) {
        for(int i=0;i<1000;++i){
            InvocationGate gate;HookEvent begin{},action{},up{};
            begin.action=HoldBegin;begin.gapMs=1000;action.action=command;up.action=HoldCancel;
            check(gate.feed(begin).empty() && gate.due() && gate.wait()==0);
            auto result=gate.feed(action);check(result.size()==1 && result[0].action==command);
            check(gate.feed(up).empty() && !gate.due());
        }
    }
    {
        InvocationGate gate;HookEvent begin{},up{},move{},command{};
        begin.action=HoldBegin;begin.gapMs=1000;begin.cursor={-400,200};up.action=HoldPin;move.action=HoldReveal;command.action=CopyStyle;
        check(gate.feed(begin).empty());auto tap=gate.feed(up);
        check(tap.size()==2 && tap[0].action==HoldBegin && tap[0].cursor.x==-400 && tap[1].action==HoldPin);
        gate.feed(begin);check(gate.due() && gate.wait()==0 && gate.reveal().action==HoldBegin && !gate.due());
        auto selected=gate.feed(command);check(selected.size()==1 && selected[0].action==CopyStyle);
        gate.feed(begin);gate.reveal();command.action=PasteStyle;
        selected=gate.feed(command);check(selected.size()==1 && selected[0].action==PasteStyle);
        gate.feed(begin);gate.reveal();command.action=CutMove;
        selected=gate.feed(command);check(selected.size()==1 && selected[0].action==CutMove);
        HookEvent cancelled{};cancelled.action=HoldCancel;
        check(gate.feed(cancelled).empty());
        gate.feed(begin);gate.reveal();command.action=EditStyle;
        selected=gate.feed(command);check(selected.size()==2 && selected[0].action==HoldCancel && selected[1].action==EditStyle);
        gate.feed(begin);auto moved=gate.feed(move);check(moved.size()==1 && moved[0].action==HoldBegin);
        up.action=HoldRelease;auto released=gate.feed(up);check(released.size()==1 && released[0].action==HoldRelease);
        gate.feed(begin);up.action=HoldCancel;check(gate.feed(up).empty() && !gate.due());
    }
    {
        // S1-1 & S1-2 & S1-5: Tab menu toggle + Caps+D/C/D+C direct clipboard + corner tip.
        Config cfg;cfg.enabled=true;cfg.overlay=HWND(3);
        cfg.bindings[0]={Toggle,{VK_TAB},1};
        cfg.bindings[1]={Hide,{VK_ESCAPE},1};
        {
            auto dim=cfg;dim.menuTools=true;dim.dimensionOpen=true;
            KeyMachine canvas;Action result=None;
            check(!canvas.event(VK_ESCAPE,true,true,dim,true,result,61) && result==None);
            check(!canvas.event(VK_ESCAPE,true,true,cfg,true,result,62) && result==None);
            check(!canvas.event(VK_ESCAPE,false,true,cfg,true,result,63));
            check(canvas.event(VK_ESCAPE,true,true,cfg,true,result,64) && result==Hide);
            check(canvas.event(VK_ESCAPE,false,true,dim,true,result,65));
        }
        const ULONGLONG id=(1ull<<38)+9;
        OpeningMenu opening{id,100,7,HWND(1),HWND(2),cfg.overlay};
        check(opening.accepts(cfg,HWND(1),HWND(2),7,101));
        check(!opening.accepts(cfg,HWND(1),HWND(4),7,101));
        check(!opening.accepts(cfg,HWND(4),HWND(2),7,101));
        check(!opening.accepts(cfg,HWND(1),HWND(2),8,101));
        check(!opening.accepts(cfg,HWND(1),HWND(2),7,1601));
        cfg.editorInput=true;check(!opening.accepts(cfg,HWND(1),HWND(2),7,101));
        cfg.editorInput=false;cfg.menuAck=id;
        check(!opening.accepts(cfg,HWND(1),HWND(2),7,101));
        cfg.menuAck=0;
        KeyMachine k;Action act=None;
        check(!k.event(VK_ESCAPE,true,true,cfg,false,act,90) && act==None);
        check(!k.event(VK_ESCAPE,false,true,cfg,false,act,91));
        check(k.event(VK_TAB,true,true,cfg,false,act,100) && act==HoldBegin);
        cfg.openingEscape=true;
        check(k.event(VK_ESCAPE,true,true,cfg,false,act,101) && act==Hide);
        check(k.event(VK_ESCAPE,true,true,cfg,false,act,102) && act==None);
        check(k.event(VK_ESCAPE,false,true,cfg,false,act,103) && act==None);
        check(k.event(VK_TAB,false,true,cfg,false,act,104) && act==HoldCancel);
        k.event(VK_CONTROL,true,true,cfg,false,act,110);
        check(!k.event(VK_ESCAPE,true,true,cfg,false,act,111) && act==None);
        InvocationGate gate;HookEvent begin{},cancel{},pin{};
        begin.action=HoldBegin;begin.menuRequest=id;cancel.action=Hide;cancel.menuRequest=id;pin.action=HoldPin;
        check(gate.feed(begin).empty() && gate.feed(cancel).empty() && !gate.due());
        check(gate.feed(pin).empty());
        check(gate.feed(begin).empty() && gate.feed(pin).size()==2);
        const auto sent=gate.feed(cancel);
        check(sent.size()==1 && sent[0].menuRequest==id);
    }
    {
        Config tabCfg;tabCfg.enabled=true;tabCfg.shortcutCornerTip=true;
        tabCfg.bindings[0]={Toggle,{VK_TAB},1};
        tabCfg.bindings[1]={CopyShapeFill,{VK_CAPITAL,'D'},2};
        tabCfg.bindings[2]={CopyStyle,{VK_CAPITAL,'C'},2};
        tabCfg.bindings[3]={PasteStyle,{VK_CAPITAL,'V'},2};
        tabCfg.bindings[4]={CutMove,{VK_CAPITAL,'X'},2};
        tabCfg.searchAllowed=true;tabCfg.evidenceFresh=true;
        tabCfg.primary.compile(tabCfg.bindings);
        // Both the recorder and the picker publish the same VK bindings.
        // Exercise every distinct pair, not just the default Tab + Caps.
        for(int toggle=1;toggle<256;++toggle)for(int prefix=1;prefix<256;++prefix){
            if(!(rolePrefixKey(toggle) || toggle==VK_ESCAPE) || !rolePrefixKey(prefix) || toggle==prefix)continue;
            Config r;r.enabled=true;r.prefix=prefix;
            r.bindings[0]={Toggle,{toggle},1};
            r.bindings[1]={CopyStyle,{prefix,'C'},2};
            r.bindings[2]={ExtendAbove,{VK_SHIFT,prefix,'W'},3};
            r.primary.compile(r.bindings,prefix);
            if(toggle!=VK_ESCAPE)check(tabGuardBound(r));
            KeyMachine state;
            Action action=None;
            auto hit=[&](int k,bool down,bool scope=true){
                return routeKey(state,k,down,scope,scope,r,false,action,1000);
            };
            check(!hit(toggle,true,false) && !hit(toggle,false,false));
            check(hit(toggle,true) && action==HoldBegin);
            check(hit(toggle,true) && action==None);
            check(hit(toggle,false) && action==HoldPin);
            check(hit(toggle,true) && action==HoldBegin);
            check(routeKey(state,toggle,false,true,true,r,false,action,2000) && action==HoldRelease);
            check(hit(toggle,true) && action==HoldBegin);
            check(hit(toggle,false,false) && action==HoldCancel);
            check(hit(prefix,true) && action==CapsTipShow);
            check(hit('C',true) && action==CopyStyle && hit('C',false));
            check(hit(prefix,false) && action==CapsTipHide);
            check(!hit(VK_LSHIFT,true) && hit(prefix,true) && hit('W',true) && action==ExtendAbove);
            check(hit('W',false) && hit(prefix,false) && !hit(VK_LSHIFT,false));
            check(!hit(prefix,true,false) && !hit('C',true) && !hit('C',false) && !hit(prefix,false));
            r.editorInput=r.capsTextInput=true;
            check(!hit(toggle,true) && !hit(toggle,false));
            check(!hit(prefix,true) && !hit(prefix,false));
            if(prefix!=VK_CAPITAL && toggle!=VK_CAPITAL)check(!hit(VK_CAPITAL,true) && !hit(VK_CAPITAL,false));
        }
        {
            KeyMachine tab;Action result=None;
            Config drain=tabCfg;drain.reserveTab=true;
            check(queueLimit(TriggerTrace)<queueLimit(HoldBegin) && queueLimit(HoldRelease)==queueCapacity);
            check(tabEpochCurrent(42,42,TabChromeOnly) && tabEpochCurrent(42,43,TabChromeOnly));
            check(!tabEpochCurrent(42,44,TabChromeOnly) && !tabEpochCurrent(0,1,TabChromeOnly));
            for(auto route:{TabQueue,TabKeyboard,TabSecondary,TabReclassified,TabActivation})
                check(tabEpochCurrent(42,42,route) && !tabEpochCurrent(42,43,route));
            check(tabRequestCurrent(1300,1000,1290,1000,true));
            check(!tabRequestCurrent(1300,1000,1290,1001,true));
            check(tabRequestCurrent(1300,1000,1290,1000,false));
            check(tabRequestCurrent(1465,1000,1455,1000,false));
            check(!tabRequestCurrent(1465,1000,1455,1001,false));
            check(!tabRequestCurrent(1465,1000,1214,0,false));
            check(!tabRequestCurrent(2001,1000,1999,0,false));
            check(!tabRequestCurrent(1451,1000,1400,0,true));
            check(tabRequestCurrent(1610,1000,1600,1000,true,true));
            check(!tabRequestCurrent(1610,1000,1600,1001,true,true));
            check(!tabRequestCurrent(2001,1000,2000,1000,true,true));
            check(!tabRequestCurrent(1300,1000,1049,0,true));
            for(int i=0;i<1000;++i){
                check(!routeKey(tab,VK_TAB,true,false,false,tabCfg,false,result,1));
                check(!routeKey(tab,VK_TAB,true,true,true,drain,false,result,2) && result==None);
                check(!routeKey(tab,VK_TAB,false,true,true,drain,false,result,3));
                tab.seed(VK_LSHIFT);
                check(!tab.event(VK_TAB,true,true,drain,false,result,4));
                tab.event(VK_LSHIFT,false,true,drain,false,result,5);
                check(!tab.event(VK_TAB,true,true,drain,false,result,6));
                check(!tab.event(VK_TAB,false,true,drain,false,result,7));
                check(tab.event(VK_TAB,true,true,drain,false,result,8) && result==None && tab.pending==-1);
                check(tab.event(VK_TAB,true,true,tabCfg,true,result,9) && result==None);
                check(tab.event(VK_TAB,false,false,tabCfg,false,result,10) && result==None);
                check(tab.event(VK_TAB,true,true,tabCfg,false,result,11) && result==HoldBegin);
                check(tab.event(VK_TAB,false,true,drain,true,result,12) && result==HoldPin);
                // Message timestamps reflect a 35 ms tap even if the up was
                // delivered to us 300 ms late. Repeats cannot restart the tap.
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,false,result,1000,1000) && result==HoldBegin);
                check(routeKey(tab,VK_TAB,false,true,true,tabCfg,true,result,1335,1035) && result==HoldPin);
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,false,result,2300,2000));
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,true,result,2310,2300) && result==None);
                check(routeKey(tab,VK_TAB,false,true,true,tabCfg,true,result,2335,2335) && result==HoldRelease);
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,false,result,3000,3000));
                check(routeKey(tab,VK_TAB,false,false,false,tabCfg,true,result,3335,3035) && result==HoldCancel);
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,false,result,4000,4000));
                check(routeKey(tab,VK_TAB,false,true,true,tabCfg,true,result,4335,3980) && result==HoldRelease);
                check(routeKey(tab,VK_TAB,true,true,true,tabCfg,false,result,0xfffffff0ULL,0xfffffff0));
                check(routeKey(tab,VK_TAB,false,true,true,tabCfg,true,result,0x100000140ULL,19) && result==HoldPin);
            }
        }
        {
            Config saved=tabCfg;
            saved.searchAllowed=false;saved.editorInput=saved.textInput=true;
            saved.searchEpoch=7;saved.searchRoot=HWND(1);saved.searchFocus=HWND(2);
            GUITHREADINFO live{};live.hwndFocus=HWND(2);
            Config key=saved;
            primaryInput(key,saved,HWND(1),live,L"PSViewC",7,true);
            check(!key.editorInput && !key.capsTextInput); // old hovered panel
            for(int last:std::array<int,3>{VK_CAPITAL,'W','S'}){
                Config hovered=saved;
                hovered.bindings[0]={ExtendAbove,{VK_SHIFT,VK_CAPITAL,'W'},3};
                hovered.bindings[1]={ExtendBelow,{VK_SHIFT,VK_CAPITAL,'S'},3};
                KeyMachine prefix;prefix.seed(VK_LSHIFT);Action result=None;
                Config start=hovered;
                primaryInput(start,hovered,HWND(1),live,L"PSViewC",7,false);
                check(prefix.event(VK_CAPITAL,true,true,start,false,result));
                const bool down=last!=VK_CAPITAL;
                check(shiftCapsContinuation(prefix,last,down,false,HWND(1),HWND(1)));
                check(!shiftCapsContinuation(prefix,last,down,false,HWND(1),HWND(2)));
                Config finish=hovered;
                primaryInput(finish,hovered,HWND(1),live,L"Edit",7,false);
                check(finish.editorInput);
                primaryInput(finish,hovered,HWND(1),live,L"PSViewC",7,false);
                check(prefix.event(last,down,true,finish,false,result));
                check(down ? result==(last=='W'?ExtendAbove:ExtendBelow) : prefix.shiftCapsReleased);
            }
            saved.focusInput=saved.capsTextInput=true;
            primaryInput(key,saved,HWND(1),live,L"PSViewC",7,true);
            check(key.editorInput && key.capsTextInput);
            primaryInput(key,saved,HWND(1),live,L"Edit",8,true);
            check(key.editorInput && key.capsTextInput);
            primaryInput(key,saved,HWND(1),live,L"PSViewC",8,true);
            check(!key.editorInput && !key.capsTextInput);
            KeyMachine fast;Action result;
            for(int i=0;i<10000;++i){
                const int k=i%2?VK_CAPITAL:VK_TAB;
                check(!routeKey(fast,k,true,false,false,key,false,result,100));
                check(!routeKey(fast,k,true,true,true,key,false,result,101));
                check(!routeKey(fast,k,false,true,true,key,false,result,102));
                check(routeKey(fast,k,true,true,true,key,false,result,103) &&
                      result==(k==VK_TAB?HoldBegin:CapsTipShow));
                check(routeKey(fast,k,true,false,false,saved,false,result,104) && result==None);
                check(routeKey(fast,k,false,false,false,saved,false,result,105) &&
                      result==(k==VK_TAB?HoldCancel:CapsTipHide));
            }
            key.bindings[5]={CopyStyle,{'A',VK_TAB},2};
            key.primary.compile(key.bindings);
            key.textInput=false;
            fast.seed('A');
            check(fast.event(VK_TAB,true,true,key,false,result,106) && result==CopyStyle);
        }
        Config fallback=tabCfg;
        check(sameLayerTab(105,100,100,100,HWND(2),HWND(2)));
        check(!sameLayerTab(105,100,0,100,HWND(2),HWND(2)));
        check(!sameLayerTab(105,100,100,99,HWND(2),HWND(2)));
        check(!sameLayerTab(105,100,100,100,HWND(3),HWND(2)));
        check(!sameLayerTab(1101,100,100,100,HWND(2),HWND(2)));
        check(!tabFallbackBound(fallback));
        fallback.searchRoot=HWND(1);fallback.searchFocus=HWND(2);
        check(tabFallbackBound(fallback));
        fallback.focusInput=true;check(!tabFallbackBound(fallback));fallback.focusInput=false;
        // Hovering a panel field sets editorInput without focusInput; Tab fallback stays armed.
        fallback.editorInput=true;check(tabFallbackBound(fallback));fallback.editorInput=false;
        {
            Config transform=fallback;transform.editorInput=transform.textInput=transform.transformTab=true;
            transform.searchEpoch=12;
            GUITHREADINFO live{};live.hwndFocus=transform.searchFocus;
            check(transformTabMatches(transform,HWND(1),live,L"PSViewC",12));
            check(!transformTabMatches(transform,HWND(1),live,L"Edit",12));
            check(!transformTabMatches(transform,HWND(1),live,L"PSViewC",13));
            check(!transformTabMatches(transform,HWND(3),live,L"PSViewC",12));
            live.hwndCaret=live.hwndFocus;
            check(!transformTabMatches(transform,HWND(1),live,L"PSViewC",12));
            live.hwndCaret=nullptr;live.hwndFocus=HWND(3);
            check(!transformTabMatches(transform,HWND(1),live,L"PSViewC",12));
        }
        fallback.bindings[0].keys[0]=VK_CAPITAL;check(!tabFallbackBound(fallback));
        KeyMachine m;Action a=None;
        // Tab opens menu when idle, passes through with modifiers or in text/editor inputs.
        check(m.event(VK_TAB,true,true,tabCfg,false,a,100) && a==HoldBegin);
        check(m.event(VK_TAB,false,true,tabCfg,true,a,150) && a==HoldPin);
        check(m.event(VK_TAB,true,true,tabCfg,true,a,200) && a==Hide);
        check(m.event(VK_TAB,false,true,tabCfg,false,a,220) && a==None);
        for(int mod:{VK_LSHIFT,VK_LCONTROL,VK_LMENU,VK_LWIN}){
            KeyMachine modState;modState.seed(mod);
            check(!modState.event(VK_TAB,true,true,tabCfg,false,a,300) && a==None);
        }
        // Unknown background focus (textInput=true, editorInput=false) must NOT kill Tab or Caps chords.
        tabCfg.textInput=true;tabCfg.editorInput=false;
        check(m.event(VK_TAB,true,true,tabCfg,false,a,305) && a==HoldBegin);
        check(m.event(VK_TAB,false,true,tabCfg,true,a,310) && a==HoldPin);
        check(m.event(VK_TAB,true,true,tabCfg,true,a,312) && a==Hide);
        check(m.event(VK_TAB,false,true,tabCfg,false,a,314) && a==None);
        // Live edit controls can own mouse capture (e.g. selecting text).
        // The menu key must still pass through even if no PS delegate is bound.
        for(int vk:{VK_TAB,VK_OEM_3,VK_SPACE,VK_F5}){
            for(const wchar_t* name:{L"Edit",L"RichEdit20W",L"RichEdit50W",L"ComboBox",L"PSViewC"}){
                Config proof=tabCfg;
                proof.bindings[0]={Toggle,{vk},1};proof.primary.compile(proof.bindings);
                proof.searchAllowed=false;
                GUITHREADINFO gui{};gui.hwndFocus=HWND(2);gui.hwndCapture=gui.hwndFocus;
                if(wcscmp(name,L"PSViewC")==0)gui.hwndCaret=gui.hwndFocus;
                Config live=proof;
                primaryInput(live,proof,HWND(1),gui,name,17,true);
                check(live.editorInput && live.editorNavigation() && !live.capsTextInput);
                live.reserveTab=true;
                KeyMachine press;Action result=None;
                check(!press.event(vk,true,true,live,false,result,400) && result==None);
                check(!press.consumed[vk] && press.pending==-1);
                check(!press.event(vk,true,true,proof,false,result,410) && result==None);
                check(!press.event(vk,false,true,proof,false,result,420) && result==None);
                check(press.event(vk,true,true,proof,false,result,430) && result==HoldBegin);
                check(press.event(vk,false,true,live,true,result,440) && result==HoldPin);
                check(tabDecision(false,false,live.editorNavigation())==TabNativeInput);
                // Capture on the canvas without a live editor stays reserved.
                gui.hwndCaret=nullptr;
                primaryInput(live,proof,HWND(1),gui,L"PSViewC",17,true);
                check(!live.editorNavigation());
                check(press.event(vk,true,true,live,false,result,450) && result==None);
                check(press.event(vk,false,true,proof,false,result,460) && result==None);
            }
        }
        for(bool shifted:{false,true}){
            Config nav=tabCfg;
            nav.editorInput=nav.directEdit=true;
            nav.bindings[5]={Toggle,{VK_TAB,'A'},2};
            nav.primary.compile(nav.bindings);
            KeyMachine kb;Action result=None;
            if(shifted)kb.seed(VK_LSHIFT);
            check(!kb.event(VK_TAB,true,true,nav,false,result,470) && result==None);
            check(!kb.event(VK_TAB,false,true,tabCfg,false,result,480) && result==None);
            nav.menuTools=true;
            check(!kb.event(VK_TAB,true,true,nav,true,result,490) && result==None);
            check(!kb.event(VK_TAB,false,true,nav,true,result,500) && result==None);
        }
        // Only confirmed text input at the current PS focus gives Windows
        // the original Caps pair. Unknown, transform and plugin UI stay reserved.
        for(bool capsToggle:{false,true}){
            Config editor=tabCfg;editor.editorInput=editor.capsTextInput=true;
            if(capsToggle)editor.bindings[0]={Toggle,{VK_CAPITAL},1};
            editor.primary.compile(editor.bindings);
            editor.searchAllowed=false;editor.searchRoot=HWND(1);editor.searchFocus=HWND(2);editor.searchEpoch=7;
            GUITHREADINFO info{};info.hwndFocus=HWND(2);
            check(capsEditorMatches(editor,HWND(1),info,7));
            check(!capsEditorMatches(editor,HWND(1),info,8) && !capsEditorMatches(editor,HWND(3),info,7));
            info.hwndFocus=HWND(3);check(!capsEditorMatches(editor,HWND(1),info,7));
            info.hwndFocus=HWND(2);info.hwndCapture=HWND(2);check(!capsEditorMatches(editor,HWND(1),info,7));
            info.hwndCapture=nullptr;editor.transformTab=true;check(!capsEditorMatches(editor,HWND(1),info,7));
            editor.transformTab=false;
            KeyMachine typed;Action result;
            check(!routeKey(typed,VK_CAPITAL,true,true,true,editor,false,result,400) &&
                  result==None && typed.nativeCaps && !typed.consumed[VK_CAPITAL]);
            editor.capsTextInput=editor.editorInput=editor.textInput=false;
            check(!typed.event(VK_CAPITAL,true,true,editor,false,result,401) && result==None);
            check(!typed.event('C',true,true,editor,false,result,402) && result==None);
            check(!typed.event('C',false,true,editor,false,result,403));
            check(!typed.event(VK_CAPITAL,false,false,editor,false,result,404) && result==None && !typed.nativeCaps);
            check(typed.event(VK_CAPITAL,true,true,editor,false,result,410) && result==(capsToggle?HoldBegin:CapsTipShow));
            editor.capsTextInput=editor.editorInput=editor.textInput=true;
            check(typed.event(VK_CAPITAL,false,true,editor,false,result,411) && !typed.nativeCaps);
            KeyMachine dialog;
            check(routeKey(dialog,VK_CAPITAL,true,false,true,editor,false,result,420) && !dialog.nativeCaps);
        }
        // Confirmed text/editor input (editorInput=true) passes Tab through when menu is closed.
        tabCfg.editorInput=true;
        check(!m.event(VK_TAB,true,true,tabCfg,false,a,320) && a==None);
        check(!m.event(VK_TAB,false,true,tabCfg,false,a,322) && a==None);
        // When shape fill/stroke color editor is open (colorEditor=true, menuTools=false), Tab MUST emit Toggle to apply & close!
        tabCfg.colorEditor=true;tabCfg.menuTools=false;
        check(m.event(VK_TAB,true,true,tabCfg,true,a,325) && a==Toggle);
        check(m.event(VK_TAB,false,true,tabCfg,false,a,330) && a==None);
        // When MenuTools (Typeset/Table/Search) is open (menuTools=true), Tab passes through for list indent / field navigation.
        tabCfg.menuTools=true;
        check(!m.event(VK_TAB,true,true,tabCfg,true,a,335) && a==None);
        check(!m.event(VK_TAB,false,true,tabCfg,true,a,338) && a==None);
        check(GradientNavigation::applyKey(VK_TAB,false,VK_TAB));
        check(!GradientNavigation::applyKey(VK_TAB,false,VK_CAPITAL));
        check(GradientNavigation::applyKey(VK_OEM_3,false,VK_OEM_3));
        check(!GradientNavigation::applyKey(VK_OEM_3,false,VK_TAB));
        {
            Config graveCfg=tabCfg;
            graveCfg.bindings[0]={Toggle,{VK_OEM_3},1};
            graveCfg.primary.compile(graveCfg.bindings);
            graveCfg.editorInput=false;graveCfg.menuTools=false;graveCfg.colorEditor=false;
            KeyMachine gm;Action ga=None;
            check(gm.event(VK_OEM_3,true,true,graveCfg,false,ga,100) && ga==HoldBegin);
            check(gm.event(VK_OEM_3,false,true,graveCfg,true,ga,150) && ga==HoldPin);
            check(gm.event(VK_OEM_3,true,true,graveCfg,true,ga,200) && ga==Hide);
            check(gm.event(VK_OEM_3,false,true,graveCfg,false,ga,220) && ga==None);
            graveCfg.editorInput=true;
            check(!gm.event(VK_OEM_3,true,true,graveCfg,false,ga,240) && ga==None);
            check(!gm.event(VK_OEM_3,false,true,graveCfg,false,ga,250) && ga==None);
            graveCfg.editorInput=false;graveCfg.menuTools=true;
            check(!gm.event(VK_OEM_3,true,true,graveCfg,true,ga,260) && ga==None);
            check(!gm.event(VK_OEM_3,false,true,graveCfg,true,ga,270) && ga==None);
            graveCfg.menuTools=false;graveCfg.colorEditor=true;
            check(gm.event(VK_OEM_3,true,true,graveCfg,true,ga,280) && ga==Toggle);
            check(gm.event(VK_OEM_3,false,true,graveCfg,false,ga,290) && ga==None);
            graveCfg.colorEditor=false;
            check(gm.event(VK_OEM_3,true,true,graveCfg,false,ga,300) && ga==HoldBegin);
            check(gm.releaseChord(VK_OEM_3,320).hadPending && !gm.physical[VK_OEM_3] && !gm.consumed[VK_OEM_3]);
        }
        tabCfg.textInput=false;tabCfg.editorInput=false;tabCfg.colorEditor=false;tabCfg.menuTools=false;
        // CapsLock is a pure prefix: holding shows corner tip, never fires HoldBegin.
        check(m.event(VK_CAPITAL,true,true,tabCfg,false,a,400) && a==CapsTipShow);
        check(m.event('D',true,true,tabCfg,false,a,410) && a==CopyShapeFill);
        check(m.event('C',true,true,tabCfg,false,a,420) && a==CopyFillStyle);
        check(m.event('D',false,true,tabCfg,false,a,430) && a==None);
        check(m.event('C',false,true,tabCfg,false,a,435) && a==None);
        check(m.event(VK_CAPITAL,false,true,tabCfg,false,a,450) && a==CapsTipHide);
        // Reverse order C -> D also upgrades to CopyFillStyle; releasing Caps resets state.
        check(m.event(VK_CAPITAL,true,true,tabCfg,false,a,500) && a==CapsTipShow);
        check(m.event('C',true,true,tabCfg,false,a,510) && a==CopyStyle);
        check(m.event('D',true,true,tabCfg,false,a,520) && a==CopyFillStyle);
        check(m.event('C',false,true,tabCfg,false,a,525) && a==None);
        check(m.event('D',false,true,tabCfg,false,a,530) && a==None);
        check(m.event(VK_CAPITAL,false,true,tabCfg,false,a,540) && a==CapsTipHide);
        // Caps+X remains CutMove without conflict, and Caps+V remains PasteStyle.
        check(m.event(VK_CAPITAL,true,true,tabCfg,false,a,600) && a==CapsTipShow);
        check(m.event('X',true,true,tabCfg,false,a,610) && a==CutMove);
        check(m.event('X',false,true,tabCfg,false,a,615) && a==None);
        check(m.event('V',true,true,tabCfg,false,a,620) && a==PasteStyle);
        check(m.event('V',false,true,tabCfg,false,a,625) && a==None);
        check(m.event(VK_CAPITAL,false,true,tabCfg,false,a,630) && a==CapsTipHide);
        // Disabled corner tip still reserves CapsLock with action==None.
        tabCfg.shortcutCornerTip=false;
        check(m.event(VK_CAPITAL,true,true,tabCfg,false,a,700) && a==None);
        check(m.event(VK_CAPITAL,false,true,tabCfg,false,a,710) && a==None);
    }
    {
        // A competing hook may pass the make and consume only the break.
        ChordRelease release;
        const auto device=HANDLE(1),other=HANDLE(2);
        release.press(100,1);
        check(!release.observe(device,100,false) && !release.observe(other,110,true));
        check(!release.observe(device,115,false)); // repeat
        const auto token=release.observe(device,120,true);
        check(token && token==release.owned.load() && !release.observe(device,125,true));
        release.press(100,2);
        check(token!=release.owned.load()); // queued old release, same clock tick
        check(!release.observe(device,99,false) && !release.observe(device,123,true));
        check(!release.observe(device,100,false) && !release.observe(other,110,false));
        check(!release.observe(device,120,true));
        release.press(0xfffffff0,3);
        check(!release.observe(device,0xfffffff0,false) && release.observe(device,5,true));
        release.press(200,4);
        check(!release.observe(device,200,false));
        release.clear();
        check(!release.observe(device,215,true));
        // WM_INPUT make can arrive before keyboard() publishes owned, or up to 16ms after hook stamp.
        ChordRelease raced;
        check(!raced.observe(device,300,false));
        raced.press(300,5);
        const auto racedToken=raced.observe(device,320,true);
        check(racedToken && racedToken==raced.owned.load() && raced.take(racedToken));
        raced.press(400,6);
        check(!raced.observe(device,412,false));
        const auto skewedToken=raced.observe(device,430,true);
        check(skewedToken && skewedToken==raced.owned.load() && raced.take(skewedToken));
        // An unblocked make before a newer press must never retire the newer press on stale break.
        raced.resetObserver();
        check(!raced.observe(device,500,false));
        raced.press(520,7);
        check(!raced.observe(device,515,true));
        raced.resetObserver();
        check(!raced.observe(device,600,false));
        raced.press(600,8);
        check(!raced.observe(device,599,true));

        Config cfg;cfg.enabled=cfg.searchAllowed=true;
        cfg.bindings[0]={CutMove,{VK_CAPITAL,'X'},2};
        KeyMachine state;
        Action a=None;
        check(state.event(VK_CAPITAL,true,true,cfg,false,a,100) && a==CapsTipShow);
        check(state.event('X',true,true,cfg,false,a,101) && a==CutMove);
        check(state.releaseChord('X',102).count==1 && state.capsTipActive);
        check(!state.releaseChord('X',103).count && !state.held['X']);
        check(state.releaseChord(VK_CAPITAL,104).hadCapsTip && !state.held[VK_CAPITAL]);
        check(!state.event('X',true,true,cfg,false,a,105) && a==None);
        check(!state.releaseChord('X',106).count && state.held['X']);
        state.event('X',false,true,cfg,false,a,107);
        check(state.event(VK_CAPITAL,true,true,cfg,false,a,108) && a==CapsTipShow);
        check(state.event('X',true,true,cfg,false,a,109) && a==CutMove);
        check(state.releaseChord(VK_CAPITAL,110).hadCapsTip && state.consumed['X']);
        check(state.event('X',false,true,cfg,false,a,111) && a==None);
    }
    {
        // A delayed make/break can cross the next press or a clock wrap.
        check(rawEventTick(0x100000005ULL,0xfffffff0U)==0xfffffff0ULL);
        check(rawEventTick(100,110)==0);
        Config cfg;cfg.enabled=true;
        cfg.bindings[0]={Toggle,{VK_TAB},1};
        cfg.bindings[1]={CopyStyle,{VK_CAPITAL,'C'},2};
        cfg.primary.compile(cfg.bindings);
        NativeCapsPass pass;
        pass.record(17,0xfffffff0U);check(pass.consume(17,5) && !pass.consume(17,6));
        pass.record(17,100);check(!pass.consume(18,200) && !pass.consume(17,201));
        pass.record(17,200);check(!pass.consume(17,951));
        std::array<bool,256> up{};
        std::array<ULONGLONG,256> stamp{};
        for(int key:{VK_TAB,VK_CAPITAL}){
            KeyMachine held;Action a;
            check(held.event(key,true,true,cfg,false,a,3000));
            stamp[key]=rawEventTick(3500,2999);
            check(!held.reconcileTracked(3500,up,stamp,up,false).count && held.consumed[key]);
            stamp[key]=rawEventTick(3500,3000);
            check(!held.reconcileTracked(3500,up,stamp,up,false).count && held.consumed[key]);
            // Miss the LL release; the next press may beat the queued notice.
            ChordRelease pair;
            pair.press(3000,1);
            check(!pair.observe(HANDLE(1),3000,false) && !pair.take());
            const auto old=pair.observe(HANDLE(1),3030,true);
            check(old && pair.take() && !pair.take(old));
            const auto result=held.releaseChord(key,3040);
            check(result.count==1 && result.hadPending==(key==VK_TAB) && result.hadCapsTip==(key==VK_CAPITAL));
            for(uint64_t i=2;i<=5001;++i){
                check(held.event(key,true,true,cfg,false,a,3050) && a==(key==VK_TAB?HoldBegin:CapsTipShow));
                pair.press(3050,i);
                check(!pair.observe(HANDLE(1),3050,false));
                const auto ticket=pair.observe(HANDLE(1),3050,true);
                check(!pair.take(old) && ticket && pair.take(ticket) && !pair.take(ticket));
                check(held.releaseChord(key,3051).count==1 && !held.consumed[key]);
            }
        }
    }
    {
        // H-1: Full tracked key self-healing (Caps, Tab, F, Win, consumed Ctrl) and session reset.
        Config cfg;cfg.enabled=true;cfg.shortcutCornerTip=true;
        cfg.bindings[0]={Toggle,{VK_TAB},1};
        cfg.bindings[1]={CopyStyle,{VK_CAPITAL,'C'},2};
        Action a=None;
        KeyMachine stuck;
        std::array<bool,256> rawDown{}, asyncDown{};
        std::array<ULONGLONG,256> rawUp{};
        // Real held Caps must NOT be cleared while rawDown[VK_CAPITAL] is true.
        check(stuck.event(VK_CAPITAL,true,true,cfg,false,a,1000) && a==CapsTipShow && stuck.capsTipActive);
        rawDown[VK_CAPITAL]=true;
        auto r0=stuck.reconcileTracked(1300,rawDown,rawUp,asyncDown,false);
        check(r0.count==0 && stuck.physical[VK_CAPITAL] && stuck.capsTipActive);
        // Raw Input observes physical release while WH_KEYBOARD_LL missed key-up.
        rawDown[VK_CAPITAL]=false; rawUp[VK_CAPITAL]=1320;
        auto r1=stuck.reconcileTracked(1600,rawDown,rawUp,asyncDown,false);
        check(r1.count==1 && r1.hadCapsTip && !stuck.physical[VK_CAPITAL] && !stuck.consumed[VK_CAPITAL] && !stuck.capsTipActive);
        // Next Caps press works immediately without acting as repeat.
        check(stuck.event(VK_CAPITAL,true,true,cfg,false,a,1700) && a==CapsTipShow);
        check(stuck.event(VK_CAPITAL,false,true,cfg,false,a,1750) && a==CapsTipHide);
        // Stuck LWin (e.g. Win+L lock screen) cleared by reconcileTracked when async+raw up.
        stuck.seed(VK_LWIN,2000);
        check(stuck.modified());
        auto r2=stuck.reconcileTracked(2300,rawDown,rawUp,asyncDown,false);
        check(r2.count>=1 && !stuck.modified() && !stuck.physical[VK_LWIN]);
        // Stuck consumed Tab pending gesture -> cancels cleanly (hadPending=true), never fires HoldPin.
        check(stuck.event(VK_TAB,true,true,cfg,false,a,3000) && a==HoldBegin && stuck.pending==VK_TAB);
        rawUp[VK_TAB]=3050;
        auto r3=stuck.reconcileTracked(3400,rawDown,rawUp,asyncDown,false);
        check(r3.count==1 && r3.hadPending && stuck.pending==-1 && !stuck.consumed[VK_TAB]);
        // Consumed Ctrl with missed up recovered on long idle (secure desktop).
        stuck.seed(VK_LCONTROL,4000); stuck.consumed[VK_CONTROL]=true;
        auto r4=stuck.reconcileTracked(6000,rawDown,rawUp,asyncDown,true);
        check(r4.count>=1 && !stuck.held[VK_CONTROL] && !stuck.consumed[VK_CONTROL]);
        // Session/desktop reset clears everything cleanly.
        check(stuck.event(VK_TAB,true,true,cfg,false,a,7000) && a==HoldBegin);
        stuck.shiftCapsPending=stuck.shiftCapsReleased=stuck.frameNative=stuck.frameSolo=true;
        stuck.frameId=7001;stuck.framePhase=0;
        auto r5=stuck.resetAll(7200);
        check(r5.count>=1 && r5.hadPending && stuck.pending==-1 && !stuck.physical[VK_TAB]);
        check(!stuck.shiftCapsPending && !stuck.shiftCapsReleased && !stuck.frameSolo &&
              !stuck.frameNative && stuck.framePhase==2 && stuck.frameId==7001);
        // H-9: Count-based deafness detection (replaces time-based H-2).
        // Must have ZERO false positives for: hook-first, WM_INPUT-first,
        // WM_INPUT delayed 500ms, auto-repeat, rapid typing, and swallowed keys.
        // Must detect true deafness in 300-400ms and only enter Level 2 after
        // 2 prior Level-1 renewals within 10s AND Photoshop foreground.
        CountDeafnessDetector det;
        std::array<uint64_t,256> rawCnt{}, hookCnt{};
        uint64_t seq=0;
        // 1. Hook arrives first, then WM_INPUT 5ms later.
        hookCnt['A']++; seq++;
        rawCnt['A']++; det.onRawKeyDown('A',rawCnt['A'],hookCnt['A'],seq,1005);
        check(det.evaluate(rawCnt,hookCnt,seq,1500,true)==0);
        // 2. WM_INPUT arrives first, hook arrives 20ms later.
        rawCnt['B']++; det.onRawKeyDown('B',rawCnt['B'],hookCnt['B'],seq,2000);
        check(det.evaluate(rawCnt,hookCnt,seq,2010,true)==0);
        hookCnt['B']++; seq++;
        check(det.evaluate(rawCnt,hookCnt,seq,2400,true)==0);
        // 3. WM_INPUT delayed 500ms after hook.
        hookCnt['C']++; seq++;
        check(det.evaluate(rawCnt,hookCnt,seq,3200,true)==0);
        rawCnt['C']++; det.onRawKeyDown('C',rawCnt['C'],hookCnt['C'],seq,3500);
        check(det.evaluate(rawCnt,hookCnt,seq,4000,true)==0);
        // 4. Auto-repeat (20 repeats) + slight 1-count drift while hook still active.
        for(int i=0;i<20;++i){
            hookCnt['D']++; seq++;
            rawCnt['D']++; det.onRawKeyDown('D',rawCnt['D'],hookCnt['D'],seq,5000+i*30);
            check(det.evaluate(rawCnt,hookCnt,seq,5000+i*30+10,false)==0);
        }
        rawCnt['D']++; det.onRawKeyDown('D',rawCnt['D'],hookCnt['D'],seq,6000);
        hookCnt['E']++; seq++; rawCnt['E']++; // Hook received another callback -> provably alive!
        check(det.evaluate(rawCnt,hookCnt,seq,6500,false)==0);
        // 5. Rapid typing (100 mixed keys in Chrome, non-PS foreground).
        for(int i=0;i<100;++i){
            int k='A'+(i%26);
            rawCnt[k]++; det.onRawKeyDown(k,rawCnt[k],hookCnt[k],seq,7000+i*5);
            hookCnt[k]++; seq++;
            check(det.evaluate(rawCnt,hookCnt,seq,7000+i*5+2,false)==0);
        }
        // 6. Swallowed keys (hookDown > rawDown) never trigger deafness.
        for(int i=0;i<10;++i){ hookCnt[VK_CAPITAL]++; seq++; }
        check(det.evaluate(rawCnt,hookCnt,seq,9000,true)==0);
        // 7. Simulated completely silent hook: Level 1 at 300-400ms, NOT earlier.
        rawCnt['K']++; det.onRawKeyDown('K',rawCnt['K'],hookCnt['K'],seq,10000);
        check(det.evaluate(rawCnt,hookCnt,seq,10200,true)==0);
        check(det.evaluate(rawCnt,hookCnt,seq,10310,true)==1 && det.lastDurationMs==310 && det.lastUnmatchedCount==1);
        // 2nd deafness within 10s -> still Level 1 (needs 2 prior Level 1s before Level 2).
        rawCnt['L']++; det.onRawKeyDown('L',rawCnt['L'],hookCnt['L'],seq,12000);
        check(det.evaluate(rawCnt,hookCnt,seq,12350,true)==1);
        // 3rd deafness within 10s outside PS -> stays Level 1 (no exit outside PS).
        rawCnt['M']++; det.onRawKeyDown('M',rawCnt['M'],hookCnt['M'],seq,14000);
        check(det.evaluate(rawCnt,hookCnt,seq,14350,false)==1);
        // Next deafness within 10s in PS foreground -> Level 2 (exit code 4).
        rawCnt['N']++; det.onRawKeyDown('N',rawCnt['N'],hookCnt['N'],seq,16000);
        check(det.evaluate(rawCnt,hookCnt,seq,16350,true)==2);
        // >10s later -> resets back to Level 1.
        rawCnt['P']++; det.onRawKeyDown('P',rawCnt['P'],hookCnt['P'],seq,30000);
        check(det.evaluate(rawCnt,hookCnt,seq,30320,true)==1);
        hookCnt[VK_TAB]+=100;
        det.reset(rawCnt,hookCnt);
        check(!missingPrimaryCallback(5010,5000) && !missingPrimaryCallback(4200,5000));
        check(missingPrimaryCallback(140,0xfffffff0u) && !missingPrimaryCallback(5,0xfffffff0u));
        det.onRawKeyDown(VK_TAB,++rawCnt[VK_TAB],hookCnt[VK_TAB],seq,31000,false);
        check(!det.pending);
        det.onRawKeyDown(VK_TAB,++rawCnt[VK_TAB],hookCnt[VK_TAB],seq,32000,true);
        check(det.evaluate(rawCnt,hookCnt,++seq,32400,true)==0 && !det.pendingPrimary);
        det.onRawKeyDown(VK_TAB,++rawCnt[VK_TAB],hookCnt[VK_TAB],seq,33000,true);
        check(det.evaluate(rawCnt,hookCnt,seq,33299,true)==0);
        check(det.evaluate(rawCnt,hookCnt,seq,33300,true)==1 && !det.pendingPrimary);
        check(det.evaluate(rawCnt,hookCnt,seq,34000,true)==0);
        hookCnt[VK_CAPITAL]+=10000;
        det.reset(rawCnt,hookCnt);
        det.onRawKeyDown(VK_CAPITAL,++rawCnt[VK_CAPITAL],hookCnt[VK_CAPITAL],seq,35000,false);
        check(!det.pending);
        det.onRawKeyDown(VK_CAPITAL,++rawCnt[VK_CAPITAL],hookCnt[VK_CAPITAL],seq,35500,true);
        check(det.evaluate(rawCnt,hookCnt,++seq,35800,true)==0 && !det.pendingPrimary);
        det.onRawKeyDown(VK_CAPITAL,++rawCnt[VK_CAPITAL],hookCnt[VK_CAPITAL],seq,36000,true);
        check(det.evaluate(rawCnt,hookCnt,seq,36299,true)==0);
        check(det.evaluate(rawCnt,hookCnt,seq,36300,true)==1 && det.lastUnmatchedCount==1);
        check(det.evaluate(rawCnt,hookCnt,seq,37000,true)==0);
    }
    {
        Config c;c.bindings.back()={CollapseGroups,{VK_CAPITAL,'G'},2};KeyMachine state;Action a;
        c.primary.compile(c.bindings);
        state.event(VK_CAPITAL,true,true,c,false,a,1000);
        check(state.event('G',true,true,c,false,a,1010) && a==CollapseGroups);
        state.event('G',true,true,c,false,a,1020);check(a!=CollapseGroups);
        state.event('G',false,true,c,false,a,1030);
        state.event(VK_CAPITAL,false,true,c,false,a,1040);
        check(!state.event('G',true,true,c,false,a,1050) && a!=CollapseGroups);
    }
    {
        Config c;c.bindings[0]={ConvertSmartObject,{VK_F5},1};c.bindings[1]={RenameLayer,{VK_F2},1};KeyMachine state;Action a;
        check(state.event(VK_F5,true,true,c,false,a,1000) && a==ConvertSmartObject);
        check(state.event(VK_F5,true,true,c,false,a,1010) && a==None);
        check(state.event(VK_F5,false,true,c,false,a,1020) && a==None);
        c.textInput=true;check(!state.event(VK_F5,true,true,c,false,a,1030) && a==None);
        state.event(VK_F5,false,true,c,false,a,1040);c.textInput=false;
        check(!routeKey(state,VK_F5,true,false,true,c,false,a,1050) && a==None);
        check(state.event(VK_F2,true,true,c,false,a,1060) && a==RenameLayer);
        check(renameInputIntent(VK_F2,true,false,true,a,state));
        check(!renameInputIntent(VK_F2,true,true,true,a,state));
        check(state.event(VK_F2,false,true,c,false,a,1080) && a==None);
        check(!renameInputIntent(VK_F2,false,false,true,a,state));
        // Reassign F2 to a different action, then rename with an arbitrary key
        // and a modified chord. Keep the language observation separate from routing.
        c.bindings[0]={ConvertSmartObject,{VK_F2},1};
        c.bindings[1]={RenameLayer,{VK_F3},1};
        check(state.event(VK_F2,true,true,c,false,a,1090) && a==ConvertSmartObject);
        check(!renameInputIntent(VK_F2,true,false,true,a,state));
        check(state.event(VK_F2,false,true,c,false,a,1100) && a==None);
        check(state.event(VK_F3,true,true,c,false,a,1110) && a==RenameLayer);
        check(renameInputIntent(VK_F3,true,false,true,a,state));
        check(state.event(VK_F3,true,true,c,false,a,1120) && a==None);
        check(!renameInputIntent(VK_F3,true,true,true,a,state));
        check(state.event(VK_F3,false,true,c,false,a,1130) && a==None);
        c.textInput=true;
        check(!state.event(VK_F3,true,true,c,false,a,1140) && a==None);
        check(!renameInputIntent(VK_F3,true,false,false,a,state));
        state.event(VK_F3,false,true,c,false,a,1150);
        c.textInput=false;
        c.bindings[1]={RenameLayer,{VK_CONTROL,VK_F3},2};
        state.event(VK_CONTROL,true,true,c,false,a,1160);
        check(state.event(VK_F3,true,true,c,false,a,1170) && a==RenameLayer);
        check(renameInputIntent(VK_F3,true,false,true,a,state));
        check(!renameInputIntent(VK_F2,true,false,false,None,state));
        state.event(VK_F3,false,true,c,false,a,1180);
        state.event(VK_CONTROL,false,true,c,false,a,1190);
        check(renameInputIntent(VK_F2,true,false,false,None,state));
        check(!renameInputIntent(VK_F2,false,false,false,None,state));
        CapsClaimShared claimTest{};
        check(tabDecision(true,false,false)==TabConsumed && !tabCanRecover(TabConsumed));
        check(tabDecision(false,true,true)==TabNativeChord && !tabCanRecover(TabNativeChord));
        check(tabDecision(false,false,true)==TabNativeInput && !tabCanRecover(TabNativeInput));
        check(tabDecision(false,false,false)==TabRecheck && tabCanRecover(TabRecheck) && tabCanRecover(TabUnseen));
        Config outside;outside.enabled=true;outside.imeHook=false;
        outside.bindings[0]={Toggle,{VK_TAB},1};outside.primary.compile(outside.bindings);
        check(tabGuardBound(outside) && !layerMapping(outside));
        ReturningTab activationTab{HWND(1),HWND(1),nullptr,1000,{},false};
        check(activationTab.current(HWND(1),1220) && !activationTab.current(HWND(1),1221) &&
              !activationTab.current(HWND(2),1001) && !activationTab.current(nullptr,1001));
        Config ready=outside;ready.searchRoot=HWND(1);ready.searchFocus=HWND(2);
        ready.searchEpoch=9;ready.searchAllowed=true;ready.textInput=false;ready.focusInput=false;
        check(!activationTab.matches(ready,9));
        activationTab.released=true;
        check(activationTab.matches(ready,9) && !activationTab.matches(ready,10));
        ready.focusInput=true;check(!activationTab.matches(ready,9));ready.focusInput=false;
        Config rootProof=ready;rootProof.searchFocus=HWND(1);
        check(activationTab.rootReady(rootProof,9,HWND(1),1054));
        check(!activationTab.rootReady(rootProof,8,HWND(1),1054));
        check(!activationTab.rootReady(rootProof,9,HWND(1),1001));
        check(!activationTab.rootReady(ready,9,HWND(1),1054));
        rootProof.focusInput=true;
        check(!activationTab.rootReady(rootProof,9,HWND(1),1054));
        PsInputSnapshot sample{1001,1,2,17,PsInputFocusPolicy|PsInputProtectedSurface|PsInputTypeToolKnown,true};
        check(activationTab.nativeReady(sample,HWND(2),1050));
        sample.focusHwnd=1;check(!activationTab.nativeReady(sample,HWND(1),1050));sample.focusHwnd=2;
        check(!activationTab.nativeReady(sample,HWND(3),1050));
        for(auto flag:{PsInputCanvasText,PsInputComposition,PsInputEntryPending,PsInputTypeToolActive}){
            sample.flags|=flag;check(!activationTab.nativeReady(sample,HWND(2),1050));sample.flags&=~flag;
        }
        sample.updatedTickMs=999;check(!activationTab.nativeReady(sample,HWND(2),1050));
        activationTab.focus=HWND(3);check(!activationTab.matches(ready,9));
        for(int alt:{VK_LMENU,VK_RMENU}){
            KeyMachine chord;Action a=None;
            check(!chord.event(alt,true,false,outside,false,a) && chord.held[VK_MENU]);
            check(!chord.event(VK_TAB,true,true,outside,false,a) && a==None);
            check(!chord.event(VK_TAB,false,true,outside,false,a));
            check(!chord.event(alt,false,false,outside,false,a) && !chord.held[VK_MENU]);
        }
        for(int vk=1;vk<256;++vk)if(typingKey(vk)){
            KeyMachine passthrough;Action passAction=None;
            for(bool down:{true,true,false})
                check(!passthrough.event(vk,down,false,outside,false,passAction) && passAction==None);
            check(!passthrough.physical[vk] && !passthrough.consumed[vk]);
        }
        recordKeyClaim(&claimTest,VK_TAB,12345,5000,1);
        check(lookupKeyClaim(&claimTest,VK_TAB,12385,5040)==0);
        check(lookupKeyClaim(&claimTest,VK_TAB,12345,5040)==1);
        check(lookupKeyClaim(&claimTest,VK_TAB,12360,5040)==1); // 15ms MSG.time forward skew
        check(lookupKeyClaim(&claimTest,VK_TAB,12344,5040)==1); // -1ms jitter
        check(lookupKeyClaim(&claimTest,VK_TAB,12305,5040)==0); // 40ms earlier press
        TabHostShared tabHostTest{};
        publishTabHostState(&tabHostTest,TabHostEnabled|TabHostMapped|TabHostGuardActive,0x100,0x200,7000);
        const auto thState=readTabHostState(&tabHostTest);
        check(thState.valid && (thState.flags&TabHostGuardActive) && thState.activeRoot==0x100 && thState.fallbackFocus==0x200);
        publishTabDelegation(&tabHostTest,42,0x100,0x300,0x400,7010,12345);
        const auto thDel=readTabDelegation(&tabHostTest);
        check(thDel.valid && thDel.id==42 && thDel.root==0x100 && thDel.edit==0x300 && thDel.panel==0x400 && thDel.msgTime==12345);
        PsInputShared psTest{};
        publishPsInputState(&psTest,7020,0x100,0x500,9,PsInputFocusPolicy|PsInputProtectedSurface);
        const auto psSnap=readPsInputState(&psTest);
        check(psSnap.valid && psSnap.rootHwnd==0x100 && psSnap.focusHwnd==0x500 && psSnap.inputEpoch==9 &&
              (psSnap.flags&PsInputProtectedSurface) && !(psSnap.flags&PsInputCanvasText));
        EvidenceBuffer evBuf{};
        Config evCfg{};evCfg.enabled=true;evCfg.sequence=77;
        evBuf.write(evCfg);
        Config evOut{};
        check(evBuf.read(evOut) && evOut.enabled && evOut.sequence==77);
        check(ChordRelease::stampNear(1000,1000) && ChordRelease::stampNear(1065,1000) && !ChordRelease::stampNear(999,1000));
        recordKeyClaim(&claimTest,VK_F2,12400,5020,1);
        recordKeyClaim(&claimTest,VK_ESCAPE,12450,5040,2);
        check(lookupKeyClaim(&claimTest,VK_TAB,12345,5050)==1);
        check(lookupKeyClaim(&claimTest,VK_F2,12400,5060)==1);
        check(lookupKeyClaim(&claimTest,VK_F2,12405,5060)==0);
        recordKeyClaim(&claimTest,VK_CAPITAL,12406,5061,2);
        check(lookupKeyClaim(&claimTest,VK_CAPITAL,12431,5086)==0);
        check(lookupKeyClaim(&claimTest,VK_CAPITAL,12406,5086)==2);
        check(lookupKeyClaim(&claimTest,VK_ESCAPE,12450,5070)==2);
        check(lookupKeyClaim(&claimTest,VK_F5,12450,5070)==0);
    }
    {
        Config c;c.searchAllowed=true;c.bindings[0]={Toggle,{VK_CAPITAL},1};c.bindings[1]={EditStyle,{VK_CAPITAL,'F'},2};Action action;
        KeyMachine bare;check(bare.event('F',true,true,c,false,action) && action==FrameLayers);
        check(bare.event('F',true,true,c,false,action) && action==None);
        check(bare.event('F',false,false,c,false,action) && action==FrameRestore);
        KeyMachine tap;check(tap.event('F',true,true,c,false,action,1000) && action==FrameLayers);
        check(tap.event('F',false,true,c,false,action,1100) && action==FrameCommit && tap.framePhase==1);
        check(!tap.event('F',false,true,c,false,action,1101) && action==None);
        KeyMachine hold;check(hold.event('F',true,true,c,false,action,1200) && action==FrameLayers);
        check(hold.event('F',true,true,c,false,action,1500) && action==None);
        check(hold.event('F',false,true,c,false,action,1600) && action==FrameRestore && hold.framePhase==2);
        check(hold.event('F',true,true,c,false,action,1700) && action==FrameLayers);
        check(hold.event(VK_ESCAPE,true,true,c,false,action,1800) && action==FrameRestore);
        check(hold.event('F',false,true,c,false,action,1900) && action==None);
        KeyMachine guardedBare;c.searchAllowed=false;check(!guardedBare.event('F',true,true,c,false,action));c.searchAllowed=true;
        KeyMachine solo;solo.seed(VK_LSHIFT);
        check(solo.event('F',true,true,c,false,action,1000) && action==FrameLayers && solo.frameSolo);
        check(solo.event('F',false,true,c,false,action,1030) && action==FrameCommit);
        KeyMachine f;f.seed(VK_CONTROL);
        check(f.event('F',true,true,c,false,action) && action==SearchLayers);
        check(f.searchConsumed);
        check(f.event('F',true,true,c,false,action) && action==None);
        check(f.event('F',false,false,c,false,action) && action==None);
        check(!f.searchConsumed);
        KeyMachine screen;screen.seed(VK_LCONTROL);screen.seed(VK_RSHIFT);
        check(screen.event('F',true,true,c,false,action) && action==CycleScreenMode);
        check(screen.event('F',true,true,c,false,action) && action==None);
        check(screen.event('F',false,true,c,false,action) && action==None);
        for(int modifier:{VK_MENU,VK_LWIN,VK_RWIN}) {
            KeyMachine modified;modified.seed(VK_CONTROL);modified.event(modifier,true,true,c,false,action);
            check(!modified.event('F',true,true,c,false,action) && action==None);
            modified.event(modifier,false,true,c,false,action);
            check(!modified.event('F',false,true,c,false,action));
        }
        for(int guarded=0;guarded<3;++guarded) {
            KeyMachine input;input.seed(VK_CONTROL);c.textInput=guarded==0;c.colorEditor=guarded==1;
            check(!routeKey(input,'F',true,guarded!=2,true,c,true,action,1000) && action==None);
            check(!input.event('F',false,false,c,true,action));
        }
        c.textInput=c.colorEditor=false;KeyMachine chord;
        check(chord.event(VK_CAPITAL,true,true,c,false,action) && action==HoldBegin);
        check(chord.event('F',true,true,c,false,action) && action==EditStyle);
        check(chord.event('F',false,true,c,false,action));
        check(chord.event(VK_CAPITAL,false,true,c,false,action) && action==HoldCancel);
        c.searchAllowed=false;KeyMachine unverified;unverified.seed(VK_CONTROL);
        check(!unverified.event('F',true,true,c,false,action) && action==None);
        check(!unverified.event('F',false,true,c,false,action));
        c.searchAllowed=true;c.searchRoot=reinterpret_cast<HWND>(10);c.searchFocus=reinterpret_cast<HWND>(11);c.searchEpoch=100;
        check(searchContextMatches(c,c.searchRoot,c.searchFocus,100));
        check(!searchContextMatches(c,c.searchRoot,c.searchFocus,101));
        check(!searchContextMatches(c,c.searchRoot,c.searchFocus,99));
        check(!searchContextMatches(c,reinterpret_cast<HWND>(12),c.searchFocus,100));
        check(!searchContextMatches(c,c.searchRoot,reinterpret_cast<HWND>(12),100));
    }
    {
        HWND root=reinterpret_cast<HWND>(10);
        passedFrameCursor=0;
        recordPassedFrame(123,root,true,false,false);
        recordPassedFrame(124,root,false,false,false);
        check(!claimPassedFrame(123,reinterpret_cast<HWND>(11)));
        check(claimPassedFrame(123,root) && !claimPassedFrame(123,root));
        check(!claimPassedFrame(124,root) && passedFrameKeys[1].state.load()==0);
    }
    {
        Config cfg;cfg.searchAllowed=true;cfg.frameThread=true;cfg.bindings[0]={Toggle,{VK_CAPITAL},1};cfg.bindings[1]={EditStyle,{VK_CAPITAL,'F'},2};Action result;
        KeyMachine thread;check(!thread.event('F',true,true,cfg,false,result,1000) && result==None);check(!thread.event('F',false,true,cfg,false,result,1100));
        KeyMachine ctrl;ctrl.seed(VK_CONTROL);check(ctrl.event('F',true,true,cfg,false,result,1200) && result==SearchLayers);
        KeyMachine outsideCaps;outsideCaps.seed(VK_CAPITAL);
        check(!outsideCaps.event('F',true,true,cfg,false,result,1200) && result==None);
        KeyMachine caps;check(caps.event(VK_CAPITAL,true,true,cfg,false,result,1150));
        check(caps.event('F',true,true,cfg,false,result,1200) && result==EditStyle);
        KeyMachine owned;cfg.frameThread=false;check(owned.event('F',true,true,cfg,false,result,1300) && result==FrameLayers);cfg.frameThread=true;
        check(owned.event('F',true,true,cfg,false,result,1400) && result==None);check(owned.event('F',false,true,cfg,false,result,1600) && result==FrameRestore);
        KeyMachine native;native.frameNative=true;native.frameId=1700;native.frameStart=1700;native.framePhase=0;
        check(!native.event('F',true,true,cfg,false,result,1700));
        check(!native.event('F',true,true,cfg,false,result,1800));
        check(!native.event('F',false,true,cfg,false,result,1900));
        check(!native.event('F',true,true,cfg,false,result,2000));
        check(native.event(VK_ESCAPE,true,true,cfg,false,result,2100) && result==FrameRestore);
        check(native.event(VK_ESCAPE,false,true,cfg,false,result,2200));
        check(!native.event('F',false,true,cfg,false,result,2300));
    }
    // Complete remote click pairs only: opt-in, same valid workspace and 2s.
    RemoteClickIntent remote;
    check(!remote.event(true,false,10,10,100));
    check(!remote.event(false,false,10,10,101));
    check(!remote.event(true,true,10,0,200));
    check(remote.event(false,true,10,10,201));
    check(!remote.event(false,true,10,10,202)); // release cannot replay
    for(auto pair:std::array<std::pair<uintptr_t,uintptr_t>,4>{{{0,10},{10,0},{11,10},{10,11}}}) {
        remote.event(true,true,10,10,300);
        check(!remote.event(false,true,pair.first,pair.second,301));
    }
    remote.event(true,true,10,10,400);
    check(!remote.event(false,true,10,10,2401));
    remote.event(true,true,10,10,3000);
    check(!remote.event(false,false,10,10,3001));
    remote.event(true,true,0,10,4000); // taskbar/foreign/modal not a workspace
    check(!remote.event(false,true,10,10,4001));
    ActivationGate gate;
    gate.observe(false,100);gate.observe(true,200);check(!gate.allowed);
    gate.click(true,201);check(gate.allowed);
    gate.observe(true,1000);check(gate.allowed);
    gate.observe(false,1100);check(!gate.allowed);
    gate.observe(true,1200);check(!gate.allowed);
    gate.observe(false,1300);gate.click(true,1400);gate.observe(true,1401);check(gate.allowed);
    gate.observe(false,1500);gate.click(true,1600);gate.observe(true,2200);check(gate.allowed);
    gate.observe(false,2300);gate.click(true,2400);gate.observe(true,4500);check(!gate.allowed);
    gate.switchIntent(4600);gate.observe(false,4601);gate.observe(true,4700);check(gate.allowed);
    gate.observe(false,4800);gate.beginSwitch(4900);
    gate.observe(false,5000);check(gate.switching && !gate.allowed);
    gate.observe(true,10000);check(!gate.allowed);
    gate.finishSwitch(true,10100);check(gate.allowed && !gate.switching && !gate.clicked);
    gate.observe(false,10200);gate.observe(true,10300);check(!gate.allowed);
    gate.observe(false,10400);gate.beginSwitch(10500);gate.finishSwitch(false,10600);
    gate.observe(true,10601);check(gate.allowed);
    // Taskbar clicking an already-foreground, unqualified PS must qualify it.
    gate.observe(false,11000);gate.observe(true,11001);check(!gate.allowed);
    gate.beginTaskbar(11002);gate.observe(true,11003);check(gate.taskbarSwitching);
    gate.finishTaskbar(true,11004);check(gate.allowed && !gate.taskbarSwitching);
    // Temporary taskbar foreground does not end the click gesture.
    gate.observe(false,11100);gate.beginTaskbar(11101);gate.observe(false,11102);
    check(gate.taskbarSwitching);gate.finishTaskbar(true,11103);check(gate.allowed);
    // Delayed final PS activation remains bounded; ordinary hover cannot reuse it.
    gate.observe(false,11200);gate.beginTaskbar(11201);gate.finishTaskbar(false,11202);
    gate.observe(true,11203);check(gate.allowed);
    gate.observe(false,11204);gate.observe(true,11205);check(!gate.allowed);
    gate.beginTaskbar(11300);gate.finishTaskbar(false,11301);
    gate.observe(true,14000);check(!gate.allowed);
    gate.observe(false,14100);gate.beginTaskbar(14101);
    gate.observeForeground(false,false,false,14102);check(gate.clicked && gate.taskbarSwitching);
    gate.finishTaskbar(true,14103);check(gate.allowed);
    gate.observe(false,14200);gate.beginTaskbar(14201);gate.finishTaskbar(false,14202);
    gate.observeForeground(false,false,false,14203);check(!gate.clicked);
    gate.observe(true,14204);check(!gate.allowed); // Other app won; hover must not inherit.
    // Taskbar release -> NULL activation gap -> PS must retain the click.
    gate.observe(false,14300);gate.beginTaskbar(14301);gate.finishTaskbar(false,14302);
    gate.observeForeground(false,false,true,14303);
    gate.observeForeground(false,false,false,14304,true);check(gate.clicked==14302);
    gate.observeForeground(true,false,false,14305);check(gate.allowed);
    // A later transient NULL must not revoke an already-qualified PS either.
    gate.observeForeground(false,false,false,14306,true);check(gate.active && gate.allowed);
    gate.observeForeground(true,false,false,14307);check(gate.allowed);
    gate.observeForeground(false,false,false,14308);check(!gate.allowed);
    gate.observeForeground(true,false,false,14309);check(!gate.allowed);
    // NULL gaps cannot extend the original two-second activation intent.
    gate.observe(false,14400);gate.beginTaskbar(14401);gate.finishTaskbar(false,14402);
    gate.observeForeground(false,false,false,17000,true);
    gate.observeForeground(true,false,false,17001);check(!gate.allowed);
    // A PS click can pass through an intermediate foreground before its up.
    gate.observe(false,15000);gate.beginDirect(15001);
    gate.observeForeground(false,false,false,15002);
    check(gate.directSwitching && gate.clicked);
    gate.finishDirect(true,15003);check(gate.allowed && !gate.directSwitching);
    gate.observe(false,15004);gate.observe(true,15005);check(!gate.allowed);
    // Also restore an already-foreground PS whose earlier qualification was lost.
    gate.beginDirect(15100);gate.finishDirect(true,15101);check(gate.allowed);
    gate.observe(false,15200);gate.beginDirect(15201);gate.finishDirect(false,15202);
    gate.observeForeground(false,false,false,15203);check(!gate.clicked);
    gate.observe(true,15204);check(!gate.allowed);
    gate.clickTarget(true,false,15300);gate.finishDirect(true,15301);check(gate.allowed);
    for (int i=0;i<10000;++i) {
        gate.clickTarget(false,true,15302+i); // Own menu click then return to PS.
        gate.observe(true,15303+i);check(gate.allowed);
    }
    gate.clickTarget(false,false,26000);check(!gate.allowed);
    gate.observe(false,26001);gate.clickTarget(false,true,26002);
    gate.observe(true,26003);check(!gate.allowed); // Own menu never grants new scope.
    for (int i=0;i<10000;++i) {
        ULONGLONG last=1000+i*20;
        check(!renewalAllowed(last+20,last,false,false,false));
        check(!renewalAllowed(last+600,last,true,false,false));
        check(!renewalAllowed(last+600,last,false,true,false));
        check(!renewalAllowed(last+600,last,false,false,true));
        check(renewalAllowed(last+250,last,false,false,false));
    }
    for (const auto pair:std::array<std::pair<int,Action>,5>{{{67,CopyStyle},{86,PasteStyle},{70,EditStyle},{87,SelectAbove},{83,SelectBelow}}}) {
        Config ref;ref.searchAllowed=true;ref.bindings[0]={Toggle,{20},1};ref.bindings[1]={pair.second,{20,pair.first},2};
        for(bool pinned:{false,true}) {
            KeyMachine machine;Action result;
            if(!pinned)check(machine.event(20,true,true,ref,false,result,1000) && result==HoldBegin);
            const Action expected=pair.second;
            check(machine.event(pair.first,true,true,ref,pinned,result,1100) && result==expected);
            check(machine.event(pair.first,true,true,ref,pinned,result,1110) && result==None);
            check(machine.event(pair.first,false,true,ref,pinned,result,1120) && result==None);
            if(!pinned)check(machine.event(20,false,true,ref,pinned,result,1200) && result==HoldCancel);
        }
        for(int guarded:{0,1,2}) {
            KeyMachine machine;Action result;ref.textInput=guarded==1;ref.colorEditor=guarded==2;
            check(!machine.event(pair.first,true,guarded!=0,ref,true,result,1000) && result==None);
        }
    }
    for(const auto [key,operation]:std::array<std::pair<int,Action>,5>{
        {{'C',CopyStyle},{'V',PasteStyle},{'F',EditStyle},{'W',SelectAbove},{'S',SelectBelow}}}){
        Config ref;ref.colorEditor=true;ref.textInput=true;ref.evidenceFresh=false;
        ref.bindings[0]={Toggle,{VK_CAPITAL},1};
        ref.bindings[1]={operation,{VK_CAPITAL,key},2};
        for(bool confirmed:{false,true})for(bool heldCaps:{false,true}){
            KeyMachine machine;Action result;
            if(heldCaps)check(machine.event(VK_CAPITAL,true,true,ref,false,result,1000) && result==HoldBegin);
            ref.capsMenuKeys=confirmed;
            check(machine.event(key,true,true,ref,true,result,1010)==confirmed && result==(confirmed?operation:None));
            check(machine.event(key,true,true,ref,true,result,1020)==confirmed && result==None);
            check(machine.event(key,false,false,ref,true,result,1030)==confirmed && result==None);
        }
        for(int modifier:{VK_LCONTROL,VK_LMENU}){
            KeyMachine machine;Action result;machine.seed(modifier);ref.capsMenuKeys=true;
            check(!machine.event(key,true,true,ref,true,result) && result==None);
        }
        KeyMachine extending;Action result;extending.seed(VK_LSHIFT);ref.capsMenuKeys=true;
        const auto shifted=key=='W'?ExtendAbove:key=='S'?ExtendBelow:None;
        check(extending.event(key,true,true,ref,true,result)==(shifted!=None) && result==shifted);
    }
    for(int shift:{VK_LSHIFT,VK_RSHIFT}) for(int key:{87,83}) for(bool shiftFirst:{false,true}) {
        Config cfg;cfg.bindings[0]={Toggle,{20},1};
        cfg.bindings[1]={key==87?SelectAbove:SelectBelow,{20,key},2};
        cfg.bindings[2]={key==87?ExtendAbove:ExtendBelow,{16,20,key},3};
        KeyMachine machine;Action result;
        machine.event(shiftFirst?shift:20,true,true,cfg,false,result,1000);
        machine.event(shiftFirst?20:shift,true,true,cfg,false,result,1010);
        check(machine.event(key,true,true,cfg,false,result,1020) && result==(key==87?ExtendAbove:ExtendBelow));
        check(machine.event(key,true,true,cfg,false,result,1030) && result==None);
        check(machine.event(key,false,true,cfg,false,result,1040) && result==None);
        machine.event(shift,false,true,cfg,false,result,1050);
        check(machine.event(20,false,true,cfg,false,result,1060) && result!=HoldRelease && result!=HoldPin);
        cfg.editorInput=true;KeyMachine guarded;
        guarded.event(shift,true,true,cfg,true,result);guarded.event(20,true,true,cfg,true,result);
        check(!guarded.event(key,true,true,cfg,true,result) && result==None);
    }
    for(int shift:{VK_LSHIFT,VK_RSHIFT}) for(bool releaseShiftFirst:{false,true}) {
        Config cfg;cfg.enabled=true;cfg.bindings[0]={Toggle,{VK_SHIFT,90},2};KeyMachine machine;Action action;
        check(!machine.event(shift,true,true,cfg,false,action,1000));
        check(machine.event(90,true,true,cfg,false,action,1010) && action==HoldBegin);
        check(machine.event(90,true,true,cfg,false,action,1020) && action==None);
        if(releaseShiftFirst)check(!machine.event(shift,false,true,cfg,true,action,1030));
        check(machine.event(90,false,true,cfg,true,action,1100) && action==HoldPin);
        if(!releaseShiftFirst)check(!machine.event(shift,false,true,cfg,true,action,1110));
        KeyMachine outside;check(!outside.event(shift,true,false,cfg,false,action));
        check(!outside.event(90,true,false,cfg,false,action) && action==None);
    }
    // Chord triggers must be reachable by their hook, never act as a bare
    // toggle, and own the release even if the modifier is released first.
    for(int key:{VK_XBUTTON1,VK_XBUTTON2,VK_F8,VK_TAB,int('Z')}){
        for(int mod:{VK_CONTROL,VK_SHIFT}){
            Config c;c.enabled=true;c.bindings[0]={Toggle,{mod,key},2};
            c.primary.compile(c.bindings);
            check(!c.primary.toggle && c.primary.triggers(key) && !c.primary.triggers(mod));
            Action a;KeyMachine idle;
            check(!idle.event(key,true,true,c,false,a,100));
            for(int guard=0;guard<=6;++guard){
                Config edit=c;edit.textInput=guard==0;edit.editorInput=guard==1;
                edit.capsTextInput=guard==2;edit.focusInput=guard==3;edit.typesetOpen=guard==4;
                if(guard==5)edit.guardOwner=HWND(1);
                edit.menuTools=guard==6;
                KeyMachine k;k.seed(mod);
                check(!k.event(key,true,true,edit,guard==6,a,110) && a==None);
                check(!k.event(key,true,true,c,false,a,120) && a==None);
                check(!k.event(key,false,true,c,false,a,140) && a==None);
            }
            KeyMachine held;held.seed(mod);
            check(held.event(key,true,true,c,false,a,200) && a==HoldBegin);
            check(held.event(key,true,true,c,false,a,220) && a==None);
            check(!held.event(mod,false,true,c,true,a,240));
            check(held.event(key,false,true,c,true,a,250) && a==HoldPin);
            KeyMachine away;away.seed(mod);
            check(away.event(key,true,true,c,false,a,300) && a==HoldBegin);
            check(away.event(key,false,false,c,false,a,350) && a==HoldCancel);
            KeyMachine missed;missed.seed(mod);
            check(missed.event(key,true,true,c,false,a,400) && a==HoldBegin);
            check(missed.releaseChord(key,450).hadPending && missed.pending==-1 && !missed.consumed[key]);
        }
    }
    std::cout<<"Menu chords passed: input guards, side buttons, repeats, focus loss, modifier and missing release\n";
    Config cfg; cfg.bindings[0]={Toggle,{20},1}; cfg.bindings[1]={Select,{20,65},2};
    KeyMachine state; Action action;
    WinRightMachine remap;DWORD mouse=0;
    for (int i=0;i<10000;++i) {
        check(remap.event(true,true,mouse) && mouse==MOUSEEVENTF_RIGHTDOWN);
        check(remap.event(true,false,mouse) && mouse==0);
        check(remap.event(false,false,mouse) && mouse==MOUSEEVENTF_RIGHTUP);
    }
    check(!remap.event(true,false,mouse) && mouse==0);
    check(!remap.event(true,true,mouse) && mouse==0);
    check(!remap.event(false,true,mouse) && mouse==0);
    remap.physical=true; // Startup while already held: do not capture mid-press.
    check(!remap.event(true,true,mouse) && mouse==0);
    check(!remap.event(false,true,mouse) && mouse==0);
    KeyMachine dialog;
    check(dialog.event(20,true,true,cfg,false,action,1000,true) && action==None);
    check(dialog.event(20,true,true,cfg,false,action,1010,true) && action==None);
    check(!dialog.event(9,true,true,cfg,false,action,1020,true) && action==None);
    check(dialog.event(20,false,false,cfg,false,action,1030,true) && action==None);
    KeyMachine processCaps;
    check(routeKey(processCaps,20,false,true,true,cfg,false,action,900) && action==None);
    check(routeKey(processCaps,20,false,false,true,cfg,false,action,901) && action==None);
    check(!routeKey(processCaps,20,false,false,false,cfg,false,action,902) && action==None);
    Config noCaps;noCaps.bindings[0]={Toggle,{9},1};
    check(!routeKey(processCaps,20,false,true,true,noCaps,false,action,903));
    for (int i=0;i<10000;++i) {
        check(routeKey(processCaps,20,true,false,true,cfg,false,action,1000) && action==None);
        check(routeKey(processCaps,20,true,false,true,cfg,false,action,1010) && action==None);
        check(!routeKey(processCaps,65,true,false,true,cfg,false,action,1020) && action==None);
        check(!routeKey(processCaps,65,false,false,true,cfg,false,action,1025) && action==None);
        check(routeKey(processCaps,20,false,false,false,cfg,false,action,1030) && action==None);
    }
    check(routeKey(processCaps,20,true,true,true,cfg,false,action,1000) && action==HoldBegin);
    check(routeKey(processCaps,20,false,false,true,cfg,true,action,1050) && action==HoldCancel);
    check(!routeKey(processCaps,20,true,false,false,cfg,false,action,1100));
    check(!routeKey(processCaps,20,true,true,true,cfg,false,action,1120));
    check(!routeKey(processCaps,20,false,true,true,cfg,false,action,1130));
    check(routeKey(processCaps,20,true,true,true,cfg,false,action,1200) && action==HoldBegin);
    check(routeKey(processCaps,20,false,true,true,cfg,true,action,1250) && action==HoldPin);
    check(routeKey(processCaps,20,false,true,true,cfg,true,action,1260) && action==None);
    check(!routeKey(processCaps,20,true,false,false,cfg,false,action,1300));
    check(!routeKey(processCaps,20,false,true,true,cfg,false,action,1310) && action==None);
    KeyMachine cancelled;
    check(cancelled.event(20,true,true,cfg,false,action,1000) && action==HoldBegin);
    cancelled.cancelGesture();
    check(cancelled.event(20,false,true,cfg,false,action,1050) && action==None);
    check(cancelled.event(20,true,true,cfg,false,action,1200) && action==HoldBegin);
    check(cancelled.event(20,false,true,cfg,true,action,1250) && action==HoldPin);
    KeyMachine taps;
    check(taps.event(20,true,true,cfg,false,action,1000) && action==HoldBegin);
    check(taps.event(20,false,true,cfg,false,action,1050) && action==HoldPin);
    check(taps.event(20,true,true,cfg,false,action,1200) && action==HoldBegin);
    check(taps.event(20,true,true,cfg,true,action,1220) && action==None);
    check(taps.event(20,false,true,cfg,true,action,1250) && action==HoldPin);
    check(taps.event(20,true,true,cfg,false,action,1600) && action==HoldBegin);
    check(taps.event(20,false,true,cfg,true,action,2000) && action==HoldRelease);
    check(taps.event(20,true,true,cfg,true,action,2010) && action==Hide);
    check(taps.event(20,false,true,cfg,false,action,2050) && action==None);
    check(taps.event(20,true,true,cfg,false,action,2100) && action==HoldBegin);
    check(taps.event(20,false,false,cfg,false,action,2150) && action==HoldCancel);
    check(taps.event(20,true,true,cfg,false,action,2200) && action==HoldBegin);
    for (int i=0;i<10000;++i) {
        check(state.event(20,true,true,cfg,false,action) && action==HoldBegin);
        check(state.event(20,true,true,cfg,false,action) && action==None);
        check(state.event(20,false,true,cfg,false,action) && action==HoldRelease);
    }
    state.event(20,true,true,cfg,false,action);
    check(state.event(65,true,true,cfg,false,action) && action==Select);
    check(state.event(65,true,true,cfg,false,action) && action==None);
    check(state.event(65,false,true,cfg,false,action));
    check(state.event(20,false,true,cfg,false,action) && action==HoldCancel);
    state.event(20,true,true,cfg,false,action);
    check(state.event(20,false,false,cfg,false,action) && action==HoldCancel);
    cfg.editorInput=true;
    state.event(20,true,true,cfg,false,action);
    check(!state.event(65,true,true,cfg,false,action) && action==None);
    state.event(65,false,true,cfg,false,action);
    check(state.event(20,false,true,cfg,false,action) && action==HoldCancel);
    cfg.editorInput=false;
    check(!state.event(20,true,false,cfg,false,action));
    check(!state.event(20,false,false,cfg,false,action));
    state.event(162,true,true,cfg,false,action);
    check(state.event(20,true,true,cfg,false,action) && action==None);
    check(state.event(20,false,true,cfg,false,action) && action==None);
    state.event(163,true,true,cfg,false,action); state.event(162,false,true,cfg,false,action);
    check(state.modified()); state.event(163,false,true,cfg,false,action); check(!state.modified());
    for (int modifier:{160,161,162,163,164,165,91,92}) {
        KeyMachine modifiedState;
        modifiedState.event(modifier,true,true,cfg,false,action);
        check(modifiedState.event(20,true,true,cfg,false,action) && action==None);
        modifiedState.event(modifier,false,true,cfg,false,action);
        check(modifiedState.event(20,true,true,cfg,false,action) && action==None);
        check(modifiedState.event(20,false,false,cfg,false,action) && action==None);
    }
    // Presses begun outside PS stay passed through until release, even when
    // auto-repeat arrives after focus returns; no unmatched release is eaten.
    check(!state.event(20,true,false,cfg,false,action));
    check(!state.event(20,true,true,cfg,false,action) && action==None);
    check(!state.event(20,false,true,cfg,false,action));
    // Conversely a captured press remains captured through disable/rebind.
    check(state.event(20,true,true,cfg,false,action) && action==HoldBegin);
    Config empty;
    check(state.event(20,true,false,empty,false,action) && action==None);
    check(state.event(20,false,false,empty,false,action) && action==HoldCancel);
    check(!state.event(20,true,true,empty,false,action));
    check(!state.event(20,false,true,empty,false,action));
    Config paintConfig=cfg;paintConfig.colorEditor=true;
    KeyMachine paintKeys;
    check(paintKeys.event(20,true,true,paintConfig,false,action,3000) && action==HoldBegin);
    for(int local:{9,65,67,87,83,49,70}) {
        check(!paintKeys.event(local,true,true,paintConfig,true,action,3100) && action==None);
        check(!paintKeys.event(local,false,true,paintConfig,true,action,3200) && action==None);
    }
    check(paintKeys.event(20,false,true,paintConfig,true,action,3400) && action==HoldRelease);
    check(paintKeys.event(20,true,true,paintConfig,true,action,3500) && action==Toggle);
    check(paintKeys.event(20,false,true,paintConfig,true,action,3510) && action==None);
    cfg.bindings[0]={Toggle,{9},1}; cfg.bindings[1]={Top,{9,87},2};
    for (int i=0;i<10000;++i) {
        check(state.event(9,true,true,cfg,false,action) && action==HoldBegin);
        check(state.event(9,false,true,cfg,false,action) && action==HoldRelease);
    }
    state.event(9,true,true,cfg,false,action);
    check(state.event(87,true,true,cfg,false,action) && action==Top);
    state.event(87,false,true,cfg,false,action);
    check(state.event(9,false,true,cfg,false,action) && action==HoldCancel);
    std::cout<<"Native hotkey self-test passed: 10000 CapsLock and Tab pairs, repeat, scope, modifiers, combinations\n";
    return 0;
}
static int foregroundScopeSelfTest() {
    HWND window=CreateWindowExW(0,L"STATIC",L"Foreground scope test",WS_OVERLAPPEDWINDOW,0,0,240,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    HWND other=CreateWindowExW(0,L"STATIC",L"Foreground scope other",WS_OVERLAPPEDWINDOW,260,0,120,80,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    check(window && other);
    controlThread=hookThread=GetCurrentThreadId();config.enabled=true;config.overlay=nullptr;
    hooksEnabled.store(true,std::memory_order_release);overlayWindow.store(nullptr,std::memory_order_release);
    for(auto& p:photoshopProcesses)if(p.handle)CloseHandle(p.handle);
    for(auto& p:nonPhotoshopProcesses)if(p.handle)CloseHandle(p.handle);
    photoshopProcesses={};nonPhotoshopProcesses={};syncVerifiedPsPids();
    try {
        // First non-PS foreground costs one query; a repeated foreground uses
        // the held negative handle with no OpenProcess/QueryFullProcessImageName.
        processQueries.store(0);
        check(!photoshopProcessWindow(window));
        const ULONG afterFirst=processQueries.load();
        for(int i=0;i<10000;++i)check(!photoshopProcessWindow(window));
        check(processQueries.load()==afterFirst);
        // Seen as the verified positive cache, the hook path must never query.
        HANDLE self=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,GetCurrentProcessId());
        check(self!=nullptr);
        photoshopProcesses[0]={GetCurrentProcessId(),self};
        syncVerifiedPsPids();
        check(photoshopProcessWindowFast(window));
        publishForegroundScope(window,true);
        processQueries.store(0);
        for(int i=0;i<10000;++i)check(photoshopKeyScope(window));
        check(processQueries.load()==0);
        check(GetKeyboardLayout(0)!=0);
        // H-5: Switching to another window of the same verified PS process
        // returns true immediately without blocking and still wakes the control thread.
        processQueries.store(0);foregroundRefreshPosted.store(false);
        check(photoshopKeyScope(other));
        check(processQueries.load()==0);
        check(foregroundRefreshPosted.load());
        MSG pending{};check(PeekMessageW(&pending,nullptr,foregroundMessage,foregroundMessage,PM_REMOVE));
        check(pending.message==foregroundMessage && reinterpret_cast<HWND>(pending.lParam)==other);
        foregroundRefreshPosted.store(false);
        // An unrelated non-PS window is conservative false and wakes control thread.
        HWND desktop=GetDesktopWindow();
        if(desktop && desktop!=window && desktop!=other) {
            check(!photoshopKeyScope(desktop));
            check(processQueries.load()==0);
            check(foregroundRefreshPosted.load());
            check(PeekMessageW(&pending,nullptr,foregroundMessage,foregroundMessage,PM_REMOVE));
            foregroundRefreshPosted.store(false);
        }
        publishForegroundScope(window,false);
        check(!photoshopKeyScope(window));
        updateForegroundScope(window,true);
        check(photoshopKeyScope(window));
        // An exited held handle cannot keep a recycled PID verified.
        HANDLE ended=CreateEventW(nullptr,TRUE,TRUE,nullptr);check(ended!=nullptr);
        CloseHandle(photoshopProcesses[0].handle);photoshopProcesses[0]={GetCurrentProcessId(),ended};
        syncVerifiedPsPids();
        check(!photoshopProcessWindowFast(window));
        std::cout<<"Foreground scope self-test passed: one process query per non-PS foreground, 10000 hook decisions with zero queries, H-5 verified PS fast-path + conservative mismatch refresh, exited-handle rejection\n";
    } catch(...) {
        for(auto& p:photoshopProcesses)if(p.handle)CloseHandle(p.handle);
        for(auto& p:nonPhotoshopProcesses)if(p.handle)CloseHandle(p.handle);
        photoshopProcesses={};nonPhotoshopProcesses={};syncVerifiedPsPids();
        DestroyWindow(other);DestroyWindow(window);throw;
    }
    for(auto& p:photoshopProcesses)if(p.handle)CloseHandle(p.handle);
    for(auto& p:nonPhotoshopProcesses)if(p.handle)CloseHandle(p.handle);
    photoshopProcesses={};nonPhotoshopProcesses={};syncVerifiedPsPids();
    DestroyWindow(other);DestroyWindow(window);return 0;
}
static int searchInputSelfTest() {
    HWND window=CreateWindowExW(0,L"STATIC",L"Search input protection test",WS_OVERLAPPEDWINDOW,0,0,240,140,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    check(window!=nullptr);
    try {
        HWND focus=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE,0,0,40,40,window,nullptr,nullptr,nullptr);
        HWND edit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE,50,0,120,24,window,nullptr,nullptr,nullptr);
        check(focus && edit);ShowWindow(window,SW_SHOW);SetForegroundWindow(window);SetFocus(focus);check(GetForegroundWindow()==window);
        config.enabled=true;config.overlay=window;
        hooksEnabled.store(true,std::memory_order_release);overlayWindow.store(window,std::memory_order_release);
        publishForegroundScope(window,true);
        check(!photoshopInputFocus(window));
        config.overlay=nullptr;overlayWindow.store(nullptr,std::memory_order_release);
        check(photoshopInputFocus(window));
        Config cfg;cfg.searchAllowed=true;cfg.searchRoot=window;cfg.searchFocus=focus;cfg.searchEpoch=0;inputEpoch=0;
        check(resumeSearchContext(true,cfg,window));
        check(!resumeSearchContext(false,cfg,window));
        cfg.colorEditor=true;check(resumeSearchContext(true,cfg,window));cfg.colorEditor=false;
        cfg.textInput=true;check(!resumeSearchContext(true,cfg,window));cfg.textInput=false;
        cfg.overlay=window;check(!resumeSearchContext(true,cfg,window));cfg.overlay=nullptr;
        const auto route=[&](){
            Config local=cfg;local.searchAllowed=searchInputAllowed(cfg,window);
            KeyMachine machine;machine.seed(VK_CONTROL);Action action;const bool blocked=routeKey(machine,'F',true,true,true,local,false,action,GetTickCount64());
            check(machine.event('F',false,true,local,false,action)==blocked);return blocked;
        };
        check(route());
        HWND menu=CreateWindowExW(0,L"STATIC",L"Search return fixture",WS_OVERLAPPEDWINDOW,0,0,80,80,nullptr,nullptr,nullptr,nullptr);
        check(menu!=nullptr);cfg.overlay=menu;
        SetFocus(menu);check(GetFocus()==menu);check(route());
        ShowWindow(menu,SW_SHOW);check(!route());ShowWindow(menu,SW_HIDE);SetFocus(menu);check(route());
        cfg.textInput=true;check(!route());cfg.textInput=false;
        ++inputEpoch;check(!route());cfg.searchEpoch=inputEpoch;
        cfg.searchFocus=edit;check(!route());cfg.searchFocus=focus;
        SetFocus(edit);check(!route());
        // Sample a real Edit while it owns capture, without injecting input.
        SetCapture(edit);
        GUITHREADINFO live{};live.cbSize=sizeof(live);
        const bool sampled=GetGUIThreadInfo(GetCurrentThreadId(),&live);
        if(GetCapture()==edit)ReleaseCapture();
        check(sampled && live.hwndFocus==edit && live.hwndCapture==edit);
        wchar_t cls[32]{};
        check(GetClassNameW(edit,cls,32) && wcscmp(cls,L"Edit")==0);
        for(int key:{VK_TAB,VK_SPACE,VK_OEM_3,VK_F5}){
            Config keyboard;keyboard.enabled=keyboard.textInput=true;
            keyboard.bindings[0]={Toggle,{key},1};keyboard.primary.compile(keyboard.bindings);
            const Config evidence=keyboard;
            primaryInput(keyboard,evidence,window,live,cls,inputEpoch.load(),true);
            check(keyboard.editorNavigation() && !keyboard.capsTextInput);
            KeyMachine state;Action result;
            check(!routeKey(state,key,true,true,true,keyboard,false,result,100) && result==None);
            check(!routeKey(state,key,false,true,true,evidence,false,result,110) && result==None);
        }
        SetFocus(focus);check(route());
        DestroyWindow(menu);cfg.overlay=nullptr;
        KeyMachine burst;Action action;
        for(int i=0;i<1000;++i) {
            cfg.searchEpoch=inputEpoch;
            for(int key:{'A','V','T'}) {
                check(!routeKey(burst,key,true,true,true,cfg,false,action,GetTickCount64()));
                check(!languageActivityKey(key,burst));
                check(!routeKey(burst,key,false,true,true,cfg,false,action,GetTickCount64()));
            }
            Config fresh=cfg;fresh.searchAllowed=searchInputAllowed(cfg,window);
            burst.seed(VK_CONTROL);
            check(routeKey(burst,'F',true,true,true,fresh,false,action,GetTickCount64()) && action==SearchLayers);
            check(routeKey(burst,'F',false,true,true,fresh,false,action,GetTickCount64()));
            burst.event(VK_CONTROL,false,true,fresh,false,action);
        }
        check(CreateCaret(focus,nullptr,1,14)!=0 && ShowCaret(focus)!=0);check(!route());check(resumeSearchContext(true,cfg,window));
        check(!languageActivityKey('A',burst));
        HideCaret(focus);cfg.searchAllowed=false;check(!route());
        cfg.searchAllowed=true;check(!route());DestroyCaret();check(route());
        ++inputEpoch;check(!route());check(!resumeSearchContext(true,cfg,window));
        for(int i=0;i<1000;++i)for(int key:{'A','V','T'})
            check(!languageActivityKey(key,burst));
        check(!route());
        check(!languageActivityKey('F',burst));
        cfg.searchEpoch=inputEpoch;check(route());
        SetFocus(edit);cfg.searchFocus=edit;cfg.searchEpoch=inputEpoch;check(!route());check(!resumeSearchContext(true,cfg,window));
        SetFocus(focus);cfg.searchFocus=edit;check(!route());check(!resumeSearchContext(true,cfg,window));
        cfg.searchFocus=focus;cfg.searchEpoch=inputEpoch;check(route());
        // Removing the host round trip must not authorise a single-key action
        // from a publication that predates the current generation or focus.
        // An explicit Caps chord stays deterministic in the same state.
        {
            Config stale=cfg;stale.searchAllowed=true;stale.searchRoot=window;stale.searchFocus=focus;
            stale.searchEpoch=inputEpoch-1;stale.evidenceFresh=false;
            KeyMachine machine;machine.seed(VK_CONTROL);
            check(!machine.event('F',true,true,stale,false,action) && action==None);
            machine.event(VK_CONTROL,false,true,stale,false,action);
            Config bindings;bindings.enabled=true;bindings.bindings[0]={Toggle,{VK_CAPITAL},1};
            bindings.bindings[1]={SelectAbove,{VK_CAPITAL,'W'},2};
            Action chordAction=None;
            check(machine.event(VK_CAPITAL,true,true,bindings,false,chordAction) && chordAction==HoldBegin);
            check(machine.event('W',true,true,bindings,false,chordAction) && chordAction==SelectAbove);
            // A stale publication also cannot make a pinned menu treat a bare
            // letter as a Caps chord.
            Config pinned=bindings;pinned.evidenceFresh=false;
            KeyMachine staleBare;
            check(!staleBare.event('W',true,true,pinned,true,action) && action==None);
            pinned.evidenceFresh=true;
            KeyMachine freshBare;
            check(freshBare.event('W',true,true,pinned,true,action) && action==SelectAbove);
        }
        DestroyWindow(window);std::cout<<"Search input self-test passed: bounded first-key decisions, stale publications cannot authorise a single-key action or a pinned bare letter, explicit chords stay deterministic, 1000 rapid A/V/T/F sequences, visible/hidden caret, native Edit, stale focus and input generations\n";return 0;
    } catch(...) {DestroyCaret();DestroyWindow(window);throw;}
}
static bool replaceHook(HHOOK& current,HHOOK next) {
    if(!next)return false;
    if(current)UnhookWindowsHookEx(current);
    current=next;
    return true;
}
static bool renewHooks(HHOOK& keyHook,HHOOK& mouseHook) {
    // A mouse installation failure must not discard a working replacement
    // keyboard hook. Retain the old handle only for the failed component.
    const bool keyboardOk=replaceHook(keyHook,SetWindowsHookExW(WH_KEYBOARD_LL,keyboard,GetModuleHandleW(nullptr),0));
    const bool mouseOk=replaceHook(mouseHook,SetWindowsHookExW(WH_MOUSE_LL,pointer,GetModuleHandleW(nullptr),0));
    return keyboardOk && mouseOk;
}
static void applySelfTestLowCpu() {
    DWORD_PTR available=0,system=0;
    if(!GetProcessAffinityMask(GetCurrentProcess(),&available,&system))throw std::runtime_error("self-test affinity");
    DWORD_PTR mask=0;int picked=0;
    for(int bit=int(sizeof(DWORD_PTR)*8)-1;bit>=0 && picked<2;--bit)
        if(system&(DWORD_PTR(1)<<bit)){mask|=DWORD_PTR(1)<<bit;++picked;}
    if(picked!=2 || !SetProcessAffinityMask(GetCurrentProcess(),mask))throw std::runtime_error("self-test low CPU affinity");
    if(!SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS))throw std::runtime_error("self-test low CPU priority");
    DWORD_PTR readback=0;int count=0;
    if(!GetProcessAffinityMask(GetCurrentProcess(),&readback,&system))throw std::runtime_error("self-test affinity readback");
    for(auto bits=readback;bits;bits&=bits-1)count++;
    if(count!=2 || readback!=mask || GetPriorityClass(GetCurrentProcess())!=BELOW_NORMAL_PRIORITY_CLASS)
        throw std::runtime_error("self-test low CPU not applied");
}
static void emitReconciledEvent(const KeyMachine::ReconcileResult& res,const char* reason) {
    if(res.hadPending) emit(HoldCancel);
    if(res.hadCapsTip) emit(CapsTipHide);
    if(res.count<=0) return;
    HookEvent event{};event.action=HookReconciled;event.key=res.firstKey;event.modifiers=res.count;
    event.gapMs=res.maxAgeMs;std::snprintf(event.reason,sizeof(event.reason),"%s",reason);
    pushEvent(event);
}
static bool anyHookInputHeld() {
    bool mouseHeld=sampleClicks.held[0] || sampleClicks.held[1] || thumbnailClicks.ownsSecondClick();
    for(bool held:mouseConsumed) mouseHeld=mouseHeld || held;
    return keys.physical[config.prefix] || keys.physical[config.primary.toggle] || keys.physical[VK_CAPITAL] || keys.physical[VK_TAB] || keys.physical[VK_OEM_3] || keys.physical['F'] ||
        keys.modified() || winRight.physical || mouseHeld;
}
struct HookThreadStart {
    HANDLE readyEvent=nullptr;
    std::atomic<bool> ok{false};
    std::atomic<int> priority{0};
};
// H-7: Dedicated TIME_CRITICAL hook thread. Runs ONLY WH_KEYBOARD_LL, WH_MOUSE_LL,
// a lightweight 100 ms gap/deferred-renew timer, and messages that mutate hook-owned
// state (config swap, key reconciliation, explicit/deaf renewal, frame key transitions).
static void hookThreadMain(HookThreadStart* start) {
    hookThread=GetCurrentThreadId();
    MSG msg{};
    PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);
    start->priority.store(GetThreadPriority(GetCurrentThread()),std::memory_order_release);
    const auto bootTick=GetTickCount64();
    for(int vk:{160,161,162,163,164,165,91,92}) if(GetAsyncKeyState(vk)&0x8000) keys.seed(vk,bootTick);
    winRight.physical=(GetAsyncKeyState(VK_LWIN)&0x8000)!=0;
    syncKeyAtomics();
    HHOOK keyHook=SetWindowsHookExW(WH_KEYBOARD_LL,keyboard,GetModuleHandleW(nullptr),0);
    HHOOK mouseHook=SetWindowsHookExW(WH_MOUSE_LL,pointer,GetModuleHandleW(nullptr),0);
    if(!keyHook || !mouseHook) {
        if(keyHook) UnhookWindowsHookEx(keyHook);
        if(mouseHook) UnhookWindowsHookEx(mouseHook);
        start->ok.store(false,std::memory_order_release);
        SetEvent(start->readyEvent);
        return;
    }
    lastRenewTickMs.store(bootTick,std::memory_order_release);
    hookPumpTickMs.store(bootTick,std::memory_order_release);
    lastRenewOk.store(true,std::memory_order_release);
    // H-14: High-resolution waitable timer + QPC measurement separating CallNextHookEx wait from OS stall.
    constexpr DWORD kHighResFlag = 0x00000002;
    HANDLE gapTimer = CreateWaitableTimerExW(nullptr, nullptr, kHighResFlag, TIMER_ALL_ACCESS);
    if (!gapTimer) gapTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    if (gapTimer) {
        LARGE_INTEGER due{};
        due.QuadPart = -1000000LL; // 100 ms
        if(!SetWaitableTimer(gapTimer, &due, 100, nullptr, nullptr, FALSE)){
            CloseHandle(gapTimer);
            gapTimer=nullptr;
        }
    }
    UINT_PTR hookGapTimer = gapTimer ? 0 : SetTimer(nullptr, 0, 100, nullptr);
    start->ok.store(true,std::memory_order_release);
    SetEvent(start->readyEvent);
    ULONGLONG prevQpcUs=microseconds();
    ULONGLONG retryRenewAt=0;
    bool deferredRenewPending=false;
    ULONGLONG deferredRenewDeadline=0;
    auto doRenew=[&]() {
        const auto started=microseconds();
        const bool ok=renewHooks(keyHook,mouseHook);
        const auto elapsed=microseconds()-started;
        lastRenewUs.store(elapsed,std::memory_order_relaxed);
        lastRenewAttempted.store(true,std::memory_order_relaxed);
        lastRenewOk.store(ok,std::memory_order_release);
        retryRenewAt=0;
        if(ok) {
            lastRenewTickMs.store(GetTickCount64(),std::memory_order_release);
            renewalFailures.store(0,std::memory_order_relaxed);
        } else {
            emit(Error);
            const auto failures=renewalFailures.fetch_add(1,std::memory_order_relaxed)+1;
            if(failures>=3) stop();
            else retryRenewAt=GetTickCount64()+250*failures;
        }
        deferredRenewPending=false;
    };
    ULONGLONG lastLossRenew=0;
    auto renewForLoss=[&]() {
        const auto now=GetTickCount64();
        // Raw Input and the PS queue can report the same loss. Preserve the
        // first deadline and the failure backoff across duplicate reports.
        if(retryRenewAt || deferredRenewPending || (lastLossRenew && now-lastLossRenew<200))return;
        lastLossRenew=now;
        if(anyHookInputHeld()){
            deferredRenewPending=true;
            deferredRenewDeadline=now+300;
        }else doRenew();
    };
    auto onGapTick=[&]() {
        checkReturningTab();
        const auto nowUs=microseconds();
        const auto elapsedUs=nowUs>=prevQpcUs?(nowUs-prevQpcUs):0;
        prevQpcUs=nowUs;
        const auto stallMs=elapsedUs>100000?(elapsedUs-100000)/1000:0;
        const auto nextUs=nextHookIntervalUs.exchange(0,std::memory_order_acq_rel);
        const auto inNextMs=(std::min)(stallMs,nextUs/1000);
        const auto otherMs=stallMs>inNextMs?(stallMs-inNextMs):0;
        updateAtomicMax(hookThreadGapPeakMs,stallMs);
        updateAtomicMax(hookGapInNextPeakMs,inNextMs);
        updateAtomicMax(hookGapOtherPeakMs,otherMs);
        const auto now=GetTickCount64();
        const auto previous=hookPumpTickMs.exchange(now,std::memory_order_acq_rel);
        if(pumpTimedOut(now,previous,lastRenewTickMs.load(std::memory_order_acquire)))
            renewForLoss();
        // Use the same held-key deferral and failure backoff for all loss signals.
        if((retryRenewAt && now>=retryRenewAt) ||
           (deferredRenewPending && (!anyHookInputHeld() || now>=deferredRenewDeadline))) {
            doRenew();
        }
    };
    auto handleThreadMsg=[&](const MSG& m) -> bool {
        if(m.message==WM_QUIT) return false;
        if(hookGapTimer && m.message==WM_TIMER && m.wParam==hookGapTimer) {
            onGapTick();
        } else if(m.message==applyHookConfigMessage) {
            std::unique_ptr<Config> next(reinterpret_cast<Config*>(m.lParam));
            if(next) {
                if(!next->enabled || !next->remoteCompatibility) remoteClick.workspace=0;
                if(config.prefix!=next->prefix || config.primary.toggle!=next->primary.toggle){
                    returningTab={};
                    if(keys.pending!=-1){keys.cancelGesture();emit(HoldCancel);}
                    if(std::exchange(keys.capsTipActive,false))emit(CapsTipHide);
                    keys.shiftCapsPending=false;
                }
                config=*next;
                checkReturningTab();
                if(shapeDragView && (!config.enabled || shapeDragOwner!=config.shapeDrawOwner ||
                   !config.shapeDrawReady || config.shapeDrawEpoch!=shapeDraw.serial))stopShapeDrag();
                // A menu-state refresh may arrive between the outside down
                // and the backend publishing the same epoch before hide.
                const bool early=!config.shapeDrawEpoch && config.enabled && !config.gradient && !config.editorInput &&
                    shapeDraw.drag.image && config.overlay && IsWindowVisible(config.overlay) &&
                    GetWindow(config.overlay,GW_OWNER)==shapeDraw.owner &&
                    reinterpret_cast<ULONG_PTR>(GetPropW(config.overlay,shapeExitEpoch))==shapeDraw.serial;
                const auto press=early?ShapeDrawInput::Gesture{}:shapeDraw.update(config.shapeDrawEpoch,
                    config.enabled && !config.gradient && !config.editorInput?config.shapeDrawOwner:nullptr,
                    config.shapeDrawReady,GetTickCount64());
                if(press.image)deliverShapePress(press);
                if(!IsWindowVisible(config.overlay)) dismissPending=false;
            }
        } else if(m.message==rawChordReleaseMessage) {
            const int key=int(m.wParam);
            auto* chord=chordRelease(key);
            if(chord && m.lParam)retireObservedPress(key,*chord,uint64_t(m.lParam));
        } else if(m.message==reconcileKeysMessage) {
            std::unique_ptr<ReconcileRequest> req(reinterpret_cast<ReconcileRequest*>(m.lParam));
            if(req && req->epoch==keyboardEpoch.load(std::memory_order_acquire)) {
                const auto now=GetTickCount64();
                auto cleared=keys.reconcileTracked(now,req->rawDown,req->rawUpTick,req->asyncDown,req->idleLong);
                for(int k=0;k<256;++k) {
                    if((gradientBlocked[k] || keyPressed[k]) && !req->rawDown[k] && !req->asyncDown[k]) {
                        // A stationary hold in the active editor is not a release.
                        // Keep idle recovery once its session or focus is gone.
                        const HWND editor=k==rotationKey?rotationEditor:k==livePhysicalKey?liveKeyEditor:nullptr;
                        const bool navigating=editor && editor==config.gradient && config.gradientOwner &&
                            (GetPropW(editor,GradientNavigation::liveProperty)==config.gradientOwner ||
                             (k==rotationKey && reinterpret_cast<ULONG_PTR>(GetPropW(editor,GradientNavigation::rotationPause))==rotationSerial)) &&
                            (GetForegroundWindow()==editor || gradientWorkspace(GetForegroundWindow(),config));
                        if(!releaseObserved(k,req->rawUpTick[k],req->rawDownTick[k],req->idleLong,navigating))continue;
                        // A missed key-up must release the gesture owner too.
                        releaseNavigationKey(k);
                        if(gradientBlocked[k]) {
                            gradientBlocked[k]=false;
                            if(!cleared.firstKey) cleared.firstKey=k;
                            ++cleared.count;
                        }
                        keyPressed[k]=false;
                    }
                }
                if(winRight.physical && !req->rawDown[VK_LWIN] && !req->asyncDown[VK_LWIN]) {
                    winRight.physical=winRight.mapped=false;
                    if(controlThread) PostThreadMessageW(controlThread,winRightMessage,MOUSEEVENTF_RIGHTUP,0);
                    if(!cleared.firstKey) cleared.firstKey=VK_LWIN;
                    ++cleared.count;
                }
                syncKeyAtomics();
                if(!keys.physical[VK_CAPITAL])capsRelease.clear();
                if(!keys.physical[VK_TAB])tabRelease.clear();
                if(!keys.physical[VK_OEM_3])graveRelease.clear();
                if(!keys.physical['X'])xRelease.clear();
                const auto empty=[](const auto& state){return std::none_of(state.begin(),state.end(),[](bool v){return v;});};
                if(!winRight.physical && empty(keys.physical) && empty(keys.consumed) && empty(gradientBlocked) && empty(keyPressed))
                    settledEpoch.store(req->epoch,std::memory_order_release);
                if(cleared.count>0 || cleared.hadPending || cleared.hadCapsTip) {
                    emitReconciledEvent(cleared,req->reason[0]?req->reason:"reconcile");
                }
            }
            if(req && req->alsoRenewDeaf)renewForLoss();
        } else if(m.message==renewHooksMessage) {
            if(m.wParam==RenewDeaf || m.wParam==RenewMissedInPs)renewForLoss();
            else if(m.wParam==RenewExplicit && m.lParam){
                HookEvent reply{};reply.action=HookHealth;reply.menuRequest=m.lParam;
                if(!anyHookInputHeld() && !layerPress.load() && keys.framePhase!=0 &&
                   !retryRenewAt && !deferredRenewPending){
                    doRenew();
                    reply.attempted=true;
                    reply.blocked=lastRenewOk.load(std::memory_order_acquire);
                }
                pushEvent(reply);
            }
            else doRenew();
        } else if(m.message==resetAndRenewMessage) {
            const auto now=GetTickCount64();
            const char* reason=m.wParam==1?"session":m.wParam==2?"power":"desktop";
            keyboardEpoch.fetch_add(1,std::memory_order_release);
            advanceInput();
            interruptLayerTab();
            psInputReader.close();
            layerEnd={};opening.clear();returningTab={};pendingEditEnd=0;
            mouseConsumed.fill(false);sampleClicks={};thumbnailClicks={};remoteClick={};
            if(keys.frameId && keys.framePhase==0){
                keys.framePhase=2;
                finishNativeFrame();
                emit(FrameRestore);
            }
            auto cleared=keys.resetAll(now);
            capsRelease.clear();tabRelease.clear();graveRelease.clear();xRelease.clear();
            for(auto& c:roleRelease)c.clear();
            if(rotationKey>=0)releaseNavigationKey(rotationKey);
            liveKeyEditor=nullptr;
            nativeZoom={};
            gradientBlocked.fill(false);keyPressed.fill(false);
            if(winRight.mapped) {
                winRight.physical=winRight.mapped=false;
                if(controlThread) PostThreadMessageW(controlThread,winRightMessage,MOUSEEVENTF_RIGHTUP,0);
                if(!cleared.firstKey) cleared.firstKey=VK_LWIN;
                ++cleared.count;
            }
            winRight.physical=false;
            for(int key:{VK_LSHIFT,VK_RSHIFT,VK_LCONTROL,VK_RCONTROL,VK_LMENU,VK_RMENU,VK_LWIN,VK_RWIN})
                if(GetAsyncKeyState(key)&0x8000)keys.seed(key,now);
            winRight.physical=keys.physical[VK_LWIN];
            syncKeyAtomics();
            emitReconciledEvent(cleared,reason);
            emit(LanguageActivity);
            lastLossRenew=0;
            doRenew();
        } else if(m.message==frameActionMessage) {
            std::unique_ptr<FrameAction> act(reinterpret_cast<FrameAction*>(m.lParam));
            if(act) {
                if(act->kind==FrameAction::ObservedRelease) {
                    observedFrameReleaseOnHook();
                } else if(act->kind==FrameAction::Commit || act->kind==FrameAction::Restore) {
                    if(act->control==nativeFrameControl && act->frameId==nativeFrameId && keys.frameId==nativeFrameCommonId) {
                        if(act->released){keys.physical['F']=keys.held['F']=false;frameRawReleased=true;}
                        keys.framePhase=act->kind==FrameAction::Commit?1:2;
                        emit(keys.framePhase==1?FrameCommit:FrameRestore);
                        finishNativeFrame();
                    }
                } else if(act->kind==FrameAction::Begin) {
                    nativeFrameControl=act->control;nativeFrameId=act->frameId;
                    keys.frameSolo=act->solo;
                    keys.frameId=act->frameId>keys.frameId?act->frameId:keys.frameId+1;nativeFrameCommonId=keys.frameId;
                    keys.frameStart=act->pressTick;keys.framePhase=0;keys.searchConsumed=false;keys.frameNative=true;
                    syncKeyAtomics();
                    emit(FrameLayers,act->focus,act->root,true);
                    if(!keys.physical['F'] && frameLastUpKnown && DWORD(frameLastUpTime-DWORD(keys.frameStart))<2000) {
                        keys.framePhase=DWORD(frameLastUpTime-DWORD(keys.frameStart))<250?1:2;
                        emit(keys.framePhase==1?FrameCommit:FrameRestore);
                        finishNativeFrame();
                    }
                }
            }
        } else if(m.message==activationSyncMessage) {
            if(reinterpret_cast<HWND>(m.lParam)!=returningTab.foreground)returningTab={};
            if(shapeDragOwner && reinterpret_cast<HWND>(m.lParam)!=shapeDragOwner)stopShapeDrag();
            if(shapeDraw.owner && reinterpret_cast<HWND>(m.lParam)!=shapeDraw.owner &&
               reinterpret_cast<HWND>(m.lParam)!=config.overlay)shapeDraw.cancel();
            observeActivation(reinterpret_cast<HWND>(m.lParam),m.wParam!=0,GetTickCount64());
        } else {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        return true;
    };
    bool hookRunning=true;
    while(hookRunning) {
        if(gapTimer) {
            const DWORD wait=MsgWaitForMultipleObjectsEx(1,&gapTimer,returningTab.released?16:INFINITE,
                                                         QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(wait==WAIT_OBJECT_0) {
                onGapTick();
            } else if(wait==WAIT_TIMEOUT) {
                checkReturningTab();
            } else if(wait==WAIT_FAILED) {
                break;
            }
            // Revisit the waitable timer even during a sustained message burst.
            for(unsigned batch=0;batch<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++batch) {
                if(!handleThreadMsg(msg)) { hookRunning=false; break; }
            }
        } else {
            if(GetMessageW(&msg,nullptr,0,0)<=0) break;
            if(!handleThreadMsg(msg)) break;
        }
    }
    if(gapTimer) CloseHandle(gapTimer);
    if(hookGapTimer) KillTimer(nullptr,hookGapTimer);
    psInputReader.close();
    UnhookWindowsHookEx(keyHook);
    UnhookWindowsHookEx(mouseHook);
}
static void openCapsClaimMapping(DWORD ownerPid) {
    if(!ownerPid)return;
    wchar_t name[96]{};
    std::swprintf(name,96,L"%ls%lu",capsClaimMapPrefix,static_cast<unsigned long>(ownerPid));
    HANDLE mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(CapsClaimShared),name);
    if(mapping) {
        auto* view=static_cast<CapsClaimShared*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(CapsClaimShared)));
        if(!view){CloseHandle(mapping);}
        else {
            view->claimTickMs.store(0,std::memory_order_relaxed);
            view->claimSeq.store(0,std::memory_order_relaxed);
            view->capsTimeMs.store(0,std::memory_order_relaxed);
            view->reserved.store(0,std::memory_order_relaxed);
            view->claimHead.store(0,std::memory_order_relaxed);
            for(auto& slot:view->ring) {
                slot.seq.store(0,std::memory_order_relaxed);
                slot.tickMs.store(0,std::memory_order_relaxed);
                slot.vk.store(0,std::memory_order_relaxed);
                slot.messageTime.store(0,std::memory_order_relaxed);
                slot.decision.store(0,std::memory_order_relaxed);
                slot.reserved.store(0,std::memory_order_relaxed);
            }
            capsClaimMapping=mapping;
            capsClaimShared=view;
        }
    }
    std::swprintf(name,96,L"%ls%lu",tabHostMapPrefix,static_cast<unsigned long>(ownerPid));
    HANDLE hostMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(TabHostShared),name);
    if(hostMap) {
        auto* hostView=static_cast<TabHostShared*>(MapViewOfFile(hostMap,FILE_MAP_ALL_ACCESS,0,0,sizeof(TabHostShared)));
        if(!hostView){CloseHandle(hostMap);}
        else {
            hostView->stateSeq.store(0,std::memory_order_relaxed);
            hostView->flags.store(0,std::memory_order_relaxed);
            hostView->rawTabTime.store(0,std::memory_order_relaxed);
            hostView->activeRoot.store(0,std::memory_order_relaxed);
            hostView->fallbackFocus.store(0,std::memory_order_relaxed);
            hostView->updatedTickMs.store(0,std::memory_order_relaxed);
            hostView->delegationSeq.store(0,std::memory_order_relaxed);
            hostView->delegationId.store(0,std::memory_order_relaxed);
            hostView->delegationRoot.store(0,std::memory_order_relaxed);
            hostView->delegationEdit.store(0,std::memory_order_relaxed);
            hostView->delegationPanel.store(0,std::memory_order_relaxed);
            hostView->delegationTickMs.store(0,std::memory_order_relaxed);
            hostView->delegationMsgTime.store(0,std::memory_order_relaxed);
            hostView->reserved1.store(0,std::memory_order_relaxed);
            tabHostMapping=hostMap;
            tabHostShared=hostView;
        }
    }
}
static void closeCapsClaimMapping() {
    if(tabHostShared){UnmapViewOfFile(tabHostShared);tabHostShared=nullptr;}
    if(tabHostMapping){CloseHandle(tabHostMapping);tabHostMapping=nullptr;}
    if(capsClaimShared){UnmapViewOfFile(capsClaimShared);capsClaimShared=nullptr;}
    if(capsClaimMapping){CloseHandle(capsClaimMapping);capsClaimMapping=nullptr;}
}
static int runRuntimeEntry(DWORD parent) {
    controlThread=GetCurrentThreadId();
    MSG message; PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE);
    frameParent=parent;
    frameBeginMessage=RegisterWindowMessageW(frameBeginName);
    frameCommitMessage=RegisterWindowMessageW(frameCommitName);
    frameRestoreMessage=RegisterWindowMessageW(frameRestoreName);
    frameReleaseMessage=RegisterWindowMessageW(frameReleaseName);
    capsMissedMessage=RegisterWindowMessageW(capsMissedName);
    keyMissedMessage=RegisterWindowMessageW(keyMissedName);
    tabFallbackMessage=RegisterWindowMessageW(tabFallbackName);
    openCapsClaimMapping(parent);
    WNDCLASSW frameClass{};frameClass.lpfnWndProc=frameProcedure;frameClass.hInstance=GetModuleHandleW(nullptr);frameClass.lpszClassName=frameEndpointClass;RegisterClassW(&frameClass);
    frameEndpoint=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,frameEndpointClass,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,frameClass.hInstance,nullptr);
    if(!frameEndpoint || !SetPropW(frameEndpoint,frameOwnerProp,reinterpret_cast<HANDLE>(ULONG_PTR(parent)))){closeCapsClaimMapping();return 1;}
    if(!SetPropW(frameEndpoint,frameScreenProp,reinterpret_cast<HANDLE>(1))){closeCapsClaimMapping();return 1;}
    if(!SetPropW(frameEndpoint,frameSoloProp,reinterpret_cast<HANDLE>(1))){closeCapsClaimMapping();return 1;}
    RAWINPUTDEVICE keyboardInput{1,6,RIDEV_INPUTSINK,frameEndpoint};
    if(!RegisterRawInputDevices(&keyboardInput,1,sizeof(keyboardInput))){closeCapsClaimMapping();return 1;}
    const bool wtsRegistered=WTSRegisterSessionNotification(frameEndpoint,NOTIFY_FOR_THIS_SESSION)!=FALSE;
    refreshPhotoshopProcesses();

    available=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!available){if(wtsRegistered)WTSUnRegisterSessionNotification(frameEndpoint);closeCapsClaimMapping();return 1;}
    std::thread writer(writeActions);

    // H-7: Spawn dedicated TIME_CRITICAL hook thread.
    HookThreadStart hookStart{};
    hookStart.readyEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!hookStart.readyEvent) {
        emit(Error); closing.store(true); SetEvent(available); writer.join();
        if(wtsRegistered) WTSUnRegisterSessionNotification(frameEndpoint);
        CloseHandle(available); closeCapsClaimMapping(); return 1;
    }
    std::thread hookWorker(hookThreadMain,&hookStart);
    WaitForSingleObject(hookStart.readyEvent,5000);
    CloseHandle(hookStart.readyEvent);
    if(!hookStart.ok.load(std::memory_order_acquire)) {
        emit(Error); stop(); hookWorker.join(); writer.join();
        if(wtsRegistered) WTSUnRegisterSessionNotification(frameEndpoint);
        CloseHandle(available); closeCapsClaimMapping(); return 1;
    }

    HWINEVENTHOOK languageForeground=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,languageFocusEvent,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    HWINEVENTHOOK languageFocus=SetWinEventHook(EVENT_OBJECT_FOCUS,EVENT_OBJECT_FOCUS,nullptr,languageFocusEvent,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    HWINEVENTHOOK desktopSwitchHook=SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH,EVENT_SYSTEM_DESKTOPSWITCH,nullptr,languageFocusEvent,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    std::thread(readSettings).detach();
    thumbnailObserver.start();
    if (parent) std::thread([parent]{
        HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,parent);
        if (process) { WaitForSingleObject(process,INFINITE); CloseHandle(process); }
        stop();
    }).detach();
    emit(Ready);
    sampleCapsState(true);
    // 100 ms tick on Control Thread handles H-9 count-based deafness evaluation,
    // control-thread gap monitoring, and (every 300 ms) foreground/Caps sampling.
    // 1 s maintenance tick handles idle key reconciliation and HookHealth reporting
    // WITHOUT H-8 blind hook renewal.
    UINT_PTR fastTimer=SetTimer(nullptr,0,100,nullptr);
    UINT_PTR maintenanceTimer=SetTimer(nullptr,0,1000,nullptr);
    if (!maintenanceTimer || !fastTimer) {stop();}
    unsigned healthPasses=0,fastTicks=0;ULONGLONG reportedDrops=0;
    ULONGLONG previousMaintenance=GetTickCount64(),previousFastTick=previousMaintenance;
    auto emitDeaf=[&](int level,int unmatchedCount,ULONGLONG durationMs,HWND fg,bool psScope,ULONGLONG peakNextUs,bool renewOk){
        HookEvent event{};event.action=HookDeaf;event.modifiers=level;event.unmatchedCount=unmatchedCount;
        event.gapMs=durationMs;event.hwnd=fg;event.process=psScope;event.blocked=renewOk;
        event.nextHookPeakUs=peakNextUs;
        GetWindowThreadProcessId(fg,&event.pid);
        GetClassNameW(fg,event.windowClass,64);
        pushEvent(event);
    };
    while (GetMessageW(&message,nullptr,0,0)>0) {
        if (message.message==WM_TIMER && message.wParam==fastTimer) {
            const auto now=GetTickCount64();
            const auto elapsed=now>=previousFastTick?now-previousFastTick:0;
            const auto stall=elapsed>100?(elapsed-100):0;
            if(stall>controlThreadGapPeakMs) controlThreadGapPeakMs=stall;
            previousFastTick=now;
            if(capsRecovery.started || fastTicks%3==0)pollCapsRecovery(now);
            // Only onRawKeyDown can introduce a new unmatched physical press.
            HWND fg=deafness.pending?GetForegroundWindow():nullptr;
            const int deafLevel=deafness.pending?deafness.evaluate(snapshotAtomicCounts(rawDownCount),
                snapshotAtomicCounts(hookDownCount),hookAnySeq.load(std::memory_order_acquire),now,
                scopeForeground.load(std::memory_order_acquire)==fg?scopeIsPhotoshop.load(std::memory_order_acquire)
                :photoshopKeyScopeSlow(fg)):0;
            if(deafLevel>0) {
                updateForegroundScope(fg,true);
                const bool psScope=photoshopKeyScopeSlow(fg);
                const auto peakNextUs=nextHookPeakUs.load(std::memory_order_relaxed);
                // H-9 Step 3: NEVER call keys.resetAll() on deafness. Only clear keys
                // proven released by raw input / async state, then perform Level 1 renewal.
                auto req=std::make_unique<ReconcileRequest>();
                req->epoch=keyboardEpoch.load(std::memory_order_acquire);
                req->asyncDown=sampleAsyncKeys();
                req->rawDown=rawKeyDown;
                req->rawUpTick=rawKeyUpTick;
                req->rawDownTick=rawKeyDownTick;
                req->idleLong=false;
                req->alsoRenewDeaf=(deafLevel==1);
                std::snprintf(req->reason,sizeof(req->reason),"%s","deaf");
                if(hookThread && PostThreadMessageW(hookThread,reconcileKeysMessage,0,reinterpret_cast<LPARAM>(req.get()))) {
                    req.release();
                }
                emitDeaf(deafLevel,deafness.lastUnmatchedCount,deafness.lastDurationMs,fg,psScope,peakNextUs,lastRenewOk.load(std::memory_order_acquire));
                // H-9 Step 4: Level 2 restarts HotkeyHost only when Photoshop is foreground.
                if(deafLevel>=2 && psScope) {
                    exitCodeOverride=4;
                    stop();
                }
            }
            if((++fastTicks%3)==0) {
                HWND foreground=GetForegroundWindow();
                updateForegroundScope(foreground);
                sampleCapsState();
            }
        } else if (message.message==resetAndRenewMessage) {
            capsRecovery.reset();
            capsRelease.resetObserver();tabRelease.resetObserver();graveRelease.resetObserver();xRelease.resetObserver();
            for(auto& c:roleRelease)c.resetObserver();
            rawKeyDown.fill(false);
            rawKeyUpTick.fill(0);rawKeyDownTick.fill(0);
            nativeCapsPass.record(0,0);
            deafness.reset(snapshotAtomicCounts(rawDownCount),snapshotAtomicCounts(hookDownCount));
            if(hookThread) PostThreadMessageW(hookThread,resetAndRenewMessage,message.wParam,message.lParam);
            updateForegroundScope(GetForegroundWindow(),true);
        } else if (message.message==explicitRenewMessage) {
            if(hookThread) PostThreadMessageW(hookThread,renewHooksMessage,RenewExplicit,message.wParam);
        } else if (message.message==shiftCapsMessage) {
            // Never call SendInput inside WH_KEYBOARD_LL. The marked pair
            // bypasses our prefix handling and the missed-key observer.
            HWND owner=reinterpret_cast<HWND>(message.lParam);
            if(GetTickCount()-DWORD(message.wParam)>250 || !owner || owner!=GetForegroundWindow() ||
               !photoshopProcessWindow(owner) || !controlConfig.enabled || IsWindowVisible(controlConfig.overlay) ||
               capsPhysicalDown.load() || (GetAsyncKeyState(VK_CAPITAL)&0x8000))continue;
            if((GetAsyncKeyState(VK_MENU)|GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)continue;
            capsRecovery.reset();
            INPUT pair[2]{};
            for(auto& key:pair){
                key.type=INPUT_KEYBOARD; key.ki.wVk=VK_CAPITAL; key.ki.dwExtraInfo=capsRestoreTag;
            }
            pair[1].ki.dwFlags=KEYEVENTF_KEYUP;
            sendingCapsRestore.store(true,std::memory_order_release);
            if(owner==GetForegroundWindow())SendInput(2,pair,sizeof(INPUT));
            sendingCapsRestore.store(false,std::memory_order_release);
        } else if (message.message==gradientFocusMessage) {
            // H-7 Step 4: Execute SetForegroundWindow(workspace) on Control Thread, never in WH_KEYBOARD_LL.
            HWND workspace=reinterpret_cast<HWND>(message.lParam);
            if(workspace && IsWindow(workspace) && !IsHungAppWindow(workspace) &&
               gradientWorkspace(workspace,controlConfig)) {
                SetForegroundWindow(workspace);
                updateForegroundScope(GetForegroundWindow(),true);
            }
        } else if (message.message==winRightMessage) {
            if (message.wParam==MOUSEEVENTF_RIGHTDOWN) {
                // Do not send a new click to a window that gained foreground
                // after the physical down. Ups still complete any sent down.
                if (!rightInjected && GetForegroundWindow()==reinterpret_cast<HWND>(message.lParam) && photoshopKeyScopeSlow(GetForegroundWindow())) {
                    rightInjected=injectRight(MOUSEEVENTF_RIGHTDOWN);
                    if (!rightInjected) emit(Error);
                }
            } else if (message.wParam==MOUSEEVENTF_RIGHTUP && rightInjected) {
                if (injectRight(MOUSEEVENTF_RIGHTUP)) rightInjected=false;
                else emit(Error);
            }
        } else if (message.message==WM_TIMER && message.wParam==maintenanceTimer) {
            const auto now=GetTickCount64();
            const auto lastIn=lastInputTick.load(std::memory_order_relaxed);
            const auto epoch=keyboardEpoch.load(std::memory_order_acquire);
            if(epoch!=settledEpoch.load(std::memory_order_acquire) && now>=lastIn && now-lastIn>=250 && hookThread) {
                auto req=std::make_unique<ReconcileRequest>();
                req->epoch=epoch;
                req->asyncDown=sampleAsyncKeys();
                req->rawDown=rawKeyDown;
                req->rawUpTick=rawKeyUpTick;
                req->rawDownTick=rawKeyDownTick;
                req->idleLong=(now-lastIn>=1500);
                req->alsoRenewDeaf=false;
                std::snprintf(req->reason,sizeof(req->reason),"%s","idle-reconcile");
                if(PostThreadMessageW(hookThread,reconcileKeysMessage,0,reinterpret_cast<LPARAM>(req.get()))) {
                    req.release();
                }
            }
            // H-8: No 1s blind hook renewal! Only renew on confirmed H-9 deafness,
            // H-10 missed_in_ps, pump timeout, session/power/desktop switch or explicit request.
            const bool renewOk=lastRenewOk.load(std::memory_order_acquire);
            const bool attempted=lastRenewAttempted.exchange(false,std::memory_order_acq_rel);
            const auto renewUs=attempted?lastRenewUs.load(std::memory_order_relaxed):0;
            const auto lastRenewTick=lastRenewTickMs.load(std::memory_order_acquire);
            const auto sinceLastRenew=now>=lastRenewTick?(now-lastRenewTick):0;
            const auto dropped=droppedEvents.load(std::memory_order_relaxed);
            bool report=!renewOk || attempted || dropped!=reportedDrops || (++healthPasses%2)==0;
            if(report){
                HookEvent event{};event.action=HookHealth;
                const auto pump=hookPumpTickMs.load(std::memory_order_acquire);
                event.pumpAgeMs=now>=pump?now-pump:0;
                event.scanUs=lastScanUs.load(std::memory_order_relaxed);
                event.renewUs=renewUs;event.attempted=attempted;
                event.inputEpoch=inputEpoch.load(std::memory_order_acquire);
                event.frameId=activeFrameId.load(std::memory_order_relaxed);
                event.framePhase=activeFramePhase.load(std::memory_order_relaxed);
                event.gapMs=now-previousMaintenance;
                event.threadGapMs=hookThreadGapPeakMs.exchange(0,std::memory_order_acq_rel);
                event.threadGapInNextMs=hookGapInNextPeakMs.exchange(0,std::memory_order_acq_rel);
                event.threadGapOtherMs=hookGapOtherPeakMs.exchange(0,std::memory_order_acq_rel);
                event.controlThreadGapMs=std::exchange(controlThreadGapPeakMs,0);
                event.sinceLastRenewMs=sinceLastRenew;
                event.keyboardPeakUs=keyboardPeakUs.exchange(0,std::memory_order_acq_rel);
                event.pointerPeakUs=pointerPeakUs.exchange(0,std::memory_order_acq_rel);
                event.nextHookPeakUs=nextHookPeakUs.exchange(0,std::memory_order_acq_rel);
                event.dropped=dropped;event.blocked=renewOk;
                pushEvent(event);
                reportedDrops=dropped;
            }
            previousMaintenance=now;
            sampleCapsState();
        } else if (message.message==WM_APP) {
            std::unique_ptr<Config> next(reinterpret_cast<Config*>(message.lParam));
            const bool beginDiagnostic=next->diagnostic && !controlConfig.diagnostic;
            controlConfig=*next;
            updateTabFocus();
            overlayWindow.store(controlConfig.overlay,std::memory_order_release);
            hooksEnabled.store(controlConfig.enabled,std::memory_order_release);
            thumbnailObserver.update(controlConfig.thumbnail);
            if(beginDiagnostic)diagnosticUntil.store(GetTickCount64()+35000,std::memory_order_relaxed);
            else if(!controlConfig.diagnostic)diagnosticUntil.store(0,std::memory_order_relaxed);
            if(hookThread) {
                auto copy=std::make_unique<Config>(controlConfig);
                if(PostThreadMessageW(hookThread,applyHookConfigMessage,0,reinterpret_cast<LPARAM>(copy.get()))) {
                    copy.release();
                }
            }
            updateForegroundScope(GetForegroundWindow(),true);
            emit(Configured,nullptr,nullptr,false,0,controlConfig.sequence);
        } else if (message.message==foregroundMessage) {
            foregroundRefreshPosted.store(false,std::memory_order_release);
            updateForegroundScope(reinterpret_cast<HWND>(message.lParam),true);
        } else if (message.message==WM_APP+1) emit(Error);
        else { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    if (maintenanceTimer) KillTimer(nullptr,maintenanceTimer);
    if (fastTimer) KillTimer(nullptr,fastTimer);
    if (languageForeground) UnhookWinEvent(languageForeground);
    if (languageFocus) UnhookWinEvent(languageFocus);
    if (desktopSwitchHook) UnhookWinEvent(desktopSwitchHook);
    if (wtsRegistered) WTSUnRegisterSessionNotification(frameEndpoint);
    stop();
    hookWorker.join();
    thumbnailObserver.stop();
    if (rightInjected) injectRight(MOUSEEVENTF_RIGHTUP);
    for (auto& p:photoshopProcesses) if (p.handle) CloseHandle(p.handle);
    for (auto& p:nonPhotoshopProcesses) if (p.handle) CloseHandle(p.handle);
    closeCapsClaimMapping();
    closing.store(true); SetEvent(available); writer.join();
    // Detached pipe/parent threads are terminated with this process.
    return exitCodeOverride;
}
static int runHotkeyHostImpl(int argc,char** argv) {
    LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);counterFrequency=frequency.QuadPart;
    disableProcessPowerThrottling();
    bool selfTestLow=false;
    int kept=1;
    for(int i=1;i<argc;++i) {
        if(std::string(argv[i])=="--low")selfTestLow=true;
        else argv[kept++]=argv[i];
    }
    argc=kept;
    if(selfTestLow) {
        try{applySelfTestLowCpu();}
        catch(const std::exception& error){std::cerr<<error.what()<<"\n";return 1;}
    }
    // MSLLHOOKSTRUCT uses physical per-monitor coordinates. GetWindowRect and
    // WindowFromPoint must use the same coordinate space at 125/150/200% DPI.
    auto dpi=reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetProcessDpiAwarenessContext"));
    if (!dpi || !dpi(reinterpret_cast<HANDLE>(-4))) SetProcessDPIAware();
    if (argc==3 && std::string(argv[1])=="--inspect-window") {
        HWND hwnd=reinterpret_cast<HWND>(std::stoull(argv[2]));RECT rect{};
        if (!GetWindowRect(hwnd,&rect)) return 1;
        std::cout<<"["<<rect.left<<","<<rect.top<<","<<rect.right<<","<<rect.bottom<<"]\n";return 0;
    }
    if (argc==3 && std::string(argv[1])=="--inspect-workspace") {
        HWND hwnd=reinterpret_cast<HWND>(std::stoull(argv[2]));
        std::cout<<(photoshop(hwnd)?"true":"false")<<"\n";return 0;
    }
    if (argc==3 && std::string(argv[1])=="--inspect-win-scope") {
        HWND hwnd=reinterpret_cast<HWND>(std::stoull(argv[2]));
        refreshPhotoshopProcesses();
        std::cout<<(photoshopProcessWindow(hwnd)?"true":"false")<<"\n";return 0;
    }
    if (argc==2 && std::string(argv[1])=="--self-test") return selfTest();
    if (argc==2 && std::string(argv[1])=="--self-test-search-input") return searchInputSelfTest();
    if (argc==2 && std::string(argv[1])=="--self-test-foreground-scope") return foregroundScopeSelfTest();
    if(argc==4 && std::string(argv[1])=="--inspect-preview-guard") {
        refreshPhotoshopProcesses();config.guardOwner=reinterpret_cast<HWND>(std::stoull(argv[2]));config.guardPanel=reinterpret_cast<HWND>(std::stoull(argv[3]));
        std::cout<<(previewGuardWindow(config.guardPanel)?"true":"false")<<"\n";
        for(auto& p:photoshopProcesses)if(p.handle)CloseHandle(p.handle);
        return 0;
    }
    if (argc==3 && std::string(argv[1])=="--self-test-process-scope") {
        bool expected=std::string(argv[2])=="true";
        refreshPhotoshopProcesses();
        for (const wchar_t* name:{L"Photoshop",L"PSFloatC",L"FutureUnknownPSPopup"}) {
            WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=name;
            check(RegisterClassW(&wc)!=0);
            HWND hwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,name,L"Isolated process scope test",
                WS_POPUP,-10000,-10000,10,10,nullptr,nullptr,wc.hInstance,nullptr);
            check(hwnd!=nullptr);
            check(photoshopProcessWindow(hwnd)==expected);
            ShowWindow(hwnd,SW_SHOWNOACTIVATE);
            check((remoteWorkspace(hwnd)!=nullptr)==(expected && wcscmp(name,L"Photoshop")==0));
            WNDCLASSW pc{};pc.lpfnWndProc=DefWindowProcW;pc.hInstance=wc.hInstance;pc.lpszClassName=L"PSViewC";RegisterClassW(&pc);
            HWND list=CreateWindowW(L"PSViewC",L"Owned layer list",WS_CHILD|WS_VISIBLE,0,0,10,10,hwnd,nullptr,wc.hInstance,nullptr);
            HWND row=CreateWindowW(L"STATIC",L"Owned row",WS_CHILD|WS_VISIBLE,0,0,5,5,list,nullptr,wc.hInstance,nullptr);
            HWND editor=CreateWindowW(L"STATIC",L"Gradient editor",WS_POPUP,0,0,10,10,nullptr,nullptr,wc.hInstance,nullptr);
            HWND other=CreateWindowW(L"STATIC",L"Unrelated window",WS_POPUP,0,0,10,10,nullptr,nullptr,wc.hInstance,nullptr);
            check(editor && other);
            Config gradient;
            gradient.gradient=editor;gradient.gradientOwner=hwnd;
            check(gradientPointerScope(editor,row,gradient,false)); // Inactive Photoshop receives the wheel.
            check(gradientPointerScope(hwnd,other,gradient,true)); // Release after a canvas drag.
            check(!gradientPointerScope(editor,editor,gradient,false) && !gradientPointerScope(other,row,gradient,false));
            HWND dialog=CreateWindowW(L"STATIC",L"Photoshop dialog",WS_POPUP,0,0,10,10,hwnd,nullptr,wc.hInstance,nullptr);
            check(dialog && !gradientWorkspace(dialog,gradient));
            DestroyWindow(dialog);
            for(int key:{int('Z'),int('R'),VK_SPACE,int('F')})
                check(GradientNavigation::navigationIntent(key,false) && !GradientNavigation::navigationIntent(key,true));
            check(!GradientNavigation::navigationIntent('T',false));
            check(!gradientToolGesture('F',false) && !gradientToolGesture('T',false));
            for(int key:{int('Z'),int('R'),VK_SPACE})
                check(gradientToolGesture(key,false) && !gradientToolGesture(key,true));
            check(GradientNavigation::viewDegrees(0,1,1,0,0)==90);
            check(GradientNavigation::viewDegrees(1,0,0,1,0)==-90);
            check(GradientNavigation::viewDegrees(0,1,1,0,160)==-110);
            check(GradientNavigation::viewDegrees(-1,-.01,-1,.01,0)==1);
            check(GradientNavigation::key(VK_SPACE,true,false,false) &&
                GradientNavigation::key('Z',false,false,false) &&
                GradientNavigation::key('R',false,false,false) && !GradientNavigation::key('R',true,false,false) &&
                GradientNavigation::key(VK_ESCAPE,false,false,false) &&
                !GradientNavigation::key('Z',true,false,false) &&
                !GradientNavigation::key('B',false,false,false));
            check(GradientNavigation::key(VK_SNAPSHOT,false,false,false) &&
                GradientNavigation::key(VK_SNAPSHOT,false,true,false) &&
                GradientNavigation::key('S',false,false,true) &&
                GradientNavigation::key('D',false,false,true) &&
                GradientNavigation::key(VK_F4,false,true,false) &&
                GradientNavigation::key(VK_F8,false,false,false) &&
                !GradientNavigation::key('1',false,false,false) &&
                !GradientNavigation::key(VK_DELETE,false,false,false) &&
                !GradientNavigation::key(VK_RETURN,false,false,false) &&
                !GradientNavigation::key('S',true,false,false));
            check(!GradientNavigation::pointer(-1,true,false,false) && GradientNavigation::pointer(-1,true,false,true) &&
                !GradientNavigation::pointer(0,false,true,false) && GradientNavigation::pointer(0,false,true,true) &&
                GradientNavigation::pointer(0,true,false,true) &&
                !GradientNavigation::pointer(0,true,false,false) &&
                !GradientNavigation::pointer(0,false,false,true));
            HWND canvas=CreateWindowW(L"PSViewC",L"Isolated canvas",WS_CHILD|WS_VISIBLE,0,0,10,10,
                hwnd,nullptr,wc.hInstance,nullptr);
            HWND image=CreateWindowW(L"STATIC",L"Isolated canvas image",WS_CHILD|WS_VISIBLE,0,0,8,8,
                canvas,reinterpret_cast<HMENU>(7509),wc.hInstance,nullptr);
            HWND scrollbar=CreateWindowW(L"SCROLLBAR",nullptr,WS_CHILD|WS_VISIBLE|SBS_VERT,8,0,2,8,
                canvas,reinterpret_cast<HMENU>(7512),wc.hInstance,nullptr);
            RECT surface{},clip{};GetWindowRect(canvas,&surface);
            check(GradientNavigation::findImage(canvas,surface,clip)==image);
            check(image && SetPropW(editor,GradientNavigation::ownerProperty,hwnd) &&
                SetPropW(editor,GradientNavigation::imageProperty,image));
            HWND hit=CreateWindowW(L"STATIC",L"Owned gradient hit area",WS_POPUP,0,0,10,10,editor,nullptr,wc.hInstance,nullptr);
            check(hit && SetPropW(hit,GradientNavigation::canvasInputProperty,editor) &&
                GradientNavigation::canvasInput(hit,editor) && !GradientNavigation::canvasInput(hit,other) &&
                !GradientNavigation::canvasInput(image,editor));
            check(SetPropW(editor,GradientNavigation::hitProperty,hit) && GradientNavigation::ownedHit(editor)==hit);
            GradientNavigation::ZoomPress press{editor,hwnd,image,0xfffffff0u};
            check(press.matches(editor,hwnd,image,2,100) && !press.matches(editor,hwnd,other,2,100) &&
                !press.matches(editor,other,image,2,100) && !press.matches(other,hwnd,image,2,100) &&
                !press.matches(editor,hwnd,image,100,100));
            check(gradientNavigationPointer(image,gradient,0,true) && !gradientNavigationPointer(row,gradient,0,true));
            DestroyWindow(hit);
            check(!GradientNavigation::ownedHit(editor));
            RemovePropW(editor,GradientNavigation::hitProperty);
            check(gradientNavigationLocked(gradient) && !gradientNavigationPointer(image,gradient,-1) &&
                !gradientNavigationPointer(scrollbar,gradient,0) && !gradientNavigationPointer(row,gradient,-1) &&
                !gradientNavigationPointer(other,gradient,-1));
            RemovePropW(editor,GradientNavigation::ownerProperty);
            check(!gradientNavigationLocked(gradient));
            DestroyWindow(other);DestroyWindow(editor);DestroyWindow(canvas);
            config.guardOwner=hwnd;config.guardPanel=list;
            bool guarded=expected && wcscmp(name,L"Photoshop")==0;
            check(previewGuardWindow(list)==guarded && previewGuardWindow(row)==guarded);
            check(!previewGuardWindow(hwnd));
            config.guardPanel=nullptr;check(!previewGuardWindow(list));config.guardPanel=list;
            ShowWindow(list,SW_HIDE);check(!previewGuardWindow(list));ShowWindow(list,SW_SHOWNOACTIVATE);
            config.guardOwner=nullptr;config.guardPanel=nullptr;DestroyWindow(list);UnregisterClassW(L"PSViewC",wc.hInstance);
            EnableWindow(hwnd,FALSE);check(photoshopProcessWindow(hwnd)==expected);
            check(remoteWorkspace(hwnd)==nullptr);
            auto previous=photoshopProcesses;
            for (auto& p:photoshopProcesses) p={};
            HANDLE ended=CreateEventW(nullptr,TRUE,TRUE,nullptr);
            check(ended!=nullptr);
            photoshopProcesses[0]={GetCurrentProcessId(),ended};
            // A stale entry is disposed by photoshopProcessWindow. A fresh
            // query must identify the current executable, never trust the stale PID.
            auto previousNegative=nonPhotoshopProcesses;
            for(auto& p:nonPhotoshopProcesses)p={};
            const auto queries=processQueries.load();
            check(photoshopProcessWindow(hwnd)==expected);
            check(processQueries.load()==queries+1);
            for(auto& p:photoshopProcesses)if(p.handle)CloseHandle(p.handle);
            for(auto& p:nonPhotoshopProcesses)if(p.handle)CloseHandle(p.handle);
            nonPhotoshopProcesses=previousNegative;
            photoshopProcesses=previous;syncVerifiedPsPids();
            DestroyWindow(hwnd);check(!photoshopProcessWindow(hwnd));
            UnregisterClassW(name,wc.hInstance);
        }
        check(!photoshopProcessWindow(nullptr));
        for (auto& p:photoshopProcesses) if (p.handle) CloseHandle(p.handle);
        std::cout<<"Process scope self-test passed: classes, executable identity, stale PID and gradient view routing\n";return 0;
    }
    if (argc==2 && std::string(argv[1])=="--self-test-hooks") {
        check(!pumpTimedOut(1099,100,100));
        check(pumpTimedOut(1100,100,100));
        check(!pumpTimedOut(1100,100,1090)); // another recovery already ran
        check(!pumpTimedOut(1100,1100,100));
        check(!pumpTimedOut(90,100,10));
        HHOOK key=nullptr,mouse=nullptr;
        Config cfg;cfg.bindings[0]={Toggle,{20},1};Action action;
        check(keys.event(20,true,true,cfg,false,action) && action==HoldBegin);
        for (int i=0;i<30;++i) {
            if (!renewHooks(key,mouse)) return 1;
            check(keys.event(20,true,true,cfg,false,action) && action==None);
            // Simulate Windows removing hooks without ending the host process.
            UnhookWindowsHookEx(key);UnhookWindowsHookEx(mouse);
        }
        if (!renewHooks(key,mouse)) return 1;
        check(keys.event(20,false,false,cfg,false,action) && action==HoldCancel);
        UnhookWindowsHookEx(key);UnhookWindowsHookEx(mouse);
        HHOOK retained=nullptr;
        check(replaceHook(retained,SetWindowsHookExW(WH_KEYBOARD_LL,keyboard,GetModuleHandleW(nullptr),0)));
        const auto installed=retained;
        check(!replaceHook(retained,nullptr) && retained==installed);
        check(UnhookWindowsHookEx(retained));
        // H-7: Verify dedicated TIME_CRITICAL hook thread startup, renewal message, and clean shutdown.
        HookThreadStart start{};
        start.readyEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        check(start.readyEvent!=nullptr);
        std::thread worker(hookThreadMain,&start);
        check(WaitForSingleObject(start.readyEvent,3000)==WAIT_OBJECT_0);
        CloseHandle(start.readyEvent);
        check(start.ok.load() && hookThread!=0 && hookThread!=GetCurrentThreadId());
        check(start.priority.load()==THREAD_PRIORITY_TIME_CRITICAL);
        // Age only this test process's pump marker. With no key input or
        // explicit renew request, the next timer tick must recover on its own.
        const auto simulatedStall=GetTickCount64()-hookTimeoutMs;
        lastRenewTickMs.store(simulatedStall);
        hookPumpTickMs.store(simulatedStall);
        const auto deadline=GetTickCount64()+2000;
        while(lastRenewTickMs.load()==simulatedStall && GetTickCount64()<deadline)Sleep(10);
        check(lastRenewTickMs.load()!=simulatedStall && lastRenewOk.load());
        lastRenewAttempted.store(false);
        check(PostThreadMessageW(hookThread,renewHooksMessage,RenewExplicit,0)!=FALSE);
        Sleep(150);
        check(lastRenewAttempted.load() && lastRenewOk.load());
        check(PostThreadMessageW(hookThread,WM_QUIT,0,0)!=FALSE);
        worker.join();
        std::cout<<"Hook renewal passed: 30 silent-removal cycles + pump timeout + H-7 dedicated TIME_CRITICAL hook thread, no input injection\n";return 0;
    }
    DWORD parent=argc==3 && std::string(argv[1])=="--parent"?std::stoul(argv[2]):0;
    return runRuntimeEntry(parent);
}

#ifdef HOTKEY_HOST_DLL
extern "C" __declspec(dllexport) int __cdecl RunHotkeyHost(int argc, char** argv) {
    return runHotkeyHostImpl(argc, argv);
}
#else
int main(int argc, char** argv) {
    return runHotkeyHostImpl(argc, argv);
}
#endif
