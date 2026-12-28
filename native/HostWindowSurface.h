#pragma once

// A stream of queue wakes can prevent any single wait from timing out.
// Measure one deadline per requested frame, including time in the message pump.
struct FrameSlotDeadline {
    static constexpr DWORD limitMs=200;
    ULONGLONG due=0,nextRepair=0;
    void reset(){due=0;}
    DWORD remaining(ULONGLONG now){
        if(!due)due=now+limitMs;
        return now>=due?0:DWORD(due-now);
    }
    bool allowRepair(ULONGLONG now){
        if(now<nextRepair)return false;
        nextRepair=now+3000;
        return true;
    }
};

// Each HWND owns its buffers and DComposition tree. Render surfaces borrow a
// device; destroying a surface never shuts down the renderer or font atlas.
class HostWindowSurface {
    IDCompositionDevice* composition=nullptr;
    IDCompositionTarget* compositionTarget=nullptr;
    IDCompositionVisual* compositionVisual=nullptr;
    IDCompositionEffectGroup* compositionEffect=nullptr;

    static HRESULT createChain(IDXGIFactory2* factory,ID3D11Device* device,const DXGI_SWAP_CHAIN_DESC1& desc,
                               IDXGISwapChain1*& chain,HANDLE& frameLatency){
        HRESULT result=factory->CreateSwapChainForComposition(device,&desc,nullptr,&chain);
        if (SUCCEEDED(result)) {
            IDXGISwapChain2* lowLatency=nullptr;
            result=chain->QueryInterface(IID_PPV_ARGS(&lowLatency));
            if (SUCCEEDED(result)) {
                result=lowLatency->SetMaximumFrameLatency(1);
                if (SUCCEEDED(result)) frameLatency=lowLatency->GetFrameLatencyWaitableObject();
                lowLatency->Release();
            }
            if (SUCCEEDED(result) && !frameLatency) result=E_FAIL;
            if (FAILED(result)) {chain->Release();chain=nullptr;}
        }
        return result;
    }
public:
    IDXGISwapChain* swapChain=nullptr;
    ID3D11RenderTargetView* target=nullptr;
    HANDLE frameLatency=nullptr;
    bool frameGranted=false;
    float opacity=-1.f;

    HostWindowSurface()=default;
    HostWindowSurface(const HostWindowSurface&)=delete;
    HostWindowSurface& operator=(const HostWindowSurface&)=delete;
    ~HostWindowSurface(){close();}

    void releaseTarget() {
        if(target){target->Release();target=nullptr;}
    }

    bool createTarget(ID3D11Device* device) {
        if(!swapChain || target)return false;
        ID3D11Texture2D* buffer=nullptr;
        if(FAILED(swapChain->GetBuffer(0,IID_PPV_ARGS(&buffer))))return false;
        const HRESULT result=device->CreateRenderTargetView(buffer,nullptr,&target);
        buffer->Release();
        return SUCCEEDED(result);
    }

    void setOpacity(float value) {
        if(compositionVisual && value!=opacity){
            compositionEffect->SetOpacity(value);
            composition->Commit();
            opacity=value;
        }
    }

