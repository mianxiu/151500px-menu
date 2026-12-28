#pragma once

#include "HostMapSurfaceTrial.h"

static bool surfaceUsesDevice(const HostWindowSurface& surface,ID3D11Device* expected) {
    ID3D11Device* actual=nullptr;
    const HRESULT result=surface.swapChain->GetDevice(IID_PPV_ARGS(&actual));
    const bool matched=SUCCEEDED(result) && actual==expected;
    if(actual)actual->Release();
    return matched;
}

static void drawSharedSurfaceLabel(const char* label) {
    // The primary host enables ImGui viewports, so its draw coordinates
    // follow the HWND origin even when the trial keeps the window hidden.
    auto* viewport=ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList(viewport)->AddText({viewport->Pos.x+8,viewport->Pos.y+8},IM_COL32_WHITE,label);
}

static HostWindowRenderer::Frame drawSharedSurfaceFrame(HostWindowSurface& surface,const char* label) {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    drawSharedSurfaceLabel(label);
    ImGui::Render();
    auto* drawData=ImGui::GetDrawData();
    const float clear[]={0,0,0,0};
    context->OMSetRenderTargets(1,&surface.target,nullptr);
    context->ClearRenderTargetView(surface.target,clear);
    ImGui_ImplDX11_RenderDrawData(drawData);
    const HRESULT presented=surface.swapChain->Present(0,0);
    context->OMSetRenderTargets(0,nullptr,nullptr);
    const auto vertices=drawData->TotalVtxCount;
    finishPlatformFrame();
    return {presented,vertices};
}

