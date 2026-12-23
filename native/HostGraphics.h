#pragma once

// DX11 device, render target, and renderer recovery.
#include "HostWindowRenderer.h"

static HostWindowSurface hostSurface;

static void releaseTarget() {
    canvasGlyphTarget.detach();
    hostSurface.releaseTarget();
}

static SIZE queuedTypesetResize{};
static void resizeTargets(UINT width,UINT height){
    if(!device || !hostSurface.swapChain || !width || !height)return;
    DXGI_SWAP_CHAIN_DESC desc{};
    if(SUCCEEDED(hostSurface.swapChain->GetDesc(&desc)) && desc.BufferDesc.Width==width && desc.BufferDesc.Height==height)return;
    context->OMSetRenderTargets(0,nullptr,nullptr);
    releaseTarget();
    const auto resized=hostSurface.swapChain->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,
        DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
    if(FAILED(resized))std::cerr<<"Menu swap chain resize failed: "<<std::hex<<resized<<std::dec<<std::endl;
    hostSurface.createTarget(device);
}
static void setOpacity(float opacity) {
    if(opacity==0.f)pieFrameOpacity=0.f;
    hostSurface.setOpacity(opacity);
}
static bool createDevice(HWND hwnd) {
    D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_0},level;
    HRESULT result=renderMode!="gpu"?E_FAIL:D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,2,D3D11_SDK_VERSION,&device,&level,&context);
    const bool hardware=SUCCEEDED(result);
    if (FAILED(result)) result=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,2,D3D11_SDK_VERSION,&device,&level,&context);
    if (FAILED(result)) return false;
    activeRenderMode=hardware?"gpu":"cpu";
    std::string adapterName;
    const bool opened=hostSurface.open(hwnd,device,&adapterName);
    pieFrameOpacity=0.f;
    if(!adapterName.empty()){
        renderAdapter=adapterName;
        std::cerr<<"DX11 renderer: "<<(hardware?"hardware GPU":"software WARP")<<", adapter="<<renderAdapter<<"\n";
    }
    if(!opened)return false;
    if(!menuShadow::create(device))std::cerr<<"Shadow atlas unavailable; drawing menu without shadows\n";
    return true;
}
static void trimIdleMemory() {
    if(!device || !window || IsWindowVisible(window))return;
    canvasGlyphTarget.reset();
    menuTools.trimIdle();
    if(!gradientWindow && !managerAppearance){
        RECT rect{};
        if(GetClientRect(window,&rect)){
            const LONG maxW=std::max<LONG>(1,LONG(720.f*scale));
            const LONG maxH=std::max<LONG>(1,LONG(560.f*scale));
            if(rect.right>maxW || rect.bottom>maxH){
                const int compactW=std::max<int>(1,int(std::lround(360.f*scale)));
                const int compactH=std::max<int>(1,int(std::lround(300.f*scale)));
                SetWindowPos(window,nullptr,0,0,compactW,compactH,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                resizeTargets(UINT(compactW),UINT(compactH));
            }
        }
    }
    IDXGIDevice3* dxgi3=nullptr;
    if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi3)))){
        dxgi3->Trim();
        dxgi3->Release();
    }
}
static void releaseDevice() {
    menuShadow::release();
    canvasGlyphTarget.reset();
    simpleGradientPreview::release();
    patternThumbnails::clear();
    releaseTarget();
    hostSurface.close();
    if (context) {context->Release();context=nullptr;}
    menuTools.clearDeviceCache();
    menuTools.clearPreview();
    if (device) {device->Release();device=nullptr;}
}
static bool recoverRenderer() {
    // A Photoshop/GPU restart can invalidate this process's D3D device too.
    // Keep the CPU font atlas and rebuild the renderer on a fresh device.
    auto& platform=ImGui::GetPlatformIO();
    const auto clipboardGet=platform.Platform_GetClipboardTextFn;
    const auto clipboardSet=platform.Platform_SetClipboardTextFn;
    const auto clipboardData=platform.Platform_ClipboardUserData;
    const auto ime=platform.Platform_SetImeDataFn;
    const auto imeData=platform.Platform_ImeUserData;
    const auto shell=platform.Platform_OpenInShellFn;
    const auto shellData=platform.Platform_OpenInShellUserData;
    ImGui_ImplDX11_Shutdown();
    // DX11 shutdown destroys platform data for ALL viewports, including the
    // main one. Reinitialize Win32 too, while retaining our owned HWND.
    ImGui_ImplWin32_Shutdown();releaseDevice();
    if (!createDevice(window)) return false;
    if (!ImGui_ImplWin32_Init(window)) return false;
    // Backend shutdown also clears core-owned OS callbacks in ImGui 1.92.
    platform.Platform_GetClipboardTextFn=clipboardGet;
    platform.Platform_SetClipboardTextFn=clipboardSet;
    platform.Platform_ClipboardUserData=clipboardData;
    platform.Platform_SetImeDataFn=ime;
    platform.Platform_ImeUserData=imeData;
    platform.Platform_OpenInShellFn=shell;
    platform.Platform_OpenInShellUserData=shellData;
    platformShowWindow=ImGui::GetPlatformIO().Platform_ShowWindow;
    ImGui::GetPlatformIO().Platform_ShowWindow=showPopupWindow;
    if (!ImGui_ImplDX11_Init(device,context)) return false;
    return prepareRendererResources();
}
