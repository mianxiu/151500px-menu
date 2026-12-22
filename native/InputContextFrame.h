#pragma once
#include <cwchar>
#include "FrameKeyProtocol.h"
static HWND frameHost=nullptr,frameLayerClick=nullptr;
static ULONGLONG frameInputEpoch=1,framePressId=0,framePressTick=0;
static bool frameKeyOwned=false,frameDrainUp=false;
static ULONGLONG frameTypeUntil=0;
static WPARAM heldTool=0;
static HWND heldToolFocus=nullptr;
static void endToolPress() {
    if(heldTool)toolIntentWallMs=wallMilliseconds();
    heldTool=0;
    heldToolFocus=nullptr;
}
static bool frameTypePending() {return GetTickCount64()<frameTypeUntil;}
static UINT frameBeginMessage=0,frameCommitMessage=0,frameRestoreMessage=0,frameReleaseMessage=0,capsMissedMessage=0,keyMissedMessage=0;
static UINT tabFallbackMessage=0;
static bool tabFallbackHeld=false;
static HANDLE capsClaimMapping=nullptr;
static const CapsClaimShared* capsClaimView=nullptr;
static ULONGLONG capsClaimRetryTick=0;
static std::atomic<ULONGLONG> lastMissedNotifyTick{0};
static std::atomic<DWORD> mainAttachThread{0};
static void closeCapsClaimView() {
    if(capsClaimView){UnmapViewOfFile(capsClaimView);capsClaimView=nullptr;}
    if(capsClaimMapping){CloseHandle(capsClaimMapping);capsClaimMapping=nullptr;}
    capsClaimRetryTick=0;
}
static void openCapsClaimView() {
    closeCapsClaimView();
    if(!ownerId)return;
    wchar_t name[96]{};
    std::swprintf(name,96,L"%ls%lu",capsClaimMapPrefix,static_cast<unsigned long>(ownerId));
    HANDLE mapping=OpenFileMappingW(FILE_MAP_READ,FALSE,name);
    if(!mapping)return;
    const auto* view=static_cast<const CapsClaimShared*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,sizeof(CapsClaimShared)));
    if(!view){CloseHandle(mapping);return;}
    capsClaimMapping=mapping;
    capsClaimView=view;
}
static bool keyClaimedRecently(UINT vk,ULONGLONG now,DWORD messageTime,bool allowReopen) {
    if(allowReopen && !capsClaimView && ownerId && (!capsClaimRetryTick || now-capsClaimRetryTick>=1000)) {
        capsClaimRetryTick=now;
        openCapsClaimView();
    }
    const auto* view=capsClaimView;
    if(view) {
        if(lookupKeyClaim(view,vk,messageTime,now)!=0)return true;
        if(vk==VK_CAPITAL) {
            const auto claimTick=view->claimTickMs.load(std::memory_order_acquire);
            if(claimTick>0 && now>=claimTick && (now-claimTick)<=250)return true;
            const auto capsTime=view->capsTimeMs.load(std::memory_order_acquire);
            if(capsTime!=0 && DWORD(messageTime-capsTime)<=250)return true;
        }
    }
    if(vk==VK_CAPITAL && frameHost) {
        const auto propTick=static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,capsClaimTickProp)));
        if(propTick!=0 && DWORD(DWORD(now)-propTick)<=250)return true;
    }
    return false;
}
static void observeMissedKey(const MSG& message,bool isMainThread) {
    if(message.message!=WM_KEYDOWN)return;
    const UINT vk=static_cast<UINT>(message.wParam);
    if(vk!=VK_CAPITAL && vk!=VK_TAB && vk!=VK_ESCAPE && vk!=VK_F5 && vk!=VK_F2)return;
    if((message.lParam&0x40000000L)!=0)return;
    // Ctrl+Alt+CapsLock always passes through to Windows/Photoshop.
    if(vk==VK_CAPITAL && (GetKeyState(VK_CONTROL)&0x8000) && (GetKeyState(VK_MENU)&0x8000))return;
    if(vk==VK_TAB && ((GetKeyState(VK_CONTROL)&0x8000) || (GetKeyState(VK_MENU)&0x8000) || (GetKeyState(VK_SHIFT)&0x8000)))return;
    const HWND host=frameHost,ctrl=control;
    const UINT capsMsg=capsMissedMessage,keyMsg=keyMissedMessage;
    if(!host || !ctrl || !capsMsg || !IsWindow(host))return;
    if(isMainThread) {
        if(!policyForeground() || canvasTextEditing || entryPending || compositionActive || candidateLists)return;
    } else {
        DWORD fgPid=0;
        GetWindowThreadProcessId(GetForegroundWindow(),&fgPid);
        if(fgPid!=GetCurrentProcessId())return;
    }
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(0,&info) || !info.hwndFocus || info.hwndCaret || info.hwndMenuOwner || info.hwndMoveSize)return;
    if(isMainThread && !ownFocus(info.hwndFocus))return;
    wchar_t name[32]{};GetClassNameW(info.hwndFocus,name,32);
    if(wcscmp(name,L"Edit")==0 || wcscmp(name,L"RichEdit20W")==0 || wcscmp(name,L"RichEdit50W")==0 || wcscmp(name,L"ComboBox")==0)return;
    if(isMainThread && compositionBusy(info.hwndFocus))return;
    const auto now=GetTickCount64();
    if(keyClaimedRecently(vk,now,message.time,isMainThread))return;
    const auto prev=lastMissedNotifyTick.load(std::memory_order_relaxed);
    if(prev && now>=prev && now-prev<200)return;
    lastMissedNotifyTick.store(now,std::memory_order_relaxed);
    if(vk==VK_CAPITAL || !keyMsg) {
        PostMessageW(host,capsMsg,WPARAM(message.time),reinterpret_cast<LPARAM>(ctrl));
    } else {
        const WPARAM packed=(WPARAM(vk&0xFFu)<<24)|WPARAM(message.time&0xFFFFFFu);
        PostMessageW(host,keyMsg,packed,reinterpret_cast<LPARAM>(ctrl));
    }
}
static bool identifyFrameLayerList(HWND window) {
    if(!window || !IsWindowVisible(window) || GetAncestor(window,GA_ROOTOWNER)!=root)return false;
    wchar_t name[32]{};GetClassNameW(window,name,32);
    if(wcscmp(name,L"PSViewC")!=0 || GetDlgCtrlID(window)!=0)return false;
    HWND palette=GetParent(window);
    for(int i=0;palette && palette!=root && i<32;++i,palette=GetParent(palette)) {
        GetClassNameW(palette,name,32);if(wcscmp(name,L"OWL.Palette")!=0)continue;
        struct Controls {unsigned mask=0;int visited=0;} controls;
        EnumChildWindows(palette,[](HWND child,LPARAM value)->BOOL {
            auto& c=*reinterpret_cast<Controls*>(value);if(++c.visited>256)return FALSE;
            wchar_t type[32]{};GetClassNameW(child,type,32);const auto id=GetDlgCtrlID(child);
            if(wcscmp(type,L"ComboBox")==0){if(id==2490)c.mask|=1;if(id==2493)c.mask|=2;}
            if(wcscmp(type,L"Edit")==0){if(id==6093)c.mask|=4;if(id==6097)c.mask|=8;if(id==6092)c.mask|=32;if(id==6037)c.mask|=128;if(id==6038)c.mask|=256;}
            if(wcscmp(type,L"ScrollBar")==0){if(id==6098)c.mask|=16;if(id==6094)c.mask|=64;if(id==6039)c.mask|=512;}
            return TRUE;
        },reinterpret_cast<LPARAM>(&controls));
        return controls.visited<=256 && ((controls.mask&31)==31 || (controls.mask&103)==103 || (controls.mask&899)==899);
    }
    return false;
}
static HWND cachedLayerWindow=nullptr,cachedLayerParent=nullptr;
static ULONGLONG cachedLayerTick=0;
static bool cachedLayerResult=false;
static bool frameLayerList(HWND window) {
    const auto now=GetTickCount64();const auto parent=window?GetParent(window):nullptr;
    if(window && window==cachedLayerWindow && parent==cachedLayerParent && now-cachedLayerTick<250 &&
       IsWindowVisible(window) && GetAncestor(window,GA_ROOTOWNER)==root)return cachedLayerResult;
    cachedLayerWindow=window;cachedLayerParent=parent;cachedLayerTick=now;
    return cachedLayerResult=identifyFrameLayerList(window);
}
static void frameInputChanged(const CWPSTRUCT& event) {
    // The Layers signature also depends on sibling controls. A rebuilt palette
    // must be classified again even when Photoshop reuses the same list HWND.
    if(event.message==WM_CREATE || event.message==WM_DESTROY || event.message==WM_NCDESTROY ||
       (event.message==WM_PARENTNOTIFY && (LOWORD(event.wParam)==WM_CREATE || LOWORD(event.wParam)==WM_DESTROY)))
        cachedLayerWindow=nullptr;
    if(event.hwnd==control)return;
    if(event.message==WM_KEYUP && event.wParam==heldTool && event.hwnd==heldToolFocus)
        endToolPress();
    if(event.message==WM_KEYDOWN && event.wParam!='F'){
        frameLayerClick=nullptr;
        if(focusPolicy && policyTsfForeground() && !canvasTextEditing &&
           (event.hwnd==root || canvasTarget(event.hwnd)) && event.wParam>='A' && event.wParam<='Z' &&
           wcschr(L"ABCEGHIJKLMNOPRSTUVWYZ",wchar_t(event.wParam)) &&
           !(event.lParam&(1LL<<30)) && !(GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_MENU)&0x8000)){
            // Tool observations originate in UXP and can arrive after another
            // physical shortcut. Only observations made after this intent may
            // arm the next canvas click for text entry.
            if((GetKeyState(VK_LWIN)|GetKeyState(VK_RWIN))&0x8000)return;
            heldTool=event.wParam;
            heldToolFocus=event.hwnd;
            toolIntentWallMs=wallMilliseconds();
            typeToolActive=event.wParam=='T';
            typeToolKnown=false;
            frameTypeUntil=typeToolActive?GetTickCount64()+2000:0;
        }
        ++frameInputEpoch;if(control)SetPropW(control,frameCurrentProp,reinterpret_cast<HANDLE>(frameInputEpoch));return;
    }
    if(event.message==WM_LBUTTONDOWN || event.message==WM_LBUTTONDBLCLK || event.message==WM_RBUTTONDOWN) {
        frameLayerClick=frameLayerList(event.hwnd)?event.hwnd:nullptr;
    } else if(event.message!=WM_SETFOCUS && event.message!=WM_KILLFOCUS && event.message!=WM_INPUTLANGCHANGE && event.message!=WM_ACTIVATEAPP && event.message!=WM_IME_STARTCOMPOSITION && event.message!=WM_IME_ENDCOMPOSITION)return;
    ++frameInputEpoch;
    if(control)SetPropW(control,frameCurrentProp,reinterpret_cast<HANDLE>(frameInputEpoch));
}
static bool protectedToolFocus(HWND focus) {
    return focusIndex(focus)>=0 && !policyRestoreFailed && !associated(focus) &&
        tsf.state()!=InputContextTsf::State::NotDisabled;
}

