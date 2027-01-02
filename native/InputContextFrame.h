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
static WPARAM fallbackKey=VK_TAB,comboHeld=0;
static HANDLE capsClaimMapping=nullptr,tabHostMapping=nullptr,psInputMapping=nullptr;
static const CapsClaimShared* capsClaimView=nullptr;
static const TabHostShared* tabHostView=nullptr;
static PsInputShared* psInputView=nullptr;
static ULONGLONG capsClaimRetryTick=0;
static std::atomic<ULONGLONG> lastMissedNotifyTick{0};
static std::atomic<DWORD> mainAttachThread{0};
// Secondary UI threads only borrow the mappings for one lock-free lookup. Never
// wait in their queue hooks, or retain a pointer across an endpoint change.
static SRWLOCK observationLock=SRWLOCK_INIT;
struct ObservationChannel {
    HWND host=nullptr,ctrl=nullptr;
    UINT caps=0,key=0;
    const CapsClaimShared* claims=nullptr;
    const TabHostShared* tabHost=nullptr;
};
static ObservationChannel observationChannel;
static void publishObservationChannel(ObservationChannel value) {
    AcquireSRWLockExclusive(&observationLock);
    observationChannel=value;
    ReleaseSRWLockExclusive(&observationLock);
}
static void closePsInputView() {
    if(psInputView){UnmapViewOfFile(psInputView);psInputView=nullptr;}
    if(psInputMapping){CloseHandle(psInputMapping);psInputMapping=nullptr;}
}
static void publishPsInput() {
    if(!psInputView || !root)return;
    const DWORD mainTid=mainAttachThread.load(std::memory_order_acquire);
    if(mainTid && GetCurrentThreadId()!=mainTid)return;
    const HWND focus=GetFocus();
    std::uint32_t flags=0;
    if(focusPolicy)flags|=PsInputFocusPolicy;
    if(canvasTextEditing)flags|=PsInputCanvasText;
    if(entryPending)flags|=PsInputEntryPending;
    if(compositionActive || candidateLists)flags|=PsInputComposition;
    if(typeToolKnown)flags|=PsInputTypeToolKnown;
    if(typeToolActive)flags|=PsInputTypeToolActive;
    if(focus && protectedFocus(focus))flags|=PsInputProtectedSurface;
    if(focus && frameLayerList(focus))flags|=PsInputLayerList;
    publishPsInputState(psInputView,GetTickCount64(),reinterpret_cast<std::uint64_t>(root),
                        reinterpret_cast<std::uint64_t>(focus),frameInputEpoch,flags);
}
static void openPsInputView() {
    closePsInputView();
    if(!ownerId || !root)return;
    wchar_t name[128]{};
    std::swprintf(name,128,L"%ls%lu.%llx",psInputMapPrefix,static_cast<unsigned long>(ownerId),
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(root)));
    HANDLE mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(PsInputShared),name);
    if(!mapping)return;
    auto* view=static_cast<PsInputShared*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PsInputShared)));
    if(!view){CloseHandle(mapping);return;}
    psInputMapping=mapping;
    psInputView=view;
    publishPsInput();
}
static void closeCapsClaimView() {
    publishObservationChannel({});
    if(tabHostView){UnmapViewOfFile(tabHostView);tabHostView=nullptr;}
    if(tabHostMapping){CloseHandle(tabHostMapping);tabHostMapping=nullptr;}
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
    if(mapping) {
        const auto* view=static_cast<const CapsClaimShared*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,sizeof(CapsClaimShared)));
        if(view){capsClaimMapping=mapping;capsClaimView=view;}
        else CloseHandle(mapping);
    }
    std::swprintf(name,96,L"%ls%lu",tabHostMapPrefix,static_cast<unsigned long>(ownerId));
    HANDLE hostMap=OpenFileMappingW(FILE_MAP_READ,FALSE,name);
    if(hostMap) {
        const auto* hostView=static_cast<const TabHostShared*>(MapViewOfFile(hostMap,FILE_MAP_READ,0,0,sizeof(TabHostShared)));
        if(hostView){tabHostMapping=hostMap;tabHostView=hostView;}
        else CloseHandle(hostMap);
    }
    if(capsClaimView || tabHostView)
        publishObservationChannel({frameHost,control,capsMissedMessage,keyMissedMessage,capsClaimView,tabHostView});
}
static bool keyClaimedRecently(UINT vk,ULONGLONG now,DWORD messageTime,bool allowReopen) {
    if(allowReopen && !capsClaimView && ownerId && (!capsClaimRetryTick || now-capsClaimRetryTick>=1000)) {
        capsClaimRetryTick=now;
        openCapsClaimView();
    }
    const auto* view=capsClaimView;
    if(view) {
        if(lookupKeyClaim(view,vk,messageTime,now)!=0)return true;
        if(vk==VK_CAPITAL && messageTime && view->claimHead.load(std::memory_order_acquire))return false;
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
    HWND host=nullptr,ctrl=nullptr;
    UINT capsMsg=0,keyMsg=0;
    if(isMainThread){
        host=frameHost;ctrl=control;capsMsg=capsMissedMessage;keyMsg=keyMissedMessage;
    }else{
        if(!TryAcquireSRWLockShared(&observationLock))return;
        const auto& channel=observationChannel;
        host=channel.host;ctrl=channel.ctrl;capsMsg=channel.caps;keyMsg=channel.key;
        const bool claimed=lookupKeyClaim(channel.claims,vk,message.time,GetTickCount64())!=0;
        ReleaseSRWLockShared(&observationLock);
        if(claimed)return;
    }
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
    if(isMainThread && keyClaimedRecently(vk,now,message.time,true))return;
    auto prev=lastMissedNotifyTick.load(std::memory_order_relaxed);
    if(prev && now>=prev && now-prev<200)return;
    if(!lastMissedNotifyTick.compare_exchange_strong(prev,now,std::memory_order_relaxed))return;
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
           protectedFocus(event.hwnd) && event.wParam>='A' && event.wParam<='Z' &&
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
    publishPsInput();
}
static bool protectedToolFocus(HWND focus) {
    return focusIndex(focus)>=0 && !policyRestoreFailed && !associated(focus) &&
        tsf.state()!=InputContextTsf::State::NotDisabled;
}
static bool tabWorkspaceForeground(HWND fg) {
    if(!fg)return false;
    if(fg==root)return true;
    if(GetAncestor(fg,GA_ROOTOWNER)!=root)return false;
    wchar_t name[64]{};
    return GetClassNameW(fg,name,64)>0 &&
        (wcscmp(name,L"OWL.DocumentWindow")==0 || wcscmp(name,L"OWL.Dock")==0 ||
         wcscmp(name,L"OWL.FrameDrawer")==0);
}

// Photoshop can treat the second tool as temporary (Spring-Loaded) if its key
// goes down before the previous tool key comes up, or if its deferred timestamp
// exceeds the spring-loaded hold threshold. Hold only that unprocessed message
// until PS has received the first release, refresh its timestamp on delivery,
// and cover all protected workspace surfaces (canvas, root, Layers panel, and
// floating document/dock windows). The private wake-up carries no key or HWND
// and is validated again before returning the original message.
static constexpr UINT toolWake=WM_APP+52,toolTapWake=WM_APP+53;
struct ToolOverlap {
    HWND focus=nullptr;
    WPARAM first=0;
    DWORD start=0;
    // One slot per physical press, in arrival order. A release may
    // precede delivery of its down, including for a later queued tool.
    struct Stroke {
        MSG down{},up{};
        DWORD received=GetTickCount();
        bool burst=false,rollover=false,olderRepeat=false;
    };
    static constexpr unsigned capacity=32;
    Stroke pending[capacity]{};
    unsigned head=0,count=0;
    Stroke& at(unsigned i){return pending[(head+i)%capacity];}
    void pop(){head=(head+1)%capacity;--count;}
    ULONG_PTR wake=0;
    std::uint32_t heldMask=0,finishedMask=0;
    ULONG_PTR tap=0;
    MSG firstDown{};
    static constexpr UINT_PTR selectionTimer=4;
    bool waitingSelection=false;
    // Object Selection (W) sometimes ignores a quick return from another
    // tool, even with a complete down/up. Time that transition from the
    // *delivered* press. A newer tool can supersede an undelivered W.
    ULONGLONG lastToolTick=0;
    HWND selectionOrigin=nullptr;
    static constexpr DWORD selectionGap=310,selectionDebounce=115,selectionHoldLimit=400;
    static constexpr DWORD returnWindow=4000,departureLimit=155,burstLimit=24,rolloverLimit=72;
    // Leaving Object Selection can still be in progress after its shortcut
    // returns. A rapid W -> tool -> W can otherwise stick on the middle
    // tool. Only the same untouched workspace gets this grace.
    bool leavingSelection(const MSG& down) const {
        return down.wParam!='W' && selectionOrigin && down.hwnd==selectionOrigin &&
            lastToolTick && GetTickCount64()-lastToolTick<returnWindow;
    }
    void delivered(const MSG& down){
        lastToolTick=GetTickCount64();
        selectionOrigin=down.wParam=='W'?down.hwnd:nullptr;
    }
    void breakSequence(){
        selectionOrigin=nullptr;
        clearQueued();
    }
    DWORD selectionDelay(const Stroke& stroke) const {
        const auto elapsed=GetTickCount64()-lastToolTick;
        const DWORD age=GetTickCount()-stroke.down.time;
        if(stroke.burst){
            // In a chord the first key to come up can be an intermediate
            // tool. Let later downs replace it before PS loads that tool.
            // Single taps and pointer movement retain their shorter paths.
            const DWORD limit=(stroke.down.wParam=='W' || stroke.olderRepeat)?selectionDebounce:
                (stroke.rollover?rolloverLimit:burstLimit);
            const DWORD queued=GetTickCount()-stroke.received;
            return queued<limit?limit-queued:0;
        }
        if(stroke.down.wParam!='W'){
            // The physical message may already be old when PS is busy.
            // Leave one full coalescing interval on the receiving thread.
            const DWORD queued=GetTickCount()-stroke.received;
            return queued<departureLimit?departureLimit-queued:0;
        }
        const DWORD gap=lastToolTick && elapsed<selectionGap?selectionGap-DWORD(elapsed):0;
        // A held W can still be rejected during a quick transition. Prefer
        // its physical release, with a deadline for an indefinitely held key.
        const bool transition=lastToolTick && elapsed<ULONGLONG(age)+selectionGap;
        const DWORD limit=transition && !stroke.up.message?selectionHoldLimit:selectionDebounce;
        const DWORD wait=age<limit?limit-age:0;
        return gap>wait?gap:wait;
    }

    static bool overlapToolKey(WPARAM key) {
        return key>='A' && key<='Z' && wcschr(L"ABCEGIJKLMOPSTUVWY",wchar_t(key))!=nullptr;
    }
    static std::uint32_t keyBit(WPARAM key) {
        return (key>='A' && key<='Z')?(std::uint32_t(1u)<<(key-'A')):0u;
    }
    void markHeld(WPARAM key){heldMask|=keyBit(key);}
    void unmarkHeld(WPARAM key){heldMask&=~keyBit(key);}
    WPARAM findOtherHeld(WPARAM exclude) {
        for(int i=0;i<26;++i){
            const auto bit=std::uint32_t(1u)<<i;
            if(!(heldMask&bit))continue;
            const WPARAM vk=WPARAM('A'+i);
            if(vk==exclude)continue;
            if(GetKeyState(int(vk))&0x8000)return vk;
            heldMask&=~bit;
        }
        return 0;
    }
    static bool plain(HWND w) {
        if(!control || !focusPolicy || changing || canvasTextEditing || entryPending ||
           compositionActive || candidateLists || !tabWorkspaceForeground(GetForegroundWindow()) ||
           !ownFocus(w) || !protectedFocus(w))return false;
        for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL,VK_SPACE})
            if(GetKeyState(vk)&0x8000)return false;
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        return GetGUIThreadInfo(GetCurrentThreadId(),&info) && info.hwndFocus==w &&
            !info.hwndCaret && !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize;
    }
    static bool ready(HWND w) {
        return plain(w) && protectedToolFocus(w) && !compositionBusy(w);
    }
    static bool ensureReady(HWND w) {
        if(!plain(w) || compositionBusy(w))return false;
        if(!protectedToolFocus(w))recheckWorkspace(w,PolicyActivateCanvas);
        return protectedToolFocus(w) && !compositionBusy(w);
    }
    void cancelSelectionWait(){
        if(waitingSelection && control)KillTimer(control,selectionTimer);
        waitingSelection=false;
    }
    void clearQueued(){
        cancelSelectionWait();
        focus=nullptr;first=0;firstDown={};start=0;head=count=0;wake=tap=0;
    }
    void clear(){breakSequence();heldMask=finishedMask=0;lastToolTick=0;}
    // Deliver the release on the next turn of this PS queue. Waiting for
    // physical key-up can turn even a non-overlapping switch into a temporary
    // tool. No keyboard injection, global key state changes or tool replay.
    void finishAsTap(){
        if(tap || !first || firstDown.wParam!=first || firstDown.hwnd!=focus)return;
        static ULONG_PTR serial=0;
        const auto token=++serial;
        if(PostMessageW(control,toolTapWake,token,0))tap=token;
    }
    void beginStroke(const MSG& down){
        delivered(down);
        focus=down.hwnd;first=down.wParam;firstDown=down;start=down.time;markHeld(first);
        // Tool selection is sticky, whether the preceding key is still held
        // or was released before this one. Navigation holds (H/Z/R/Space)
        // and non-tool shortcuts never enter this path.
        finishAsTap();
    }
    void released(WPARAM key){
        unmarkHeld(key);first=0;firstDown={};tap=0;
        if(!count || !ensureReady(focus) || !schedule())clearQueued();
    }
    bool schedule(bool moving=false) {
        cancelSelectionWait();
        if(!moving && count==1 && at(0).down.message==WM_KEYDOWN &&
           (at(0).burst || at(0).down.wParam=='W' || leavingSelection(at(0).down))){
            const DWORD delay=selectionDelay(at(0));
            if(delay && SetTimer(control,selectionTimer,delay,nullptr)){
                waitingSelection=true;
                return true;
            }
        }
        static ULONG_PTR sequence=0;
        wake=++sequence;
        return PostMessageW(control,toolWake,wake,0)!=FALSE;
    }
    void selectionReady(){
        if(!waitingSelection)return;
        if(!count || !ensureReady(focus) || !schedule())clearQueued();
    }
    void deliverFront(MSG& m){
        const DWORD now=GetTickCount();
        if(!count || (at(0).down.message==WM_KEYDOWN && DWORD(now-at(0).down.time)>2000) || !ensureReady(focus)){
            clearQueued();return;
        }
        auto& stroke=at(0);
        MSG next=stroke.down;
        // Pair both edges at delivery of the down. A slow tool (e.g.
        // Object Selection) can block PS for over a second between
        // these wakes. Re-stamping the up after that work turns the
        // queued tap into a spring-loaded hold. Only downs can expire.
        if(next.message==WM_KEYDOWN)next.time=now;
        if(stroke.up.message){
            // Reserve the next wake before exposing a down whose physical
            // release has already been consumed.
            stroke.down=stroke.up;stroke.down.time=now;stroke.up={};
            if(!schedule()){clearQueued();return;}
            delivered(next);
            markHeld(next.wParam);
        }else{
            pop();
            if(next.message==WM_KEYDOWN){
                beginStroke(next);
            }else{
                unmarkHeld(next.wParam);
                if(!count || !schedule())clearQueued();
            }
        }
        m=next;
    }
    void filter(MSG& m) {
        if(m.hwnd==control && m.message==toolTapWake){
            if(!tap || tap!=m.wParam)return;
            tap=0;
            if(!first || !ensureReady(focus)){
                clearQueued();return;
            }
            m=firstDown;
            m.message=WM_KEYUP;
            m.lParam=(m.lParam&0x01ff0000L)|0xc0000001u;
            finishedMask|=keyBit(first);
            released(first);
            return;
        }
        if(m.hwnd==control && m.message==toolWake){
            if(!wake || m.wParam!=wake)return;
            wake=0;
            deliverFront(m);
            return;
        }
        if(m.message==WM_MOUSEMOVE && waitingSelection && count==1 && m.hwnd==focus){
            // End the grace period when the user starts pointing with the
            // new tool. Do not modify, delay or replay the mouse message.
            const auto& down=at(0).down;
            if((m.pt.x!=down.pt.x || m.pt.y!=down.pt.y) && ensureReady(focus) &&
               !schedule(true))clearQueued();
            return;
        }
        if(m.message!=WM_KEYDOWN && m.message!=WM_KEYUP)return;
        const bool press=m.message==WM_KEYDOWN;
        const auto key=m.wParam;
        if(!overlapToolKey(key)){if(press)breakSequence();return;}
        const bool repeat=press && (m.lParam&(1LL<<30));
        if(finishedMask&keyBit(key)){
            if(!repeat)finishedMask&=~keyBit(key);
            if(!press || repeat){
                if(plain(m.hwnd)){
                    // An older held key can repeat while PS is still
                    // pulling a multi-tool chord from its queue. Keep the
                    // original deadline base so repeats cannot defer it
                    // indefinitely or promote the older key.
                    if(repeat && waitingSelection && focus==m.hwnd && count==1 &&
                       at(0).rollover && at(0).down.wParam!=key)at(0).olderRepeat=true;
                    m={};
                }
                return;
            }
        }
        if(focus && focus!=m.hwnd)breakSequence();
        // A queued physical MSG may be older than a refreshed wake timestamp.
        if(first && !tap && !count && LONG(m.time-start)>2000){
            if(GetKeyState(int(first))&0x8000)start=m.time;
            else clearQueued();
        }
        if(!press){
            if(first && key==first){
                if(firstDown.wParam==key)m.time=firstDown.time;
                released(key);
                return;
            }
            for(unsigned i=0;i<count;++i){
                auto& stroke=at(i);
                if(stroke.down.message==WM_KEYDOWN && stroke.down.wParam==key && !stroke.up.message){
                    if(ensureReady(focus)){
                        stroke.up=m;m={};
                        // Only a delivered W can starve WM_TIMER while PS
                        // leaves Object Selection. Outside that transition
                        // a quick up does not end the physical burst.
                        if(!i && count==1 && waitingSelection && stroke.rollover && leavingSelection(stroke.down)){
                            deliverFront(m);
                        }else if(!i && waitingSelection)selectionReady();
                    }
                    else clearQueued();
                    return;
                }
            }
            unmarkHeld(key);
            return;
        }
        if(repeat){
            bool waiting=false;
            for(unsigned i=0;i<count;++i)if(at(i).down.wParam==key)waiting=true;
            if((count || tap) && (key==first || waiting) && ensureReady(focus))m={};
            else if(first && key==first && !count)start=m.time;
            return;
        }
        if(ensureReady(m.hwnd)){
            const bool superseding=waitingSelection || (wake && !first && count==1 &&
                at(0).down.message==WM_KEYDOWN && (at(0).burst || leavingSelection(at(0).down)));
            const bool rollover=superseding && (!at(0).up.message || at(0).rollover);
            if(superseding){
                // Neither edge has reached Photoshop. Discard only this
                // undelivered stroke, never a release owed for a real down.
                if(!at(0).up.message)finishedMask|=keyBit(at(0).down.wParam);
                clearQueued();
            }
            if(!first && !count){
                first=findOtherHeld(key);
                if(first){focus=m.hwnd;start=m.time;}
            }
            if(count || (first && key!=first)){
                MSG replacement{};
                // A new key arriving between wakes can deliver the pending
                // release immediately. The existing wake drains the next pair.
                if(!first && at(0).down.message==WM_KEYUP){
                    replacement=at(0).down;
                    unmarkHeld(replacement.wParam);pop();
                }
                if(count==capacity)return; // Preserve already owned pairs.
                at(count++)={m,{}};
                if(first)finishAsTap();
                m=replacement;
                return;
            }
            clearQueued();
            const bool departing=leavingSelection(m);
            // Photoshop may block the queue while changing tools. Give the
            // first physical key the same short grace as subsequent keys so
            // it cannot displace the last one after a slow change. Commands
            // posted without a scan code retain their timing.
            const bool physical=(m.lParam&0x00ff0000L)!=0;
            const bool burst=physical && (superseding || (key!='W' && !departing));
            if(key=='W' || burst || departing){
                focus=m.hwnd;at(count++)={m,{},GetTickCount(),burst,physical && rollover};
                if(schedule()){m={};return;}
                clearQueued();
            }
            m.time=GetTickCount();
            beginStroke(m);
            return;
        }
        breakSequence();
        if(plain(m.hwnd)){focus=m.hwnd;first=key;start=m.time;markHeld(key);}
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
// PS can select a different layer without releasing its numeric edit. Move
// focus on the PS thread before it dispatches that list click. Leave the
// actual mouse message and Tab navigation inside fields untouched.
static void finishLayerNumberOnClick(const MSG& m) {
    if(m.message!=WM_LBUTTONDOWN || !control || !frameHost || !m.hwnd ||
       GetPropW(frameHost,tabLayerClickProp)!=frameHost ||
       reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,frameOwnerProp))!=ownerId ||
       !tabWorkspaceForeground(GetForegroundWindow()) || canvasTextEditing || entryPending ||
       compositionActive || candidateLists || frameKeyOwned || GetCapture() || changing)return;
    const HWND edit=GetFocus();
    if(!edit || GetParent(edit)!=m.hwnd || GetWindowThreadProcessId(m.hwnd,nullptr)!=GetCurrentThreadId())return;
    wchar_t name[16]{};
    if(!GetClassNameW(edit,name,16) || wcscmp(name,L"Edit") || !frameLayerList(m.hwnd))return;
    const int id=GetDlgCtrlID(edit);
    if(id!=6093 && id!=6097 && id!=6092 && id!=6037 && id!=6038)return;
    if(GetDlgItem(m.hwnd,id)!=edit || !IsWindowEnabled(m.hwnd) || WindowFromPoint(m.pt)!=m.hwnd)return;
    // Only the row area, excluding the fill strip and footer buttons.
    HWND bar=GetDlgItem(m.hwnd,6098);
    if(!bar)bar=GetDlgItem(m.hwnd,6094);
    if(!bar)bar=GetDlgItem(m.hwnd,6039);
    RECT rows{};
    if(!bar || !GetWindowRect(bar,&rows) || m.pt.y<rows.top || m.pt.y>=rows.bottom || compositionBusy(edit))return;
    for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL})
        if(GetKeyState(vk)&0x8000)return;
    if(GetFocus()==edit && tabWorkspaceForeground(GetForegroundWindow()))SetFocus(m.hwnd);
}
// Wait for non-input approval of the list after PS commits the focused
// edit. Never replay Tab or inject Enter into a subsequent window.
static HWND tabLayerTarget=nullptr;
static ULONGLONG tabLayerTick=0,tabLayerEpoch=0,tabRequestId=0;
static std::uint64_t tabLayerDelegation=0;
static POINT tabLayerPoint{};
// Only this PS thread writes these properties. Clear the commit marker before
// updating the payload so a late reader cannot join two different presses.
static bool postTab(HWND focus,POINT pt,ULONGLONG tick,bool layer,std::uint64_t delegationId=0,TabRoute route=TabQueue){
    const auto id=++tabRequestId;
    const auto token=reinterpret_cast<HANDLE>(ULONG_PTR(id));
    RemovePropW(control,tabPressIdProp);
    if(!SetPropW(control,tabRouteProp,reinterpret_cast<HANDLE>(ULONG_PTR(route))))return false;
    if(delegationId) {
        if(!SetPropW(control,tabPressDelegationProp,reinterpret_cast<HANDLE>(ULONG_PTR(delegationId))))return false;
    } else RemovePropW(control,tabPressDelegationProp);
    if(!SetPropW(control,tabPressFocusProp,focus) ||
       !SetPropW(control,tabPressEpochProp,reinterpret_cast<HANDLE>(frameInputEpoch)) ||
       !SetPropW(control,tabPressXProp,tabCoordinate(pt.x)) ||
       !SetPropW(control,tabPressYProp,tabCoordinate(pt.y)) ||
       !SetPropW(control,tabPressTimeProp,reinterpret_cast<HANDLE>(tick)) ||
       !SetPropW(control,tabFallbackTickProp,reinterpret_cast<HANDLE>(GetTickCount64())) ||
       (layer && !SetPropW(control,tabLayerTickProp,token)) ||
       !SetPropW(control,tabPressIdProp,token))return false;
    return PostMessageW(frameHost,tabFallbackMessage,WPARAM(id),reinterpret_cast<LPARAM>(control))!=FALSE;
}
static void cancelLayerTab(){
    if(tabLayerTarget && control)KillTimer(control,3);
    tabLayerTarget=nullptr;tabLayerTick=tabLayerEpoch=0;tabLayerDelegation=0;
}
static bool layerTabEnabled(){
    const auto hostState=readTabHostState(tabHostView);
    const bool hostLayer=hostState.valid && (hostState.flags&TabHostLayerMapped) &&
        (!hostState.activeRoot || hostState.activeRoot==reinterpret_cast<std::uint64_t>(root));
    return frameHost && control && (GetPropW(frameHost,tabLayerClickProp)==frameHost || hostLayer) &&
        reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,frameOwnerProp))==ownerId &&
        tabWorkspaceForeground(GetForegroundWindow()) && !canvasTextEditing && !entryPending &&
        !compositionActive && !candidateLists && !changing && !frameKeyOwned && !GetCapture();
}
static void dispatchLayerTab(){
    HWND panel=tabLayerTarget;
    if(!panel)return;
    const bool armed=(tabLayerDelegation!=0) ||
        (frameHost && reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,tabPreparedTickProp))==tabLayerTick);
    if(GetTickCount64()-tabLayerTick>(armed?tabQueueDeadlineMs:tabLayerDeadlineMs) || frameInputEpoch!=tabLayerEpoch ||
       !layerTabEnabled() || GetFocus()!=panel ||
       !IsWindowEnabled(panel) || !frameLayerList(panel)){
        cancelLayerTab();return;
    }
    if(!tabLayerDelegation && GetPropW(frameHost,tabFallbackFocusProp)!=panel)return;
    bool allowed=false;
    if(!frameNonInput(&allowed,true) || !allowed)return;
    // PostMessage failure means no message was queued. Only retry the
    // notification in that case, never repeat SetFocus or the original key.
    if(tabLayerTarget==panel && frameInputEpoch==tabLayerEpoch && GetFocus()==panel &&
       postTab(panel,tabLayerPoint,tabLayerTick,true,tabLayerDelegation))cancelLayerTab();
}
static bool finishLayerEditOnTab(HWND edit,ULONGLONG tick,POINT pt,std::uint64_t delegationId=0){
    wchar_t name[16]{};
    if(!GetClassNameW(edit,name,16) || wcscmp(name,L"Edit") || !layerTabEnabled() ||
       !IsWindowVisible(edit) || !IsWindowEnabled(edit) ||
       GetWindowThreadProcessId(edit,nullptr)!=GetCurrentThreadId())return false;
    const HWND panel=GetParent(edit);
    if(!panel || !frameLayerList(panel) || !IsWindowEnabled(panel))return false;
    const int id=GetDlgCtrlID(edit);
    const bool numeric=id==6093 || id==6097 || id==6092 || id==6037 || id==6038;
    // Inline rename has a transient id. Exclude the search strip and combo boxes.
    HWND bar=GetDlgItem(panel,6098);
    if(!bar)bar=GetDlgItem(panel,6094);
    if(!bar)bar=GetDlgItem(panel,6039);
    RECT rows{},field{};
    if(!bar || !GetWindowRect(bar,&rows) || !GetWindowRect(edit,&field) ||
       (numeric ? GetDlgItem(panel,id)!=edit : field.top<rows.top || field.bottom>rows.bottom) ||
       compositionBusy(edit) || GetFocus()!=edit)return false;
    SetFocus(panel);
    if(GetFocus()!=panel || !layerTabEnabled() || !SetTimer(control,3,12,nullptr))return true;
    tabLayerTarget=panel;tabLayerTick=tick;tabLayerEpoch=frameInputEpoch;tabLayerPoint=pt;tabLayerDelegation=delegationId;
    dispatchLayerTab();
    return true;
}
// A secondary thread must not modify the main thread's press properties.
// Give the main thread a single-use receipt, never a synthetic keystroke.
static constexpr UINT secondaryTabMessage=WM_APP+87;
struct SecondaryTab {
    HWND host=nullptr,ctrl=nullptr,focus=nullptr;
    POINT pt{};
    DWORD time=0;
    ULONG_PTR epoch=0;
};
static SRWLOCK secondaryLock=SRWLOCK_INIT;
static SecondaryTab secondaryPress;
static bool tabHostOwnsFocus(const TabHostState& state, HWND workspace, HWND focus){
    return state.valid && (state.flags&TabHostGuardActive) && (state.flags&TabHostAllowRecover) &&
        !(state.flags&TabHostInputActive) && workspace && focus &&
        state.activeRoot==reinterpret_cast<ULONG_PTR>(workspace) &&
        state.fallbackFocus==reinterpret_cast<ULONG_PTR>(focus);
}
static void forwardSecondaryTab(HWND window,DWORD time) {
    if(!TryAcquireSRWLockExclusive(&secondaryLock))return;
    const auto press=secondaryPress;
    if(press.time==time)secondaryPress={};
    ReleaseSRWLockExclusive(&secondaryLock);
    const auto tick=GetTickCount64();
    const auto age=DWORD(tick-time);
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!time || press.time!=time || age>250 || press.epoch!=frameInputEpoch ||
       press.ctrl!=window || window!=control || !frameHost || press.host!=frameHost ||
       GetPropW(frameHost,frameOwnerProp)!=reinterpret_cast<HANDLE>(ULONG_PTR(ownerId)) ||
       !tabWorkspaceForeground(GetForegroundWindow()) || !GetGUIThreadInfo(0,&info) ||
       info.hwndFocus!=press.focus || info.hwndCaret || info.hwndMenuOwner || info.hwndCapture ||
       info.hwndMoveSize || canvasTextEditing || entryPending || compositionActive || candidateLists ||
       !tabHostOwnsFocus(readTabHostState(tabHostView),root,press.focus))return;
    postTab(press.focus,press.pt,tick-age,false,0,TabSecondary);
}
// Secondary PS UI threads run a non-blocking guard against missed bare Tab
// so a floating palette/panel on another UI thread cannot leak Tab to PS's
// hide-all UI shortcut.
static bool takeSecondaryMissedTab(const MSG& message) {
    thread_local WPARAM secondaryTabHeld=0;
    if(!fallbackCandidate(message.wParam))return false;
    if(message.message==WM_KEYUP || message.message==WM_SYSKEYUP){
        if(secondaryTabHeld!=message.wParam)return false;
        secondaryTabHeld=0;
        return true;
    }
    if(message.message!=WM_KEYDOWN || !message.hwnd)return false;
    if(message.lParam&0x40000000L)return secondaryTabHeld==message.wParam;
    if(!TryAcquireSRWLockShared(&observationLock))return false;
    const auto channel=observationChannel;
    const auto hostState=readTabHostState(channel.tabHost);
    const auto tick=GetTickCount64();
    const auto decision=lookupKeyClaim(channel.claims,unsigned(message.wParam),message.time,tick);
    ReleaseSRWLockShared(&observationLock);
    if(!channel.ctrl || !channel.host || !hostState.valid || !(hostState.flags&TabHostGuardActive) ||
       message.wParam!=menuRoleKey(hostState.flags) ||
       (hostState.flags&TabHostInputActive) || !tabCanRecover(decision))return false;
    secondaryTabHeld=0;
    for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,int(comboRoleKey(hostState.flags))})
        if(vk!=int(message.wParam) && (GetKeyState(vk)&0x8000))return false;
    const HWND fg=GetForegroundWindow();
    if(!fg)return false;
    DWORD fgPid=0;
    GetWindowThreadProcessId(fg,&fgPid);
    if(fgPid!=GetCurrentProcessId())return false;
    wchar_t fgClass[64]{};
    if(!GetClassNameW(fg,fgClass,64) || wcscmp(fgClass,L"#32770")==0 || wcscmp(fgClass,L"PSFloatC")==0 ||
       explicitInputClass(fgClass))return false;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(0,&info) || !info.hwndFocus || info.hwndCaret || info.hwndMenuOwner || info.hwndMoveSize ||
       info.hwndCapture || info.hwndFocus!=GetFocus() || info.hwndFocus!=message.hwnd)return false;
    wchar_t focusClass[64]{};
    if(!GetClassNameW(info.hwndFocus,focusClass,64) || explicitInputClass(focusClass))return false;
    const HWND workspace=GetAncestor(fg,GA_ROOTOWNER);
    if(!tabHostOwnsFocus(hostState,workspace,info.hwndFocus) ||
       GetPropW(channel.ctrl,frameRootProp)!=workspace || GetPropW(channel.ctrl,frameHostProp)!=channel.host ||
       !message.time || DWORD(tick-message.time)>250)return false;
    const auto epoch=reinterpret_cast<ULONG_PTR>(GetPropW(channel.ctrl,frameCurrentProp));
    if(!epoch || !TryAcquireSRWLockExclusive(&secondaryLock))return false;
    secondaryPress={channel.host,channel.ctrl,info.hwndFocus,message.pt,message.time,epoch};
    ReleaseSRWLockExclusive(&secondaryLock);
    secondaryTabHeld=PostMessageW(channel.ctrl,secondaryTabMessage,message.time,0)?message.wParam:0;
    return secondaryTabHeld;
}
// A missed bare Tab hides the toolbar as well as the palettes. Shift+Tab
// restores only the palettes. Stop the original message before PS handles it.
static bool takeMissedTab(const MSG& message,bool keyboard=false) {
    const auto key=message.wParam;
    if(!fallbackCandidate(key))return false;
    if(message.message==WM_KEYUP || message.message==WM_SYSKEYUP){
        if(comboHeld==key){comboHeld=0;return true;}
        if(key!=fallbackKey)return false;
        const bool owned=tabFallbackHeld;
        tabFallbackHeld=false;
        return owned;
    }
    if(message.message!=WM_KEYDOWN && message.message!=WM_SYSKEYDOWN)return false;
    if(message.lParam&0x40000000L)return (tabFallbackHeld && key==fallbackKey) || key==comboHeld;
    if(comboHeld==key)comboHeld=0;
    if(key==fallbackKey)tabFallbackHeld=false;
    if(message.message==WM_SYSKEYDOWN)return false;
    const auto tick=GetTickCount64();
    if(!capsClaimView || !tabHostView)keyClaimedRecently(unsigned(key),tick,message.time,true);
    const auto hostState=readTabHostState(tabHostView);
    if(tabHostView && !hostState.valid)return false;
    const bool prefixOnly=key!=menuRoleKey(hostState.flags);
    if(prefixOnly && (!(hostState.flags&TabHostPrefixActive) || key!=comboRoleKey(hostState.flags)))return false;
    if(!prefixOnly)fallbackKey=key;
    const HWND fg=GetForegroundWindow();
    const HWND focus=GetFocus();
    if(!frameHost || !control || !tabFallbackMessage || !message.hwnd ||
       (!tabWorkspaceForeground(fg) && !menuReturning()) || !focus ||
       (focus!=message.hwnd && !IsChild(message.hwnd,focus) && !IsChild(focus,message.hwnd)) ||
       reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,frameOwnerProp))!=ownerId)return false;
    for(int vk:{VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,int(comboRoleKey(hostState.flags))})
        if(int(key)!=vk && (GetKeyState(vk)&0x8000))return false;
    const auto hostDelegation=readTabDelegation(tabHostView);
    const bool rootMatches=!hostState.activeRoot || hostState.activeRoot==reinterpret_cast<std::uint64_t>(root);
    const bool hostGuard=hostState.valid && (hostState.flags&TabHostGuardActive) && rootMatches;
    const bool hostMapped=hostState.valid && (hostState.flags&TabHostMapped) && rootMatches;
    const bool hostLayer=hostState.valid && (hostState.flags&TabHostLayerMapped) && rootMatches;
    const bool mapped=(GetPropW(frameHost,tabLayerClickProp)==frameHost) || hostLayer;
    const bool guardActive=hostState.valid?hostGuard:mapped;
    // The mapping is not authority to take text or an IME candidate.
    if(canvasTextEditing || entryPending || compositionActive || candidateLists || compositionBusy(focus))return false;
    const DWORD age=DWORD(tick-message.time);
    if(prefixOnly){
        // A missed prefix must not toggle PS palettes or run a tool. Never
        // replay an action on its behalf or take a native edit/navigation key.
        if((hostState.flags&TabHostInputActive) || !workspaceSurface(focus) || !tabHostOwnsFocus(hostState,root,focus) ||
           !hostGuard || !capsClaimView || !message.time || (GetKeyState(VK_SHIFT)&0x8000) ||
           !tabCanRecover(lookupKeyClaim(capsClaimView,unsigned(key),message.time,tick,true)))return false;
        comboHeld=key;
        return true;
    }
    if(GetKeyState(VK_SHIFT)&0x8000){
        if(key!=VK_TAB)return false;
        // The LL hook may be the very component that missed Tab. Observe the
        // native chord on dequeue without taking either half from Photoshop.
        bool allowed=false;
        if(!keyboard && message.time && age<=250 && hostGuard && hostMapped && capsClaimView &&
           !(hostState.flags&TabHostInputActive) && workspaceSurface(focus) &&
           tabWorkspaceForeground(fg) && (tabHostOwnsFocus(hostState,root,focus) ||
           (frameNonInput(&allowed,true) && allowed))){
            const auto claim=lookupKeyClaim(capsClaimView,VK_TAB,message.time,tick);
            if(claim==TabNativeChord || tabCanRecover(claim))
                postTab(focus,message.pt,tick-age,false,0,TabChromeOnly);
        }
        return false;
    }
    const bool delayed=age>250;
    std::uint64_t matchedDelegation=0;
    if(key==VK_TAB && hostDelegation.valid && hostDelegation.id!=0 &&
       hostDelegation.root==reinterpret_cast<std::uint64_t>(root) &&
       (hostDelegation.edit==reinterpret_cast<std::uint64_t>(focus) ||
        hostDelegation.panel==reinterpret_cast<std::uint64_t>(GetParent(focus))) &&
       tick>=hostDelegation.tickMs && tick-hostDelegation.tickMs<=tabQueueDeadlineMs) {
        const auto msgDelta=static_cast<std::int32_t>(message.time-hostDelegation.msgTime);
        if(!hostDelegation.msgTime || !message.time ||
           (msgDelta>=-2 && msgDelta<=static_cast<std::int32_t>(tabQueueDeadlineMs))) {
            matchedDelegation=hostDelegation.id;
        }
    }
    wchar_t name[64]{};
    const bool isInputClass=!GetClassNameW(focus,name,64) || explicitInputClass(name);
    if(keyboard && (isInputClass || !tabHostOwnsFocus(hostState,root,focus) ||
        !workspaceSurface(focus) || age>250))return false;
    if(!tick || age>=tick || !message.time)return false;
    if(age>tabQueueDeadlineMs){
        const auto decision=lookupKeyClaim(capsClaimView,unsigned(key),message.time,tick,true);
        return tabFallbackHeld=guardActive && !isInputClass && workspaceSurface(focus) &&
            !(hostState.flags&TabHostInputActive) && decision!=TabNativeInput &&
            decision!=TabNativeChord && decision!=TabChromeAnnounced;
    }
    // PS can spend more than 250 ms applying the preceding digits. Only
    // extend an exact passed down still armed by the hook for this parent.
    const bool legacyDelayedArmed=mapped && message.time &&
        reinterpret_cast<ULONG_PTR>(GetPropW(frameHost,tabPreparedTickProp))==tick-age &&
        GetPropW(frameHost,tabFallbackFocusProp)==GetParent(focus);
    const auto decision=lookupKeyClaim(capsClaimView,unsigned(key),message.time,tick,delayed);
    if(decision==TabNativeChord || decision==TabChromeAnnounced)return false;
    const auto route=keyboard?TabKeyboard:decision==TabRecheck?TabReclassified:TabQueue;
    const bool approved=tabHostOwnsFocus(hostState,root,focus) && workspaceSurface(focus);
    if(delayed && !matchedDelegation && !(legacyDelayedArmed && decision==2)){
        // Never reinterpret a late edit as a workspace shortcut. The host
        // checks the original press against later input, not just post time.
        // A late Tab delegated to a Layers field must never advance or
        // commit a different value. Outside that list, preserve native Tab.
        if(isInputClass)return tabFallbackHeld=mapped && frameLayerList(GetParent(focus));
        if(decision==TabNativeInput || (hostState.flags&TabHostInputActive))return false;
        bool allowed=false;
        if(tabCanRecover(decision) && capsClaimView && message.time && hostMapped && hostGuard &&
           hostState.activeRoot==reinterpret_cast<std::uint64_t>(root) &&
           (approved || (frameNonInput(&allowed,true) && allowed)))
            postTab(focus,message.pt,tick-age,false,0,route);
        return tabFallbackHeld=guardActive && workspaceSurface(focus);
    }
    // The low-level hook deliberately passes Edit messages to this thread.
    // A consumed key (1) must never commit a second time.
    if(key==VK_TAB && !keyboard && (matchedDelegation || (mapped && capsClaimView)) && decision!=TabConsumed &&
       finishLayerEditOnTab(focus,matchedDelegation?hostDelegation.tickMs:(tick-age),message.pt,matchedDelegation))
        return tabFallbackHeld=true;
    if(decision==TabConsumed)return tabFallbackHeld=true;
    if(isInputClass)return false;
    if(!tabCanRecover(decision) || (hostState.flags&TabHostInputActive))return false;
    GUITHREADINFO gui{};gui.cbSize=sizeof(gui);
    if(!GetGUIThreadInfo(GetCurrentThreadId(),&gui) || gui.hwndFocus!=focus ||
       gui.hwndCaret || gui.hwndMenuOwner || gui.hwndMoveSize || gui.hwndCapture)return false;
    if(!capsClaimView)return tabFallbackHeld=guardActive && workspaceSurface(focus);
    // A verified workspace can independently correct an uncertain LL pass.
    // With IME protection disabled require the exact host-approved focus.
    if(!focusPolicy && !approved)return false;
    bool allowed=false;
    const bool nonInput=approved || (frameNonInput(&allowed,true) && allowed && !compositionActive && !candidateLists);
    const bool hostApproved=(GetPropW(frameHost,tabFallbackFocusProp)==focus) ||
        (hostState.valid && (hostState.flags&TabHostAllowRecover) && rootMatches &&
         (!hostState.fallbackFocus || hostState.fallbackFocus==reinterpret_cast<std::uint64_t>(focus)));
    if(hostApproved && nonInput) {
        tabFallbackHeld=true;
        postTab(focus,message.pt,tick-age,false,0,route);
        return true;
    }
    if(guardActive && workspaceSurface(focus) && !compositionActive && !candidateLists) {
        tabFallbackHeld=true;
        if(nonInput && hostMapped) {
            postTab(focus,message.pt,tick-age,false,0,route);
        } else {
            observeMissedKey(message,true);
        }
        return true;
    }
    return false;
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
    if(host && host==frameHost && GetPropW(control,frameHostProp)==host &&
       GetPropW(control,tabEditHostProp)==host && GetPropW(control,frameRootProp)==root &&
       reinterpret_cast<ULONG_PTR>(GetPropW(host,frameOwnerProp))==ownerId){
        if(!capsClaimView || !tabHostView)openCapsClaimView();
        if(!psInputView)openPsInputView();
        return true;
    }
    cancelLayerTab();
    tabFallbackHeld=false;
    RemovePropW(control,tabEditHostProp);
    if(!host){frameEnd(true);closeCapsClaimView();frameHost=nullptr;RemovePropW(control,frameHostProp);return true;}
    wchar_t name[64]{};GetClassNameW(host,name,64);
    if(wcscmp(name,frameEndpointClass)!=0 || reinterpret_cast<ULONG_PTR>(GetPropW(host,frameOwnerProp))!=ownerId)return false;
    frameBeginMessage=RegisterWindowMessageW(frameBeginName);frameCommitMessage=RegisterWindowMessageW(frameCommitName);frameRestoreMessage=RegisterWindowMessageW(frameRestoreName);frameReleaseMessage=RegisterWindowMessageW(frameReleaseName);
    capsMissedMessage=RegisterWindowMessageW(capsMissedName);
    keyMissedMessage=RegisterWindowMessageW(keyMissedName);
    tabFallbackMessage=RegisterWindowMessageW(tabFallbackName);
    if(!frameBeginMessage || !frameCommitMessage || !frameRestoreMessage)return false;
    if(tabFallbackMessage)SetPropW(control,tabEditHostProp,host);
    frameHost=host;openCapsClaimView();if(!psInputView)openPsInputView();SetPropW(control,frameRootProp,root);SetPropW(control,frameHostProp,host);SetPropW(control,frameCurrentProp,reinterpret_cast<HANDLE>(frameInputEpoch));return true;
}
