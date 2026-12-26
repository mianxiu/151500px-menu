#pragma once

// One peer on the existing MenuHost pipe. Synthetic commands are only
// available in the hidden runner, with the runner HWND as the owner.
class SharedMapPipe {
    using Binding=SharedGradientMapDock::Binding;
    static constexpr LPARAM fixtureEpoch=14;
    static constexpr UINT_PTR ownerTimer=0x534d;
    HWND host;
    std::string session;
    bool fixture;
    SharedGradientMapDock dock;
    std::uint64_t lastGeneration=0;
    RECT frame{};
    bool armed=false;
    ULONGLONG armDeadline=0;
    UINT timerInterval=0;

    static bool number(const Json& scope,const char* key,std::uint64_t expected) {
        const auto field=scope.find(key);
        return field!=scope.end() && field->is_number_integer() && *field==expected;
    }

    Json ownerScope(const Binding& binding) const {
        return {{"session",session},{"epoch",binding.epoch},
            {"owner",reinterpret_cast<std::uintptr_t>(binding.owner)},
            {"owner_pid",binding.ownerPid},{"hwnd",reinterpret_cast<std::uintptr_t>(binding.hwnd)}};
    }

    void scopedEvent(const Binding& binding,Json event) const {
        event["shared_dock"]=ownerScope(binding);
        event["map_mode"]=true;
        event["map_generation"]=binding.generation;
        std::cout<<event.dump()<<std::endl;
    }

    bool reject(const std::string& type,const char* reason) const {
        if(fixture)std::cout<<Json{{"type","gradient.shared.rejected"},{"for",type},{"reason",reason}}.dump()<<std::endl;
        return true;
    }

    bool matchesScope(const Json& scope,const Binding& binding) const {
        return scope.is_object() && scope.size()==5 && scope.contains("session") && scope["session"]==session &&
            number(scope,"epoch",binding.epoch) && number(scope,"owner_pid",binding.ownerPid) &&
            number(scope,"owner",reinterpret_cast<std::uintptr_t>(binding.owner)) &&
            number(scope,"hwnd",reinterpret_cast<std::uintptr_t>(binding.hwnd));
    }

    static bool ownerForeground(const Binding& binding,HWND front) {
        DWORD pid=0;
        const HWND root=GetAncestor(front,GA_ROOT);
        GetWindowThreadProcessId(root,&pid);
        return pid==binding.ownerPid && (root==binding.owner ||
            (GetAncestor(root,GA_ROOTOWNER)==binding.owner &&
             (GradientNavigation::windowClass(root,L"OWL.DocumentWindow") ||
              GradientNavigation::windowClass(root,L"OWL.Dock"))));
    }

    bool openingIsCurrent(const Binding& binding) const {
        return IsWindowVisible(host) && menuEpoch==binding.epoch && GetWindow(host,GW_OWNER)==binding.owner &&
            GradientNavigation::windowClass(binding.owner,L"Photoshop") && IsWindowVisible(binding.owner) &&
            IsWindowEnabled(binding.owner) && !IsIconic(binding.owner) && gradientMapMenuTarget() &&
            ownerForeground(binding,GetForegroundWindow());
    }

    static bool dockFrame(HWND owner,RECT& result) {
        RECT bounds{};
        if(!GetWindowRect(owner,&bounds))return false;
        const auto work=gradientWorkArea(bounds);
        const auto dpi=UINT(std::lround(96*ImGui_ImplWin32_GetDpiScaleForHwnd(owner)));
        result=GradientPanel::dockBounds(bounds,dpi,work);
        return dpi && result.left>=work.left && result.top>=work.top &&
            result.right<=work.right && result.bottom<=work.bottom;
    }

    bool timer(UINT interval) {
        if(interval!=timerInterval && !SetTimer(host,ownerTimer,interval,nullptr))return false;
        timerInterval=interval;
        return true;
    }

    void closeDock() {
        if(timerInterval)KillTimer(host,ownerTimer);
        dock.close();
        armed=false;
        armDeadline=0;
        timerInterval=0;
    }

    void retire(Binding binding) {
        const bool unarmed=!armed;
        closeDock();
        if(unarmed)binding.hwnd=nullptr;
        scopedEvent(binding,{{"type",unarmed?"gradient.shared.refused":"gradient.shared.lost"}});
    }

