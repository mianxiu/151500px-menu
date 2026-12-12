// Compare both hook orders on a self-owned, foreground-only F23 test window.
// No application key or user keystroke is delayed, counted or recorded.
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

static constexpr ULONG_PTR testTag=0x51500E1u;
static HWND target=nullptr;
static int delivered=0;
static std::atomic<int> delayMs{0},fastHits{0},slowHits{0};

template<bool slow>
static LRESULT CALLBACK observe(int code,WPARAM wp,LPARAM lp){
    if(code==HC_ACTION && wp==WM_KEYDOWN){
        const auto& event=*reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if(event.vkCode==VK_F23 && event.dwExtraInfo==testTag && (event.flags&LLKHF_INJECTED) &&
                GetForegroundWindow()==target){
            (slow?slowHits:fastHits).fetch_add(1,std::memory_order_relaxed);
            if(slow){const int ms=delayMs.load();if(ms)Sleep(ms);}
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}

// The last installed hook runs first. Give each hook an independent queue
// and join its thread before resetting any counters for the next order.
struct Hook {
    HANDLE ready=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::atomic<bool> installed{false};
    std::thread thread;
    explicit Hook(bool slow){
        if(!ready || !stop)return;
        thread=std::thread([this,slow]{
            MSG msg{};
            PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
            HHOOK hook=SetWindowsHookExW(WH_KEYBOARD_LL,slow?observe<true>:observe<false>,GetModuleHandleW(nullptr),0);
            installed.store(hook!=nullptr);
            SetEvent(ready);
            if(!hook)return;
            while(MsgWaitForMultipleObjects(1,&stop,FALSE,INFINITE,QS_ALLINPUT)==WAIT_OBJECT_0+1)
                while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE))DispatchMessageW(&msg);
            UnhookWindowsHookEx(hook);
        });
    }
    bool started()const{return ready && WaitForSingleObject(ready,3000)==WAIT_OBJECT_0 && installed.load();}
    ~Hook(){
        if(stop)SetEvent(stop);
        if(thread.joinable())thread.join();
        if(stop)CloseHandle(stop);
        if(ready)CloseHandle(ready);
    }
};

static bool pump(DWORD ms){
    const auto end=GetTickCount64()+ms;
    for(;;){
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            if(msg.message==WM_QUIT)return false;
            if(msg.hwnd==target && msg.message==WM_KEYDOWN && msg.wParam==VK_F23 &&
                    GetMessageExtraInfo()==testTag)++delivered;
            DispatchMessageW(&msg);
        }
        if(!IsWindow(target) || GetForegroundWindow()!=target || GetFocus()!=target)return false;
        const auto now=GetTickCount64();
        if(now>=end)return true;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,DWORD(end-now),QS_ALLINPUT);
    }
}

static bool sendProbe(int delay){
    for(int key:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_LBUTTON,VK_RBUTTON,VK_CAPITAL,VK_F23})
        if(GetAsyncKeyState(key)&0x8000)return false;
    INPUT events[2]{};
    for(auto& e:events){e.type=INPUT_KEYBOARD;e.ki.wVk=VK_F23;e.ki.dwExtraInfo=testTag;}
    events[1].ki.dwFlags=KEYEVENTF_KEYUP;
    delayMs.store(delay);
    const int before=delivered;
    if(!pump(0) || SendInput(2,events,sizeof(INPUT))!=2)return false;
    return pump(DWORD(delay+180)) && delivered==before+1;
}

static bool runCase(bool slowFirst,int ms,int rounds){
    fastHits=0;slowHits=0;
    Hook first(slowFirst);
    if(!first.started())return false;
    Hook second(!slowFirst);
    if(!second.started())return false;
    // A missing baseline or lost focus is an invalid trial, not a removed hook.
    bool valid=sendProbe(0) && fastHits==1 && slowHits==1;
    const int start=delivered;
    fastHits=0;slowHits=0;
    for(int i=0;valid && i<rounds;++i)valid=sendProbe(ms);
    const int fast=fastHits.load(),slow=slowHits.load();
    valid=valid && sendProbe(0);
    std::printf("{\"order\":\"%s\",\"sleep_ms\":%d,\"rounds\":%d,\"delivered_including_probe\":%d,"
                "\"fast_hits\":%d,\"slow_hits\":%d,\"fast_alive\":%s,\"slow_alive\":%s,\"valid\":%s}\n",
                slowFirst?"fast_upstream_of_slow":"slow_upstream_of_fast",ms,rounds,delivered-start,fast,slow,
                !valid?"null":fastHits>fast?"true":"false",!valid?"null":slowHits>slow?"true":"false",valid?"true":"false");
    std::fflush(stdout);
    return valid;
}

int main(int argc,char** argv){
    const int rounds=argc>=2?std::clamp(std::atoi(argv[1]),1,10):3;
    const bool low=argc==3 && std::string(argv[2])=="--low";
    if(low){
        DWORD_PTR mask=0,system=0;
        if(!GetProcessAffinityMask(GetCurrentProcess(),&mask,&system) || !(mask&(mask-1)))return 2;
        const DWORD_PTR first=mask&-mask,rest=mask^first,two=first|(rest&-rest);
        if(!SetProcessAffinityMask(GetCurrentProcess(),two) || !SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS) ||
           !GetProcessAffinityMask(GetCurrentProcess(),&mask,&system) || mask!=two ||
           GetPriorityClass(GetCurrentProcess())!=BELOW_NORMAL_PRIORITY_CLASS)return 2;
    }
    DWORD timeout=0,size=sizeof(timeout);
    const LSTATUS result=RegGetValueW(HKEY_CURRENT_USER,L"Control Panel\\Desktop",L"LowLevelHooksTimeout",
                                     RRF_RT_REG_DWORD,nullptr,&timeout,&size);
    std::printf("{\"low\":%s,\"timeout_read_status\":%ld,\"value_ms\":%lu}\n",low?"true":"false",result,timeout);
    const HWND previous=GetForegroundWindow();
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"PhotoshopMenu.SlowHookTest";
    if(!RegisterClassW(&wc))return 2;
    target=CreateWindowW(wc.lpszClassName,L"151500px E-1 · F23",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,360,110,nullptr,nullptr,wc.hInstance,nullptr);
    if(!target)return 2;
    ShowWindow(target,SW_SHOWNORMAL);SetForegroundWindow(target);
    bool valid=pump(150);
    for(int ms:{0,100,300,400,600,1000,2500}){
        if(!valid)break;
        valid=runCase(true,ms,rounds) && runCase(false,ms,rounds);
    }
    if(GetForegroundWindow()==target && IsWindow(previous))SetForegroundWindow(previous);
    DestroyWindow(target);
    return valid?0:3;
}