    bool open(HWND hwnd,ID3D11Device* device,std::string* adapterName=nullptr) {
        if(!device || swapChain || !IsWindow(hwnd))return false;
        IDXGIDevice* dxgi=nullptr;IDXGIAdapter* adapter=nullptr;IDXGIFactory2* factory=nullptr;IDXGISwapChain1* chain=nullptr;
        HRESULT result=device->QueryInterface(IID_PPV_ARGS(&dxgi));
        if (SUCCEEDED(result)) result=dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(result) && adapterName) {
            DXGI_ADAPTER_DESC info{};
            if(SUCCEEDED(adapter->GetDesc(&info))) {
                std::wstring name(info.Description);
                adapterName->assign(name.begin(),name.end());
            }
        }
        if (SUCCEEDED(result)) result=adapter->GetParent(IID_PPV_ARGS(&factory));
        RECT bounds{};GetClientRect(hwnd,&bounds);
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=std::max<LONG>(1,bounds.right);desc.Height=std::max<LONG>(1,bounds.bottom);
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;desc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        desc.Flags=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        if (SUCCEEDED(result)) result=createChain(factory,device,desc,chain,frameLatency);
        if (SUCCEEDED(result)) {swapChain=chain;result=DCompositionCreateDevice(dxgi,__uuidof(IDCompositionDevice),reinterpret_cast<void**>(&composition));}
        if (SUCCEEDED(result)) result=composition->CreateTargetForHwnd(hwnd,TRUE,&compositionTarget);
        if (SUCCEEDED(result)) result=composition->CreateVisual(&compositionVisual);
        if (SUCCEEDED(result)) result=composition->CreateEffectGroup(&compositionEffect);
        if (SUCCEEDED(result)) result=compositionEffect->SetOpacity(0.f);
        if (SUCCEEDED(result)) result=compositionVisual->SetEffect(compositionEffect);
        if (SUCCEEDED(result)) result=compositionVisual->SetContent(swapChain);
        if (SUCCEEDED(result)) result=compositionTarget->SetRoot(compositionVisual);
        if (SUCCEEDED(result)) result=composition->Commit();
        if (factory) factory->Release();if (adapter) adapter->Release();if (dxgi) dxgi->Release();
        opacity=0.f;
        frameGranted=false;
        if(SUCCEEDED(result) && createTarget(device))return true;
        close();
        return false;
    }

    // Replace only the presentation buffers. Keep the HWND, device, atlas,
    // canvas textures, opacity and edit session, even if allocation fails.
    bool renewChain(ID3D11Device* device) {
        if(!device || !swapChain || !composition || !compositionVisual)return false;
        IDXGIFactory2* factory=nullptr;
        IDXGISwapChain1 *previous=nullptr,*next=nullptr;
        ID3D11RenderTargetView* nextTarget=nullptr;
        ID3D11Texture2D* buffer=nullptr;
        HANDLE nextEvent=nullptr;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        HRESULT hr=swapChain->QueryInterface(IID_PPV_ARGS(&previous));
        if(SUCCEEDED(hr))hr=previous->GetDesc1(&desc);
        if(SUCCEEDED(hr))hr=previous->GetParent(IID_PPV_ARGS(&factory));
        if(SUCCEEDED(hr))hr=createChain(factory,device,desc,next,nextEvent);
        if(SUCCEEDED(hr))hr=next->GetBuffer(0,IID_PPV_ARGS(&buffer));
        if(SUCCEEDED(hr))hr=device->CreateRenderTargetView(buffer,nullptr,&nextTarget);
        if(buffer)buffer->Release();
        if(factory)factory->Release();
        if(previous)previous->Release();
        if(SUCCEEDED(hr))hr=compositionVisual->SetContent(next);
        if(SUCCEEDED(hr)){
            hr=composition->Commit();
            if(FAILED(hr)){
                compositionVisual->SetContent(swapChain);
                composition->Commit();
            }
        }
        if(FAILED(hr)){
            if(nextTarget)nextTarget->Release();
            if(nextEvent)CloseHandle(nextEvent);
            if(next)next->Release();
            return false;
        }
        releaseTarget();
        if(frameLatency)CloseHandle(frameLatency);
        swapChain->Release();
        swapChain=next;target=nextTarget;frameLatency=nextEvent;frameGranted=false;
        return true;
    }

    void close() {
        releaseTarget();
        if(frameLatency){CloseHandle(frameLatency);frameLatency=nullptr;}
        frameGranted=false;
        if(compositionEffect){compositionEffect->Release();compositionEffect=nullptr;}
        if(compositionVisual){compositionVisual->Release();compositionVisual=nullptr;}
        if(compositionTarget){compositionTarget->Release();compositionTarget=nullptr;}
        if(composition){composition->Release();composition=nullptr;}
        if(swapChain){swapChain->Release();swapChain=nullptr;}
        opacity=-1.f;
    }
};
