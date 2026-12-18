#pragma once

#include <windows.h>

// A monitor transition can briefly confine the pointer to one display.
// An edge sample during that interval is not a settled hover or release.
// The predicate never changes the desktop clip.
namespace PointerSeam {
template<class Adjacent>
inline bool atJoin(POINT p,const RECT& clip,Adjacent adjacent){
    if(!PtInRect(&clip,p))return false;
    return (p.x==clip.left && adjacent(POINT{p.x-1,p.y})) ||
           (p.x==clip.right-1 && adjacent(POINT{p.x+1,p.y})) ||
           (p.y==clip.top && adjacent(POINT{p.x,p.y-1})) ||
           (p.y==clip.bottom-1 && adjacent(POINT{p.x,p.y+1}));
}
inline bool transient(POINT p){
    RECT clip{};
    if(!GetClipCursor(&clip))return false;
    return atJoin(p,clip,[&](POINT beyond){
        const auto neighbor=MonitorFromPoint(beyond,MONITOR_DEFAULTTONULL);
        if(!neighbor)return false;
        const auto current=MonitorFromPoint(p,MONITOR_DEFAULTTONULL);
        MONITORINFO info{sizeof(info)};
        return current && neighbor!=current && GetMonitorInfoW(current,&info) &&
               EqualRect(&clip,&info.rcMonitor);
    });
}


// SetCursorPos can change screens without delivering a low-level motion
// sample. A mapper may then treat the first button as a border crossing.
// Prime it at the *current* point only for an idle warp within one pinned
// menu. Follow a clipped join by movement alone, never a button or a retry.
struct MenuWarp {
    POINT last{},goal{},edge{},inset{};
    LPARAM epoch{};
    ULONGLONG deadline{};
    enum Phase { idle, sampled, entering } phase=idle;

    static bool route(RECT from,RECT to,POINT at,POINT& border,POINT& inside){
        if(!PtInRect(&to,at))return false;
        const auto shared=[](LONG v,LONG a,LONG b,LONG c,LONG d){
            return v>=a+32 && v<b-32 && v>=c+32 && v<d-32;
        };
        border=inside=at;
        if(shared(at.y,from.top,from.bottom,to.top,to.bottom) &&
           (from.right==to.left || from.left==to.right)){
            const bool right=from.right==to.left;
            border.x=right?to.left:to.right-1;
            inside.x=border.x+(right?2:-2);
            return std::abs(at.x-border.x)>=16;
        }
        if(shared(at.x,from.left,from.right,to.left,to.right) &&
           (from.bottom==to.top || from.top==to.bottom)){
            const bool down=from.bottom==to.top;
            border.y=down?to.top:to.bottom-1;
            inside.y=border.y+(down?2:-2);
            return std::abs(at.y-border.y)>=16;
        }
        return false;
    }
    static bool same(POINT a,POINT b){return a.x==b.x && a.y==b.y;}
    static bool move(HWND hwnd,POINT expected,POINT target,const RECT& desktop){
        POINT now{};
        if(GetForegroundWindow()!=hwnd || GetCapture() || !GetCursorPos(&now) || !same(now,expected) ||
           !PtInRect(&desktop,target) || WindowFromPoint(now)!=hwnd || WindowFromPoint(target)!=hwnd)return false;
        for(int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2})
            if(GetAsyncKeyState(key)&0x8000)return false;
        INPUT input{};
        input.type=INPUT_MOUSE;
        input.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK;
        input.mi.dx=LONG(((target.x-desktop.left)*65536LL+32768)/(desktop.right-desktop.left));
        input.mi.dy=LONG(((target.y-desktop.top)*65536LL+32768)/(desktop.bottom-desktop.top));
        return SendInput(1,&input,sizeof(input))==1;
    }
    void observe(HWND hwnd,LPARAM session,POINT origin,POINT at){
        if(epoch!=session){phase=idle;epoch=session;last=origin;}
        const POINT before=last;
        last=at;
        const auto now=GetTickCount64();
        if(phase==idle){
            LASTINPUTINFO input{sizeof(input)};
            if(same(before,at) || !GetLastInputInfo(&input) || DWORD(now)-input.dwTime<32)return;
        }
        const LONG x=GetSystemMetrics(SM_XVIRTUALSCREEN),y=GetSystemMetrics(SM_YVIRTUALSCREEN);
        const RECT desktop{x,y,x+GetSystemMetrics(SM_CXVIRTUALSCREEN),y+GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        RECT clip{};
        if(!GetClipCursor(&clip) || desktop.right-x>65536 || desktop.bottom-y>65536){phase=idle;return;}
        if(phase!=idle){
            const auto step=phase;
            phase=idle;
            if(now>deadline || WindowFromPoint(goal)!=hwnd)return;
            if(step==entering){
                if(same(at,inset) && EqualRect(&clip,&desktop) && move(hwnd,at,goal,desktop))last=goal;
                return;
            }
            const bool horizontal=edge.x!=inset.x;
            const bool landed=horizontal?(at.x==edge.x && std::abs(at.y-edge.y)<=32):
                                         (at.y==edge.y && std::abs(at.x-edge.x)<=32);
            if(landed && transient(at) && move(hwnd,at,inset,desktop))phase=entering;
            return;
        }
        if(!EqualRect(&desktop,&clip) || WindowFromPoint(before)!=hwnd)return;
        const auto a=MonitorFromPoint(before,MONITOR_DEFAULTTONULL),b=MonitorFromPoint(at,MONITOR_DEFAULTTONULL);
        MONITORINFO src{sizeof(src)},dst{sizeof(dst)};
        if(!a || !b || a==b || !GetMonitorInfoW(a,&src) || !GetMonitorInfoW(b,&dst) ||
           !route(src.rcMonitor,dst.rcMonitor,at,edge,inset) ||
           WindowFromPoint(edge)!=hwnd || WindowFromPoint(inset)!=hwnd)return;
        goal=at;
        if(move(hwnd,at,at,desktop)){phase=sampled;deadline=now+64;}
    }
};
}
