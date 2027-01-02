// Runs only in the verified PS UI thread. The rotation path reads only the
// toolbar caption and its angle, never document text.
#include <windows.h>
#include "GradientNavigation.h"
#include <imm.h>
#include <tlhelp32.h>
#include "InputContextTsf.h"
#include <initializer_list>

static const wchar_t* controlClass=L"PhotoshopMenu.InputContext.v1";
static const wchar_t* controlProperty=L"PhotoshopMenu.InputContext.Window.v1";
static const wchar_t* nonceProperty=L"PhotoshopMenu.InputContext.Nonce.v1";
static const wchar_t* ownerProperty=L"PhotoshopMenu.InputContext.Owner.v1";
static const wchar_t* revisionProperty=L"PhotoshopMenu.InputContext.Revision.v1";
static const wchar_t* policyTickProperty=L"PhotoshopMenu.InputContext.PolicyTick.v1";
static constexpr UINT contextChangedMessage=WM_APP+51;
static UINT attachMessage=0,controlMessage=0;
static HMODULE module=nullptr;
static HWND control=nullptr,root=nullptr,disabledWindow=nullptr;
static HIMC originalContext=nullptr;
static HANDLE owner=nullptr;
static DWORD ownerId=0;
static ULONG_PTR nonce=0;
static ULONGLONG deadline=0;
static bool restoreFailed=false,changing=false,contextChangeQueued=false;
static bool restored=false;
static ULONG_PTR revision=1;
static InputContextTsf tsf;
static bool menuHandoff=false;
#ifdef INPUT_CONTEXT_SELF_TEST
static bool testTrace=false;
#endif
static HANDLE menuProcess=nullptr;
static DWORD menuPid=0;

// Canvas text editing: clicking the PS canvas with a type tool, double-clicking
// any text, or pressing Enter on a selected text layer enters text editing
// without a focus change. The queue hook restores the canvas HIMC before PS
// processes that message; Esc/Ctrl+Enter post a disable that runs after PS has
// handled the key. Background UXP evidence only corrects a missed entry/exit.
static const wchar_t* canvasEntryTickProperty=L"PhotoshopMenu.InputContext.Canvas.EntryTick.v1";
static const wchar_t* canvasEntryTriggerProperty=L"PhotoshopMenu.InputContext.Canvas.EntryTrigger.v1";
static const wchar_t* canvasExitTickProperty=L"PhotoshopMenu.InputContext.Canvas.ExitTick.v1";
static const wchar_t* canvasExitTriggerProperty=L"PhotoshopMenu.InputContext.Canvas.ExitTrigger.v1";
static const wchar_t* canvasEpochProperty=L"PhotoshopMenu.InputContext.Canvas.Epoch.v1";
static const wchar_t* canvasCorrectionsProperty=L"PhotoshopMenu.InputContext.Canvas.Corrections.v1";
static const wchar_t* policyTraceCountProperty=L"PhotoshopMenu.InputContext.PolicyTrace.Count.v1";
enum CanvasTrigger : DWORD {
    CanvasNone=0,CanvasClickText=1,CanvasDoubleClick=2,CanvasEnterText=3,
    CanvasCorrectionEnter=4,CanvasEsc=5,CanvasCtrlEnter=6,CanvasNumpadEnter=7,
    CanvasCorrectionExit=8,CanvasTimeoutExit=9,CanvasFocusLeave=10
};
static ULONGLONG toolIntentWallMs=0;
static bool canvasTextEditing=false,typeToolActive=false,typeToolKnown=false;
static bool compositionActive=false,entryPending=false;
static ULONGLONG compositionTick=0;
static HWND canvasEditChild=nullptr,canvasEntryWindow=nullptr;
static DWORD candidateLists=0;
static bool traceFirstToolKey=false;
static ULONGLONG canvasEntryTick=0,canvasEntryWallMs=0,canvasExitTick=0,canvasExitWallMs=0;
static DWORD canvasEntryTrigger=CanvasNone,canvasExitTrigger=CanvasNone;
static DWORD canvasEpoch=1,canvasCorrections=0;
static constexpr int traceCapacity=20;
static ULONGLONG policyTrace[traceCapacity]{};
static unsigned policyTraceCount=0,restoreRetries=0;
static bool forcedRecheck=false;
#ifdef INPUT_CONTEXT_SELF_TEST
static int testCtrlHeld=-1,testAltHeld=-1;
#endif

// Focus policy: the PS UI thread synchronously detaches the IME context of the
// verified non-input focus target (root window or its PSViewC canvas) in the
// WM_SETFOCUS callback. Every other focus target restores the saved association
// before its own window procedure runs. A short save list keeps the original
// HIMC per window; associations PS has replaced itself are never overwritten.
enum PolicyReason : DWORD {
    PolicyNone=0,PolicyDisableRoot=1,PolicyDisableView=2,PolicyRestoreOther=3,
    PolicyRestoreForeground=4,PolicyReapplyLanguage=5,PolicyRestoreOwner=6,
    PolicyOff=7,PolicyReapplyDrift=8,PolicyEnable=9,PolicyWindowGone=10,
    PolicyRestoreCanvasText=11,PolicyDisableCanvasExit=12,PolicyCorrectionEnter=13,
    PolicyCorrectionExit=14,PolicyCanvasFocus=15,PolicyActivateCanvas=16
};
enum PolicyTraceAction : DWORD {TraceDisable=1,TraceRestore=2,TraceEnable=3,TraceOff=4,TraceCorrection=5,TraceCanvasEnter=6,TraceCanvasExit=7,
    TraceComposition=8,TraceFirstToolKey=9,TraceProfile=10};
struct FocusEntry { HWND window=nullptr; HIMC context=nullptr; ULONGLONG used=0; };
static constexpr int focusCapacity=64;
static FocusEntry focusEntries[focusCapacity];
static int focusCount=0;
static bool focusPolicy=false,policyRestoreFailed=false;
static bool policyTsf=false;
static DWORD policyReason=0;
static ULONGLONG policyTick=0;

static bool ownMenu(HWND window) {
    if(!window || !owner)return false;
    window=GetAncestor(window,GA_ROOTOWNER);
    wchar_t name[64]{};GetClassNameW(window,name,64);
    if(!GradientNavigation::editorClass(name) || WaitForSingleObject(owner,0)!=WAIT_TIMEOUT)return false;
    DWORD pid=0;GetWindowThreadProcessId(window,&pid);
    if(menuProcess && menuPid==pid && WaitForSingleObject(menuProcess,0)==WAIT_TIMEOUT)return true;
    if(menuProcess){CloseHandle(menuProcess);menuProcess=nullptr;menuPid=0;}
    const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot==INVALID_HANDLE_VALUE)return false;
    PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);bool valid=false;
    for(BOOL found=Process32FirstW(snapshot,&entry);found;found=Process32NextW(snapshot,&entry))
        if(entry.th32ProcessID==pid){
            valid=entry.th32ParentProcessID==ownerId && (
                _wcsicmp(entry.szExeFile,L"MenuHost.exe")==0 ||
                _wcsicmp(entry.szExeFile,L"151500px-menu.exe")==0 ||
                _wcsicmp(entry.szExeFile,L"PhotoshopMenu.exe")==0);
            break;
        }
    CloseHandle(snapshot);if(!valid)return false;
    const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
    FILETIME created{},exited{},kernel{},user{},ownerCreated{};
    if(!process)return false;
    valid=GetProcessTimes(process,&created,&exited,&kernel,&user) && GetProcessTimes(owner,&ownerCreated,&exited,&kernel,&user) &&
        CompareFileTime(&created,&ownerCreated)>=0 && WaitForSingleObject(process,0)==WAIT_TIMEOUT;
    if(!valid){CloseHandle(process);return false;}
    menuProcess=process;menuPid=pid;return true;
}
static bool ownMenuThread(DWORD thread) {
    bool found=false;
    if(thread)EnumThreadWindows(thread,[](HWND window,LPARAM data)->BOOL{
        if(!ownMenu(window))return TRUE;
        *reinterpret_cast<bool*>(data)=true;return FALSE;
    },reinterpret_cast<LPARAM>(&found));
    return found;
}
static bool menuReturning() {
    const auto window=GetForegroundWindow(),focus=GetFocus();
    return menuHandoff && (!window || window==root) && (!focus || focus==root || focus==disabledWindow);
}
static bool menuActive() {
    const auto window=GetForegroundWindow();
    return ownMenu(window) || (window==root && ownMenu(GetFocus()));
}