    bool open(const Json& event,const Json& scope,std::uint64_t generation) {
        Binding binding{nullptr,fixture?host:GetWindow(host,GW_OWNER),0,fixture?fixtureEpoch:menuEpoch,generation,session};
        GetWindowThreadProcessId(binding.owner,&binding.ownerPid);
        if(!generation || !matchesScope(scope,binding) || !binding.ownerPid){
            // A stale opening cannot be routed to another owner. For a
            // valid packet on this pipe, confirm that its claimed open did
            // not reach any renderer so a future deliberate open can proceed.
            if(!fixture && generation && scope.size()==5 && scope.contains("session") && scope["session"]==session &&
               number(scope,"hwnd",0) && scope.contains("owner") && scope["owner"].is_number_unsigned() &&
               scope.contains("owner_pid") && scope["owner_pid"].is_number_unsigned() &&
               scope.contains("epoch") && scope["epoch"].is_number_unsigned()){
                const auto owner=scope["owner"].get<std::uintptr_t>();
                const auto pid=scope["owner_pid"].get<std::uint64_t>();
                const auto epoch=scope["epoch"].get<std::uint64_t>();
                if(owner && pid>0 && pid<=UINT_MAX && epoch>0 && epoch<(1ULL<<53))
                    scopedEvent({nullptr,reinterpret_cast<HWND>(owner),DWORD(pid),LPARAM(epoch),generation,session},
                        {{"type","gradient.shared.refused"}});
            }
            return reject("gradient.open","session or owner");
        }
        if(dockOpen() || generation<=lastGeneration)
            return reject("gradient.open","peer already open or generation consumed");
        lastGeneration=generation;
        const auto refused=[&]{
            closeDock();
            if(!fixture)scopedEvent(binding,{{"type","gradient.shared.refused"}});
            return reject("gradient.open","peer could not open");
        };
        if(fixture)frame=SharedGradientMapDockTrial::bounds(host);
        else if(!openingIsCurrent(binding) || !dockFrame(binding.owner,frame))return refused();
        if(!dock.open(binding.owner,binding.epoch,session,event,frame,hostSurface,context,
            [this](const Binding& source,const Json& action){if(armed)scopedEvent(source,action);}))
            return refused();
        const auto ready=dock.identity();
        const auto first=dock.paint(true);
        if(FAILED(first.presented) || !first.vertices || !dock.matches(ready))return refused();
        if(!fixture && (!timer(16) || !openingIsCurrent(binding) || !dock.show()))
            return refused();
        if(!fixture)armDeadline=GetTickCount64()+15000;
        scopedEvent(ready,{{"type","gradient.shared.ready"},{"vertices",first.vertices}});
        return true;
    }

public:
    SharedMapPipe(HWND host,const std::string& token,bool fixture):host(host),session(token),fixture(fixture){}

    void ready() const {
        const Binding binding{nullptr,host,GetCurrentProcessId(),fixtureEpoch,0,session};
        std::cout<<Json{{"type","gradient.shared.pipe.ready"},{"shared_dock",ownerScope(binding)}}.dump()<<std::endl;
    }

    bool dockOpen() const {return dock.identity().hwnd!=nullptr;}

    void stop() {
        if(dockOpen())retire(dock.identity());
    }

    void poll() {
        if(!dockOpen() || fixture)return;
        const auto binding=dock.identity();
        if(!dock.matches(binding) || (!armed && (!openingIsCurrent(binding) || GetTickCount64()>=armDeadline))){
            stop();return;
        }
        const HWND front=GetForegroundWindow();
        const bool visible=IsWindowVisible(binding.owner) && IsWindowEnabled(binding.owner) &&
            !IsIconic(binding.owner) && (front==binding.hwnd || ownerForeground(binding,front));
        if(!timer(visible && front==binding.hwnd?16:80)){
            stop();return;
        }
        if(!visible){
            // Photoshop may temporarily disable or minimize its workspace
            // while the existing backend transaction still owns an Apply.
            dock.hide();
            return;
        }
        RECT wanted{};
        if(!dockFrame(binding.owner,wanted) || !EqualRect(&frame,&wanted) ||
           (!IsWindowVisible(binding.hwnd) && !dock.show())){
            stop();return;
        }
        const auto result=dock.paint(!armed);
        if(FAILED(result.presented) || !dock.matches(binding))retire(binding);
    }