// Photoshop can treat the second tool as temporary if its key goes down
// before the previous tool key comes up. Hold only that unprocessed message
// until PS has received the first release. The private wake-up carries no
// key or HWND and is validated again before returning the original message.
static constexpr UINT toolWake=WM_APP+52;
struct ToolOverlap {
    HWND focus=nullptr;
    WPARAM first=0;
    DWORD start=0;
    MSG down{},up{};
    ULONG_PTR wake=0;

    static bool plain(HWND w) {
        if(!control || !focusPolicy || changing || canvasTextEditing || entryPending ||
           compositionActive || candidateLists || GetForegroundWindow()!=root ||
           !ownFocus(w) || !(w==root || canvasTarget(w)) || !protectedFocus(w))return false;
        for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL,VK_SPACE})
            if(GetKeyState(vk)&0x8000)return false;
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        return GetGUIThreadInfo(GetCurrentThreadId(),&info) && info.hwndFocus==w &&
            !info.hwndCaret && !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize;
    }
    static bool ready(HWND w) {
        return plain(w) && protectedToolFocus(w) && !compositionBusy(w);
    }
    void clear(){*this={};}
    bool schedule() {
        static ULONG_PTR sequence=0;
        wake=++sequence;
        return PostMessageW(control,toolWake,wake,0)!=FALSE;
    }
    void filter(MSG& m) {
        if(m.hwnd==control && m.message==toolWake){
            if(!wake || m.wParam!=wake)return;
            if(!down.message || DWORD(GetTickCount()-down.time)>2000 || !ready(focus)){clear();return;}
            const auto next=down;
            if(up.message){
                down=up;up={};
                if(!schedule()){clear();return;}
            }else{
                clear();
                if(next.message==WM_KEYDOWN){first=next.wParam;focus=next.hwnd;start=next.time;}
            }
            m=next;
            return;
        }
        if(m.message!=WM_KEYDOWN && m.message!=WM_KEYUP)return;
        const bool press=m.message==WM_KEYDOWN;
        const auto key=m.wParam;
        if(key!='A' && key!='V' && key!='T'){if(press)clear();return;}
        // Pair by the UI thread's ordered down/up events. A keyboard
        // snapshot may already reflect a later release under load.
        if(focus && (focus!=m.hwnd || DWORD(m.time-start)>2000))clear();
        if(!press){
            if(first && key==first){
                if(!down.message || !ready(focus) || !schedule())clear();
                else first=0;
            }else if(down.message==WM_KEYDOWN && key==down.wParam && ready(focus)){
                up=m;m={};
            }
            return;
        }
        if(m.lParam&(1LL<<30)){
            if(down.message && (key==first || key==down.wParam) && ready(focus))m={};
            return;
        }
        if(first && key!=first && !down.message && ready(focus)){
            down=m;m={};return;
        }
        clear();
        if(plain(m.hwnd)){focus=m.hwnd;first=key;start=m.time;}
    }
};
static ToolOverlap toolOverlap;