static void contextChanged() {
    // Defer mutation until the TSF notification callback has returned.
    if(!contextChangeQueued && control && (disabledWindow || focusPolicy)){
        contextChangeQueued=PostMessageW(control,contextChangedMessage,0,0)!=FALSE;
        if(!contextChangeQueued)SetTimer(control,2,16,nullptr);
    }
}

static void recheckAfterDispatch(){
    contextChanged();
    if(control && !forcedRecheck){forcedRecheck=SetTimer(control,2,16,nullptr)!=0;}
}

static HIMC associated(HWND window) {
    const auto context=ImmGetContext(window);
    if(context)ImmReleaseContext(window,context);
    return context;
}
static ULONGLONG wallMilliseconds() {
    FILETIME value{};
#ifdef INPUT_CONTEXT_SELF_TEST
    GetSystemTimeAsFileTime(&value);
#else
    GetSystemTimePreciseAsFileTime(&value);
#endif
    const ULONGLONG ticks=(static_cast<ULONGLONG>(value.dwHighDateTime)<<32)|value.dwLowDateTime;
    return ticks/10000ULL-11644473600000ULL;
}
static unsigned windowKind(HWND window) {
    if(!window)return 0;
    if(window==root)return 1;
    wchar_t name[64]{};GetClassNameW(window,name,64);
    if(wcscmp(name,L"PSViewC")==0)return 2;
    if(wcscmp(name,L"Edit")==0)return 3;
    if(wcscmp(name,L"PSFloatC")==0)return 4;
    return 5;
}
static void recordPolicyTrace(DWORD action,DWORD reason,HWND window) {
    const ULONGLONG tick=GetTickCount64();
    const ULONGLONG packed=((tick&0xffffffffffULL)<<24)|(ULONGLONG(windowKind(window)&0xf)<<20)|
        (ULONGLONG(reason&0xff)<<8)|(action&0xff);
    const unsigned index=policyTraceCount%traceCapacity;
    policyTrace[index]=packed;++policyTraceCount;
    if(control) {
        wchar_t name[64]{};
        wsprintfW(name,L"PhotoshopMenu.InputContext.PolicyTrace.%u.v1",index);
        SetPropW(control,name,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(packed)));
        wchar_t className[96]{};
        const int length=window?GetClassNameW(window,className,96):0;
        DWORD classHash=0;
        for(int i=0;i<length;++i)classHash=(classHash*33)^className[i];
        const unsigned sinks=(tsf.watching()?1u:0u)|(tsf.profileCookie!=TF_INVALID_COOKIE?2u:0u)|
            (tsf.keyboardCookie!=TF_INVALID_COOKIE?4u:0u)|(tsf.openCookie!=TF_INVALID_COOKIE?8u:0u);
        const ULONGLONG details=1u|(ULONGLONG(tsf.state())<<1)|(ULONGLONG(sinks)<<3)|
            (ULONGLONG(tsf.openValue()+1)<<7)|(ULONGLONG(canvasTextEditing?canvasEntryTrigger:canvasExitTrigger)<<9)|
            (ULONGLONG(action==TraceComposition && reason==3)<<13)|(ULONGLONG(classHash)<<16)|
            (ULONGLONG(tsf.lostContexts&0xff)<<48);
        wsprintfW(name,L"PhotoshopMenu.InputContext.PolicyTraceDetail.%u.v1",index);
        SetPropW(control,name,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(details)));
        SetPropW(control,policyTraceCountProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(policyTraceCount)));
    }
}
static void publishPsInput();
static void publishCanvas() {
    if(!control)return;
    SetPropW(control,canvasEntryTickProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasEntryTick)));
    SetPropW(control,L"PhotoshopMenu.InputContext.Canvas.EntryWallMs.v1",reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasEntryWallMs)));
    SetPropW(control,canvasEntryTriggerProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasEntryTrigger)));
    SetPropW(control,canvasExitTickProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasExitTick)));
    SetPropW(control,canvasExitTriggerProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasExitTrigger)));
    SetPropW(control,canvasEpochProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasEpoch)));
    SetPropW(control,canvasCorrectionsProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(canvasCorrections)));
    publishPsInput();
}
static bool compositionBusy(HWND window) {
    if(!window)return false;
    const auto context=ImmGetContext(window);
    LONG length=IMM_ERROR_NODATA;bool candidatesIdle=true;
    if(context){
        length=ImmGetCompositionStringW(context,GCS_COMPSTR,nullptr,0);
        if(candidateLists){
            for(DWORD i=0;i<32;++i)if((candidateLists&(DWORD(1)<<i)) && ImmGetCandidateListW(context,i,nullptr,0)>0)candidatesIdle=false;
        }
        ImmReleaseContext(window,context);
        if(length>0)return true;
    }
    const auto status=InputContextTsf::composition();
    using Composition=InputContextTsf::Composition;
    if(compositionActive || candidateLists){
        if(GetTickCount64()-compositionTick<120 || !context || (length!=0 && length!=IMM_ERROR_NODATA) || !candidatesIdle || status!=Composition::Idle)return true;
        compositionActive=false;candidateLists=0;recordPolicyTrace(TraceComposition,3,window);
    }
    return status==Composition::Active || status==Composition::Unknown ||
        (canvasTextEditing && status==Composition::Unavailable && (!context || length==IMM_ERROR_GENERAL));
}
static void clearCanvasState(DWORD exitReason) {
    canvasEditChild=nullptr;canvasEntryWindow=nullptr;
    if(canvasTextEditing || entryPending) {
        canvasTextEditing=false;entryPending=false;
        canvasExitTick=GetTickCount64();canvasExitWallMs=wallMilliseconds();
        if(exitReason!=CanvasNone)canvasExitTrigger=exitReason;
        canvasEpoch=canvasEpoch==0xffffffff?1:canvasEpoch+1;
        publishCanvas();
    }
    compositionActive=false;
    candidateLists=0;
}
static void policyChanged(DWORD reason,HWND window=nullptr) {
    policyReason=reason;policyTick=GetTickCount64();
    if(control)SetPropW(control,policyTickProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(policyTick)));
    if(reason!=PolicyNone) {
        DWORD action=TraceDisable;
        if(reason==PolicyEnable)action=TraceEnable;
        else if(reason==PolicyOff||reason==PolicyRestoreOwner)action=TraceOff;
        else if(reason==PolicyRestoreOther||reason==PolicyRestoreForeground||reason==PolicyReapplyLanguage||reason==PolicyRestoreCanvasText)action=TraceRestore;
        else if(reason==PolicyCorrectionEnter||reason==PolicyCorrectionExit)action=TraceCorrection;
        recordPolicyTrace(action,reason,window);
    }
}
static bool frameLayerList(HWND window);
static bool explicitInputClass(const wchar_t* name) {
    return !name[0] || !_wcsicmp(name,L"Edit") || !_wcsnicmp(name,L"RichEdit",8) ||
        !_wcsnicmp(name,L"ComboBox",8) || !_wcsicmp(name,L"#32770") || !_wcsnicmp(name,L"Chrome_",7) ||
        !_wcsnicmp(name,L"CEF",3) || !_wcsnicmp(name,L"OWL.Edit",8) || !_wcsnicmp(name,L"OWL.Text",8);
}
static bool workspaceSurface(HWND window,bool canvasOnly=false) {
    if(!window || !root || !IsWindow(window))return false;
    DWORD pid=0;
    if(GetWindowThreadProcessId(window,&pid)!=GetCurrentThreadId() || pid!=GetCurrentProcessId() ||
       (window!=root && GetAncestor(window,GA_ROOTOWNER)!=root))return false;
    if(window==root)return !canvasOnly;
    bool known=false,document=false,palette=false;
    for(HWND node=window;node && node!=root;node=GetParent(node)){
        wchar_t name[96]{};GetClassNameW(node,name,96);
        if(explicitInputClass(name))return false;
        if(node==window){
            known=!wcscmp(name,L"PSViewC");
            if(!known && !canvasOnly){
                for(auto container:{L"OWL.Document",L"OWL.DocumentWindow",L"OWL.Dock",L"OWL.Palette",L"OWL.TabPane",
                    L"OWL.Toolbar",L"OWL.ControlBar",L"OWL.ApplicationBar"})if(!wcscmp(name,container)){known=true;break;}
            }
        }
        document|=!wcscmp(name,L"OWL.DocumentWindow");
        palette|=!wcscmp(name,L"OWL.Palette");
    }
    if(canvasOnly && palette)return false;
    return known && (GetAncestor(window,GA_ROOT)==root || document || palette);
}
static bool protectedFocus(HWND window) {
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    return workspaceSurface(window) && GetGUIThreadInfo(GetCurrentThreadId(),&info) &&
        (!info.hwndCaret || (info.hwndCaret!=window && !IsChild(window,info.hwndCaret)));
}
static int focusIndex(HWND window) {
    for(int i=0;i<focusCount;++i)if(focusEntries[i].window==window)return i;
    return -1;
}
static DWORD focusReason(HWND window);
static bool policyTsfForeground() {
    const auto front=GetForegroundWindow();
    if(front && (front==root || GetAncestor(front,GA_ROOTOWNER)==root))return true;
    return menuReturning() && GetFocus() && GetActiveWindow()==root;
}
static bool syncPolicyTsf(HWND window) {
    if(!policyTsfForeground() || GetFocus()!=window || changing)return false;
    if(tsf.currentDisabled())return true;
    changing=true;
    policyTsf=true;
    const bool ok=tsf.start() && tsf.state()!=InputContextTsf::State::NotDisabled;
    changing=false;
    return ok;
}
static bool restoreAssociation(const FocusEntry& entry) {
    if(!IsWindow(entry.window))return true;
    // If Photoshop already installed a new association it owns that choice.
    if(associated(entry.window) || !entry.context)return true;
    changing=true;
    SetLastError(ERROR_SUCCESS);ImmAssociateContext(entry.window,entry.context);
    const bool invalid=GetLastError()==ERROR_INVALID_HANDLE;
    bool ok=associated(entry.window)==entry.context;
    if(!ok && invalid && !associated(entry.window))
        ok=ImmAssociateContextEx(entry.window,nullptr,IACE_DEFAULT) && associated(entry.window);
    changing=false;return ok;
}
static bool disableFocus(HWND window,DWORD reason) {
    if(!focusPolicy || changing || !policyTsfForeground() || !protectedFocus(window))return false;
    const auto current=associated(window);
    auto index=focusIndex(window);
    if(index<0) {
        if(focusCount==focusCapacity){
            int oldest=0;
            for(int i=1;i<focusCount;++i)if(!IsWindow(focusEntries[i].window) || focusEntries[i].used<focusEntries[oldest].used)oldest=i;
            const auto entry=focusEntries[oldest];
            if(!restoreAssociation(entry))return false;
            focusEntries[oldest]=focusEntries[--focusCount];focusEntries[focusCount]={};
        }
        index=focusCount++;
        focusEntries[index].window=window;
        focusEntries[index].context=current;
    } else if(current && current!=focusEntries[index].context) {
        // PS reassociated while the same non-input window stayed focused; the
        // newest association is the one to restore on leaving that focus.
        focusEntries[index].context=current;
    }
    focusEntries[index].used=GetTickCount64();
    const bool tsfOk=syncPolicyTsf(window);
    if(!focusPolicy || !policyTsfForeground() || GetFocus()!=window)return false;
    if(current) {
        changing=true;ImmAssociateContext(window,nullptr);changing=false;
    }
    if(associated(window)) {
        index=focusIndex(window);
        if(index>=0){focusEntries[index]=focusEntries[--focusCount];focusEntries[focusCount]={};}
        changing=true;tsf.restoreContext();changing=false;
        policyRestoreFailed=true;
        return false;
    }
    policyChanged(reason,window);
    return tsfOk;
}
static bool restoreFocus(DWORD reason) {
    if(!focusCount && !tsf.context && (focusPolicy || !tsf.thread)){policyRestoreFailed=false;policyTsf=focusPolicy && tsf.thread;return true;}
    bool ok=true;
    if(policyTsf || tsf.thread){
        changing=true;
        ok=focusPolicy?tsf.restoreContext():tsf.restore();
        changing=false;
        if(ok)policyTsf=focusPolicy && tsf.thread;
    }
    int keep=0;FocusEntry next[focusCapacity]{};
    for(int i=focusCount-1;i>=0;--i) {
        const auto entry=focusEntries[i];
        focusEntries[i]={};
        if(!restoreAssociation(entry)){next[keep++]=entry;ok=false;}
    }
    focusCount=keep;
    for(int i=0;i<keep;++i)focusEntries[i]=next[i];
    policyRestoreFailed=!ok;
    if(ok)restoreRetries=0;
    policyChanged(reason);
    return ok;
}
static bool canvasTarget(HWND window) {
    return workspaceSurface(window,true) && !frameLayerList(window);
}
// Restore the canvas association synchronously, before PS handles the message
// that enters text editing. focusCount>0 means our policy currently owns it.
static bool canvasEntry(HWND target,DWORD trigger) {
    if(!focusPolicy || !policyTsfForeground() || !canvasTarget(target) || !focusCount)return false;
    if(canvasTextEditing)return true;
    restoreFocus(PolicyRestoreCanvasText);
    // Keep the IME open before Photoshop handles the click, even when the host
    // has not yet confirmed that it entered a modal text edit.
    canvasTextEditing=true;entryPending=true;canvasEntryWindow=target;
    canvasEntryTick=GetTickCount64();canvasEntryWallMs=wallMilliseconds();
    canvasEntryTrigger=trigger;compositionActive=false;candidateLists=0;traceFirstToolKey=false;
    canvasEpoch=canvasEpoch==0xffffffff?1:canvasEpoch+1;
    publishCanvas();
    recordPolicyTrace(TraceCanvasEnter,trigger,target);
    return true;
}
static void postCanvasExit(DWORD trigger) {
    if(!control)return;
    canvasExitTrigger=trigger;
    const ULONGLONG packed=(static_cast<ULONGLONG>(trigger&0xff)<<32)|(canvasEpoch&0xffffffff);
    PostMessageW(control,controlMessage,(nonce<<8)|7,static_cast<LPARAM>(packed));
}
// Runs after PS processed Esc/Ctrl+Enter. A new entry bumps the epoch, so a
// stale posted exit cannot disable a later editing round.
static void canvasExitApply(ULONGLONG epoch,DWORD trigger) {
    if(!focusPolicy || !canvasTextEditing || epoch!=canvasEpoch)return;
    const auto focus=GetFocus();
    if(!protectedFocus(focus)) {
        clearCanvasState(CanvasFocusLeave);
        return;
    }
    if(compositionBusy(focus))return;
    clearCanvasState(trigger);
    traceFirstToolKey=true;disableFocus(focus,PolicyDisableCanvasExit);
    contextChanged();recordPolicyTrace(TraceCanvasExit,trigger,focus);
}
static void confirmCanvasEntry(HWND focus,ULONGLONG stamp) {
    if(!entryPending || stamp<canvasEntryWallMs || !IsWindow(canvasEntryWindow) ||
       (focus!=canvasEntryWindow && (!canvasEditChild || focus!=canvasEditChild)))return;
    entryPending=false;
    publishCanvas();recordPolicyTrace(TraceCorrection,PolicyCorrectionEnter,focus);
}
// Background UXP correction, timestamped in Unix milliseconds so a late event
// from an earlier round cannot affect the current one.
static void canvasCorrect(bool enter,ULONGLONG stamp) {
    if(!focusPolicy)return;
    ++canvasCorrections;publishCanvas();
    if(enter) {
        if(stamp<=canvasExitWallMs || stamp<toolIntentWallMs || !policyTsfForeground())return;
        const auto focus=GetFocus();
        if(canvasTextEditing) {
            confirmCanvasEntry(focus,stamp);
            return;
        }
        if(!canvasTarget(focus))return;
        restoreFocus(PolicyCorrectionEnter);
        canvasTextEditing=true;entryPending=false;compositionActive=false;
        canvasEntryTick=GetTickCount64();canvasEntryWallMs=stamp;
        canvasEntryTrigger=CanvasCorrectionEnter;
        canvasEpoch=canvasEpoch==0xffffffff?1:canvasEpoch+1;
        publishCanvas();recordPolicyTrace(TraceCorrection,PolicyCorrectionEnter,focus);
        return;
    }
    if(!canvasTextEditing || stamp<canvasEntryWallMs)return;
    const auto focus=GetFocus();
    if(!protectedFocus(focus)){clearCanvasState(CanvasFocusLeave);return;}
    if(compositionBusy(focus))return;
    clearCanvasState(CanvasCorrectionExit);
    if(stamp>canvasExitWallMs)canvasExitWallMs=stamp;
    traceFirstToolKey=true;disableFocus(focus,PolicyCorrectionExit);
    contextChanged();recordPolicyTrace(TraceCorrection,PolicyCorrectionExit,focus);
}
static bool legacyImmOnly() {
    return originalContext && !tsf.context && !InputContextTsf::available();
}
static bool restore() {
    if(!disabledWindow)return true;
    changing=true;const bool tsfRestored=tsf.restore();changing=false;
    if(!tsfRestored){restoreFailed=true;return false;}
    if(!IsWindow(disabledWindow)){disabledWindow=nullptr;originalContext=nullptr;restored=true;return true;}
    const auto current=associated(disabledWindow);
    // Do not overwrite a context PS has already replaced itself.
    if(current && current!=originalContext){disabledWindow=nullptr;originalContext=nullptr;restored=true;return true;}
    changing=true;ImmAssociateContext(disabledWindow,originalContext);changing=false;
    if(associated(disabledWindow)!=originalContext){restoreFailed=true;return false;}
    disabledWindow=nullptr;originalContext=nullptr;restoreFailed=false;restored=true;menuHandoff=false;return true;
}
static bool foreground() {
    const auto window=GetForegroundWindow();
    return window?(GetAncestor(window,GA_ROOTOWNER)==root || window==root || ownMenu(window)):menuReturning();
}
static bool policyForeground() {
    const auto window=GetForegroundWindow();
    if(!window)return menuHandoff;
    return window==root || GetAncestor(window,GA_ROOTOWNER)==root || ownMenu(window);
}
static bool ownFocus(HWND window) {
    DWORD pid=0;
    return window && GetWindowThreadProcessId(window,&pid)==GetCurrentThreadId() && pid==GetCurrentProcessId() && GetFocus()==window;
}
static void verifyContext(DWORD reason=PolicyNone) {
    if(focusPolicy) {
        const auto focus=GetFocus();
        if(canvasTextEditing) {
            if(!policyTsfForeground() || !focus || focus==root || (canvasEditChild && focus==canvasEditChild) || canvasTarget(focus)) {
                // Keeping the canvas open is the whole point of this state; the
                // 100 ms watchdog must not detach it again mid-edit.
                if(focusCount || tsf.context)restoreFocus(PolicyRestoreCanvasText);
                return;
            }
            clearCanvasState(CanvasFocusLeave);
        }
        if(!protectedFocus(focus)) {
            if(focusCount || tsf.context)restoreFocus(PolicyRestoreOther);
            return;
        }
        if(!policyTsfForeground())return;
        if((focusIndex(focus)<0 || associated(focus)) && compositionBusy(focus))return;
        if(focusIndex(focus)<0 || associated(focus))
            disableFocus(focus,reason==PolicyNone?focusReason(focus):reason);
        else syncPolicyTsf(focus);
        // Live windows retain their saved association until explicitly restored.
        for(int i=focusCount-1;i>=0;--i) {
            const auto window=focusEntries[i].window;
            if(IsWindow(window))continue;
            focusEntries[i]=focusEntries[--focusCount];focusEntries[focusCount]={};
        }
        return;
    }
    if(disabledWindow && (associated(disabledWindow) || (tsf.state()==InputContextTsf::State::NotDisabled && !legacyImmOnly()))) {
        const bool immChanged=associated(disabledWindow)!=nullptr;
        const bool tsfChanged=!tsf.currentDisabled();
#ifdef INPUT_CONTEXT_SELF_TEST
        if(testTrace)std::fprintf(stderr,"restore: changed context associated=%p tsf_current=%d handoff=%d menu=%d foreground=%p focus=%p disabled=%p\n",associated(disabledWindow),tsf.currentDisabled(),int(menuHandoff),int(menuActive()),GetForegroundWindow(),GetFocus(),disabledWindow);
#endif
        const auto focus=GetFocus();
        if(!immChanged && tsfChanged && menuHandoff && foreground() && (focus==disabledWindow || focus==root)) {
            // IMM remains detached, so the non-input shortcut protection is
            // intact. Try to rebind TSF on the same PS focus after a menu or
            // activation round-trip; never restore only because TSF focus moved.
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            if(GetGUIThreadInfo(0,&info) && !info.hwndCaret && !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize) {
                changing=true;const bool rebound=tsf.restore() && tsf.start() && tsf.currentDisabled();changing=false;
                if(rebound)return;
            }
            return;
        }
        revision=revision==0x7fffffff?1:revision+1;
        SetPropW(control,revisionProperty,reinterpret_cast<HANDLE>(revision));
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        const auto activeFocus=GetFocus();const auto activeContext=activeFocus?associated(activeFocus):nullptr;
        const bool handoff=menuHandoff && !associated(disabledWindow) && foreground() &&
            (activeFocus==disabledWindow || activeFocus==root) && GetGUIThreadInfo(0,&info) &&
            !info.hwndCaret && !info.hwndCapture && !info.hwndMenuOwner && !info.hwndMoveSize &&
            (!activeContext || ImmGetCompositionStringW(activeContext,GCS_COMPSTR,nullptr,0)<=0);
        if(handoff) {
            changing=true;const bool rebound=tsf.restore() && tsf.start() && tsf.currentDisabled();changing=false;
            if(rebound)return;
        }
        restore();
    }
}
static LRESULT state(HWND focus,bool inspectComposition=false) {
    DWORD pid=0;
    if(focus && (GetWindowThreadProcessId(focus,&pid)!=GetCurrentThreadId() || pid!=GetCurrentProcessId()))return 9;
    const bool protectedTarget=protectedFocus(focus);
    const bool canvasOpen=canvasTextEditing && canvasTarget(focus) && associated(focus)!=nullptr;
    LRESULT value=1 | (disabledWindow?2:0) |
        (!disabledWindow && focus && ((!protectedTarget && (associated(focus) || InputContextTsf::available())) || canvasOpen)?4:0) |
        (restoreFailed?8:0) | (restored?16:0) | (tsf.keyboard && tsf.currentDisabled()?32:0) | (tsf.watching()?64:0) |
        (((disabledWindow || (focusPolicy && focusCount))) && (menuActive() || menuReturning())?128:0);
    if(focusPolicy)value|=0x100;
    if(policyRestoreFailed || (!focusPolicy && (focusCount || policyTsf)) ||
       (focusPolicy && protectedTarget && !canvasOpen &&
        (focusIndex(focus)<0 || associated(focus) ||
         (focus==GetFocus() && policyTsfForeground() && tsf.state()==InputContextTsf::State::NotDisabled))))value|=0x200;
    value|=LRESULT(focusCount&0xff)<<16;
    value|=LRESULT(policyReason&0xff)<<24;
    value|=LRESULT(canvasTextEditing && !entryPending?1:0)<<32;
    value|=LRESULT(typeToolActive?1:0)<<33;
    value|=LRESULT(typeToolKnown?1:0)<<34;
    const bool composing=compositionActive || candidateLists ||
        (inspectComposition && canvasTextEditing && focus==GetFocus() && compositionBusy(focus));
    value|=LRESULT(composing?1:0)<<35;
    value|=LRESULT(tsf.profileCookie!=TF_INVALID_COOKIE?1:0)<<37;
    value|=LRESULT(entryPending?1:0)<<36;
    value|=LRESULT(tsf.state())<<38;
    // A missing TSF context proves nothing about the IMM association on this HWND.
    if(inspectComposition && focusPolicy && protectedTarget && focus==GetFocus() && policyTsfForeground() &&
       !canvasTextEditing && !entryPending && focusIndex(focus)>=0 && !associated(focus))
        value|=LRESULT(1)<<40;
    return value;
}
static void recheckWorkspace(HWND target,DWORD reason);
#include "InputContextFrame.h"
// Activation can precede the real focus switch. Recheck on the Photoshop UI
// thread before translation, without consuming, synthesizing or delaying a key.
static void recheckWorkspace(HWND target,DWORD reason) {
    if(!focusPolicy || changing || canvasTextEditing || entryPending || !target ||
       GetFocus()!=target || !tabWorkspaceForeground(GetForegroundWindow()) ||
       !ownFocus(target) || !protectedFocus(target))return;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(GetCurrentThreadId(),&info) || info.hwndFocus!=target ||
       info.hwndCaret || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize ||
       (info.flags&(GUI_INMENUMODE|GUI_POPUPMENUMODE|GUI_INMOVESIZE|GUI_SYSTEMMENUMODE)))return;
    if(focusIndex(target)>=0 && !associated(target) &&
       tsf.state()!=InputContextTsf::State::NotDisabled)return;
    if(!compositionBusy(target) && target==GetFocus() && !canvasTextEditing && !entryPending)
        verifyContext(reason);
}
static bool restoreGradientKeyboardFocus(HWND editor){
    const HWND canvas=GradientNavigation::keyboardCanvas(editor,root);
    const HWND front=GetForegroundWindow();
    if(!canvas || !front || !IsWindowEnabled(root) || IsIconic(root) ||
        GetAncestor(canvas,GA_ROOT)!=front || !ownMenu(editor))return false;
    DWORD pid=0;
    if(GetWindowThreadProcessId(canvas,&pid)!=GetCurrentThreadId() || pid!=GetCurrentProcessId() ||
        canvasTextEditing || compositionActive || candidateLists || entryPending || frameKeyOwned)return false;
    GUITHREADINFO info{};info.cbSize=sizeof(info);
    if(!GetGUIThreadInfo(GetCurrentThreadId(),&info) || info.hwndActive!=front || info.hwndCaret ||
        info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize || (info.flags&0x1e))return false;
    const auto focus=GetFocus();
    if(focus==canvas || (focus && IsChild(canvas,focus))){
        if(focusPolicy && protectedFocus(focus))verifyContext(PolicyActivateCanvas);
        return true;
    }
    if(focus && focus!=front && focus!=GetParent(canvas) && !frameLayerList(focus))return false;
    if(GetForegroundWindow()!=front || GradientNavigation::keyboardCanvas(editor,root)!=canvas)return false;
    SetFocus(canvas);
    return GetForegroundWindow()==front && GetFocus()==canvas;
}