    bool accept(const Json& event,const std::string& type) {
        const auto scope=event.find("shared_dock");
        if(fixture && type=="document")return false;
        if(!fixture && scope==event.end())return false;
        if(scope==event.end() || !scope->is_object())return reject(type,"session or owner");
        if(fixture && type=="gradient.shared.pipe.probe"){
            const Binding binding{nullptr,host,GetCurrentProcessId(),fixtureEpoch,0,session};
            if(!matchesScope(*scope,binding))return reject(type,"probe must address the host");
            std::cout<<Json{{"type","gradient.shared.pipe.status"},{"shared_dock",ownerScope(binding)},
                {"document",document},{"active_generation",dock.identity().generation},
                {"active_hwnd",reinterpret_cast<std::uintptr_t>(dock.identity().hwnd)}}.dump()<<std::endl;
            return true;
        }
        const auto generation=GradientMapDraft::generation(event);
        if(type=="gradient.open")return open(event,*scope,generation);

        const auto binding=dock.identity();
        if(!generation || generation!=binding.generation || !dock.matches(binding) || !matchesScope(*scope,binding))
            return reject(type,"stale peer");
        if(type=="gradient.arm"){
            if(armed)return reject(type,"arming refused");
            if(!fixture && !openingIsCurrent(binding)){
                stop();return true;
            }
            scopedEvent(binding,{{"type","gradient.shared.armed"}});
            armed=true;
            dock.arm();
            return true;
        }
        if(type=="gradient.close"){
            if(!armed || !dock.requestClose(binding))return reject(type,"peer already closing or awaiting terminal state");
            if(fixture)dock.paint(true);
            return true;
        }
        if(type=="gradient.state"){
            if(!dock.receive(binding,event))return reject(type,"state refused");
            if(!dockOpen()){
                closeDock();
                scopedEvent(binding,{{"type","gradient.shared.closed"},{"phase",event["phase"]}});
            }else scopedEvent(binding,{{"type","gradient.shared.state"},{"phase",event["phase"]}});
            return true;
        }
        if(fixture && type=="gradient.shared.pipe.apply"){
            if(!armed || !SharedGradientMapDockTrial::apply(dock,binding))return reject(type,"peer cannot apply");
            return true;
        }
        return reject(type,"not a shared dock command");
    }
};

static SharedMapPipe* sharedMapPipeFixture=nullptr;
static std::optional<SharedMapPipe> sharedMapPipe;

static bool routeSharedMapPipe(const Json& event,const std::string& type) {
    if(sharedMapPipeFixture)return sharedMapPipeFixture->accept(event,type);
    if(event.contains("shared_dock") && (type=="gradient.open" || type=="gradient.arm" ||
        type=="gradient.state" || type=="gradient.close"))return !sharedMapPipe || sharedMapPipe->accept(event,type);
    return false;
}

static std::string sharedMapPipeSessionId() {
    wchar_t permission[2]{};
    if(GetEnvironmentVariableW(L"PX_MENU_GRADIENT_MAP_TRIAL",permission,2)!=1 || permission[0]!=L'1' ||
       GetEnvironmentVariableW(L"PX_MENU_SHARED_GRADIENT_MAP_TRIAL",permission,2)!=1 || permission[0]!=L'1')
        return {};
    GUID id{};
    wchar_t guid[40]{};
    if(FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,guid,40))return {};
    std::string session;
    for(auto c:guid){
        if(c>=L'A' && c<=L'F')c+=L'a'-L'A';
        if((c>=L'a' && c<=L'f') || (c>=L'0' && c<=L'9'))session.push_back(static_cast<char>(c));
    }
    return SharedGradientMapDock::validSession(session)?session:std::string{};
}

static void pollSharedMapPipe() {if(sharedMapPipe)sharedMapPipe->poll();}
static void stopSharedMapPipe() {if(sharedMapPipe)sharedMapPipe->stop();}

static bool runSharedMapPipeTrial(const std::string& session) {
    const auto root=drawSharedSurfaceFrame(hostSurface,"Shared Map pipe fixture");
    if(FAILED(root.presented) || root.vertices<=0)return false;
    SharedMapPipe fixture(window,session,true);
    sharedMapPipeFixture=&fixture;
    fixture.ready();
    std::thread(readEvents,GetCurrentThreadId()).detach();
    const auto deadline=GetTickCount64()+15000;
    while(GetTickCount64()<deadline && pumpMessages()){
        const DWORD wake=MsgWaitForMultipleObjectsEx(0,nullptr,250,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(wake==WAIT_FAILED)break;
    }
    sharedMapPipeFixture=nullptr;
    // A peer close only retires its own HWND. EOF on the main pipe is the
    // normal way for this runner's real window/message loop to exit.
    return !IsWindow(window) && !fixture.dockOpen();
}