static bool frameNonInput(bool* executable=nullptr,bool tab=false) {
    if(executable)*executable=false;
    if(!focusPolicy || !frameHost || !policyForeground())return false;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(0,&info) || !info.hwndFocus || info.hwndCaret || info.hwndMenuOwner || info.hwndMoveSize)return false;
    const HWND focus=info.hwndFocus;
    if(!ownFocus(focus))return false;
    wchar_t name[32]{};GetClassNameW(focus,name,32);
    if(wcscmp(name,L"Edit")==0 || wcscmp(name,L"RichEdit20W")==0 || wcscmp(name,L"RichEdit50W")==0 || wcscmp(name,L"ComboBox")==0)return false;
    if(compositionBusy(focus))return false;
    const bool layer=frameLayerList(focus) || (frameLayerClick && frameLayerList(frameLayerClick) && (focus==root || canvasTarget(focus)));
    // T selects a tool. Only a click, Enter or a validated modal event starts
    // editing. During the tool poll gap Tab still has a live host-approved
    // focus and must not leak through to Photoshop's hide-all shortcut.
    const bool switching=tab && !typeToolKnown && toolIntentWallMs &&
        wallMilliseconds()-toolIntentWallMs<2000 && protectedToolFocus(focus);
    const bool known=layer || (protectedFocus(focus) && ((typeToolKnown && !frameTypePending()) || switching) &&
        !canvasTextEditing && !entryPending && !compositionActive);
    if(executable)*executable=known && !info.hwndCapture && !canvasTextEditing && !entryPending;
    return known;
}
static bool tabWorkspaceForeground(HWND fg) {
    if(!fg)return false;
    if(fg==root)return true;
    if(GetAncestor(fg,GA_ROOTOWNER)!=root)return false;
    wchar_t name[64]{};
    return GetClassNameW(fg,name,64)>0 &&
        (wcscmp(name,L"OWL.DocumentWindow")==0 || wcscmp(name,L"OWL.Dock")==0);
}
// A missed bare Tab hides the toolbar as well as the palettes. Shift+Tab
// restores only the palettes. Stop the original message before PS handles it.
static bool takeMissedTab(const MSG& message) {
    if(message.wParam!=VK_TAB)return false;
    if(message.message==WM_KEYUP){
        const bool owned=tabFallbackHeld;
        tabFallbackHeld=false;
        return owned;
    }
    if(message.message!=WM_KEYDOWN)return false;
    if(message.lParam&0x40000000L)return tabFallbackHeld;
    tabFallbackHeld=false;
    if(!frameHost || !control || !tabFallbackMessage || !message.hwnd ||
       !tabWorkspaceForeground(GetForegroundWindow()) || GetFocus()!=message.hwnd ||
       GetPropW(frameHost,tabFallbackFocusProp)!=message.hwnd ||
       reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,frameOwnerProp))!=ownerId)return false;
    for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL})
        if(GetKeyState(vk)&0x8000)return false;
    bool allowed=false;
    if(!frameNonInput(&allowed,true) || !allowed || compositionActive || candidateLists)return false;
    const auto tick=GetTickCount64();
    if(!tick || DWORD(tick-message.time)>250 || keyClaimedRecently(VK_TAB,tick,message.time,true) || !capsClaimView)return false;
    if(!SetPropW(control,tabFallbackTickProp,reinterpret_cast<HANDLE>(ULONG_PTR(tick))))return false;
    tabFallbackHeld=PostMessageW(frameHost,tabFallbackMessage,WPARAM(tick),reinterpret_cast<LPARAM>(control))!=FALSE;
    return tabFallbackHeld;
}
static void frameEnd(bool restore,bool released=false) {
    if(!frameKeyOwned)return;
    SetPropW(control,frameReleasedProp,reinterpret_cast<HANDLE>(released?framePressId:0));
    PostMessageW(frameHost,restore?frameRestoreMessage:frameCommitMessage,WPARAM(framePressId),reinterpret_cast<LPARAM>(control));
    frameKeyOwned=false;
}
static bool frameKeyboard(int code,WPARAM key,LPARAM data,DWORD messageTime=DWORD(GetMessageTime())) {
    if(code!=HC_ACTION || key!='F')return false;
    const auto bits=static_cast<ULONG_PTR>(data);const bool up=(bits&0x80000000U)!=0,repeat=(bits&0x40000000U)!=0;
    if(up && !frameKeyOwned) {
        const auto active=reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,frameActiveProp));
        if(active){SetPropW(control,frameReleaseTimeProp,reinterpret_cast<HANDLE>(ULONG_PTR(messageTime)));PostMessageW(frameHost,frameReleaseMessage,active,reinterpret_cast<LPARAM>(control));}
        if(frameDrainUp){frameDrainUp=false;return 1;}
    }
    if(!up && !repeat)frameDrainUp=false;
    if(frameKeyOwned){if(up)frameEnd(!policyForeground() || DWORD(messageTime-DWORD(framePressTick))>=250,true);return 1;}
    bool executable=false;
    const bool screen=(GetKeyState(VK_SHIFT)&0x8000) && GetPropW(frameHost,frameScreenProp);
    const bool plain=(!(GetKeyState(VK_CONTROL)&0x8000) || screen) && (!(GetKeyState(VK_SHIFT)&0x8000) || GetPropW(frameHost,frameSoloProp)) && !(GetKeyState(VK_MENU)&0x8000) && !(GetKeyState(VK_CAPITAL)&0x8000) && !(GetKeyState(VK_LWIN)&0x8000) && !(GetKeyState(VK_RWIN)&0x8000);
    if(up || !plain || !frameNonInput(&executable))return false;
    // Known non-input F never falls back to PS, including notification failure and repeats.
    if(repeat)return 1;
    SetPropW(control,frameReleasedProp,nullptr);
    frameKeyOwned=true;const auto now=GetTickCount64();framePressTick=now-DWORD(DWORD(now)-messageTime);framePressId=now>framePressId?now:framePressId+1;
    if(!executable)return 1;
    SetPropW(control,frameRootProp,root);SetPropW(control,frameFocusProp,GetFocus());
    SetPropW(control,frameIdProp,reinterpret_cast<HANDLE>(framePressId));
    SetPropW(control,frameEpochProp,reinterpret_cast<HANDLE>(frameInputEpoch));
    SetPropW(control,frameTickProp,reinterpret_cast<HANDLE>(framePressTick));
    SetPropW(control,frameMessageTimeProp,reinterpret_cast<HANDLE>(ULONG_PTR(messageTime)));
    PostMessageW(frameHost,frameBeginMessage,WPARAM(framePressId),reinterpret_cast<LPARAM>(control));
    return 1;
}
static bool configureFrameHost(HWND host) {
    if(host==frameHost){if(host && !capsClaimView)openCapsClaimView();return true;}
    tabFallbackHeld=false;
    if(!host){frameEnd(true);closeCapsClaimView();frameHost=nullptr;SetPropW(control,frameHostProp,nullptr);return true;}
    wchar_t name[64]{};GetClassNameW(host,name,64);
    if(wcscmp(name,frameEndpointClass)!=0 || reinterpret_cast<ULONG_PTR>(GetPropW(host,frameOwnerProp))!=ownerId)return false;
    frameBeginMessage=RegisterWindowMessageW(frameBeginName);frameCommitMessage=RegisterWindowMessageW(frameCommitName);frameRestoreMessage=RegisterWindowMessageW(frameRestoreName);frameReleaseMessage=RegisterWindowMessageW(frameReleaseName);
    capsMissedMessage=RegisterWindowMessageW(capsMissedName);
    keyMissedMessage=RegisterWindowMessageW(keyMissedName);
    tabFallbackMessage=RegisterWindowMessageW(tabFallbackName);
    if(!frameBeginMessage || !frameCommitMessage || !frameRestoreMessage)return false;
    frameHost=host;openCapsClaimView();SetPropW(control,frameRootProp,root);SetPropW(control,frameHostProp,host);SetPropW(control,frameCurrentProp,reinterpret_cast<HANDLE>(frameInputEpoch));return true;
}