// PS 24 processes cross-thread sends in separate modal cycles. Validate and
// edit its own rotation control within one dispatch, with no synthetic keys.
static bool rotateGradientView(HWND editor){
    using namespace GradientNavigation;
    const auto serial=GetPropW(editor,rotationHold);
    const auto request=GetPropW(editor,rotationRequest);
    const auto canvas=keyboardCanvas(editor,root);
    int before=0,after=0;
    if(!serial || !canvas || !anglePair(reinterpret_cast<ULONG_PTR>(request),before,after) ||
       !ownMenu(editor) || GetWindowThreadProcessId(canvas,nullptr)!=GetCurrentThreadId())return false;
    auto current=[&]{
        GUITHREADINFO info{sizeof(info)};
        return GetForegroundWindow()==root && GetFocus()==canvas && IsWindowEnabled(root) &&
            !canvasTextEditing && !compositionActive && !candidateLists && !entryPending && !frameKeyOwned &&
            GetGUIThreadInfo(GetCurrentThreadId(),&info) && !info.hwndCapture && !info.hwndCaret &&
            !info.hwndMenuOwner && !info.hwndMoveSize && !(info.flags&0x1e) &&
            keyboardCanvas(editor,root)==canvas && GetPropW(editor,liveProperty)==root &&
            GetPropW(editor,rotationHold)==serial && GetPropW(editor,rotationReady)==serial &&
            GetPropW(editor,rotationRequest)==request && !sampling(editor);
    };
    if(!current())return false;
    struct Match { HWND field=nullptr; bool ambiguous=false; } match;
    EnumChildWindows(root,[](HWND h,LPARAM state)->BOOL{
        if(GetWindowThreadProcessId(h,nullptr)!=GetCurrentThreadId() || !windowClass(h,L"Edit") ||
           !IsWindowVisible(h) || !IsWindowEnabled(h))return TRUE;
        const auto panel=GetParent(h);
        if(!windowClass(panel,L"PSViewC") || !windowClass(GetParent(panel),L"OWL.ControlBar") ||
           !IsWindowEnabled(panel))return TRUE;
        const auto caption=FindWindowExW(panel,nullptr,L"Static",nullptr);
        wchar_t label[48]{};
        if(!caption || !IsWindowVisible(caption) || GetWindowThreadProcessId(caption,nullptr)!=GetCurrentThreadId() ||
           !GetWindowTextW(caption,label,48) || !rotationLabel(label))return TRUE;
        auto& result=*reinterpret_cast<Match*>(state);
        if(result.field){result.ambiguous=true;return FALSE;}
        result.field=h;return TRUE;
    },reinterpret_cast<LPARAM>(&match));
    const HWND field=match.field;
    wchar_t actual[48]{},expected[16]{},value[16]{};
    wsprintfW(expected,L"%d°",before);wsprintfW(value,L"%d°",after);
    if(match.ambiguous || !field || GetAncestor(field,GA_ROOT)!=root ||
       !GetWindowTextW(field,actual,48) || wcscmp(actual,expected) || !current())return false;
    SendMessageW(field,EM_SETSEL,0,-1);
    if(!current() || GetAncestor(field,GA_ROOT)!=root || !IsWindowEnabled(field) || !IsWindowVisible(field) ||
       !GetWindowTextW(field,actual,48) || wcscmp(actual,expected))return false;
    SendMessageW(field,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(value));
    return GetWindowTextW(field,actual,48) && !wcscmp(actual,value);
}