static bool runSharedSurfaceTrial() {
    auto* primary=ImGui::GetCurrentContext();
    auto* atlas=ImGui::GetIO().Fonts;
    const auto primaryBefore=drawSharedSurfaceFrame(hostSurface,"Primary surface / Secondary surface");
    const ImVec2 primaryOrigin=ImGui::GetMainViewport()->Pos;
    if(FAILED(primaryBefore.presented) || primaryBefore.vertices<=0){
        std::cout<<Json{{"type","shared-surfaces.self-test"},{"passed",false},{"stage","primary_frame_before_peer"},
            {"graphics",graphicsInfo()},{"hresult",static_cast<long>(primaryBefore.presented)},
            {"vertices",primaryBefore.vertices},{"origin",{primaryOrigin.x,primaryOrigin.y}}}.dump()<<std::endl;
        return false;
    }
    const auto texture=atlas->TexRef.GetTexID();
    const int atlasRefs=atlas->RefCount;
    const unsigned atlasBuilds=fontBuilds;
    const auto primaryTarget=hostSurface.target;
    const auto primaryChain=hostSurface.swapChain;
    constexpr wchar_t className[]=L"PhotoshopMenuSurfaceTrial";
    WNDCLASSW trialClass{};
    trialClass.lpfnWndProc=DefWindowProcW;
    trialClass.hInstance=GetModuleHandleW(nullptr);
    trialClass.lpszClassName=className;
    if(!RegisterClassW(&trialClass)){
        std::cerr<<"Shared surface trial could not register its peer window\n";
        return false;
    }
    // Both HWNDs stay hidden. The peer is independent of the Caps wndproc,
    // so destroying it cannot post WM_QUIT for the shared UI thread.
    const HWND peer=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,
        className,L"",WS_POPUP,100,100,320,200,nullptr,nullptr,trialClass.hInstance,nullptr);
    HostWindowRenderer peerRenderer;
    DWORD peerPid=0;
    const DWORD peerThread=peer?GetWindowThreadProcessId(peer,&peerPid):0;
    const bool sameOwner=peer && peer!=window && peerPid==GetCurrentProcessId() && peerThread==GetCurrentThreadId();
    const bool opened=sameOwner && peerRenderer.open(peer,hostSurface,context,ImGuiConfigFlags_NoMouse);
    const auto& peerSurface=peerRenderer.surface();
    const bool distinct=opened && peerSurface.target!=primaryTarget && peerSurface.swapChain!=primaryChain &&
        peerSurface.frameLatency!=hostSurface.frameLatency;
    const bool sharedDevice=distinct && surfaceUsesDevice(hostSurface,device) && surfaceUsesDevice(peerSurface,device);
    bool sharedAtlas=false,peerFrame=false;
    if(sharedDevice){
        const auto frame=peerRenderer.render([&]{
            sharedAtlas=ImGui::GetCurrentContext()!=primary && ImGui::GetIO().Fonts==atlas && atlas->RefCount==atlasRefs+1;
            drawSharedSurfaceLabel("Secondary surface");
        });
        peerFrame=SUCCEEDED(frame.presented) && frame.vertices>0 && ImGui::GetCurrentContext()==primary;
    }
    peerRenderer.close();
    const bool released=!peerSurface.swapChain && !peerSurface.target && !peerSurface.frameLatency &&
        atlas->TexRef.GetTexID()==texture && atlas->RefCount==atlasRefs;
    const bool reopened=released && peerRenderer.open(peer,hostSurface,context,ImGuiConfigFlags_NavEnableKeyboard);
    bool reusedFrame=false,isolatedInput=false;
    if(reopened){
        bool keyboard=false;
        const int primaryEvents=GImGui->InputEventsQueue.Size;
        peerRenderer.windowMessage(window,WM_CHAR,L'z',0);
        peerRenderer.windowMessage(peer,WM_CHAR,L'x',0);
        const auto frame=peerRenderer.render([&]{
            auto& io=ImGui::GetIO();
            keyboard=(io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard)!=0;
            isolatedInput=io.InputQueueCharacters.Size==1 && io.InputQueueCharacters[0]==L'x';
            drawSharedSurfaceLabel("Secondary surface");
        });
        isolatedInput=isolatedInput && GImGui->InputEventsQueue.Size==primaryEvents;
        reusedFrame=keyboard && SUCCEEDED(frame.presented) && frame.vertices>0 && ImGui::GetCurrentContext()==primary;
    }
    peerRenderer.close();
    const bool peerClosed=peer && DestroyWindow(peer) && !IsWindow(peer);
    UnregisterClassW(className,trialClass.hInstance);
    const Json mapDock=SharedGradientMapDockTrial::run();
    const bool primaryIntact=IsWindow(window) && ImGui::GetCurrentContext()==primary &&
        hostSurface.target==primaryTarget && hostSurface.swapChain==primaryChain &&
        ImGui::GetIO().Fonts==atlas && atlas->RefCount==atlasRefs && fontBuilds==atlasBuilds;
    MSG quit{};
    const bool noQuit=!PeekMessageW(&quit,nullptr,WM_QUIT,WM_QUIT,PM_NOREMOVE);
    const auto primaryAfter=primaryIntact && noQuit?
        drawSharedSurfaceFrame(hostSurface,"Primary surface"):HostWindowRenderer::Frame{};
    const bool primaryFrame=SUCCEEDED(primaryAfter.presented) && primaryAfter.vertices>0;
    // A busy owner queue used to restart the frame wait indefinitely.
    // Drive the deadline with a synthetic clock; exercise the actual DXGI
    // replacement on this hidden primary HWND and render through it.
    FrameSlotDeadline deadline;
    bool bounded=true;
    for(unsigned tick=0;tick<=FrameSlotDeadline::limitMs;++tick)
        if(deadline.remaining(5000+tick)!=FrameSlotDeadline::limitMs-tick)bounded=false;
    bounded=bounded && deadline.remaining(6000)==0 && deadline.allowRepair(6000) &&
        !deadline.allowRepair(6001) && deadline.allowRepair(9000);
    deadline.reset();
    bounded=bounded && deadline.remaining(10000)==FrameSlotDeadline::limitMs;
    const auto oldLatency=hostSurface.frameLatency;
    const auto oldOpacity=hostSurface.opacity;
    context->OMSetRenderTargets(0,nullptr,nullptr);
    canvasGlyphTarget.detach();
    const bool retained=!hostSurface.renewChain(nullptr) && hostSurface.frameLatency==oldLatency &&
        hostSurface.swapChain==primaryChain && hostSurface.target==primaryTarget;
    const bool replaced=primaryFrame && retained && hostSurface.renewChain(device) &&
        hostSurface.frameLatency && hostSurface.frameLatency!=oldLatency && !hostSurface.frameGranted &&
        hostSurface.swapChain!=primaryChain && hostSurface.target!=primaryTarget &&
        hostSurface.opacity==oldOpacity && surfaceUsesDevice(hostSurface,device) &&
        ImGui::GetCurrentContext()==primary && ImGui::GetIO().Fonts==atlas && atlas->TexRef.GetTexID()==texture;
    const bool granted=replaced && WaitForSingleObject(hostSurface.frameLatency,1000)==WAIT_OBJECT_0;
    const auto recovered=granted?drawSharedSurfaceFrame(hostSurface,"Recovered surface"):HostWindowRenderer::Frame{};
    const bool recoveredFrame=granted && recovered.presented==S_OK && recovered.vertices>0;
    const bool passed=sharedDevice && sharedAtlas && peerFrame && released && reusedFrame && isolatedInput &&
        peerClosed && primaryFrame && mapDock.value("passed",false) && bounded && recoveredFrame;
    std::cout<<Json{{"type","shared-surfaces.self-test"},{"passed",passed},{"graphics",graphicsInfo()},
        {"same_owner",sameOwner},{"distinct_surfaces",distinct},{"shared_device",sharedDevice},
        {"shared_atlas",sharedAtlas},{"secondary_frame",peerFrame},{"secondary_released",released},
        {"secondary_reopened",reusedFrame},{"secondary_closed",peerClosed},
        {"primary_vertices_before_peer",primaryBefore.vertices},
        {"primary_origin",{primaryOrigin.x,primaryOrigin.y}},
        {"isolated_input",isolatedInput},{"map_dock",mapDock},
        {"frame_deadline",bounded},{"frame_replaced",replaced},{"frame_granted",granted},{"frame_recovered",recoveredFrame},
        {"primary_frame_after_close",primaryFrame}}.dump()<<std::endl;
    return passed;
}
