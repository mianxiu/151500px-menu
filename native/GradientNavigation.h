#pragma once
#include <cmath>

namespace GradientNavigation {
inline constexpr wchar_t ownerProperty[]=L"PhotoshopMenu.GradientNavigation.Owner.v1";
inline constexpr wchar_t imageProperty[]=L"PhotoshopMenu.GradientNavigation.Image.v1";
inline constexpr wchar_t canvasInputProperty[]=L"PhotoshopMenu.GradientNavigation.CanvasInput.v1";
inline constexpr wchar_t hitProperty[]=L"PhotoshopMenu.GradientNavigation.Hit.v1";
inline constexpr wchar_t sampleProperty[]=L"PhotoshopMenu.GradientNavigation.Sample.v1";
inline constexpr wchar_t editorIdleProperty[]=L"PhotoshopMenu.GradientNavigation.EditorIdle.v1";
inline constexpr UINT cancelSample=WM_APP+34;
inline constexpr UINT applyOverlay=WM_APP+48;
inline constexpr UINT deleteStops=WM_APP+49;
inline constexpr UINT navigationDown=WM_APP+91;
inline constexpr UINT navigationUp=WM_APP+92;
inline constexpr UINT zoomTapUp=WM_APP+98;
inline constexpr wchar_t liveProperty[]=L"PhotoshopMenu.GradientNavigation.Live.v1";
inline constexpr UINT liveDrag=WM_APP+93;
inline constexpr UINT liveRotate=WM_APP+94;
inline constexpr UINT rotationStart=WM_APP+95,rotationMove=WM_APP+96,rotationEnd=WM_APP+97;
inline int viewDegrees(double x,double y,double fromX,double fromY,int start){
    const double delta=std::atan2(y,x)-std::atan2(fromY,fromX);
    return int(std::remainder(start+std::round(delta*180.0/3.141592653589793),360.0));
}
inline constexpr wchar_t rotationHold[]=L"PhotoshopMenu.GradientNavigation.Rotating.v1";
inline constexpr wchar_t rotationReady[]=L"PhotoshopMenu.GradientNavigation.Rotate.v1";
inline constexpr wchar_t rotationPause[]=L"PhotoshopMenu.GradientNavigation.PauseRotate.v1";
inline constexpr wchar_t nativeRotation[]=L"PhotoshopMenu.GradientNavigation.NativeRotate.v1";
inline constexpr wchar_t rotationEndpoint[]=L"PhotoshopMenu.GradientNavigation.RotateField.v1";
inline constexpr wchar_t rotationRequest[]=L"PhotoshopMenu.GradientNavigation.Angles.v1";
inline constexpr WPARAM rotateFieldOperation=14;
// A scalar, never a pointer or a target HWND supplied by the caller.
inline ULONG_PTR angles(int previous,int next){
    if(previous < -180 || previous > 180 || next < -180 || next > 180 || previous==next)return 0;
    return ULONG_PTR(previous+181) | (ULONG_PTR(next+181)<<9);
}
inline bool anglePair(ULONG_PTR value,int& previous,int& next){
    previous=int(value&511)-181;next=int((value>>9)&511)-181;
    return value && value==angles(previous,next);
}
inline bool rotationLabel(const wchar_t* value){
    return !wcscmp(value,L"Rotation Angle:") || !wcscmp(value,L"旋转角度:") || !wcscmp(value,L"旋转角度：");
}
inline bool navigationIntent(int key,bool modified){
    return !modified && (key=='Z' || key=='R' || key==VK_SPACE || key=='F');
}
enum EditKey {Undo,Redo,SelectAll,Left,Right,CoarseLeft,CoarseRight,CompareDown,CompareUp,EditKeyCount};
inline constexpr UINT editKeyFirst=WM_APP+81;
inline int editKey(int vk,bool ctrl,bool shift,bool alt,bool win){
    if(alt || win)return -1;
    if(ctrl){
        if(vk=='Z')return shift?Redo:Undo;
        if(!shift && vk=='Y')return Redo;
        if(!shift && vk=='A')return SelectAll;
    }else{
        if(vk==VK_LEFT)return shift?CoarseLeft:Left;
        if(vk==VK_RIGHT)return shift?CoarseRight:Right;
        if(!shift && vk==VK_OEM_5)return CompareDown;
    }
    return -1;
}
inline bool applyKey(int key,bool modified,int toggleKey=VK_CAPITAL){return !modified && (key==VK_RETURN || key==VK_CAPITAL || ((toggleKey==VK_TAB || toggleKey==VK_OEM_3) && key==toggleKey));}
inline constexpr WPARAM focusCanvasOperation=11;

// Retry briefly for the same foreground/focus pair. A new focus or canvas
// starts a fresh recovery without sending more requests to a stable control.
struct FocusRecovery {
    HWND canvas=nullptr,focus=nullptr;
    ULONGLONG probeAt=0,postAt=0;
    unsigned attempts=0;
    bool due(ULONGLONG now){
        if(now<probeAt)return false;
        probeAt=now+120;
        return true;
    }
    void observe(HWND nextCanvas,HWND nextFocus){
        if(canvas==nextCanvas && focus==nextFocus)return;
        canvas=nextCanvas;focus=nextFocus;attempts=0;postAt=0;
    }
    bool request(ULONGLONG now){
        if(attempts>=3 || now<postAt)return false;
        ++attempts;postAt=now+240;
        return true;
    }
};

inline bool editorClass(const wchar_t* name){
    return wcscmp(name,L"PhotoshopMenuImGui")==0 || wcscmp(name,L"PhotoshopGradientImGui")==0 ||
        wcscmp(name,L"PhotoshopGradientHandles")==0;
}

inline bool sampling(HWND editor){return editor && GetPropW(editor,sampleProperty)==editor;}

inline bool canvasInput(HWND hit,HWND editor){
    return hit && editor && GetPropW(hit,canvasInputProperty)==editor && GetWindow(hit,GW_OWNER)==editor;
}

// The low-level keyboard and mouse callbacks share the hook thread. A
// physical Z down may precede the asynchronous key-state update.
struct ZoomPress {
    HWND editor=nullptr,workspace=nullptr,image=nullptr;
    DWORD stamp=0;
    bool matches(HWND window,HWND front,HWND current,DWORD now,DWORD lifetime) const {
        return editor && editor==window && workspace==front && image && image==current &&
            DWORD(now-stamp)<lifetime;
    }
};

inline HWND ownedHit(HWND editor){
    const auto hit=static_cast<HWND>(GetPropW(editor,hitProperty));
    return canvasInput(hit,editor) && GetWindowThreadProcessId(hit,nullptr)==GetWindowThreadProcessId(editor,nullptr)
        ?hit:nullptr;
}

inline bool postCanvasButton(HWND hit,UINT message,POINT at){
    return ScreenToClient(hit,&at) &&
        PostMessageW(hit,message,message==WM_LBUTTONDOWN?MK_LBUTTON:0,MAKELPARAM(at.x,at.y));
}

inline bool windowClass(HWND hwnd,const wchar_t* expected) {
    wchar_t name[32]{};
    return GetClassNameW(hwnd,name,32) && wcscmp(name,expected)==0;
}

inline HWND keyboardCanvas(HWND editor,HWND owner){
    if(!editor || !owner || !IsWindowVisible(editor) || !windowClass(editor,L"PhotoshopGradientImGui") ||
        GetPropW(editor,ownerProperty)!=owner)return nullptr;
    const auto image=static_cast<HWND>(GetPropW(editor,imageProperty));
    const auto canvas=GetParent(image);
    if(!windowClass(image,L"Static") || !IsWindowVisible(image) || !windowClass(canvas,L"PSViewC") ||
        !IsWindowVisible(canvas) || !IsWindowEnabled(canvas) || GetAncestor(canvas,GA_ROOTOWNER)!=owner)return nullptr;
    return canvas;
}

inline HWND findImage(HWND canvas,const RECT& surface,RECT& bounds) {
    HWND image=nullptr;
    for(HWND child=GetWindow(canvas,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
        RECT rect{};
        if(!IsWindowVisible(child) || !windowClass(child,L"Static") || !GetWindowRect(child,&rect) ||
            rect.left!=surface.left || rect.top!=surface.top || rect.right>surface.right ||
            rect.bottom>surface.bottom || IsRectEmpty(&rect))continue;
        if(image)return nullptr;
        image=child;bounds=rect;
    }
    return image;
}

inline bool scrollbar(HWND hwnd,HWND canvas,HWND image) {
    RECT rect{},clip{};
    if(GetParent(hwnd)!=canvas || !windowClass(hwnd,L"ScrollBar") ||
        !GetWindowRect(hwnd,&rect) || !GetWindowRect(image,&clip))return false;
    if(GetWindowLongPtrW(hwnd,GWL_STYLE)&SBS_VERT)
        return rect.left==clip.right && rect.top==clip.top && rect.bottom==clip.bottom;
    return rect.top==clip.bottom && rect.left>=clip.left && rect.right==clip.right;
}

inline bool key(int value,bool ctrl,bool alt,bool windows) {
    if(windows)return true;
    if(value==VK_ESCAPE || value==VK_SPACE || value==VK_CONTROL || value==VK_SHIFT ||
        value==VK_MENU || value==VK_LWIN || value==VK_RWIN)return true;
    if((alt && (value==VK_TAB || value==VK_F4)) || (ctrl && value==VK_ESCAPE))return true;
    if((value=='Z' || value=='R') && !ctrl && !alt)return true;
    return value!=VK_DELETE && MapVirtualKeyW(value,MAPVK_VK_TO_CHAR)==0;
}

inline bool held() {
    return (GetAsyncKeyState(VK_SPACE)&0x8000) ||
        (((GetAsyncKeyState('Z')|GetAsyncKeyState('R'))&0x8000) &&
         !((GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_MENU)|GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000));
}

inline bool pointer(int button,bool image,bool scrollbar,bool navigating) {
    return navigating && ((button<=0 && (image || scrollbar)) || (button==2 && image));
}
}