static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wParam,LPARAM lParam) {
    if(message==secondaryTabMessage){forwardSecondaryTab(window,DWORD(wParam));return 0;}
    if(message==controlMessage && (wParam>>8)==nonce) {
        const auto focus=reinterpret_cast<HWND>(lParam);const auto operation=wParam&255;
        // Normal service shutdown. Release the published endpoint while its owner
        // is still alive, after both the policy and all owned changes are restored.
        if(operation==12){
            if(focusPolicy || disabledWindow || focusCount || policyTsf || policyRestoreFailed || restoreFailed || frameKeyOwned)
                return 0;
            return DestroyWindow(window)!=FALSE;
        }
        if(operation==9){configureFrameHost(focus);return state(GetFocus());}
        if(operation==10){if(framePressId==static_cast<ULONGLONG>(lParam)){frameKeyOwned=false;frameDrainUp=true;}return state(GetFocus());}
        if(operation==GradientNavigation::focusCanvasOperation)return restoreGradientKeyboardFocus(focus);
        if(operation==GradientNavigation::rotateFieldOperation)return rotateGradientView(focus);
        if(operation==3){restore();if(focusCount || policyTsf)restoreFocus(PolicyOff);clearCanvasState(CanvasNone);return state(focus);}
        if(operation==1)return state(focus,true);
        if(operation==6 || operation==13) {
            // Background push: current tool is a type tool (horizontal,
            // vertical or mask variant). Stored only; no window is touched.
            const auto stamp=static_cast<ULONGLONG>(lParam)>>1;
            // Sampling between down and release can still report the
            // previous (or temporary) tool. Fence both edges of the press.
            if(operation==6)endToolPress();
            const bool agrees=typeToolActive==bool(lParam&1);
            if(operation==6 || (stamp>=toolIntentWallMs &&
                (agrees || (!heldTool && stamp>toolIntentWallMs)))){
                typeToolActive=(lParam&1)!=0;typeToolKnown=true;frameTypeUntil=0;
                publishPsInput();
            }
            return state(GetFocus());
        }
        if(operation==7) {
            canvasExitApply(static_cast<ULONGLONG>(lParam)&0xffffffffULL,DWORD((static_cast<ULONGLONG>(lParam)>>32)&0xff));
            return state(GetFocus());
        }
        if(operation==8) {
            const bool enter=(lParam&1)!=0;
            if(enter)frameLayerClick=nullptr;
            canvasCorrect(enter,static_cast<ULONGLONG>(lParam)>>1);
            return state(GetFocus());
        }
        if(operation==4){
            if(!focusPolicy)verifyContext();
            if(disabledWindow==focus && foreground() && (ownFocus(focus) || menuActive()))deadline=GetTickCount64()+1500;
            return state(focus);
        }
        if(operation==5) {
            if(lParam) {
                if(!focusPolicy) {
                    // A lease from the previous mechanism is restored before the
                    // policy takes over; no pending request is reissued here.
                    if(!restore())return state(GetFocus())|8;
                    focusPolicy=true;policyRestoreFailed=false;frameTypeUntil=0;
                    clearCanvasState(CanvasNone);typeToolKnown=false;
                    changing=true;tsf.watchThread();changing=false;policyTsf=tsf.thread!=nullptr;
                    policyChanged(PolicyEnable);
                    const auto target=GetFocus();
                    if(protectedFocus(target))disableFocus(target,focusReason(target));
                    else restoreFocus(PolicyEnable);
                }
            } else if(focusPolicy) {
                toolOverlap.clear();
                focusPolicy=false;
                clearCanvasState(CanvasNone);
                restoreFocus(PolicyOff);
                restore();
                policyChanged(PolicyOff);
            }
            publishPsInput();
            return state(GetFocus());
        }
        if(operation==2) {
            if(focusPolicy)return state(focus)|8;
            GUITHREADINFO info{};info.cbSize=sizeof(info);
            if(disabledWindow || !GetForegroundWindow() || menuActive() || !foreground() || !ownFocus(focus) || !GetGUIThreadInfo(0,&info) || info.hwndCaret || info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize)return state(focus)|8;
            const auto context=associated(focus);
            if(!context && !InputContextTsf::available())return state(focus)|8;
            if(context && ImmGetCompositionStringW(context,GCS_COMPSTR,nullptr,0)>0)return state(focus)|8;
            restored=false;originalContext=context;disabledWindow=focus;deadline=GetTickCount64()+1500;menuHandoff=false;
            changing=true;const bool tsfDisabled=tsf.start();const auto previous=ImmAssociateContext(focus,nullptr);changing=false;
            if(((!tsfDisabled || tsf.state()==InputContextTsf::State::NotDisabled) && !legacyImmOnly()) || previous!=context || associated(focus) || !ownFocus(focus)){restore();return state(focus)|8;}
            const auto status=state(focus);
            return status&2?status:status|8;
        }
        return state(focus)|8;
    }
    if(message==contextChangedMessage){
        if(changing){contextChangeQueued=false;SetTimer(window,2,16,nullptr);return 0;}
        contextChangeQueued=false;
        static unsigned observedProfile=0;
        if(observedProfile!=tsf.profileChanges){
            observedProfile=tsf.profileChanges;
            recordPolicyTrace(TraceProfile,0,GetFocus());
        }
        if(!focusPolicy || (owner && WaitForSingleObject(owner,0)==WAIT_TIMEOUT))verifyContext();
        return 0;
    }
    if(message==WM_TIMER && wParam==ToolOverlap::selectionTimer){toolOverlap.selectionReady();return 0;}
    if(message==WM_TIMER && wParam==3){dispatchLayerTab();return 0;}
    if(message==WM_TIMER && wParam==2){KillTimer(window,2);forcedRecheck=false;contextChanged();return 0;}
    if(message==WM_TIMER) {
        if(frameKeyOwned && !(GetAsyncKeyState('F')&0x8000))frameEnd(true,true);
        const bool exited=!owner || WaitForSingleObject(owner,0)!=WAIT_TIMEOUT;
        if(focusPolicy) {
            if(exited) {
#ifdef INPUT_CONTEXT_SELF_TEST
                if(testTrace)std::fprintf(stderr,"restore: owner exit policy windows=%d\n",focusCount);
#endif
                clearCanvasState(CanvasNone);
                focusPolicy=false;restoreFocus(PolicyRestoreOwner);
            } else if(!policyForeground()) {
                compositionActive=false;candidateLists=0;traceFirstToolKey=false;
                restoreFocus(PolicyRestoreForeground);menuHandoff=false;
            }
        } else if(disabledWindow && (exited || !foreground() || (GetFocus()!=disabledWindow && !menuActive() && !menuReturning()) || GetTickCount64()>deadline)) {
#ifdef INPUT_CONTEXT_SELF_TEST
            if(testTrace)std::fprintf(stderr,"restore: timer exited=%d foreground=%p focus=%p disabled=%p expired=%d\n",exited,GetForegroundWindow(),GetFocus(),disabledWindow,GetTickCount64()>deadline);
#endif
            restore();
        }
        verifyContext();
        if(!focusPolicy && (focusCount || policyTsf) && policyRestoreFailed && restoreRetries<5 && GetTickCount64()-policyTick>500){
            ++restoreRetries;
            if(restoreFocus(PolicyOff))restoreRetries=0;
            else if(restoreRetries==5)recordPolicyTrace(TraceOff,PolicyOff,GetFocus());
        }
        if(exited && !disabledWindow && !focusCount && !policyTsf)DestroyWindow(window);
        return 0;
    }
    if(message==WM_DESTROY) {
        cancelLayerTab();tabFallbackHeld=false;comboHeld=0;
        frameEnd(true);closeCapsClaimView();closePsInputView();frameHost=nullptr;lastMissedNotifyTick.store(0,std::memory_order_relaxed);
        focusPolicy=false;
        clearCanvasState(CanvasNone);
        typeToolActive=false;typeToolKnown=false;
        if(policyTsf || focusCount)restoreFocus(PolicyRestoreOwner);
        restore();
        KillTimer(window,1);KillTimer(window,2);RemovePropW(root,controlProperty);RemovePropW(window,nonceProperty);RemovePropW(window,ownerProperty);RemovePropW(window,revisionProperty);RemovePropW(window,policyTickProperty);
        if(owner)CloseHandle(owner);
        if(menuProcess){CloseHandle(menuProcess);menuProcess=nullptr;menuPid=0;}
        owner=nullptr;control=nullptr;root=nullptr;ownerId=0;focusCount=0;
        return 0;
    }
    return DefWindowProcW(window,message,wParam,lParam);
}
[[maybe_unused]] static bool namedProcess(HANDLE process,const wchar_t* expected) {
    wchar_t path[32768]{};DWORD length=32768;
    if(!QueryFullProcessImageNameW(process,0,path,&length))return false;
    const auto name=wcsrchr(path,L'\\');return _wcsicmp(name?name+1:path,expected)==0;
}
static DWORD focusReason(HWND window) {
    if(window==root)return PolicyDisableRoot;
    wchar_t name[64]{};GetClassNameW(window,name,64);
    return wcscmp(name,L"PSViewC")==0?PolicyDisableView:PolicyDisableRoot;
}
static void applyFocusPolicy(HWND window,DWORD reason) {
    if(!focusPolicy)return;
    if(canvasTextEditing && (window==root || canvasTarget(window))) {
        // The canvas is the text-edit carrier; a focus notification for it
        // while editing must not detach the association again.
        restoreFocus(PolicyRestoreCanvasText);
        return;
    }
    if(protectedFocus(window))disableFocus(window,reason);
    else restoreFocus(PolicyRestoreOther);
}
static bool canvasControlHeld() {
#ifdef INPUT_CONTEXT_SELF_TEST
    if(testCtrlHeld>=0)return testCtrlHeld!=0;
#endif
    return (GetKeyState(VK_CONTROL)&0x8000)!=0;
}
static bool canvasAltHeld() {
#ifdef INPUT_CONTEXT_SELF_TEST
    if(testAltHeld>=0)return testAltHeld!=0;
#endif
    return (GetKeyState(VK_MENU)&0x8000)!=0;
}
// Entry/exit state machine fed by both the queued-input and sent-message hooks.
// Entry restores before PS processes the message; exit only posts a control
// message so the key is handled first (Q5 ordering).
static void canvasInputMessage(const CWPSTRUCT& event) {
    if(!focusPolicy)return;
    if(event.message==WM_IME_STARTCOMPOSITION || event.message==WM_IME_ENDCOMPOSITION ||
       event.message==WM_IME_NOTIFY){
        if(!canvasTextEditing || !(canvasTarget(event.hwnd) || (event.message!=WM_IME_STARTCOMPOSITION && event.hwnd==root)))return;
        compositionTick=GetTickCount64();
        const bool before=compositionActive || candidateLists;
        if(event.message==WM_IME_STARTCOMPOSITION)compositionActive=true;
        else if(event.message==WM_IME_ENDCOMPOSITION)compositionActive=false;
        else if(event.wParam==IMN_OPENCANDIDATE)candidateLists|=DWORD(event.lParam);
        else if(event.wParam==IMN_CLOSECANDIDATE)candidateLists&=~DWORD(event.lParam);
        if(before!=bool(compositionActive || candidateLists)) {
            recordPolicyTrace(TraceComposition,before?0:1,event.hwnd);
            publishPsInput();
        }
        return;
    }
    if(!canvasTextEditing) {
        if(traceFirstToolKey && event.message==WM_KEYDOWN && (event.wParam=='V' || event.wParam=='B' || event.wParam=='T') &&
           focusCount && ownFocus(event.hwnd) && protectedFocus(event.hwnd) && policyTsfForeground()){
            traceFirstToolKey=false;
            recordPolicyTrace(TraceFirstToolKey,DWORD(event.wParam),event.hwnd);
        }
        if(!canvasTarget(event.hwnd) || !focusCount)return;
        const bool control=canvasControlHeld(),alt=canvasAltHeld();
        const bool typeClick=!control && !alt && !(GetKeyState(VK_SPACE)&0x8000) && ((typeToolKnown && typeToolActive) || frameTypePending());
        if(event.message==WM_LBUTTONDOWN && typeClick)canvasEntry(event.hwnd,CanvasClickText);
        else if(event.message==WM_LBUTTONDBLCLK && typeClick)canvasEntry(event.hwnd,CanvasDoubleClick);
        else if(event.message==WM_KEYDOWN && event.wParam==VK_RETURN && ((typeToolKnown && typeToolActive) || frameTypePending()) && !control && !alt)
            canvasEntry(event.hwnd,CanvasEnterText);
        return;
    }
    const auto focus=GetFocus();
    if(!canvasTarget(focus) || !canvasTarget(event.hwnd)) {
        if(event.message==WM_KEYDOWN && event.hwnd!=canvasEditChild)clearCanvasState(CanvasFocusLeave);
        return;
    }
    const bool control=canvasControlHeld(),alt=canvasAltHeld();
    if(event.message==WM_KEYDOWN && !alt) {
        DWORD exit=CanvasNone;
        if(event.wParam==VK_ESCAPE && !control)exit=CanvasEsc;
        if(event.wParam==VK_RETURN && control)exit=CanvasCtrlEnter;
        else if(event.wParam==VK_RETURN && (event.lParam&(1<<24)))exit=CanvasNumpadEnter;
        if(exit!=CanvasNone){
            if(compositionBusy(focus))recordPolicyTrace(TraceComposition,2,focus);
            else postCanvasExit(exit);
        }
    }
}
static void observeMessage(const CWPSTRUCT& event) {
        if(event.message==WM_ACTIVATEAPP || event.message==WM_INPUTLANGCHANGE ||
           event.message==WM_IME_STARTCOMPOSITION || event.message==WM_SYSKEYDOWN){
            toolOverlap.clear();
            endToolPress();
        }else if(event.message==WM_KILLFOCUS){
            const auto next=reinterpret_cast<HWND>(event.wParam);
            if(next!=toolOverlap.focus){
                if(next && protectedFocus(next))toolOverlap.breakSequence();
                else toolOverlap.clear();
            }
            endToolPress();
        }else if(event.message==WM_SETFOCUS){
            if(event.hwnd!=toolOverlap.focus){
                if(protectedFocus(event.hwnd))toolOverlap.breakSequence();
                else toolOverlap.clear();
            }
            endToolPress();
        }else if(event.message==WM_LBUTTONDOWN || event.message==WM_RBUTTONDOWN ||
                 event.message==WM_MBUTTONDOWN){
            toolOverlap.breakSequence();
            endToolPress();
        }
        frameInputChanged(event);
        if((disabledWindow || focusPolicy) && event.message==WM_ACTIVATEAPP && !event.wParam)
            menuHandoff=ownMenuThread(DWORD(event.lParam)) || ownMenu(GetForegroundWindow());
        if(focusPolicy && event.message==WM_ACTIVATEAPP && event.wParam && !ownMenu(GetForegroundWindow()))menuHandoff=false;
        if((disabledWindow || focusPolicy) && event.message==WM_KILLFOCUS && ownMenu(reinterpret_cast<HWND>(event.wParam)))menuHandoff=true;
        if(disabledWindow && menuHandoff && event.message==WM_KEYDOWN && !ownMenu(event.hwnd) &&
           event.wParam!=VK_RETURN && event.wParam!=VK_F2){verifyContext();menuHandoff=false;}
        if(focusPolicy && !changing && event.hwnd!=control && !ownMenu(event.hwnd)) {
            canvasInputMessage(event);
            if(event.message==WM_SETFOCUS) {
                const auto target=event.hwnd;
                if(canvasTextEditing && policyTsfForeground()){
                    wchar_t cls[64]{};GetClassNameW(target,cls,64);
                    if(!IsWindowVisible(target) && (!_wcsicmp(cls,L"Edit") || !_wcsnicmp(cls,L"RichEdit",8)))canvasEditChild=target;
                    else if(canvasEditChild && canvasEditChild!=target)clearCanvasState(CanvasFocusLeave);
                    else if(target!=root && !canvasTarget(target))clearCanvasState(CanvasFocusLeave);
                }
                applyFocusPolicy(target,focusReason(target));
                publishPsInput();
                recheckAfterDispatch();
                return;
            }
            if(event.message==WM_ACTIVATE && LOWORD(event.wParam)!=WA_INACTIVE && !HIWORD(event.wParam) &&
               event.hwnd==GetForegroundWindow() && tabWorkspaceForeground(event.hwnd)) {
                recheckWorkspace(GetFocus(),PolicyActivateCanvas);
                recheckAfterDispatch();return;
            }
            if(event.message==WM_INPUTLANGCHANGE || (event.message==WM_IME_SETCONTEXT && event.wParam)) {
                // Keep the user's chosen IME/layout; only re-detach the current
                // non-input PS association after a manual language switch.
                if(canvasTextEditing && canvasTarget(GetFocus()))return;
                const auto target=GetFocus();
                if(protectedFocus(target))recheckWorkspace(target,PolicyReapplyLanguage);
                else applyFocusPolicy(target,PolicyReapplyLanguage);
                recheckAfterDispatch();
                return;
            }
            if(event.message==WM_ACTIVATEAPP && !event.wParam && !ownMenu(GetForegroundWindow()) && !ownMenuThread(DWORD(event.lParam))) {
                // An app switch does not end an in-progress Photoshop text edit.
                frameTypeUntil=0;
                compositionActive=false;
                candidateLists=0;
                restoreFocus(PolicyRestoreForeground);
                menuHandoff=false;
                return;
            }
        }
        if(!focusPolicy && !changing && disabledWindow && event.hwnd!=control && !ownMenu(event.hwnd) &&
            ((event.message==WM_KILLFOCUS && reinterpret_cast<HWND>(event.wParam)!=disabledWindow && !ownMenu(reinterpret_cast<HWND>(event.wParam)) && !ownMenu(GetForegroundWindow()) && !menuReturning()) || event.message==WM_INPUTLANGCHANGE || event.message==WM_LBUTTONDOWN || event.message==WM_LBUTTONDBLCLK || event.message==WM_RBUTTONDOWN ||
             (event.message==WM_ACTIVATEAPP && !event.wParam && !ownMenu(GetForegroundWindow()) && !ownMenuThread(DWORD(event.lParam))) ||
             (event.message==WM_KEYDOWN && (event.wParam==VK_RETURN || event.wParam==VK_F2)))){
#ifdef INPUT_CONTEXT_SELF_TEST
            if(testTrace)std::fprintf(stderr,"restore: message=%x hwnd=%p disabled=%p w=%p foreground=%p\n",event.message,event.hwnd,disabledWindow,reinterpret_cast<void*>(event.wParam),GetForegroundWindow());
#endif
            restore();
        }
}
// Attach this in-process context helper to a Photoshop root window. Called by
// the injected queue/call hooks (legacy transport) and directly by the TSF
// service (InputService.dll), which is registered in HKLM instead of injected.
static bool attach(HWND rootWindow,DWORD ownerProcess,ULONG_PTR nonceValue) {
    if(!rootWindow || !ownerProcess)return false;
    wchar_t name[64]{};GetClassNameW(rootWindow,name,64);
    if(wcscmp(name,L"Photoshop")!=0 || rootWindow!=GetAncestor(rootWindow,GA_ROOTOWNER))return false;
    if(control)return ownerId==ownerProcess;
    // A pinned older DLL can still own this root while restoring its leases.
    // Do not replace its published control from a second module instance.
    const auto published=static_cast<HWND>(GetPropW(rootWindow,controlProperty));
    if(published && IsWindow(published))return false;
    const auto candidate=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,ownerProcess);
    if(!candidate)return false;
