#define INPUT_CONTEXT_SELF_TEST
#include <cstdio>
#include "../native/InputContext.cpp"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <random>

static HWND childEdit=nullptr;
static HIMC childContext=nullptr;
static HWND policyCanvas=nullptr,policyDialog=nullptr,policyDialogView=nullptr;
static HIMC policyCanvasContext=nullptr,policyDialogContext=nullptr,policyForeignContext=nullptr;
static bool canvasSawContext=false;
// The window procedure stands in for PS: it must observe the restored HIMC
// while handling the very click that enters canvas text editing.
static LRESULT CALLBACK canvasProcedure(HWND window,UINT message,WPARAM wParam,LPARAM lParam) {
    if(message==WM_LBUTTONDOWN)canvasSawContext=associated(window)!=nullptr;
    return DefWindowProcW(window,message,wParam,lParam);
}
static PROCESS_INFORMATION fixtureChild{};
static void closeChild() {
    if(!fixtureChild.hProcess)return;
    if(WaitForSingleObject(fixtureChild.hProcess,0)==WAIT_TIMEOUT) {
        EnumWindows([](HWND window,LPARAM data)->BOOL{
            DWORD pid=0;GetWindowThreadProcessId(window,&pid);
            wchar_t name[64]{};GetClassNameW(window,name,64);
            if(pid==DWORD(data) && wcscmp(name,L"PhotoshopMenuImGui")==0)SendMessageW(window,WM_CLOSE,0,0);
            return TRUE;
        },LPARAM(fixtureChild.dwProcessId));
        if(WaitForSingleObject(fixtureChild.hProcess,5000)!=WAIT_OBJECT_0)std::fprintf(stderr,"Owned menu fixture did not exit normally\n");
    }
    CloseHandle(fixtureChild.hThread);CloseHandle(fixtureChild.hProcess);fixtureChild={};
}
static LRESULT CALLBACK menuProcedure(HWND window,UINT message,WPARAM wParam,LPARAM lParam) {
    if(message==WM_APP+53)return associated(childEdit)==childContext && ImmGetOpenStatus(childContext);
    if(message==WM_APP+54){SetFocus(childEdit);return 1;}
    if(message==WM_APP+56)return SetForegroundWindow(window);
    if(message==WM_APP+55){
        const auto target=reinterpret_cast<HWND>(wParam);DWORD pid=0;GetWindowThreadProcessId(target,&pid);
        AllowSetForegroundWindow(pid);return SetForegroundWindow(target);
    }
    if(message==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(window,message,wParam,lParam);
}
static int childMenu() {
    WNDCLASSW wc{};wc.lpfnWndProc=menuProcedure;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"PhotoshopMenuImGui";
    if(!RegisterClassW(&wc))return 2;
    auto window=CreateWindowW(wc.lpszClassName,L"Owned input fixture",WS_OVERLAPPEDWINDOW,320,0,240,120,nullptr,nullptr,wc.hInstance,nullptr);
    WNDCLASSW gradientClass{};gradientClass.lpfnWndProc=DefWindowProcW;gradientClass.hInstance=wc.hInstance;
    gradientClass.lpszClassName=L"PhotoshopGradientImGui";
    if(!RegisterClassW(&gradientClass))return 2;
    auto gradient=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,gradientClass.lpszClassName,L"",
        WS_POPUP,320,150,120,40,nullptr,nullptr,wc.hInstance,nullptr);
    childEdit=CreateWindowW(L"EDIT",L"",WS_CHILD|WS_VISIBLE,0,0,120,24,window,nullptr,wc.hInstance,nullptr);
    childContext=ImmCreateContext();if(!window || !gradient || !childEdit || !childContext)return 3;
    ImmAssociateContext(childEdit,childContext);ImmSetOpenStatus(childContext,TRUE);ShowWindow(window,SW_SHOWNOACTIVATE);
    ShowWindow(gradient,SW_SHOWNOACTIVATE);
    MSG message{};while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}
    ImmDestroyContext(childContext);return 0;
}

static void check(bool value,const char* message){if(!value){wchar_t name[128]{};GetClassNameW(GetForegroundWindow(),name,128);std::fprintf(stderr,"root=%p foreground=%p class=%ls focus=%p owned=%p assoc_focus=%p assoc_owned=%p restore_failed=%d tsf=%d policy=%d count=%d\n",root,GetForegroundWindow(),name,GetFocus(),disabledWindow,associated(GetFocus()),disabledWindow?associated(disabledWindow):nullptr,restoreFailed,tsf.keyboard!=nullptr,int(focusPolicy),focusCount);throw std::runtime_error(message);}}

