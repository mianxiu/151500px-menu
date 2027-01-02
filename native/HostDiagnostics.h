#pragma once

// Message pumping, rendering benchmarks, and PNG preview capture.
// Long diagnostic loops must service the same queue as the normal renderer.
static bool pumpMessages() {
    // Continuous activation / pointer traffic must leave time for ImGui
    // to consume its input queue and submit a frame.
    const bool dimension=menuToolsVisible() && menuTools.standaloneDimension;
    unsigned pumped=0;
    MSG msg;
    while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
        TranslateMessage(&msg);DispatchMessageW(&msg);
        if(msg.message==WM_QUIT)running=false;
        if(dimension && ++pumped>=64)break;
    }
    return running;
}
static bool waitMessages(DWORD milliseconds) {
    const auto until=GetTickCount64()+milliseconds;
    while(pumpMessages()) {
        const auto now=GetTickCount64();if(now>=until)return true;
        if(MsgWaitForMultipleObjectsEx(0,nullptr,DWORD(until-now),QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED)
            throw std::runtime_error("Diagnostic message wait failed");
    }
    return false;
}
static void benchmarkShapeEditor(const Json& fixture) {
    if(shapeBenchmarkOutput.empty())return;
    Json report={{"scope",benchmarkRenderCompletion?"warm CPU build/submission plus DX11 EVENT completion (includes queue/driver/query wait); no Present/vsync or physical key latency":"warm native CPU frame build + DX11 command submission; no Present/vsync, physical key latency or PS IPC"},{"graphics",graphicsInfo()},{"samples_per_case",200},{"font","large"},{"dpi_scale",scale},{"cases",Json::array()}};
    ID3D11Query* completion=nullptr;
    if(benchmarkRenderCompletion){D3D11_QUERY_DESC desc={D3D11_QUERY_EVENT,0};if(FAILED(device->CreateQuery(&desc,&completion)))throw std::runtime_error("Unable to create render completion query");}
    const auto releaseQuery=[](ID3D11Query* p){if(p)p->Release();};
    std::unique_ptr<ID3D11Query,decltype(releaseQuery)> queryOwner(completion,releaseQuery);
    auto& io=ImGui::GetIO();uiFontSize="large";io.FontDefault=menuFont(MenuTextRole::Body);layerAware=true;layerKind=6;layerCount=1;layerMask=15;quickMask=127;panelKind=2;capsReady=documentSortReady=true;
    const auto actionsBefore=testedActions.size();
    std::cout<<Json{{"type","benchmark.started"},{"hwnd",reinterpret_cast<uintptr_t>(window)}}.dump()<<std::endl;
    for(const char* themeName:{"light","light-gray","dark-gray","dark"}){
        if(benchmarkMenuOnly && std::string(themeName)!="light-gray")continue;
        uiTheme=themeName;theme();
        for(const char* kind:{"plain","solid","gradient","pattern"}){
            if(benchmarkMenuOnly && std::string(kind)!="plain")continue;
            shapeEditor.prepare(fixture);setHoldMode(true);shapePanelOpen=true;
            if(std::string(kind)=="plain")shapeEditor.available=false;
            else if(std::string(kind)=="gradient")shapeEditor.mode(1);
            else if(std::string(kind)=="pattern")shapeEditor.mode(2);
            std::vector<double> values,completed;int vertices=0,commands=0;
            for(int frame=0;frame<221;++frame){
                if(!pumpMessages() || frame==20 && !waitMessages(250))return;
                ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();io.DeltaTime=1.f/60;
                const auto start=std::chrono::steady_clock::now();
                ImGui::NewFrame();
            if (!io.Fonts->IsBuilt()) throw std::runtime_error("Font atlas unavailable after core NewFrame");
            drawMenu();ImGui::Render();
            lastVisibleVertices=ImGui::GetDrawData()->TotalVtxCount;
                context->OMSetRenderTargets(1,&hostSurface.target,nullptr);const float clear[]={0,0,0,0};context->ClearRenderTargetView(hostSurface.target,clear);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                if(completion){
                    context->End(completion);context->Flush();HRESULT done;
                    while((done=context->GetData(completion,nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE){
                        if(std::chrono::steady_clock::now()-start>std::chrono::seconds(2))throw std::runtime_error("Render completion timed out");
                        if(!pumpMessages())return;
                        SwitchToThread();
                    }
                    if(FAILED(done))throw std::runtime_error("Render device failed during completion benchmark");
                    if(frame>=21)completed.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
                }
                vertices=ImGui::GetDrawData()->TotalVtxCount;commands=0;for(auto* list:ImGui::GetDrawData()->CmdLists)commands+=list->CmdBuffer.Size;finishPlatformFrame();
                if(frame>=21)values.push_back(elapsed);
                if(frame==0 || frame==20)report["render_transitions"].push_back({{"theme",themeName},{"kind",kind},{"phase",frame==0?"initial-render":"idle-250ms-render"},{"samples",Json::array({elapsed})}});
            }
            const auto raw=values,rawCompleted=completed;
            std::sort(values.begin(),values.end());
            report["cases"].push_back({{"theme",themeName},{"kind",kind},{"phase","warm-render"},{"samples",raw},{"maximum_ms",values.back()},{"median_ms",values[100]},{"p95_ms",values[189]},{"vertices",vertices},{"draw_commands",commands}});
            if(completion){std::sort(completed.begin(),completed.end());report["cases"].back()["completion_median_ms"]=completed[100];report["cases"].back()["completion_p95_ms"]=completed[189];report["cases"].back()["completion_maximum_ms"]=completed.back();report["cases"].back()["completion_samples"]=rawCompleted;}
        }
    }
    report["shadow_enabled"]=menuShadow::enabled;
    if(testedActions.size()!=actionsBefore)throw std::runtime_error("Rendering benchmark submitted an operation");
    std::ofstream output{std::filesystem::path(shapeBenchmarkOutput)};output<<report.dump(2);
}
static void screenshot(const std::wstring& path) {
    ID3D11Texture2D *buffer=nullptr,*staging=nullptr;
    // Capture the texture actually bound for this frame. A flip-chain buffer
    // queried separately can expose a different alias from the rendered RTV.
    ID3D11Resource* rendered=nullptr;
    if(hostSurface.target)hostSurface.target->GetResource(&rendered);
    HRESULT sourceResult=rendered?rendered->QueryInterface(IID_PPV_ARGS(&buffer)):E_FAIL;
    if(rendered)rendered->Release();
    if (FAILED(sourceResult)) throw std::runtime_error("Preview render texture unavailable");
    D3D11_TEXTURE2D_DESC desc;buffer->GetDesc(&desc);
    // Re-render the completed draw data into a dedicated non-flip texture.
    // Flip-chain aliases can return partially updated contents during capture;
    // this preview-only pass does not change the production display path.
    D3D11_TEXTURE2D_DESC captureDesc=desc;
    captureDesc.Usage=D3D11_USAGE_DEFAULT;captureDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
    captureDesc.CPUAccessFlags=0;captureDesc.MiscFlags=0;
    ID3D11Texture2D* capture=nullptr;ID3D11RenderTargetView* captureTarget=nullptr;
    HRESULT captureResult=device->CreateTexture2D(&captureDesc,nullptr,&capture);
    if(SUCCEEDED(captureResult))captureResult=device->CreateRenderTargetView(capture,nullptr,&captureTarget);
    if(FAILED(captureResult)) {if(capture)capture->Release();buffer->Release();throw std::runtime_error("Preview offscreen target failed");}
    const float transparent[]={0,0,0,0};
    context->OMSetRenderTargets(1,&captureTarget,nullptr);
    context->ClearRenderTargetView(captureTarget,transparent);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    context->OMSetRenderTargets(1,&hostSurface.target,nullptr);
    captureTarget->Release();buffer->Release();buffer=capture;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;
    HRESULT result=device->CreateTexture2D(&desc,nullptr,&staging);
    if (FAILED(result)) {buffer->Release();throw std::runtime_error("Preview staging failed");}
    context->CopyResource(staging,buffer);buffer->Release();D3D11_MAPPED_SUBRESOURCE pixels;
    if (FAILED(context->Map(staging,0,D3D11_MAP_READ,0,&pixels))) {staging->Release();throw std::runtime_error("Preview read failed");}
    IWICImagingFactory* factory=nullptr;IWICStream* stream=nullptr;IWICBitmapEncoder* encoder=nullptr;IWICBitmapFrameEncode* frame=nullptr;
    result=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if (SUCCEEDED(result)) result=factory->CreateStream(&stream);
    if (SUCCEEDED(result)) result=stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE);
    if (SUCCEEDED(result)) result=factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder);
    if (SUCCEEDED(result)) result=encoder->Initialize(stream,WICBitmapEncoderNoCache);
    if (SUCCEEDED(result)) result=encoder->CreateNewFrame(&frame,nullptr);
    if (SUCCEEDED(result)) result=frame->Initialize(nullptr);
    if (SUCCEEDED(result)) result=frame->SetSize(desc.Width,desc.Height);
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppRGBA;
    if (SUCCEEDED(result)) result=frame->SetPixelFormat(&format);
    std::vector<BYTE> converted;
    UINT stride=pixels.RowPitch;BYTE* data=static_cast<BYTE*>(pixels.pData);
    if (SUCCEEDED(result)) {
        stride=desc.Width*4;converted.resize(stride*desc.Height);
        for (UINT y=0;y<desc.Height;++y) for (UINT x=0;x<desc.Width;++x) {
            BYTE* source=data+y*pixels.RowPitch+x*4;BYTE* output=converted.data()+y*stride+x*4;
            bool bgra=IsEqualGUID(format,GUID_WICPixelFormat32bppBGRA);
            // DComposition buffers are premultiplied BGRA; PNG stores straight alpha.
            const int alpha=source[3];
            auto straight=[&](int channel)->BYTE {return alpha?BYTE(std::min(255,(int(source[channel])*255+alpha/2)/alpha)):0;};
            output[0]=straight(bgra?0:2);output[1]=straight(1);output[2]=straight(bgra?2:0);
            output[3]=BYTE(alpha);
        }
        data=converted.data();
    } else if (SUCCEEDED(result) && !IsEqualGUID(format,GUID_WICPixelFormat32bppRGBA)) result=E_FAIL;
    if (SUCCEEDED(result)) result=frame->WritePixels(desc.Height,stride,stride*desc.Height,data);
    if (SUCCEEDED(result)) result=frame->Commit();
    if (SUCCEEDED(result)) result=encoder->Commit();
    if (frame) frame->Release();if (encoder) encoder->Release();if (stream) stream->Release();if (factory) factory->Release();
    context->Unmap(staging,0);staging->Release();
    if (FAILED(result)) throw std::runtime_error("Preview PNG encoding failed");
}