#ifdef INPUT_CONTEXT_SELF_TEST
    const bool valid=ownerProcess==GetCurrentProcessId();
#else
    const bool valid=namedProcess(GetCurrentProcess(),L"Photoshop.exe") && (namedProcess(candidate,L"151500px-menu.exe") || namedProcess(candidate,L"PhotoshopMenu.exe"));
#endif
    if(!valid){CloseHandle(candidate);return false;}
    // The control window must remain valid until PS exits, even after unhooking.
    HMODULE pinned=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&attach),&pinned);
    WNDCLASSW wc{};wc.lpfnWndProc=procedure;wc.hInstance=module;wc.lpszClassName=controlClass;RegisterClassW(&wc);
    root=rootWindow;ownerId=ownerProcess;owner=candidate;nonce=nonceValue;revision=1;tsf.notify=contextChanged;
    mainAttachThread.store(GetCurrentThreadId(),std::memory_order_release);
    restored=false;restoreFailed=false;menuHandoff=false;frameHost=nullptr;frameLayerClick=nullptr;frameInputEpoch=1;
    frameKeyOwned=false;frameDrainUp=false;framePressId=framePressTick=0;
    focusCount=0;focusPolicy=false;policyRestoreFailed=false;contextChangeQueued=false;policyReason=0;policyTick=0;
    canvasTextEditing=false;entryPending=false;canvasEntryWindow=nullptr;compositionActive=false;candidateLists=0;traceFirstToolKey=false;
    toolOverlap.clear();
    endToolPress();
    typeToolActive=false;typeToolKnown=false;frameTypeUntil=toolIntentWallMs=0;
    canvasEntryTick=canvasExitTick=0;canvasEntryTrigger=canvasExitTrigger=CanvasNone;
    canvasEntryWallMs=canvasExitWallMs=0;canvasEpoch=1;canvasCorrections=0;
    policyTraceCount=0;restoreRetries=0;forcedRecheck=false;cachedLayerWindow=nullptr;
    for(auto& entry:policyTrace)entry=0;
    control=CreateWindowExW(0,controlClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,nullptr);
    if(!control){CloseHandle(owner);owner=nullptr;ownerId=0;return false;}
    if(!SetPropW(control,nonceProperty,reinterpret_cast<HANDLE>(nonce)) ||
       !SetPropW(control,ownerProperty,reinterpret_cast<HANDLE>(ULONG_PTR(ownerId))) ||
       !SetPropW(control,revisionProperty,reinterpret_cast<HANDLE>(revision)) ||
       !SetPropW(root,controlProperty,control) || !SetTimer(control,1,100,nullptr)) {
        DestroyWindow(control);control=nullptr;return false;
    }
    SetPropW(control,GradientNavigation::rotationEndpoint,root);
    openPsInputView();
    publishCanvas();
    return true;
}
static bool detach() {
    if(!control)return true;
    focusPolicy=false;
    restoreFocus(PolicyOff);
    restore();
    DestroyWindow(control);
    control=nullptr;
    return true;
}
extern "C" __declspec(dllexport) BOOL WINAPI InputContextAttach(HWND rootWindow,DWORD ownerProcess,ULONG_PTR nonceValue) {
    return attach(rootWindow,ownerProcess,nonceValue)?TRUE:FALSE;
}
extern "C" __declspec(dllexport) BOOL WINAPI InputContextDetach() {
    return detach()?TRUE:FALSE;
}
extern "C" __declspec(dllexport) DWORD WINAPI InputContextOwner() {
    return ownerId;
}
// Thread-specific WH_KEYBOARD, never global. GetMessageTime alone can still
// describe a previous message here. Require corroborating physical input,
// otherwise let WH_GETMESSAGE decide with the actual MSG and target window.
extern "C" __declspec(dllexport) LRESULT CALLBACK InputContextTabHook(int code,WPARAM key,LPARAM flags) {
    if(code==HC_ACTION && fallbackCandidate(key) && GetCurrentThreadId()==mainAttachThread.load(std::memory_order_acquire) &&
       frameHost && tabHostView && capsClaimView && !(flags&0x20000000L)) {
        const bool up=(flags&0x80000000U)!=0;
        if(up || (flags&0x40000000L)){
            if(tabFallbackHeld && key==fallbackKey) {
                if(up)tabFallbackHeld=false;
                return 1;
            }
        }else{
            if(key==fallbackKey)tabFallbackHeld=false;
            const auto role=readTabHostState(tabHostView);
            const DWORD stamp=DWORD(GetMessageTime());
            if(role.valid && key==menuRoleKey(role.flags) && stamp && stamp==tabHostView->rawTabTime.load(std::memory_order_acquire) &&
               GetTickCount()-stamp<=250 && tabCanRecover(lookupKeyClaim(capsClaimView,unsigned(key),stamp,GetTickCount64()))) {
                MSG event{};
                event.hwnd=GetFocus();event.message=WM_KEYDOWN;event.wParam=key;event.lParam=flags;event.time=stamp;
                if(GetCursorPos(&event.pt) && takeMissedTab(event,true))return 1;
            }
        }
    }
    return CallNextHookEx(nullptr,code,key,flags);
}
extern "C" __declspec(dllexport) LRESULT CALLBACK InputContextQueueHook(int code,WPARAM wParam,LPARAM lParam) {
    if(code>=0 && wParam==PM_REMOVE) {
        auto& message=*reinterpret_cast<MSG*>(lParam);
        const DWORD mainTid=mainAttachThread.load(std::memory_order_acquire);
        const bool isMain=(mainTid==0 || GetCurrentThreadId()==mainTid);
        if(!isMain) {
            // Extra PS UI threads run nonblocking read-only observation plus
            // bare-Tab protection against leaking Photoshop's hide-all UI key.
            if(takeSecondaryMissedTab(message)) {
                message.message=WM_NULL;message.wParam=message.lParam=0;
                return CallNextHookEx(nullptr,code,wParam,lParam);
            }
            if(message.message==WM_KEYDOWN) observeMissedKey(message,false);
            return CallNextHookEx(nullptr,code,wParam,lParam);
        }
        if(message.message==WM_MOUSEWHEEL && control && frameHost &&
           tabWorkspaceForeground(GetForegroundWindow()) && workspaceSurface(message.hwnd)){
            // Observe the flags Photoshop actually receives. Never replay,
            // scale or change the wheel event, nor synthesize modifier keys.
            const auto value=(GetTickCount64()<<3) | ((GetKeyState(VK_MENU)&0x8000)?1:0) |
                ((GetKeyState(VK_LMENU)&0x8000)?2:0) | ((GetKeyState(VK_RMENU)&0x8000)?4:0);
            SetPropW(control,L"PhotoshopMenu.InputContext.Wheel.v1",reinterpret_cast<HANDLE>(value));
        }
        if(message.message==WM_KEYDOWN && !(message.lParam&0x40000000L) &&
           ((message.wParam>='A' && message.wParam<='Z') || (message.wParam>='0' && message.wParam<='9') ||
            message.wParam==VK_SPACE || message.wParam==VK_PROCESSKEY) &&
           !((GetKeyState(VK_CONTROL)|GetKeyState(VK_MENU)|GetKeyState(VK_LWIN)|GetKeyState(VK_RWIN))&0x8000))
            recheckWorkspace(message.hwnd,PolicyActivateCanvas);
        if(message.wParam=='F' && (message.message==WM_KEYDOWN || message.message==WM_KEYUP || message.message==WM_SYSKEYDOWN || message.message==WM_SYSKEYUP) &&
           frameKeyboard(HC_ACTION,message.wParam,message.lParam,message.time)) {
            message.message=WM_NULL;message.wParam=message.lParam=0;
        }
        toolOverlap.filter(message);
        if(tabLayerTarget && (message.message==WM_LBUTTONDOWN || message.message==WM_RBUTTONDOWN ||
           message.message==WM_SYSKEYDOWN || (message.message==WM_KEYDOWN &&
           !(message.wParam==VK_TAB && (message.lParam&0x40000000L)))))cancelLayerTab();
        finishLayerNumberOnClick(message);
        if(takeMissedTab(message)){
            message.message=WM_NULL;message.wParam=message.lParam=0;
        }
        // Other unclaimed plugin keys remain observation-only.
        if(message.message==WM_KEYDOWN) {
            observeMissedKey(message,true);
        }
        const CWPSTRUCT event{message.lParam,message.wParam,message.message,message.hwnd};
        observeMessage(event);
    }
    return CallNextHookEx(nullptr,code,wParam,lParam);
}
extern "C" __declspec(dllexport) LRESULT CALLBACK InputContextHook(int code,WPARAM wParam,LPARAM lParam) {
    if(code>=0) {
        if(!attachMessage){attachMessage=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Attach.v1");controlMessage=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Control.v1");}
        const auto& event=*reinterpret_cast<CWPSTRUCT*>(lParam);
        observeMessage(event);
        if(event.message==attachMessage && event.wParam && event.lParam>0)
            attach(event.hwnd,DWORD(event.wParam),ULONG_PTR(event.lParam));
    }
    return CallNextHookEx(nullptr,code,wParam,lParam);
}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH){module=instance;DisableThreadLibraryCalls(instance);}
    return TRUE;
}