struct TestCompartment : ITfCompartment {
    bool valid=true,disabled=false,failRead=false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void**) override{return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef() override{return 1;}
    ULONG STDMETHODCALLTYPE Release() override{return 1;}
    HRESULT STDMETHODCALLTYPE SetValue(TfClientId,const VARIANT* value) override{
        if(!valid)return E_UNEXPECTED;
        disabled=value->vt==VT_I4 && value->lVal==1;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetValue(VARIANT* value) override{
        if(!valid)return E_UNEXPECTED;
        if(std::exchange(failRead,false))return E_FAIL;
        if(!disabled){value->vt=VT_EMPTY;return S_FALSE;}
        value->vt=VT_I4;value->lVal=1;return S_OK;
    }
};
struct TestCompartmentManager : ITfCompartmentMgr {
    TestCompartment old,replacement;
    unsigned cleared=0;bool disconnected=false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void**) override{return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef() override{return 1;}
    ULONG STDMETHODCALLTYPE Release() override{return 1;}
    HRESULT STDMETHODCALLTYPE GetCompartment(REFGUID,ITfCompartment** value) override{if(disconnected){*value=nullptr;return TF_E_DISCONNECTED;}*value=old.valid?&old:&replacement;return S_OK;}
    HRESULT STDMETHODCALLTYPE ClearCompartment(TfClientId,REFGUID) override{old.valid=false;++cleared;return S_OK;}
    HRESULT STDMETHODCALLTYPE EnumCompartments(IEnumGUID**) override{return E_NOTIMPL;}
};
static void testTsfRestore() {
    TestCompartmentManager manager;
    manager.old.disabled=true;manager.replacement.failRead=true;
    InputContextTsf observed;
    observed.compartments=&manager;observed.keyboard=&manager.old;observed.changed=true;
    check(!observed.restore() && observed.changed && manager.cleared==1,"TSF readback failure must remain pending");
    check(observed.restore() && !observed.changed && manager.cleared==1,"TSF retry must verify through the live compartment");
    observed.threadCookie=42;
    check(!observed.currentDisabled(),"absent TSF context must not claim confirmed disabled");
    observed.threadCookie=TF_INVALID_COOKIE;
    manager.replacement.disabled=true;
    observed.compartments=&manager;observed.keyboard=&manager.old;observed.changed=true;
    check(observed.restore() && manager.cleared==1 && manager.replacement.disabled,"TSF must preserve an externally replaced compartment");
    manager.disconnected=true;
    observed.compartments=&manager;observed.keyboard=&manager.replacement;observed.changed=true;
    check(observed.restore() && observed.lostContexts==1 && !observed.compartments && !observed.keyboard && !observed.changed,
          "TSF disconnected compartment must retire with an invalidation record");
    static_assert(focusCapacity>=64);

}
static bool forceForeground(HWND window) {
    if(GetForegroundWindow()==window)return true;
    const auto previous=GetForegroundWindow();
    const auto targetThread=GetWindowThreadProcessId(window,nullptr);
    const auto foregroundThread=previous?GetWindowThreadProcessId(previous,nullptr):0;
    bool attached=false;
    if(foregroundThread && targetThread && foregroundThread!=targetThread)
        attached=AttachThreadInput(foregroundThread,targetThread,TRUE)!=0;
    SetForegroundWindow(window);
    if(attached)AttachThreadInput(foregroundThread,targetThread,FALSE);
    if(GetForegroundWindow()!=window)SwitchToThisWindow(window,TRUE);
    return GetForegroundWindow()==window;
}
static HWND initialForeground=nullptr;
static void settledForeground(HWND window) {
    const auto end=GetTickCount64()+500;
    while(GetForegroundWindow()!=window && GetTickCount64()<end) {
        forceForeground(window);
        MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);}Sleep(1);
    }
    check(GetForegroundWindow()==window,"fixture foreground did not settle");
}
int main(int argc,char** argv) {
    if(argc==2 && strcmp(argv[1],"--owned-menu")==0)return childMenu();
    try {
        if(argc==2 && strcmp(argv[1],"--tsf-restore-only")==0){testTsfRestore();return 0;}
        if(argc==2 && strcmp(argv[1],"--canvas-confirm")==0) {
            // Message-only handles exercise native state and identity, without foreground or keyboard input.
            HWND first=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
            HWND other=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
            check(first && other,"private message-only fixture");
            canvasTextEditing=true;entryPending=true;canvasEntryWindow=first;canvasEntryWallMs=20;
            check(!(state(nullptr)>>32&1) && (state(nullptr)>>36&1),"click must be pending only");
            confirmCanvasEntry(first,19);confirmCanvasEntry(other,21);
            check(entryPending,"stale or unrelated host entered text");
            confirmCanvasEntry(first,21);
            check((state(nullptr)>>32&1) && !(state(nullptr)>>36&1),"fresh modal confirmation");
            clearCanvasState(CanvasCorrectionExit);
            confirmCanvasEntry(first,21);
            check(!(state(nullptr)>>32&1) && !(state(nullptr)>>36&1),"ended edit reopened");
            DestroyWindow(other);DestroyWindow(first);
            std::puts("Pending, stale, unrelated, confirmed and exited canvas states passed.");return 0;
        }
        bool low=false,queuedOnly=false;
        for(int i=1;i<argc;++i) {
            if(strcmp(argv[i],"--low")==0)low=true;
            else if(strcmp(argv[i],"--queued-only")==0)queuedOnly=true;
            else throw std::runtime_error("Unknown fixture argument");
        }
        if(low){
            DWORD_PTR available=0,system=0;
            check(GetProcessAffinityMask(GetCurrentProcess(),&available,&system)!=0,"fixture affinity");
            DWORD_PTR mask=0;int picked=0;
            for(int bit=int(sizeof(DWORD_PTR)*8)-1;bit>=0 && picked<2;--bit)
                if(system&(DWORD_PTR(1)<<bit)){mask|=DWORD_PTR(1)<<bit;++picked;}
            check(picked==2 && SetProcessAffinityMask(GetCurrentProcess(),mask)!=0,"fixture low CPU affinity");
            check(SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS)!=0,"fixture low CPU priority");
            DWORD_PTR affinity=0;int count=0;
            check(GetProcessAffinityMask(GetCurrentProcess(),&affinity,&system)!=0,"fixture affinity readback");
            for(auto bits=affinity;bits;bits&=bits-1)count++;
            check(count==2 && affinity==mask && GetPriorityClass(GetCurrentProcess())==BELOW_NORMAL_PRIORITY_CLASS,"fixture low CPU not applied");
        }
        initialForeground=GetForegroundWindow();
        module=GetModuleHandleW(nullptr);
        WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=module;wc.lpszClassName=L"Photoshop";
        check(RegisterClassW(&wc)!=0,"fixture class");
        auto fixture=CreateWindowW(L"Photoshop",L"Owned input context test",WS_OVERLAPPEDWINDOW,0,0,300,180,nullptr,nullptr,module,nullptr);
        auto focus=CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,0,0,40,40,fixture,nullptr,module,nullptr);
        auto edit=CreateWindowW(L"EDIT",L"",WS_CHILD|WS_VISIBLE,50,0,100,24,fixture,nullptr,module,nullptr);
        WNDCLASSW viewClass{};viewClass.lpfnWndProc=DefWindowProcW;viewClass.hInstance=module;viewClass.lpszClassName=L"PSViewC";
        check(RegisterClassW(&viewClass)!=0,"policy view class");
        WNDCLASSW floatClass{};floatClass.lpfnWndProc=DefWindowProcW;floatClass.hInstance=module;floatClass.lpszClassName=L"PSFloatC";
        check(RegisterClassW(&floatClass)!=0,"policy dialog class");
        policyCanvas=CreateWindowW(L"PSViewC",L"",WS_CHILD|WS_VISIBLE,160,0,60,60,fixture,nullptr,module,nullptr);
        if(policyCanvas)SetWindowLongPtrW(policyCanvas,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(canvasProcedure));
        policyDialog=CreateWindowExW(WS_EX_TOOLWINDOW,L"PSFloatC",L"Policy dialog fixture",WS_OVERLAPPEDWINDOW,420,0,180,120,fixture,nullptr,module,nullptr);
        policyDialogView=CreateWindowW(L"PSViewC",L"",WS_CHILD|WS_VISIBLE,0,0,60,40,policyDialog,nullptr,module,nullptr);
        check(policyCanvas && policyDialog && policyDialogView,"policy focus fixtures");
        policyCanvasContext=ImmCreateContext();policyDialogContext=ImmCreateContext();policyForeignContext=ImmCreateContext();
        check(policyCanvasContext && policyDialogContext && policyForeignContext,"policy IME contexts");
        ImmAssociateContext(policyCanvas,policyCanvasContext);ImmAssociateContext(policyDialogView,policyDialogContext);
        auto context=ImmCreateContext();check(context!=nullptr,"IME context");ImmAssociateContext(focus,context);
        ShowWindow(fixture,SW_SHOWNORMAL);settledForeground(fixture);SetFocus(focus);LockSetForegroundWindow(LSFW_LOCK);
        check(GetForegroundWindow()==fixture,"fixture foreground denied");
        const auto layout=GetKeyboardLayout(0);
        auto hook=SetWindowsHookExW(WH_CALLWNDPROC,InputContextHook,nullptr,GetCurrentThreadId());check(hook!=nullptr,"thread hook");
        auto queuedHook=SetWindowsHookExW(WH_GETMESSAGE,InputContextQueueHook,nullptr,GetCurrentThreadId());check(queuedHook!=nullptr,"queued input hook");
        auto attach=RegisterWindowMessageW(L"PhotoshopMenu.InputContext.Attach.v1");
        SendMessageW(fixture,attach,GetCurrentProcessId(),12345);
        check(control && GetPropW(fixture,controlProperty)==control,"in-thread handshake");
        check(GetPropW(control,ownerProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(GetCurrentProcessId())),"service ownership binding");
        const auto command=[&](UINT op,HWND target=0){return SendMessageW(control,controlMessage,(12345<<8)|op,reinterpret_cast<LPARAM>(target?target:focus));};
        const auto dispatchContextEvents=[&](){MSG event{};bool seen=false;while(PeekMessageW(&event,control,contextChangedMessage,contextChangedMessage,PM_REMOVE)){DispatchMessageW(&event);seen=true;}check(seen,"TSF change event was not posted");};
        check(command(1)==5,"association read");
        SendMessageW(control,controlMessage,(54321<<8)|2,reinterpret_cast<LPARAM>(focus));check(associated(focus)==context,"foreign nonce changed context");
        check((command(2)&15)==3 && associated(focus)==nullptr,"disable association readback");
        check(GetKeyboardLayout(0)==layout,"keyboard profile changed");
        SendMessageW(focus,WM_KEYDOWN,'T',0);check(disabledWindow==focus && associated(focus)==nullptr,"idle type tool released protection before editing");
        SendMessageW(focus,WM_LBUTTONDOWN,0,0);check(associated(focus)==context && !disabledWindow,"mouse input did not restore before editing");
        check((command(2)&15)==3,"queued input disable");
        check(PostMessageW(focus,WM_LBUTTONDOWN,0,0)!=0,"queued mouse message");
        MSG queued{};while(PeekMessageW(&queued,nullptr,0,0,PM_REMOVE)){TranslateMessage(&queued);DispatchMessageW(&queued);}
        check(associated(focus)==context && !disabledWindow,"queued mouse input did not restore before editing");
        // The click can return the fixture's focus to its top-level window.
        // Establish the independent keyboard scenario on its intended child.
        settledForeground(fixture);SetFocus(focus);
        check((command(2)&15)==3,"queued keyboard disable");
        PostMessageW(focus,WM_KEYDOWN,'T',0);
        check(PeekMessageW(&queued,focus,WM_KEYDOWN,WM_KEYDOWN,PM_REMOVE) && disabledWindow==focus,"queued idle T released protection");
        DispatchMessageW(&queued);
        PostMessageW(focus,WM_KEYDOWN,VK_RETURN,0);
        check(PeekMessageW(&queued,focus,WM_KEYDOWN,WM_KEYDOWN,PM_NOREMOVE) && disabledWindow==focus,"peek without removal changed input context");
        check(PeekMessageW(&queued,focus,WM_KEYDOWN,WM_KEYDOWN,PM_REMOVE) && !disabledWindow && associated(focus)==context,"queued Enter did not restore before translation");
        TranslateMessage(&queued);DispatchMessageW(&queued);
        if(queuedOnly) {
            check(GetForegroundWindow()==fixture,"queued fixture foreground changed");
            UnhookWindowsHookEx(queuedHook);UnhookWindowsHookEx(hook);DestroyWindow(control);DestroyWindow(fixture);ImmDestroyContext(context);
            std::puts("Queued PS-thread input passed: mouse restoration, idle T retained, Enter restored before TranslateMessage, PM_NOREMOVE unchanged, original IMM and HKL preserved");return 0;
        }
        check((command(2)&15)==3,"second disable");SetFocus(edit);check(associated(focus)==context && !disabledWindow,"focus input restoration");
        SetFocus(focus);check((command(2)&15)==3,"watchdog disable");
        deadline=GetTickCount64()-1;forceForeground(fixture);SetFocus(focus);SendMessageW(control,WM_TIMER,1,0);
        check(GetForegroundWindow()==fixture && GetFocus()==focus,"foreground changed during lease-expiry fixture");
        check(associated(focus)==context && !disabledWindow,"expired lease restoration");
        check((command(2)&15)==3,"explicit restore disable");check(command(3)==21 && associated(focus)==context,"explicit original-context restoration");
        check(GetKeyboardLayout(0)==layout,"restore changed keyboard profile");
        check((command(2)&15)==3,"external IMM reassociation disable");ImmAssociateContext(focus,context);
        check(command(1)&2,"read-only state unexpectedly restored ownership");
        check(command(4)==21 && associated(focus)==context,"external IMM reassociation survived lease validation");
        check((command(2)&15)==3,"profile notification disable");SendMessageW(focus,WM_INPUTLANGCHANGE,0,reinterpret_cast<LPARAM>(layout));
        check(command(1)==21 && associated(focus)==context && GetKeyboardLayout(0)==layout,"profile notification did not restore original context");
        wchar_t ownPath[32768]{};check(GetModuleFileNameW(nullptr,ownPath,32768)!=0,"fixture path");
        std::wstring folder=ownPath;folder=folder.substr(0,folder.find_last_of(L"\\"))+L"\\input-context-menu-fixture";
        check(CreateDirectoryW(folder.c_str(),nullptr) || GetLastError()==ERROR_ALREADY_EXISTS,"fixture directory");
        std::wstring childPath=folder+L"\\MenuHost.exe";check(CopyFileW(ownPath,childPath.c_str(),FALSE)!=0,"menu fixture copy");
        std::wstring childCommand=L"\""+childPath+L"\" --owned-menu";STARTUPINFOW startup{};startup.cb=sizeof(startup);auto& child=fixtureChild;
        check(CreateProcessW(childPath.c_str(),childCommand.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,folder.c_str(),&startup,&child)!=0,"menu fixture process");
        WaitForInputIdle(child.hProcess,3000);HWND menu=nullptr;
        const auto findMenu=[](HWND window,LPARAM data)->BOOL {
            auto args=reinterpret_cast<std::pair<DWORD,HWND*>*>(data);DWORD pid=0;GetWindowThreadProcessId(window,&pid);
            wchar_t name[64]{};GetClassNameW(window,name,64);
            if(pid==args->first && wcscmp(name,L"PhotoshopMenuImGui")==0){*args->second=window;return FALSE;}return TRUE;
        };
        std::pair<DWORD,HWND*> search{child.dwProcessId,&menu};const auto readyEnd=GetTickCount64()+3000;
        do {EnumWindows(findMenu,reinterpret_cast<LPARAM>(&search));if(menu)break;Sleep(10);}while(GetTickCount64()<readyEnd && WaitForSingleObject(child.hProcess,0)==WAIT_TIMEOUT);
        check(menu!=nullptr,"child menu window readiness");check(ownMenu(menu),"trusted child menu identity");
        HWND gradient=nullptr;
        std::pair<DWORD,HWND*> findGradient{child.dwProcessId,&gradient};
        const auto visibleGradient=[](HWND window,LPARAM value)->BOOL {
            const auto& match=*reinterpret_cast<std::pair<DWORD,HWND*>*>(value);
            DWORD pid=0;GetWindowThreadProcessId(window,&pid);
            if(pid!=match.first || !IsWindowVisible(window) || !GradientNavigation::windowClass(window,L"PhotoshopGradientImGui"))return TRUE;
            *match.second=window;return FALSE;
        };
        // The menu HWND is created before the child shows its gradient window.
        // Wait for both windows, even when the child is scheduled on two cores.
        const auto gradientEnd=GetTickCount64()+3000;
        do {
            EnumWindows(visibleGradient,reinterpret_cast<LPARAM>(&findGradient));
        }while(!gradient && GetTickCount64()<gradientEnd && WaitForSingleObject(child.hProcess,10)==WAIT_TIMEOUT);
        const auto image=CreateWindowW(L"Static",L"",WS_CHILD|WS_VISIBLE,0,0,30,30,policyCanvas,nullptr,module,nullptr);
        check(gradient && image && SetPropW(gradient,GradientNavigation::ownerProperty,fixture) &&
            SetPropW(gradient,GradientNavigation::imageProperty,image),"gradient focus binding fixture");
        forceForeground(fixture);settledForeground(fixture);
        SetFocus(edit);check(!command(GradientNavigation::focusCanvasOperation,gradient) && GetFocus()==edit,"gradient took focus from an input");
        SetFocus(fixture);
        check(!command(GradientNavigation::focusCanvasOperation,menu) && GetFocus()==fixture,"ordinary menu requested gradient focus");
        const auto recovered=command(GradientNavigation::focusCanvasOperation,gradient);
        if(!recovered || GetFocus()!=policyCanvas){
            GUITHREADINFO info{};info.cbSize=sizeof(info);GetGUIThreadInfo(GetCurrentThreadId(),&info);
            std::fprintf(stderr,"gradient recovery=%lld canvas=%p expected=%p owned=%d active=%p caret=%p capture=%p flags=%u candidate=%lu composition=%d\n",
                static_cast<long long>(recovered),GradientNavigation::keyboardCanvas(gradient,fixture),policyCanvas,
                int(ownMenu(gradient)),info.hwndActive,info.hwndCaret,info.hwndCapture,static_cast<unsigned>(info.flags),
                static_cast<unsigned long>(candidateLists),int(compositionActive));
        }
        check(recovered==1 && GetFocus()==policyCanvas,"gradient did not restore canvas focus");
        RemovePropW(gradient,GradientNavigation::imageProperty);SetFocus(fixture);
        check(!command(GradientNavigation::focusCanvasOperation,gradient) && GetFocus()==fixture,"gradient reused stale canvas focus");
        ShowWindow(gradient,SW_HIDE);DestroyWindow(image);
        forceForeground(fixture);SetFocus(focus);check((command(2)&15)==3,"menu origin disable");
        testTrace=true;
        LockSetForegroundWindow(LSFW_UNLOCK);
        for(int i=0;i<50;++i) {
            check(AllowSetForegroundWindow(child.dwProcessId) && SendMessageW(menu,WM_APP+56,0,0),"fixture could not activate its menu");
            settledForeground(menu);SendMessageW(menu,WM_APP+54,0,0);
            check((command(1)&130)==130 && associated(focus)==nullptr && SendMessageW(menu,WM_APP+53,0,0),"own menu released PS protection or changed menu IME");
            command(4);SendMessageW(control,WM_TIMER,1,0);check(disabledWindow==focus,"own menu renewal lost lease");
            SendMessageW(menu,WM_APP+55,reinterpret_cast<WPARAM>(fixture),0);settledForeground(fixture);
            // Drain activation before focusing the child. SetForegroundWindow
            // can return before the receiving GUI thread has processed WM_ACTIVATE.
            MSG activation{};
            PeekMessageW(&activation,nullptr,0,0,PM_NOREMOVE);
            SetFocus(focus);
            check(GetForegroundWindow()==fixture,"PS return foreground changed");
            {const auto returnState=command(1);const auto returnAssociation=associated(focus);if((returnState&15)!=3 || returnAssociation)std::fprintf(stderr,"loop return state=%llx assoc=%p focus=%p disabled=%p\n",(unsigned long long)returnState,returnAssociation,GetFocus(),disabledWindow);}
            check((command(1)&15)==3 && associated(focus)==nullptr,"PS return exposed an IME gap");
        }
        testTrace=false;
        forceForeground(menu);SendMessageW(menu,WM_APP+54,0,0);deadline=GetTickCount64()-1;SendMessageW(control,WM_TIMER,1,0);
        check(!disabledWindow && associated(focus)==context,"own menu bypassed lease expiry");
        SendMessageW(menu,WM_APP+55,reinterpret_cast<WPARAM>(fixture),0);settledForeground(fixture);SetFocus(focus);check((command(2)&15)==3,"foreign application fixture disable");
        auto foreign=CreateWindowW(L"STATIC",L"Foreign window",WS_OVERLAPPEDWINDOW,580,0,120,100,nullptr,nullptr,module,nullptr);
        ShowWindow(foreign,SW_SHOW);forceForeground(foreign);SetFocus(foreign);SendMessageW(control,WM_TIMER,1,0);
        check(!disabledWindow && associated(focus)==context && !ownMenu(foreign),"foreign application retained PS protection");
        DestroyWindow(foreign);SendMessageW(menu,WM_CLOSE,0,0);check(WaitForSingleObject(child.hProcess,5000)==WAIT_OBJECT_0,"menu fixture normal exit");
        closeChild();settledForeground(fixture);SetFocus(focus);LockSetForegroundWindow(LSFW_LOCK);
        check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"TSF fixture COM");
        ITfThreadMgr* manager=nullptr;ITfDocumentMgr* document=nullptr;ITfContext* text=nullptr;ITfCompartmentMgr* compartments=nullptr;ITfCompartment* keyboard=nullptr;TfClientId client=0;TfEditCookie cookie=0;
        check(SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr,nullptr,CLSCTX_INPROC_SERVER,IID_ITfThreadMgr,reinterpret_cast<void**>(&manager))),"TSF manager");
        check(SUCCEEDED(manager->Activate(&client)),"TSF client");
        const auto associate=[&](ITfDocumentMgr* value){ITfDocumentMgr* previous=nullptr;const auto result=manager->AssociateFocus(focus,value,&previous);if(previous)previous->Release();check(SUCCEEDED(result),"TSF HWND association");};
        check(SUCCEEDED(manager->CreateDocumentMgr(&document)) && SUCCEEDED(document->CreateContext(client,0,nullptr,&text,&cookie)) && SUCCEEDED(document->Push(text)) && SUCCEEDED(manager->SetFocus(document)),"TSF focused context");
        associate(document);check(SUCCEEDED(manager->SetFocus(document)),"TSF associated focus");
        check(SUCCEEDED(text->QueryInterface(IID_ITfCompartmentMgr,reinterpret_cast<void**>(&compartments))) && SUCCEEDED(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_DISABLED,&keyboard)),"TSF keyboard compartment");
        VARIANT prior{},value{};check(SUCCEEDED(keyboard->GetValue(&prior)),"TSF prior value");
        check((command(2)&35)==35 && SUCCEEDED(keyboard->GetValue(&value)) && value.vt==VT_I4 && value.lVal==1,"TSF actual disabled readback");VariantClear(&value);
        check((command(1)&64) && tsf.watching(),"TSF subscriptions not active");
        check((command(3)&15)==5,"TSF explicit restore");keyboard->Release();keyboard=nullptr;
        check(SUCCEEDED(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_DISABLED,&keyboard)) && SUCCEEDED(keyboard->GetValue(&value)) && value.vt==prior.vt && (value.vt==VT_EMPTY || value.lVal==prior.lVal),"TSF original value restoration");
        VariantClear(&value);
        check((command(2)&35)==35,"TSF reset disable");
        check(SUCCEEDED(manager->SetFocus(nullptr)) && (command(4)&35)==35,"temporary absent TSF focus discarded original protection");
        check(SUCCEEDED(manager->SetFocus(document)),"TSF focus return");value.vt=VT_I4;value.lVal=0;
        const auto resetRevision=GetPropW(control,revisionProperty);
        check(SUCCEEDED(keyboard->SetValue(client,&value)),"external TSF reset");VariantClear(&value);
        check((command(1)&35)==3 && disabledWindow,"TSF drift read changed ownership or reported disabled");
        dispatchContextEvents();
        check((command(1)&51)==17 && !disabledWindow,"external TSF reset survived notification handling");
        check(GetPropW(control,revisionProperty)!=resetRevision && !tsf.watching() && tsf.references==1,"TSF reset did not invalidate evidence or release subscriptions");
        check((command(2)&35)==35,"TSF renewed disable");
        ITfDocumentMgr* secondDocument=nullptr;ITfContext* secondText=nullptr;ITfCompartmentMgr* secondCompartments=nullptr;ITfCompartment* secondKeyboard=nullptr;
        check(SUCCEEDED(manager->CreateDocumentMgr(&secondDocument)) && SUCCEEDED(secondDocument->CreateContext(client,0,nullptr,&secondText,&cookie)) && SUCCEEDED(secondDocument->Push(secondText)) && SUCCEEDED(manager->SetFocus(secondDocument)),"second TSF context");
        associate(secondDocument);check(SUCCEEDED(manager->SetFocus(secondDocument)),"second associated focus");
        check(SUCCEEDED(secondText->QueryInterface(IID_ITfCompartmentMgr,reinterpret_cast<void**>(&secondCompartments))) && SUCCEEDED(secondCompartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_DISABLED,&secondKeyboard)),"second keyboard compartment");
        VARIANT secondPrior{};check(SUCCEEDED(secondKeyboard->GetValue(&secondPrior)),"second TSF original");
        dispatchContextEvents();
        check((command(1)&51)==17 && !disabledWindow,"notification accepted a different TSF context");
        check(SUCCEEDED(keyboard->GetValue(&value)) && value.vt==VT_I4 && value.lVal==0,"old TSF context not restored");VariantClear(&value);
        check(SUCCEEDED(secondKeyboard->GetValue(&value)) && value.vt==secondPrior.vt && (value.vt==VT_EMPTY || value.lVal==secondPrior.lVal),"unverified new TSF context modified");VariantClear(&value);
        check((command(2)&35)==35 && (command(3)&15)==5,"fresh TSF context cannot be independently protected and restored");
        for(int i=0;i<20;i++)check((command(2)&99)==99 && (command(3)&15)==5 && tsf.references==1 && !tsf.watching(),"repeated lease leaked subscriptions or failed readback");
        VariantClear(&secondPrior);secondKeyboard->Release();secondCompartments->Release();associate(document);manager->SetFocus(document);secondDocument->Pop(TF_POPF_ALL);secondText->Release();secondDocument->Release();
        SetFocus(policyCanvas);
        check(SUCCEEDED(manager->SetFocus(document)),"policy TSF initial context");
        check((SendMessageW(control,controlMessage,(12345<<8)|5,1)&0x120)==0x120 &&
            tsf.currentDisabled(),"focus policy did not disable the current TSF context");
        value.vt=VT_I4;value.lVal=0;
        check(SUCCEEDED(keyboard->SetValue(client,&value)) && !tsf.currentDisabled(),"focus policy fixture did not reset TSF");
        VariantClear(&value);
        dispatchContextEvents();
        check(tsf.currentDisabled() && !associated(policyCanvas) && GetKeyboardLayout(0)==layout,
            "focus policy waited for polling after a TSF notification");
        // Pass a held Zoom shortcut through the production queue hook on our own canvas.
        const auto zoomMessage=[&](UINT kind,LPARAM flags){
            check(PostMessageW(policyCanvas,kind,'Z',flags)!=0,"queue Z");
            MSG message{};
            check(PeekMessageW(&message,policyCanvas,kind,kind,PM_REMOVE) &&
                message.message==kind && message.wParam=='Z' && message.lParam==flags,"Z edge lost or rewritten");
            DispatchMessageW(&message);
            check(GetFocus()==policyCanvas && !associated(policyCanvas) && tsf.currentDisabled(),
                "held Z enabled the canvas IME");
        };
        zoomMessage(WM_KEYDOWN,0x002c0001);
        for(int repeat=0;repeat<32;++repeat){
            Sleep(repeat==0?500:32);
            MSG pending{};
            while(PeekMessageW(&pending,control,0,0,PM_REMOVE))DispatchMessageW(&pending);
            zoomMessage(WM_KEYDOWN,0x402c0001);
        }
        zoomMessage(WM_KEYUP,0xc02c0001);
        check(GetKeyboardLayout(0)==layout,"held Z changed keyboard layout");
        std::puts("Held Z: initial down, 32 repeats and release delivered with canvas IMM/TSF protection");
        SetFocus(edit);
        check(SUCCEEDED(keyboard->GetValue(&value)) && value.vt==VT_I4 && value.lVal==0,
            "edit focus did not restore the TSF compartment value");VariantClear(&value);
        check(!tsf.context && !tsf.keyboard && !focusCount && !policyRestoreFailed,
            "edit focus retained transient TSF or IMM ownership");
        check(tsf.watching(),"edit focus dropped the policy's thread subscription");
        check(!(SendMessageW(control,controlMessage,(12345<<8)|5,0)&0x300),"policy TSF fixture did not release");
        VariantClear(&prior);VariantClear(&value);keyboard->Release();compartments->Release();manager->SetFocus(nullptr);document->Pop(TF_POPF_ALL);text->Release();document->Release();manager->Deactivate();manager->Release();CoUninitialize();
        // Focus policy: synchronous IMM detach in WM_SETFOCUS, no lease, no
        // mouse/edit-key restoration, PSFloatC dialogs excluded.
        const auto policy=[&](int enable){return SendMessageW(control,controlMessage,(12345<<8)|5,enable);};
        forceForeground(fixture);settledForeground(fixture);SetFocus(policyCanvas);
        check(associated(policyCanvas)==policyCanvasContext,"policy fixture association");
        check((policy(1)&0x100) && focusPolicy,"focus policy enable");
        check(associated(policyCanvas)==nullptr && focusCount==1,"canvas sync disable");
        const LRESULT currentHimcNull=LRESULT(1)<<40;
        check((state(policyCanvas,true)&currentHimcNull) && !(state(edit,true)&currentHimcNull),
              "HIMC readback did not identify only the current protected focus");
        check((command(1)>>16&0xff)==1 && ((command(1)>>24)&0xff)==2,"policy state count or reason");
        check(GetKeyboardLayout(0)==layout,"policy changed keyboard profile");
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(associated(policyCanvas)==nullptr && focusCount==1,"mouse down released policy protection");
        for(int key:{int('T'),int(VK_RETURN),int(VK_F2)}){SendMessageW(control,controlMessage,(12345<<8)|6,0);SendMessageW(policyCanvas,WM_KEYDOWN,key,0);}
        check(associated(policyCanvas)==nullptr && focusCount==1,"edit key released policy protection");
        deadline=GetTickCount64()-1;forceForeground(fixture);SetFocus(policyCanvas);SendMessageW(control,WM_TIMER,1,0);
        check(associated(policyCanvas)==nullptr && focusCount==1,"policy lease expiry released protection");
        SetFocus(edit);
        check(associated(policyCanvas)==policyCanvasContext && focusCount==0,"edit focus did not restore policy context");
        HWND tabs[12]{};HIMC originalTabContexts[12]{};
        for(int index=0;index<12;++index){
            tabs[index]=CreateWindowW(L"PSViewC",L"",WS_CHILD|WS_VISIBLE,0,0,24,24,fixture,nullptr,module,nullptr);
            originalTabContexts[index]=ImmCreateContext();
            check(tabs[index] && originalTabContexts[index],"failed to create tab fixture");
            ImmAssociateContext(tabs[index],originalTabContexts[index]);
            SetFocus(tabs[index]);
            check(associated(tabs[index])==nullptr,"tab failed synchronous non-input protection");
        }
        SetFocus(edit);
        for(int index=0;index<12;++index){
            check(associated(tabs[index])==originalTabContexts[index],"tab lost its original IME association");
            ImmAssociateContext(tabs[index],nullptr);DestroyWindow(tabs[index]);ImmDestroyContext(originalTabContexts[index]);
        }
        SetFocus(policyCanvas);
        check(associated(policyCanvas)==nullptr && focusCount==1,"canvas refocus not disabled");
        // Some IMEs synchronously deliver WM_IME_SETCONTEXT during fixture setup.
        // Stage the reassociation, then exercise the independent language-change edge.
        changing=true;
        ImmAssociateContext(policyCanvas,policyCanvasContext);
        changing=false;
        check(associated(policyCanvas)==policyCanvasContext,"policy reapply precondition");
        check(!(state(policyCanvas,true)&currentHimcNull),"reassociated HIMC was reported as absent");
        SendMessageW(policyCanvas,WM_INPUTLANGCHANGE,0,reinterpret_cast<LPARAM>(layout));
        check(associated(policyCanvas)==nullptr && focusCount==1,"input language change did not reapply policy");
        check(GetKeyboardLayout(0)==layout,"language reapply changed keyboard profile");
        ShowWindow(policyDialog,SW_SHOW);forceForeground(policyDialog);settledForeground(policyDialog);SetFocus(policyDialogView);
        check(associated(policyCanvas)==policyCanvasContext && focusCount==0,"float dialog PSViewC restored policy context");
        check(associated(policyDialogView)==policyDialogContext,"float dialog lost its IME context");
        forceForeground(fixture);settledForeground(fixture);SetFocus(policyCanvas);
        check(associated(policyCanvas)==nullptr && focusCount>=1,"return to canvas did not reapply policy");
        auto policyForeign=CreateWindowW(L"STATIC",L"Foreign policy window",WS_OVERLAPPEDWINDOW,620,0,120,100,nullptr,nullptr,module,nullptr);
        ShowWindow(policyForeign,SW_SHOW);forceForeground(policyForeign);SetFocus(policyForeign);SendMessageW(control,WM_TIMER,1,0);
        check(focusPolicy && focusCount==0 && associated(policyCanvas)==policyCanvasContext,"foreground loss did not restore policy");
        forceForeground(fixture);settledForeground(fixture);SetFocus(policyCanvas);
        check(associated(policyCanvas)==nullptr && focusCount>=1,"foreground return did not reapply policy");
        // Replay the activation notification while retaining the same HWND and
        // without pumping either a focus message or the policy timer.
        check(restoreFocus(PolicyRestoreForeground) && GetFocus()==policyCanvas &&
              associated(policyCanvas)==policyCanvasContext,"same-focus activation precondition");
        CWPSTRUCT activation{0,WA_CLICKACTIVE,WM_ACTIVATE,fixture};
        compositionTick=GetTickCount64();compositionActive=true;
        observeMessage(activation);
        check(associated(policyCanvas)==policyCanvasContext,"activation detached an active composition");
        compositionActive=false;
        observeMessage(activation);
        check(associated(policyCanvas)==nullptr && focusCount==1 && policyReason==PolicyActivateCanvas,
              "activation left first key unprotected");
        MSG firstLetter{policyCanvas,WM_KEYDOWN,'V',1,GetTickCount(),{}};
        auto queuedLetter=[&](WPARAM mode=PM_REMOVE){
            InputContextQueueHook(HC_ACTION,mode,reinterpret_cast<LPARAM>(&firstLetter));
            check(firstLetter.message==WM_KEYDOWN && firstLetter.wParam=='V',"workspace swallowed a letter");
        };
        changing=true;ImmAssociateContext(policyCanvas,policyCanvasContext);changing=false;
        check(state(policyCanvas,true)&0x200,"stale HIMC reported protected");
        queuedLetter(PM_NOREMOVE);
        check(associated(policyCanvas)==policyCanvasContext,"peek changed association");
        compositionActive=true;compositionTick=GetTickCount64();
        queuedLetter();verifyContext();
        check(associated(policyCanvas)==policyCanvasContext,"first key interrupted composition");
        compositionActive=false;
        queuedLetter();
        check(!associated(policyCanvas) && GetKeyboardLayout(0)==layout,"first key missed silent reassociation");
        SetFocus(edit);
        firstLetter.hwnd=edit;
        const auto editIme=associated(edit);
        queuedLetter();
        check(associated(edit)==editIme && !focusCount,"edit letter interrupted IME");
        SetFocus(policyCanvas);firstLetter.hwnd=policyCanvas;
        check(canvasEntry(policyCanvas,CanvasClickText),"app switch text-edit precondition");
        const CWPSTRUCT deactivation{0,0,WM_ACTIVATEAPP,fixture};
        observeMessage(deactivation);
        observeMessage(activation);
        queuedLetter();
        check(canvasTextEditing && associated(policyCanvas)==policyCanvasContext,
              "app switch stopped an active canvas text edit");
        canvasExitApply(canvasEpoch,CanvasEsc);
        check(!canvasTextEditing && associated(policyCanvas)==nullptr,"text exit after app switch");
        ImmAssociateContext(policyCanvas,policyForeignContext);
        SetFocus(edit);
        check(associated(policyCanvas)==policyForeignContext && focusCount==0,"policy overwrote PS replacement");
        SetFocus(policyCanvas);
        check(associated(policyCanvas)==nullptr && focusCount==1,"replacement canvas not disabled");
        SetFocus(edit);
        check(associated(policyCanvas)==policyForeignContext && focusCount==0,"policy did not restore newest PS association");
        auto rootContext=ImmCreateContext();check(rootContext!=nullptr,"policy root context");ImmAssociateContext(fixture,rootContext);
        SetFocus(policyCanvas);check(associated(policyCanvas)==nullptr && focusCount==1,"root fixture precondition");
        SetFocus(fixture);
        check(associated(fixture)==nullptr && focusCount==2,"root window was not disabled");
        SetFocus(edit);
        check(associated(fixture)==rootContext && associated(policyCanvas)==policyForeignContext && focusCount==0,"root/edit focus did not restore all policy contexts");
        SetFocus(policyCanvas);check(associated(policyCanvas)==nullptr,"policy off precondition");
        check((policy(0)&0x300)==0 && !focusPolicy && focusCount==0 && associated(policyCanvas)==policyForeignContext,"policy disable did not confirm restoration");
        check((policy(1)&0x100) && associated(policyCanvas)==nullptr,"policy re-enable persistence");
        {
            WNDCLASSW hostClass{};hostClass.lpfnWndProc=DefWindowProcW;hostClass.hInstance=module;hostClass.lpszClassName=frameEndpointClass;RegisterClassW(&hostClass);
            const auto host=CreateWindowW(frameEndpointClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,nullptr);
            SetPropW(host,frameOwnerProp,reinterpret_cast<HANDLE>(ULONG_PTR(GetCurrentProcessId())));
            check(configureFrameHost(host),"F endpoint binding failed");
            RemovePropW(control,frameHostProp);RemovePropW(control,tabEditHostProp);
            check(configureFrameHost(host) && GetPropW(control,frameHostProp)==host &&
                  GetPropW(control,tabEditHostProp)==host,"same-host repair failed");
            typeToolKnown=true;typeToolActive=false;frameLayerClick=nullptr;
            check(frameNonInput(),"known canvas non-input F not eligible");
            {
                CapsClaimShared claims{};
                const auto previous=capsClaimView;
                capsClaimView=&claims;
                MSG tab{policyCanvas,WM_KEYDOWN,VK_TAB,1,GetTickCount(),{}};
                check(!takeMissedTab(tab),"Tab fallback without host approval");
                SetPropW(host,tabFallbackFocusProp,policyCanvas);
                check(takeMissedTab(tab),"Unclaimed canvas Tab leaked to Photoshop");
                tab.lParam=0x40000001;
                check(takeMissedTab(tab),"Tab fallback repeat leaked");
                tab.message=WM_KEYUP;
                check(takeMissedTab(tab) && !takeMissedTab(tab),"Tab release was not paired");
                MSG request{};
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE) &&
                    !PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Tab fallback dispatched more than once");
                tab.message=WM_KEYDOWN;tab.lParam=1;
                BYTE saved[256]{},modified[256]{};
                check(GetKeyboardState(saved)!=0,"Tab fixture keyboard state");
                for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL}){
                    std::copy(saved,saved+256,modified);modified[vk]=0x80;
                    check(SetKeyboardState(modified)!=0 && !takeMissedTab(tab),"Modified Tab intercepted");
                }
                check(SetKeyboardState(saved)!=0,"Tab modifier restore");
                auto toolMessage=[&](UINT msg,WPARAM key,LPARAM bits=1){
                    MSG m{policyCanvas,msg,key,bits,GetTickCount(),{}};
                    toolOverlap.filter(m);
                    return m;
                };
                auto nextTap=[&](WPARAM key){
                    MSG tap{};
                    while(PeekMessageW(&tap,control,toolTapWake,toolTapWake,PM_REMOVE)){
                        if(tap.message==toolTapWake)continue; // invalidated by a physical release
                        return tap.message==WM_KEYUP && tap.wParam==key && tap.hwnd==policyCanvas &&
                               (tap.lParam&0xc0000000u)==0xc0000000u;
                    }
                    return false;
                };
                const std::string tools="ABCEGIJKLMOPSTUVWY";
                for(const auto initial:tools)for(const auto second:tools){
                    if(initial==second || initial=='W' || second=='W')continue;
                    toolOverlap.clear();
                    check(toolMessage(WM_KEYDOWN,initial).wParam==WPARAM(initial) && nextTap(initial),"Missing primary tap");
                    check(!toolMessage(WM_KEYDOWN,initial,1LL<<30).message,"Repeat reselected primary tool");
                    check(toolMessage(WM_KEYDOWN,second).wParam==WPARAM(second) && nextTap(second),"Delayed follow-up tool");
                    check(!toolMessage(WM_KEYUP,initial).message && !toolMessage(WM_KEYUP,second).message,
                          "Late physical releases reached Photoshop twice");
                }
                toolOverlap.clear();
                toolMessage(WM_KEYDOWN,'T');
                check(toolMessage(WM_KEYUP,'T').wParam=='T' && !nextTap('T'),"Early release duplicated");
                check(toolMessage(WM_KEYDOWN,'B').wParam=='B' && nextTap('B'),"Non-overlap after T was spring-loaded");
                toolMessage(WM_KEYUP,'B');
                for(const auto key:tools){
                    if(key=='W')continue;
                    toolOverlap.clear();
                    check(toolMessage(WM_KEYDOWN,key).wParam==WPARAM(key) && nextTap(key),"Standalone tool tap missing");
                    check(!toolMessage(WM_KEYDOWN,key,1LL<<30).message && !toolMessage(WM_KEYUP,key).message,
                          "Standalone repeat or physical release leaked");
                }
                for(int key:{'Z','H','R','D','X','Q',' '}){
                    toolOverlap.clear();
                    check(toolMessage(WM_KEYDOWN,key).wParam==WPARAM(key) && !nextTap(key) &&
                          toolMessage(WM_KEYUP,key).wParam==WPARAM(key),"Unrelated long press changed");
                }
                for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL,VK_SPACE}){
                    std::copy(saved,saved+256,modified);modified[vk]=0x80;
                    check(SetKeyboardState(modified)!=0,"Tool modifier fixture");
                    for(const auto key:tools){
                        toolOverlap.clear();
                        check(toolMessage(WM_KEYDOWN,key).wParam==WPARAM(key) && !nextTap(key) &&
                              toolMessage(WM_KEYUP,key).wParam==WPARAM(key),"Modified tool became a tap");
                    }
                }
                check(SetKeyboardState(saved)!=0,"Tool modifier restore");
                MSG selection{};
                for(const auto previous:tools){
                    toolOverlap.clear();
                    if(previous!='W'){
                        toolMessage(WM_KEYDOWN,previous);
                        check(nextTap(previous) && !toolMessage(WM_KEYUP,previous).message,"Prior release duplicated");
                    }
                    check(!toolMessage(WM_KEYDOWN,'W').message && toolOverlap.waitingSelection,"W prematurely delivered");
                    check(!toolMessage(WM_KEYDOWN,'W',1LL<<30).message,"W repeat leaked");
                    check(!toolMessage(WM_KEYUP,'W').message && toolOverlap.waitingSelection,"Quick W released early");
                    toolOverlap.at(0).down.time-=ToolOverlap::selectionDebounce;
                    toolOverlap.selectionReady();
                    if(previous!='W'){
                        check(toolOverlap.waitingSelection,"W ignored previous tool transition");
                        toolOverlap.lastToolTick-=ToolOverlap::selectionGap;
                        toolOverlap.selectionReady();
                    }
                    for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                        check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                              selection.message==kind && selection.wParam=='W',"Queued W pair was lost");
                }
                auto selectW=[&](){
                    toolOverlap.clear();
                    check(!toolMessage(WM_KEYDOWN,'W').message,"W wait missing");
                    toolOverlap.at(0).down.time-=ToolOverlap::selectionDebounce;
                    toolOverlap.selectionReady();
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYDOWN && selection.wParam=='W' && nextTap('W'),"W fixture");
                    check(!toolMessage(WM_KEYUP,'W').message,"W fixture release");
                };
                for(const auto middle:tools)for(bool earlyUp:{false,true}){
                    if(middle=='W')continue;
                    selectW();
                    check(!toolMessage(WM_KEYDOWN,middle).message && toolOverlap.waitingSelection,"Premature tool after W");
                    if(earlyUp)check(!toolMessage(WM_KEYUP,middle).message,"Intermediate release leaked");
                    check(!toolMessage(WM_KEYDOWN,'W').message && toolOverlap.waitingSelection,"Return to W missed");
                    if(!earlyUp)check(!toolMessage(WM_KEYUP,middle).message,"Superseded Intermediate release leaked");
                    check(!toolMessage(WM_KEYUP,'W').message,"W up leaked");
                    toolOverlap.at(0).down.time-=ToolOverlap::selectionDebounce;
                    toolOverlap.lastToolTick-=ToolOverlap::selectionGap;
                    toolOverlap.selectionReady();
                    for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                        check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                              selection.message==kind && selection.wParam=='W',"Intermediate tool reached PS");
                    check(!PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE),"Stale intermediate");
                    selectW();
                    toolMessage(WM_KEYDOWN,middle);
                    if(earlyUp)toolMessage(WM_KEYUP,middle);
                    toolOverlap.at(0).down.time-=500;
                    toolOverlap.selectionReady();
                    check(toolOverlap.waitingSelection,"Busy queue skipped coalescing");
                    toolOverlap.at(0).received-=ToolOverlap::departureLimit;
                    toolOverlap.selectionReady();
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYDOWN && selection.wParam==WPARAM(middle),"Direct tool lost after W");
                    if(earlyUp)check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYUP && selection.wParam==WPARAM(middle),"Tool pair lost");
                    else check(nextTap(middle) && !toolMessage(WM_KEYUP,middle).message,"Held tool released twice");
                }
                selectW();
                toolMessage(WM_KEYDOWN,'V');
                MSG move{policyCanvas,WM_MOUSEMOVE,0,0,GetTickCount(),{5,5}};
                toolOverlap.filter(move);
                check(move.message==WM_MOUSEMOVE && PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                      selection.message==WM_KEYDOWN && selection.wParam=='V' && nextTap('V'),"Pointer movement delayed V");
                toolMessage(WM_KEYUP,'V');
                selectW();
                toolMessage(WM_KEYDOWN,'L');
                SetFocus(edit);
                toolOverlap.selectionReady();
                check(!PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE),"L crossed into input");
                SetFocus(policyCanvas);
                selectW();
                toolOverlap.lastToolTick-=ToolOverlap::returnWindow;
                check(toolMessage(WM_KEYDOWN,'L').wParam=='L' && nextTap('L'),"Idle L delayed");
                toolMessage(WM_KEYUP,'L');
                selectW();
                toolOverlap.breakSequence();
                check(toolMessage(WM_KEYDOWN,'L').wParam=='L' && nextTap('L'),"Gesture retained previous W");
                toolMessage(WM_KEYUP,'L');
                for(bool physical:{true,false}){
                    toolOverlap.clear();
                    toolMessage(WM_KEYDOWN,'L');
                    check(nextTap('L') && !toolMessage(WM_KEYUP,'L').message,"L release leaked");
                    toolMessage(WM_KEYDOWN,'W');
                    toolOverlap.lastToolTick-=395;
                    toolOverlap.at(0).down.time-=320;
                    toolOverlap.selectionReady();
                    check(toolOverlap.waitingSelection,"Held W delivered before physical release");
                    if(physical)check(!toolMessage(WM_KEYUP,'W').message,"W up leaked");
                    else {
                        toolOverlap.at(0).down.time-=ToolOverlap::selectionHoldLimit-320;
                        toolOverlap.selectionReady();
                    }
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYDOWN && selection.wParam=='W',"Delayed W down lost");
                    if(physical)check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYUP && selection.wParam=='W',"Delayed W up lost");
                    else check(nextTap('W') && !toolMessage(WM_KEYUP,'W').message,"Held W did not finish once");
                }
                for(int scenario=0;scenario<4;++scenario){
                    toolOverlap.clear();toolMessage(WM_KEYDOWN,'W');
                    if(scenario==0)SetFocus(edit);
                    else if(scenario==1)toolOverlap.at(0).down.time-=ToolOverlap::selectionDebounce;
                    else {
                        if(scenario==3)check(!toolMessage(WM_KEYUP,'W').message,"W up leaked");
                        check(toolMessage(WM_KEYDOWN,'C').wParam=='C' && nextTap('C'),"Following C delayed");
                        if(scenario==2)check(!toolMessage(WM_KEYUP,'W').message,"Superseded W released");
                        check(!toolMessage(WM_KEYUP,'C').message,"C released twice");
                    }
                    toolOverlap.selectionReady();
                    if(scenario!=1){
                        check(!PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE),"Stale W replayed");
                        if(scenario==0)SetFocus(policyCanvas);
                    }else{
                        check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                              selection.message==WM_KEYDOWN && selection.wParam=='W' && nextTap('W'),"Held W lost");
                        check(!toolMessage(WM_KEYUP,'W').message,"W released twice");
                    }
                }
                toolOverlap.clear();
                toolMessage(WM_KEYDOWN,'T');
                SetFocus(edit);
                check(!nextTap('T'),"Tap release crossed into text input");
                SetFocus(policyCanvas);
                // Reproduce a busy PS queue between a delayed down and its
                // paired release, including a stall past the stale-down limit.
                for(DWORD stall:{320u,1373u,2500u}){
                    toolOverlap.clear();
                    toolMessage(WM_KEYDOWN,'W');
                    toolMessage(WM_KEYUP,'W');
                    toolOverlap.at(0).down.time-=500;
                    toolOverlap.selectionReady();
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYDOWN && selection.wParam=='W',"Busy W down");
                    const auto issued=selection.time-stall;
                    toolOverlap.at(0).down.time=issued;
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYUP && selection.wParam=='W' && selection.time==issued,
                          "Busy W release extended a tap or expired");
                }
                toolOverlap.clear();
                std::copy(saved,saved+256,modified);modified['A']=0x80;
                check(SetKeyboardState(modified)!=0,"A G E W fixture");
                auto scan=[&](int key){return LPARAM(1u|(MapVirtualKeyW(key,MAPVK_VK_TO_VSC)<<16));};
                for(int key:{'A','G','E','W'})
                    check(!toolMessage(WM_KEYDOWN,key,scan(key)).message && toolOverlap.waitingSelection,"Burst tool leaked");
                for(int key:{'W','E','G','A'})
                    check(!toolMessage(WM_KEYUP,key).message,"Reverse release leaked");
                toolOverlap.at(0).received-=500;
                toolOverlap.selectionReady();
                for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==kind && selection.wParam=='W',"Fast rollover lost its last key");
                check(!toolOverlap.finishedMask && !toolOverlap.count && SetKeyboardState(saved),"Burst cleanup");
                for(const auto key:tools){
                    toolOverlap.clear();
                    check(!toolMessage(WM_KEYDOWN,key,scan(key)).message && toolOverlap.waitingSelection,"Initial press escaped");
                    check(!toolMessage(WM_KEYUP,key,scan(key)|0xc0000000u).message,"Physical tap leaked");
                    toolOverlap.at(0).down.time-=300;
                    toolOverlap.at(0).received-=300;
                    toolOverlap.selectionReady();
                    for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                        check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                              selection.message==kind && selection.wParam==WPARAM(key),"Single physical tap lost");
                }
                // Real rapid rolls with intervening key-ups. A repeated
                // down of an older held key must not win the selection.
                for(const std::string sequence:{"MUMuPWPpwm","LJLBbAlSJsWwja","JjYAAaVYEySEves"}){
                    toolOverlap.clear();
                    unsigned held=0;
                    int winner=0;
                    for(char ch:sequence){
                        const bool press=ch<='Z';
                        const int key=press?ch:ch-'a'+'A';
                        const auto bit=ToolOverlap::keyBit(key);
                        const bool repeated=press && (held&bit);
                        if(press && !repeated)winner=key;
                        const auto flags=press?(repeated?0x40000000u:0u):0xc0000000u;
                        held=press?(held|bit):(held&~bit);
                        check(!toolMessage(press?WM_KEYDOWN:WM_KEYUP,key,scan(key)|flags).message,
                              "Early release exposed an intermediate shortcut");
                        if(repeated && key=='Y' && winner=='V'){
                            // On the 311-layer PSD an older Y repeated as
                            // the V -> E gap stretched to 97 ms. Exercise
                            // the timer tick inside that gap deterministically.
                            auto& v=toolOverlap.at(0);
                            v.received=GetTickCount()-97;
                            const auto received=v.received;
                            check(!toolMessage(WM_KEYDOWN,'Y',scan('Y')|0x40000000u).message &&
                                  v.received==received,"Repeat reset the physical deadline");
                            toolOverlap.selectionReady();
                            check(toolOverlap.waitingSelection && v.down.wParam=='V',
                                  "Intermediate V escaped on the timer tick");
                            v.received-=ToolOverlap::selectionDebounce;
                            check(!toolOverlap.selectionDelay(v),"Older repeat stalled a real V");
                        }
                    }
                    check(!held && toolOverlap.waitingSelection && toolOverlap.count==1,"Missing rolled tool");
                    toolOverlap.at(0).received-=500;
                    toolOverlap.selectionReady();
                    for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                        check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                              selection.message==kind && selection.wParam==WPARAM(winner),"Wrong final tool pair");
                    check(!toolOverlap.finishedMask && !toolOverlap.count && !toolOverlap.heldMask,
                          "Tool still held after interleaved rollover");
                }
                // W followed by a five-key rollover. No timer or queue
                // turn between the physical edges, even on a busy PS thread.
                for(bool reverse:{true,false}){
                    selectW();
                    for(int key:{'C','J','U','Y','G'})
                        check(!toolMessage(WM_KEYDOWN,key,scan(key)).message,"Rollover leaked intermediate tool");
                    auto release=[&](int k){return toolMessage(WM_KEYUP,k,scan(k)|0xc0000000u);};
                    if(!reverse)for(int key:{'C','J','U','Y'})
                        check(!release(key).message,"Earlier release leaked");
                    MSG down=release('G');
                    check(down.message==WM_KEYDOWN && down.wParam=='G' && down.hwnd==policyCanvas &&
                          !toolOverlap.waitingSelection,"G still waiting for timer after rollover");
                    if(reverse)for(int key:{'Y','U','J','C'})
                        check(!release(key).message,"Earlier reverse release leaked");
                    toolOverlap.selectionReady();
                    check(PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE) &&
                          selection.message==WM_KEYUP && selection.wParam=='G' && selection.time==down.time,
                          "Rollover lost matched G release");
                    check(!toolOverlap.finishedMask && !toolOverlap.count && !toolOverlap.heldMask &&
                          !PeekMessageW(&selection,control,toolWake,toolWake,PM_REMOVE),"Extra rollover message");
                }
                // Mix physical edges, repeats, out-of-order releases and
                // private wakes. The seed and case number reproduce failures.
                std::mt19937 randomKeys(151500882u);
                for(unsigned trial=0;trial<1000;++trial){
                    toolOverlap.clear();
                    WPARAM active=0,last=0,expected=0;
                    const auto verify=[&](bool valid){
                        if(!valid)throw std::runtime_error("Tool sequence 151500882 case "+std::to_string(trial));
                    };
                    const auto accept=[&](const MSG& event){
                        if(event.message==WM_KEYDOWN){
                            verify(!active && !(event.lParam&0x40000000u));
                            active=last=event.wParam;
                        }else if(event.message==WM_KEYUP){
                            verify(active && active==event.wParam);
                            active=0;
                        }
                    };
                    const auto drain=[&](unsigned turns){
                        while(turns--){
                            if(toolOverlap.waitingSelection){
                                toolOverlap.at(0).down.time-=500;
                                toolOverlap.at(0).received-=500;
                                toolOverlap.lastToolTick-=500;
                                toolOverlap.selectionReady();
                            }
                            MSG wake{};
                            if(!PeekMessageW(&wake,control,toolWake,toolTapWake,PM_REMOVE))break;
                            accept(wake);
                        }
                    };
                    auto order=tools;
                    const unsigned n=2+randomKeys()%9;
                    for(unsigned i=0;i<n;++i){
                        std::swap(order[i],order[i+randomKeys()%(order.size()-i)]);
                        expected=order[i];
                        accept(toolMessage(WM_KEYDOWN,expected,trial%2?scan(int(expected)):1));
                        if(randomKeys()%2)accept(toolMessage(WM_KEYDOWN,order[randomKeys()%(i+1)],1LL<<30));
                        drain(randomKeys()%3);
                    }
                    for(unsigned i=n;i;--i){
                        std::swap(order[i-1],order[randomKeys()%i]);
                        accept(toolMessage(WM_KEYUP,order[i-1]));
                        drain(randomKeys()%3);
                    }
                    drain(64);
                    verify(!active && last==expected && !toolOverlap.first && !toolOverlap.count &&
                           !toolOverlap.tap && !toolOverlap.wake && !toolOverlap.finishedMask && !toolOverlap.heldMask);
                }
                std::puts("1000 randomized tool key sequences passed (seed 151500882)");
                auto overlap=[&](){
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['A']=0x80;
                    check(SetKeyboardState(modified)!=0,"Tool rollover key state");
                    check(toolMessage(WM_KEYDOWN,'A').wParam=='A',"A down swallowed");
                    check(!toolMessage(WM_KEYDOWN,'T').message,"Overlapping T dispatched before A release");
                    check(!toolMessage(WM_KEYDOWN,'A',1LL<<30).message,"A repeat reclaimed T");
                };
                overlap();
                check(!toolMessage(WM_KEYUP,'T').message,"Early T release leaked");
                check(toolMessage(WM_KEYUP,'A').wParam=='A',"A release swallowed");
                MSG queuedTool{};
                check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                      queuedTool.hwnd==policyCanvas && queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T',
                      "Overlapping T was not delivered after A");
                check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                      queuedTool.message==WM_KEYUP && queuedTool.wParam=='T',"T release lost");
                overlap();
                toolMessage(WM_KEYUP,'A');
                check(!toolMessage(WM_KEYUP,'T').message,"T release overtook the pending T down");
                for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==kind && queuedTool.wParam=='T',"Rapid release order changed");
                overlap();
                toolMessage(WM_KEYUP,'A');
                SetFocus(edit);
                check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                      queuedTool.message==toolWake,"Deferred tool key entered an edit");
                SetFocus(policyCanvas);
                // Delayed toolWake must refresh MSG.time so waiting behind V does
                // not trigger Photoshop's ~200ms Spring-Loaded snap-back.
                {
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['V']=0x80;
                    check(SetKeyboardState(modified)!=0,"Stale-time rollover key state");
                    const DWORD oldTick=GetTickCount()-280;
                    MSG vDown{policyCanvas,WM_KEYDOWN,'V',1,oldTick-40,{}};
                    toolOverlap.filter(vDown);
                    check(vDown.wParam=='V',"V down swallowed");
                    MSG tDown{policyCanvas,WM_KEYDOWN,'T',1,oldTick,{}};
                    toolOverlap.filter(tDown);
                    check(!tDown.message,"Delayed T down not held behind V");
                    check(toolMessage(WM_KEYUP,'V').wParam=='V',"V up swallowed");
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T' &&
                          DWORD(GetTickCount()-queuedTool.time)<100,
                          "Deferred T kept stale timestamp that triggers PS spring-loaded snap-back");
                    check(toolMessage(WM_KEYUP,'T').wParam=='T',"Delayed T up swallowed");
                }
                // Other PS tool keys (e.g. M/B/U -> T) must also be protected,
                // while navigation holds (H/Z/R) remain untouched.
                {
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['M']=0x80;
                    check(SetKeyboardState(modified)!=0,"M->T rollover state");
                    check(toolMessage(WM_KEYDOWN,'M').wParam=='M',"M down swallowed");
                    check(!toolMessage(WM_KEYDOWN,'T').message,"M->T overlap leaked");
                    check(toolMessage(WM_KEYUP,'M').wParam=='M',"M up swallowed");
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T',"M->T delivery lost");
                    toolMessage(WM_KEYUP,'T');
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['H']=0x80;
                    check(SetKeyboardState(modified)!=0,"H navigation state");
                    check(toolMessage(WM_KEYDOWN,'H').wParam=='H',"H down swallowed");
                    check(toolMessage(WM_KEYDOWN,'T').wParam=='T',"H navigation delayed T");
                    toolMessage(WM_KEYUP,'H');toolMessage(WM_KEYUP,'T');
                }
                // Long-held V (>2000ms) and click-while-holding-V must keep tracking
                // held V so subsequent T rollover does not jump back to V.
                {
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['V']=0x80;
                    check(SetKeyboardState(modified)!=0,"Long-held V key state");
                    MSG vDown{policyCanvas,WM_KEYDOWN,'V',1,GetTickCount()-2500,{}};
                    toolOverlap.filter(vDown);
                    check(!toolMessage(WM_KEYDOWN,'T').message,"Long-held V->T overlap leaked");
                    check(toolMessage(WM_KEYUP,'V').wParam=='V',"Long-held V up swallowed");
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T',"Long-held V->T delivery lost");
                    toolMessage(WM_KEYUP,'T');
                    toolOverlap.clear();
                    typeToolKnown=true;typeToolActive=false;frameTypeUntil=0;
                    check(toolMessage(WM_KEYDOWN,'V').wParam=='V',"Click-held V down swallowed");
                    SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
                    check(!toolMessage(WM_KEYDOWN,'T').message,"Click-while-holding-V leaked T overlap");
                    check(toolMessage(WM_KEYUP,'V').wParam=='V',"Click-held V up swallowed");
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T',"Click-held V->T delivery lost");
                    toolMessage(WM_KEYUP,'T');
                }
                // Third tool before the first wake, both before and after V up.
                for(int third:{'A','B'})for(bool early:{false,true}){
                    toolOverlap.clear();
                    check(toolMessage(WM_KEYDOWN,'V').wParam=='V',"V down");
                    check(!toolMessage(WM_KEYDOWN,'T').message,"T down escaped");
                    if(early)check(!toolMessage(WM_KEYDOWN,third).message,"Third tool overtook T");
                    check(!toolMessage(WM_KEYUP,'T').message,"Unpaired T up");
                    check(toolMessage(WM_KEYUP,'V').wParam=='V',"V up");
                    if(!early)check(!toolMessage(WM_KEYDOWN,third).message,"Third tool erased deferred T");
                    check(!toolMessage(WM_KEYUP,third).message,"Unpaired third release");
                    for(int key:{int('T'),third})for(UINT kind:{WM_KEYDOWN,WM_KEYUP})
                        check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                              queuedTool.message==kind && queuedTool.wParam==WPARAM(key),"Rollover pair missing or reordered");
                    check(!PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE),"Extra tool wake");
                }
                // 3-key sequence: V down -> T down -> T up -> V up -> wake#1 (T down) ->
                // A down arrives before wake#2 (T up): T up must be delivered before A down.
                {
                    toolOverlap.clear();
                    std::copy(saved,saved+256,modified);modified['V']=0x80;
                    check(SetKeyboardState(modified)!=0,"3-key rollover state");
                    toolMessage(WM_KEYDOWN,'V');
                    check(!toolMessage(WM_KEYDOWN,'T').message,"3-key T down leaked");
                    check(!toolMessage(WM_KEYUP,'T').message,"3-key T up leaked");
                    toolMessage(WM_KEYUP,'V');
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='T',"3-key T down lost");
                    const auto swapped=toolMessage(WM_KEYDOWN,'A');
                    check(swapped.message==WM_KEYUP && swapped.wParam=='T',"3-key dropped pending T release");
                    check(PeekMessageW(&queuedTool,control,toolWake,toolWake,PM_REMOVE) &&
                          queuedTool.message==WM_KEYDOWN && queuedTool.wParam=='A',"3-key deferred A lost");
                    toolMessage(WM_KEYUP,'A');
                    typeToolKnown=true;typeToolActive=false;frameTypeUntil=0;
                }
                for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_CAPITAL,VK_SPACE}){
                    std::copy(saved,saved+256,modified);modified[vk]=modified['A']=0x80;
                    check(SetKeyboardState(modified)!=0,"Modifier state");
                    toolMessage(WM_KEYDOWN,'A');
                    check(toolMessage(WM_KEYDOWN,'T').wParam=='T',"Modified T delayed");
                }
                check(SetKeyboardState(saved)!=0,"Tool modifier restore");
                SetFocus(edit);tab.hwnd=edit;SetPropW(host,tabFallbackFocusProp,edit);
                check(!takeMissedTab(tab),"Tab intercepted in edit");
                SetFocus(policyCanvas);tab.hwnd=policyCanvas;
                check(!takeMissedTab(tab),"Stale Tab focus accepted");
                SetPropW(host,tabFallbackFocusProp,policyCanvas);
                tab.time=GetTickCount();
                for(int key:{'T','V','A'}){
                    SendMessageW(policyCanvas,WM_KEYDOWN,key,1);
                    check(!typeToolKnown && !frameNonInput(),"Tool switch prematurely authorized F");
                    tab.time=GetTickCount();
                    check(takeMissedTab(tab),"Tab leaked while waiting for the tool report");
                    tab.message=WM_KEYUP;
                    check(takeMissedTab(tab),"Tool transition Tab release leaked");
                    check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Tool transition lost menu request");
                    tab.message=WM_KEYDOWN;
                }
                entryPending=true;
                check(!takeMissedTab(tab),"Tab intercepted during pending canvas input");
                entryPending=false;
                canvasTextEditing=true;
                check(!takeMissedTab(tab),"Tab intercepted during canvas input");
                canvasTextEditing=false;
                toolIntentWallMs=0;
                check(!takeMissedTab(tab),"Unknown tool without a recent intent authorized Tab");
                typeToolKnown=true;
                recordKeyClaim(&claims,VK_TAB,tab.time,GetTickCount64(),2);
                check(!takeMissedTab(tab),"Deliberately passed Tab intercepted");
                tab.time-=40;
                check(takeMissedTab(tab),"Another Tab claim disabled fallback");
                tab.message=WM_KEYUP;
                check(takeMissedTab(tab),"Independent Tab release leaked");
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Independent Tab dispatch missing");
                // TabHostShared v2: guard active must block unclaimed canvas Tab
                // even during the 50-200ms InputFocus refresh window (no tabFallbackFocusProp),
                // while deliberately passed (decision==2) non-delegated Tab passes through.
                TabHostShared hostShared{};
                CapsClaimShared freshClaims{};
                const auto prevTabHost=tabHostView;
                const auto prevClaims=capsClaimView;
                tabHostView=&hostShared;
                capsClaimView=&freshClaims;
                publishTabHostState(&hostShared,TabHostEnabled|TabHostMapped|TabHostLayerMapped|TabHostGuardActive,
                                    reinterpret_cast<std::uint64_t>(fixture),0,GetTickCount64());
                RemovePropW(host,tabFallbackFocusProp);
                tab.hwnd=policyCanvas;tab.message=WM_KEYDOWN;tab.lParam=1;tab.time=GetTickCount();
                check(takeMissedTab(tab),"Unclaimed canvas Tab leaked during InputFocus refresh gap");
                tab.message=WM_KEYUP;
                check(takeMissedTab(tab) && !takeMissedTab(tab),"Guard-blocked Tab release was not paired");
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Guard-blocked canvas Tab did not dispatch menu");
                for(DWORD lag:{300u,465u,1100u}){
                    tab.message=WM_KEYDOWN;tab.time=GetTickCount()-lag;
                    check(takeMissedTab(tab),"Slow bare Tab leaked");
                    const bool posted=PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE)!=FALSE;
                    check(posted==(lag<tabQueueDeadlineMs),"Incorrect recovery for delayed Tab");
                    if(posted)check(DWORD(ULONG_PTR(GetPropW(control,tabPressTimeProp)))==tab.time,
                                    "Recovered Tab lost physical press time");
                    tab.message=WM_KEYUP;check(takeMissedTab(tab),"Slow Tab release");
                }
                for(unsigned decision:{1u,2u}){
                    const auto stamp=GetTickCount64()-465;
                    tab.message=WM_KEYDOWN;tab.time=DWORD(stamp);
                    recordKeyClaim(&freshClaims,VK_TAB,tab.time,stamp,decision);
                    check(takeMissedTab(tab)==(decision==1),"Late Tab claim changed ownership");
                    tab.message=WM_KEYUP;takeMissedTab(tab);
                    check(!PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Claimed Tab replayed");
                }
                const auto passedTick=GetTickCount64()-20;
                const auto passedTime=DWORD(passedTick);
                tab.message=WM_KEYDOWN;tab.time=passedTime;
                recordKeyClaim(&freshClaims,VK_TAB,passedTime,passedTick,2);
                check(!takeMissedTab(tab),"Deliberately passed Tab turned into dead key when mapped");
                tab.time=passedTime+12; // 12ms forward skew from slow external LL hook still matches claim
                check(!takeMissedTab(tab),"Forward-skewed passed Tab misclassified as missed");
                const auto guardFlags=TabHostEnabled|TabHostMapped|TabHostGuardActive|TabHostAllowRecover;
                const auto publish=[&](unsigned flags){
                    publishTabHostState(&hostShared,flags,ULONG_PTR(fixture),ULONG_PTR(policyCanvas),GetTickCount64());
                };
                publish(guardFlags|tabRoleFlags(VK_F8,VK_F9)|TabHostPrefixActive);
                MSG custom=tab;
                custom.message=WM_KEYDOWN;custom.lParam=1;custom.time=GetTickCount();
                check(!takeMissedTab(custom),"Old menu key still owned");
                for(unsigned role:{VK_F8,VK_F9}){
                    for(DWORD lag:{0u,350u,1500u}){
                        custom.message=WM_KEYDOWN;custom.wParam=role;custom.time=GetTickCount()-lag;
                        check(takeMissedTab(custom),"Remapped workspace key leaked");
                        const bool notified=PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE);
                        check(!notified || role==VK_F8,"Prefix opened a menu");
                        custom.message=WM_KEYUP;
                        check(takeMissedTab(custom),"Remapped release leaked");
                    }
                }
                publish(guardFlags);
                // Give WH_KEYBOARD a corroborated time; HC_NOREMOVE must have
                // no side effects, and the down/repeat/up can open only once.
                check(PostMessageW(host,WM_APP+91,0,0) &&
                      PeekMessageW(&request,host,WM_APP+91,WM_APP+91,PM_REMOVE),"keyboard stamp");
                hostShared.rawTabTime.store(request.time);
                recordKeyClaim(&freshClaims,VK_TAB,request.time,GetTickCount64(),TabRecheck);
                InputContextTabHook(HC_NOREMOVE,VK_TAB,1);
                check(!PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"peek issued Tab");
                check(InputContextTabHook(HC_ACTION,VK_TAB,1)==1 &&
                      InputContextTabHook(HC_ACTION,VK_TAB,0x40000001)==1 &&
                      InputContextTabHook(HC_ACTION,VK_TAB,0xc0000001)==1,"keyboard ownership");
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE) &&
                      !PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"keyboard recovery count");
                BYTE original[256]{},shifted[256]{};
                check(GetKeyboardState(original)!=0,"read keyboard");
                std::copy(original,original+256,shifted);
                shifted[VK_SHIFT]=shifted[VK_LSHIFT]=0x80;
                check(SetKeyboardState(shifted)!=0,"set Shift for chrome");
                for(auto claim:{TabUnseen,TabNativeChord,TabChromeAnnounced,TabNativeInput}){
                    tab.message=WM_KEYDOWN;tab.time=GetTickCount();
                    recordKeyClaim(&freshClaims,VK_TAB,tab.time,GetTickCount64(),claim);
                    check(!takeMissedTab(tab),"consumed Shift+Tab");
                    const bool posted=PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE);
                    check(posted==(claim==TabUnseen || claim==TabNativeChord),"Shift+Tab receipt count");
                    if(posted)check(ULONG_PTR(GetPropW(control,tabRouteProp))==TabChromeOnly,"Shift+Tab opened menu");
                    tab.message=WM_KEYUP;check(!takeMissedTab(tab),"consumed Shift+Tab release");
                }
                check(SetKeyboardState(original)!=0,"restore Shift fixture");
                for(auto decision:{TabNativeChord,TabNativeInput,TabChromeAnnounced,TabRecheck}){
                    tab.message=WM_KEYDOWN;tab.time=GetTickCount();
                    recordKeyClaim(&freshClaims,VK_TAB,tab.time,GetTickCount64(),decision);
                    const bool recover=decision==TabRecheck;
                    check(takeMissedTab(tab)==recover,"Incorrect handling of classified Tab");
                    tab.message=WM_KEYUP;check(takeMissedTab(tab)==recover,"Tab ownership changed on release");
                    check(!!PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE)==recover,"Wrong recheck dispatch");
                }
                tab.message=WM_KEYDOWN;
                publish(guardFlags|TabHostInputActive);
                check(!takeMissedTab(tab),"Host input was overridden by uncertain Tab");
                publish(guardFlags);
                const bool enabledBefore=focusPolicy;
                focusPolicy=false;
                check(takeMissedTab(tab),"Tab guard disabled with IME off");
                tab.message=WM_KEYUP;check(takeMissedTab(tab),"IME off release");
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"IME off recovery missing");
                focusPolicy=enabledBefore;
                SetFocus(edit);tab.hwnd=edit;tab.message=WM_KEYDOWN;tab.time=GetTickCount();
                check(!takeMissedTab(tab),"Guard intercepted Tab in native Edit");
                SetFocus(policyCanvas);tab.hwnd=policyCanvas;
                tabHostView=prevTabHost;
                capsClaimView=prevClaims;
                {
                    WNDCLASSW docClass{};docClass.lpfnWndProc=DefWindowProcW;docClass.hInstance=module;docClass.lpszClassName=L"OWL.DocumentWindow";RegisterClassW(&docClass);
                    WNDCLASSW dockClass{};dockClass.lpfnWndProc=DefWindowProcW;dockClass.hInstance=module;dockClass.lpszClassName=L"OWL.Dock";RegisterClassW(&dockClass);
                    WNDCLASSW drawerClass{};drawerClass.lpfnWndProc=DefWindowProcW;drawerClass.hInstance=module;drawerClass.lpszClassName=L"OWL.FrameDrawer";RegisterClassW(&drawerClass);
                    const auto floatingDoc=CreateWindowExW(WS_EX_TOOLWINDOW,L"OWL.DocumentWindow",L"Floating doc",WS_POPUP,0,0,80,80,fixture,nullptr,module,nullptr);
                    const auto floatingDock=CreateWindowExW(WS_EX_TOOLWINDOW,L"OWL.Dock",L"Floating dock",WS_POPUP,0,0,80,80,fixture,nullptr,module,nullptr);
                    const auto floatingDrawer=CreateWindowExW(WS_EX_TOOLWINDOW,L"OWL.FrameDrawer",L"Floating drawer",WS_POPUP,0,0,80,80,fixture,nullptr,module,nullptr);
                    const auto popupDialog=CreateWindowExW(WS_EX_TOOLWINDOW,L"PSFloatC",L"Owned dialog",WS_POPUP,0,0,80,80,fixture,nullptr,module,nullptr);
                    check(floatingDoc && floatingDock && floatingDrawer && popupDialog,"floating Tab workspace fixtures");
                    check(tabWorkspaceForeground(fixture) && tabWorkspaceForeground(floatingDoc) && tabWorkspaceForeground(floatingDock) && tabWorkspaceForeground(floatingDrawer),"Tab fallback rejected owned workspace window");
                    check(!tabWorkspaceForeground(popupDialog) && !tabWorkspaceForeground(policyDialog) && !tabWorkspaceForeground(nullptr),"Tab fallback accepted dialog or null foreground");
                    DestroyWindow(popupDialog);
                    DestroyWindow(floatingDrawer);
                    DestroyWindow(floatingDock);
                    DestroyWindow(floatingDoc);
                }
                capsClaimView=previous;
            }
            check(frameKeyboard(HC_ACTION,'F',1)==1 && frameKeyOwned,"F down not owned");
            const auto id=framePressId;
            check(frameKeyboard(HC_ACTION,'F',0x40000001)==1 && framePressId==id,"F repeat submitted twice");
            check(frameKeyboard(HC_ACTION,'F',0xc0000001)==1 && !frameKeyOwned,"F up not drained");
            BYTE originalKeys[256]{},shiftKeys[256]{};
            check(GetKeyboardState(originalKeys)!=0,"keyboard state unavailable");
            std::copy(originalKeys,originalKeys+256,shiftKeys);
            shiftKeys[VK_SHIFT]=shiftKeys[VK_LSHIFT]=0x80;
            check(SetKeyboardState(shiftKeys)!=0,"fixture Shift unavailable");
            check(!frameKeyboard(HC_ACTION,'F',1),"Shift+F taken with an older host");
            SetPropW(host,frameSoloProp,reinterpret_cast<HANDLE>(1));
            check(frameKeyboard(HC_ACTION,'F',1) && frameKeyOwned,"Shift+F not owned");
            check(frameKeyboard(HC_ACTION,'F',0xc0000001) && !frameKeyOwned,"Shift+F not released");
            SetFocus(edit);check(!frameKeyboard(HC_ACTION,'F',1),"Shift+F taken in edit");
            check(SetKeyboardState(originalKeys)!=0,"fixture keyboard restore failed");
            SetFocus(edit);check(!frameNonInput() && !frameKeyboard(HC_ACTION,'F',1),"F input was swallowed");SetFocus(policyCanvas);
            compositionTick=GetTickCount64();compositionActive=true;check(!frameNonInput(),"composition eligible for F");compositionActive=false;
            WNDCLASSW paletteClass{};paletteClass.lpfnWndProc=DefWindowProcW;paletteClass.hInstance=module;paletteClass.lpszClassName=L"OWL.Palette";RegisterClassW(&paletteClass);
            const auto palette=CreateWindowW(L"OWL.Palette",L"",WS_CHILD|WS_VISIBLE,0,0,200,200,fixture,nullptr,module,nullptr);
            const auto list=CreateWindowW(L"PSViewC",L"",WS_CHILD|WS_VISIBLE,0,0,100,100,palette,nullptr,module,nullptr);
            HWND fields[5]{};int n=0;
            for(auto value:{std::pair<const wchar_t*,int>{L"ComboBox",2490},{L"ComboBox",2493},{L"Edit",6093},{L"Edit",6097},{L"ScrollBar",6098}})
                fields[n++]=CreateWindowW(value.first,L"",WS_CHILD|WS_VISIBLE,0,0,10,10,palette,reinterpret_cast<HMENU>(INT_PTR(value.second)),module,nullptr);
            check(frameLayerList(list) && !canvasTarget(list),"Layers PSViewC confused with text canvas");
            SetParent(fields[2],list);SetParent(fields[4],list);
            MoveWindow(fields[4],90,25,10,65,TRUE);
            BringWindowToTop(palette);BringWindowToTop(list);SetFocus(fields[2]);
            MSG rowClick{list,WM_LBUTTONDOWN,MK_LBUTTON,0,GetTickCount(),{30,35}};
            ClientToScreen(list,&rowClick.pt);
            finishLayerNumberOnClick(rowClick);
            check(GetFocus()==fields[2],"inactive Tab mapping moved focus");
            SetPropW(host,tabLayerClickProp,host);
            compositionActive=true;finishLayerNumberOnClick(rowClick);compositionActive=false;
            check(GetFocus()==fields[2],"Layers click interrupted composition");
            MSG headerClick=rowClick;headerClick.pt.y-=20;
            finishLayerNumberOnClick(headerClick);
            check(GetFocus()==fields[2],"Layers header moved focus");
            finishLayerNumberOnClick(rowClick);
            check(GetFocus()==list,"numeric edit retained focus on Layers row click");
            {
                CapsClaimShared claims{};
                const auto previous=capsClaimView;
                capsClaimView=&claims;
                SetFocus(fields[2]);
                MSG tab{fields[2],WM_KEYDOWN,VK_TAB,1,GetTickCount(),{-825,0}};
                compositionActive=true;
                check(!takeMissedTab(tab) && GetFocus()==fields[2] && !tabLayerTarget,"Tab interrupted Layers composition");
                tab.message=WM_KEYUP;check(!takeMissedTab(tab),"composition Tab up consumed");
                compositionActive=false;
                tab.message=WM_KEYDOWN;
                recordKeyClaim(&claims,VK_TAB,tab.time,GetTickCount64(),2);
                check(takeMissedTab(tab) && GetFocus()==list && tabLayerTarget==list,"Tab did not leave opacity");
                MSG request{};
                check(!PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Layers Tab opened before validation");
                tabLayerTick-=215; // delayed permission, same focus and generation
                SetPropW(host,tabFallbackFocusProp,list);
                dispatchLayerTab();dispatchLayerTab();
                check(PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE) &&
                    !PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"Layers Tab dispatch count");
                check(GetPropW(control,tabPressFocusProp)==list && GetPropW(control,tabPressEpochProp)==GetPropW(control,frameCurrentProp) &&
                      GetPropW(control,tabPressXProp)==tabCoordinate(-825) && GetPropW(control,tabPressYProp)==tabCoordinate(0) &&
                      reinterpret_cast<ULONG_PTR>(GetPropW(control,tabPressIdProp))==request.wParam,"Tab request lost its source");
                tab.message=WM_KEYUP;
                check(takeMissedTab(tab) && !takeMissedTab(tab),"Layers Tab release was not paired");
                // Slow PS may only dequeue Tab after applying both digits.
                // A matching panel alone must never authorize a late commit.
                const auto delayed=GetTickCount64()-600;
                SetFocus(fields[2]);tab.message=WM_KEYDOWN;tab.time=DWORD(delayed);
                recordKeyClaim(&claims,VK_TAB,tab.time,delayed,2);
                check(takeMissedTab(tab) && GetFocus()==fields[2],"unarmed late Tab committed");
                SetPropW(host,tabPreparedTickProp,reinterpret_cast<HANDLE>(delayed+1));
                check(takeMissedTab(tab) && GetFocus()==fields[2],"late Tab borrowed another press");
                SetPropW(host,tabPreparedTickProp,reinterpret_cast<HANDLE>(delayed));
                recordKeyClaim(&claims,VK_TAB,tab.time,delayed,1);
                check(takeMissedTab(tab) && GetFocus()==fields[2],"consumed late Tab committed");
                recordKeyClaim(&claims,VK_TAB,tab.time,delayed,2);
                check(takeMissedTab(tab) && GetFocus()==list &&
                    PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE) &&
                    !PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"armed late Tab lost");
                RemovePropW(host,tabPreparedTickProp);
                tab.message=WM_KEYUP;check(takeMissedTab(tab),"late Tab release");
                RemovePropW(host,tabFallbackFocusProp);
                for(bool expired:{false,true}){
                    SetFocus(fields[2]);tab.message=WM_KEYDOWN;tab.time=GetTickCount();
                    check(takeMissedTab(tab) && tabLayerTarget==list,"delayed Tab setup");
                    if(expired)tabLayerTick-=tabLayerDeadlineMs+1;
                    else {SetFocus(edit);SetFocus(list);}
                    SetPropW(host,tabFallbackFocusProp,list);
                    dispatchLayerTab();
                    check(!tabLayerTarget && !PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE),"stale Layers approval");
                    RemovePropW(host,tabFallbackFocusProp);
                    tab.message=WM_SYSKEYUP;check(takeMissedTab(tab),"Alt after Tab lost the release");
                }
                SetFocus(fields[2]);tab.message=WM_KEYDOWN;
                check(takeMissedTab(tab),"second Tab failed");
                SetFocus(edit);dispatchLayerTab();
                check(!tabLayerTarget && GetFocus()==edit,"Layers Tab survived a focus change");
                tab.message=WM_KEYUP;takeMissedTab(tab);
                // Synchronous shared-memory TabDelegation commits and dispatches
                // immediately without waiting for controlThread tabFallbackFocusProp.
                {
                    TabHostShared delHost{};
                    const auto prevHostView=tabHostView;
                    tabHostView=&delHost;
                    RemovePropW(host,tabFallbackFocusProp);
                    RemovePropW(host,tabPreparedTickProp);
                    const auto delTick=GetTickCount64()-400;
                    const auto delMsgTime=DWORD(delTick);
                    publishTabHostState(&delHost,TabHostEnabled|TabHostMapped|TabHostLayerMapped|TabHostGuardActive,
                                        reinterpret_cast<std::uint64_t>(fixture),0,GetTickCount64());
                    publishTabDelegation(&delHost,77,reinterpret_cast<std::uint64_t>(fixture),
                                         reinterpret_cast<std::uint64_t>(fields[2]),
                                         reinterpret_cast<std::uint64_t>(list),delTick,delMsgTime);
                    SetFocus(fields[2]);
                    MSG delTab{fields[2],WM_KEYDOWN,VK_TAB,1,delMsgTime+8,{-825,0}};
                    recordKeyClaim(&claims,VK_TAB,delMsgTime,delTick,2);
                    check(takeMissedTab(delTab) && GetFocus()==list && !tabLayerTarget &&
                          PeekMessageW(&request,host,tabFallbackMessage,tabFallbackMessage,PM_REMOVE) &&
                          reinterpret_cast<ULONG_PTR>(GetPropW(control,tabPressDelegationProp))==77,
                          "Shared-memory TabDelegation did not dispatch immediately");
                    delTab.message=WM_KEYUP;check(takeMissedTab(delTab),"Delegated Tab release leaked");
                    tabHostView=prevHostView;
                }
                SetFocus(edit);
                tab.hwnd=edit;tab.message=WM_KEYDOWN;tab.time=GetTickCount();
                check(!takeMissedTab(tab) && GetFocus()==edit && !tabLayerTarget,"native text input intercepted");
                tab.message=WM_KEYUP;check(!takeMissedTab(tab),"native text input up intercepted");
                capsClaimView=previous;
            }
            RemovePropW(host,tabLayerClickProp);
            SetFocus(list);typeToolActive=true;SendMessageW(list,WM_LBUTTONDOWN,0,0);
            check(!canvasTextEditing && frameNonInput(),"type-tool Layers click entered canvas text editing");
            // ToolOverlap must also protect Layers panel focus and cross-surface
            // focus transitions (Layers panel -> Canvas) while V is still held.
            {
                BYTE savedKeys[256]{},modKeys[256]{};
                check(GetKeyboardState(savedKeys)!=0,"Layers rollover key state");
                std::copy(savedKeys,savedKeys+256,modKeys);modKeys['V']=0x80;
                check(SetKeyboardState(modKeys)!=0,"Layers rollover V held");
                toolOverlap.clear();
                MSG m{list,WM_KEYDOWN,'V',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                check(m.wParam=='V',"Layers V down swallowed");
                m={list,WM_KEYDOWN,'T',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                check(!m.message,"Layers panel V->T overlap leaked");
                m={list,WM_KEYUP,'V',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                MSG wakeMsg{};
                check(PeekMessageW(&wakeMsg,control,toolWake,toolWake,PM_REMOVE) &&
                      wakeMsg.hwnd==list && wakeMsg.message==WM_KEYDOWN && wakeMsg.wParam=='T',
                      "Layers panel deferred T lost");
                m={list,WM_KEYUP,'T',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                // Cross-surface: V down on Layers panel, focus moves to Canvas, T down on Canvas.
                toolOverlap.clear();
                m={list,WM_KEYDOWN,'V',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                SetFocus(policyCanvas);
                m={policyCanvas,WM_KEYDOWN,'T',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                check(!m.message,"Cross-surface Layers->Canvas V->T overlap leaked");
                m={policyCanvas,WM_KEYUP,'V',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                check(PeekMessageW(&wakeMsg,control,toolWake,toolWake,PM_REMOVE) &&
                      wakeMsg.hwnd==policyCanvas && wakeMsg.message==WM_KEYDOWN && wakeMsg.wParam=='T',
                      "Cross-surface deferred T lost");
                m={policyCanvas,WM_KEYUP,'T',1,GetTickCount(),{}};
                toolOverlap.filter(m);
                typeToolKnown=true;typeToolActive=false;frameTypeUntil=0;
                check(SetKeyboardState(savedKeys)!=0,"Layers rollover key restore");
            }
            DestroyWindow(fields[4]);check(!frameLayerList(list),"incomplete Layers signature accepted");
            SetFocus(policyCanvas);typeToolActive=false;frameLayerClick=nullptr;DestroyWindow(palette);
            DestroyWindow(host);
            check(frameKeyboard(HC_ACTION,'F',1)==1 && frameKeyOwned,"failed notification leaked native F");
            frameKeyboard(HC_ACTION,'F',0xc0000001);check(!frameKeyOwned,"failed notification pair not drained");
            configureFrameHost(nullptr);
        }
        // Canvas text editing: type-tool click, double-click, and Enter restore
        // before PS handles the message; Esc/Ctrl+Enter/numpad Enter post the
        // disable; a composition keeps the first Esc local; UXP corrections are
        // timestamped so late evidence cannot hit a later round.
        const auto canvasPump=[&](){MSG queued{};while(PeekMessageW(&queued,nullptr,0,0,PM_REMOVE)){TranslateMessage(&queued);DispatchMessageW(&queued);}};
        const auto canvasPush=[&](UINT operation,LPARAM value){return SendMessageW(control,controlMessage,(12345<<8)|operation,value);};
        const auto canvasStatus=[&](){return SendMessageW(control,controlMessage,(12345<<8)|1,reinterpret_cast<LPARAM>(policyCanvas));};
        canvasPush(6,1);
        const auto previousTool=wallMilliseconds();
        SendMessageW(policyCanvas,WM_KEYDOWN,'V',0);
        canvasPush(13,(previousTool<<1)|1);
        canvasPush(13,((wallMilliseconds()+1)<<1)|1);
        check(!typeToolActive,"In-flight T observation overrode held V");
        SendMessageW(policyCanvas,WM_KEYUP,'V',0);
        canvasPush(13,(toolIntentWallMs<<1)|1);
        check(!typeToolActive,"Pre-release T observation reclaimed V");
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(!typeToolActive && !canvasTextEditing && associated(policyCanvas)==nullptr,
              "A late confirmed T observation reclaimed a V canvas click");
        canvasPush(6,0);
        SendMessageW(policyCanvas,WM_KEYDOWN,'T',0);
        check(frameTypePending() && typeToolActive && !typeToolKnown,"T did not arm an unconfirmed canvas entry hint");
        SendMessageW(policyCanvas,WM_KEYDOWN,'V',0);
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(!frameTypePending() && !canvasTextEditing && associated(policyCanvas)==nullptr,
              "T followed by V let IME into a non-text canvas click");
        SendMessageW(policyCanvas,WM_KEYDOWN,'T',0);
        frameTypeUntil=GetTickCount64();
        SendMessageW(policyCanvas,WM_KEYDOWN,'T',1LL<<30);
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(!frameTypePending() && !canvasTextEditing,"T repeat extended an expired canvas hint");
        check((canvasPush(6,1)>>33&1) && (canvasPush(6,1)>>34&1),"type tool push not visible in state");
        canvasSawContext=false;
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(canvasSawContext && associated(policyCanvas)==policyForeignContext && canvasTextEditing && focusCount==0,
              "type-tool click did not restore before PS handled it");
        check(!(canvasStatus()>>32&1) && (canvasStatus()>>36&1) && !(canvasStatus()>>35&1),"pending canvas entry state bits");
        compositionTick=GetTickCount64();compositionActive=true;
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);canvasPump();
        check(canvasTextEditing && associated(policyCanvas)==policyForeignContext,"Esc with an active composition left editing");
        compositionActive=false;
        SendMessageW(policyCanvas,WM_IME_NOTIFY,IMN_OPENCANDIDATE,3);
        SendMessageW(policyCanvas,WM_IME_NOTIFY,IMN_CLOSECANDIDATE,1);
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_RETURN,1<<24);
        SendMessageW(policyCanvas,WM_IME_NOTIFY,IMN_CLOSECANDIDATE,2);
        canvasPump();
        check(canvasTextEditing && !candidateLists,"candidate commit queued an edit exit");
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);canvasPump();
        check(!canvasTextEditing && focusCount==1 && associated(policyCanvas)==nullptr,"Esc without a composition did not re-disable");
        check(GetPropW(control,canvasExitTriggerProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(CanvasEsc)),"Esc exit trigger not published");
        canvasPush(6,0);
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(!canvasTextEditing && focusCount==1 && associated(policyCanvas)==nullptr,"non-type single click restored protection");
        SendMessageW(policyCanvas,WM_LBUTTONDBLCLK,0,0);
        check(!canvasTextEditing && !associated(policyCanvas),"non-type double click entered text editing");
        canvasPush(6,1);SendMessageW(policyCanvas,WM_LBUTTONDBLCLK,0,0);
        check(canvasTextEditing && associated(policyCanvas)==policyForeignContext,"type-tool double click did not restore");
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);canvasPump();
        check(!canvasTextEditing && focusCount==1,"double-click round did not exit");
        canvasPush(6,1);
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_RETURN,0);
        check(canvasTextEditing && associated(policyCanvas)==policyForeignContext,"type-tool Enter did not restore");
        check(GetPropW(control,canvasEntryTriggerProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(CanvasEnterText)),"Enter entry trigger not published");
        testCtrlHeld=1;SendMessageW(policyCanvas,WM_KEYDOWN,VK_RETURN,0);testCtrlHeld=-1;canvasPump();
        check(!canvasTextEditing && focusCount==1 && associated(policyCanvas)==nullptr,"Ctrl+Enter did not re-disable");
        check(GetPropW(control,canvasExitTriggerProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(CanvasCtrlEnter)),"Ctrl+Enter exit trigger not published");
        canvasPush(6,1);
        SendMessageW(policyCanvas,WM_LBUTTONDBLCLK,0,0);
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_RETURN,1<<24);canvasPump();
        check(!canvasTextEditing && focusCount==1,"numpad Enter did not re-disable");
        check(GetPropW(control,canvasExitTriggerProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(CanvasNumpadEnter)),"numpad Enter exit trigger not published");
        canvasPush(6,1);SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(canvasTextEditing,"correction fixture entry");
        canvasPush(8,static_cast<LPARAM>(((wallMilliseconds()+1)<<1)|0));
        check(!canvasTextEditing && focusCount==1,"async not-entered correction did not roll back");
        check(GetPropW(control,canvasCorrectionsProperty)==reinterpret_cast<HANDLE>(ULONG_PTR(1)),"correction count not published");
        SendMessageW(policyCanvas,WM_LBUTTONDOWN,0,0);
        check(canvasTextEditing,"stale correction fixture entry");
        check(entryPending && !(state(policyCanvas)&(LRESULT(1)<<32)) && (state(policyCanvas)&(LRESULT(1)<<36)),
              "unconfirmed canvas click reported a Photoshop text edit");
        const auto pendingEpoch=canvasEpoch;
        canvasPush(8,static_cast<LPARAM>(((canvasEntryWallMs-1)<<1)|1));
        check(entryPending && associated(policyCanvas)==policyForeignContext,"stale text enter confirmed a new click");
        const auto confirmedAt=(std::max)(canvasEntryWallMs,canvasExitWallMs)+1;
        canvasPush(8,static_cast<LPARAM>((confirmedAt<<1)|1));
        check(!entryPending && (state(policyCanvas)&(LRESULT(1)<<32)) && canvasEpoch==pendingEpoch &&
              associated(policyCanvas)==policyForeignContext,"modal confirmation did not preserve the IME and entry epoch");
        canvasPush(8,static_cast<LPARAM>(((canvasEntryWallMs-10000)<<1)|0));
        check(canvasTextEditing,"late correction hit a newer canvas round");
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);canvasPump();
        check(!canvasTextEditing && focusCount==1,"stale-correction round did not exit");
        const ULONGLONG correctionEnter=wallMilliseconds();
        canvasPush(8,static_cast<LPARAM>(((correctionEnter+1)<<1)|1));
        check(canvasTextEditing && associated(policyCanvas)==policyForeignContext && focusCount==0,"missed-entry correction did not restore");
        SendMessageW(policyCanvas,WM_KEYDOWN,VK_ESCAPE,0);canvasPump();
        check(!canvasTextEditing && focusCount==1,"correction-entry round did not exit");
        check(GetPropW(control,policyTraceCountProperty)!=nullptr,"policy trace was not published");
        check(GetPropW(control,canvasEpochProperty)!=nullptr,"canvas epoch was not published");
        check(!command(12) && GetPropW(fixture,controlProperty)==control,"shutdown released an active policy");
        HANDLE exited=CreateEventW(nullptr,TRUE,TRUE,nullptr);check(exited!=nullptr,"policy owner exit event");
        HANDLE previousOwner=owner;owner=exited;if(previousOwner)CloseHandle(previousOwner);
        SendMessageW(control,WM_TIMER,1,0);
        check(control==nullptr && !focusPolicy && focusCount==0 && associated(policyCanvas)==policyForeignContext,"owner exit did not restore and detach policy");
        SendMessageW(fixture,attach,GetCurrentProcessId(),12345);
        check(control && command(12)==1 && !control && !GetPropW(fixture,controlProperty),"clean shutdown retained the original endpoint");
        UnhookWindowsHookEx(queuedHook);UnhookWindowsHookEx(hook);
        LockSetForegroundWindow(LSFW_UNLOCK);
        if(initialForeground)SetForegroundWindow(initialForeground);
        if(control)DestroyWindow(control);
        DestroyWindow(policyDialog);DestroyWindow(policyForeign);DestroyWindow(fixture);
        ImmDestroyContext(policyCanvasContext);ImmDestroyContext(policyDialogContext);ImmDestroyContext(policyForeignContext);ImmDestroyContext(rootContext);ImmDestroyContext(context);
        std::puts("PS-thread context: nonce, real association, focus/mouse/profile restore, IMM reassociation, TSF event reset/context replacement without timer or renew, 50 cross-process menu returns with independent menu IME, 20 subscription lifecycles, lease expiry, original context and unchanged HKL passed; focus policy sync canvas/root disable, Edit restore, PSFloatC exclusion, mouse/edit-key/lease immunity, input-language reapply, foreground return, PS replacement protection, owner exit restoration passed; canvas text editing type-tool click/double-click/Enter restore-before-window-procedure, non-type click stays disabled, composition-aware Esc, Ctrl/numpad Enter posted exit, timestamped async corrections and trigger/trace diagnostics passed");return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());LockSetForegroundWindow(LSFW_UNLOCK);if(initialForeground)SetForegroundWindow(initialForeground);closeChild();return 1;}
}
