#pragma once
// Called on the action writer, never from either low-level hook.
#include <oleauto.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <sstream>
#include <string_view>

namespace DirectStyle {
using Json=nlohmann::json;
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h):value(h){}
    Handle(const Handle&)=delete;
    ~Handle(){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    operator HANDLE() const {return value;}
};
struct Apartment {
    HRESULT status=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment(){if(SUCCEEDED(status))CoUninitialize();}
};
struct Com {
    IUnknown* object=nullptr;
    IDispatch* ps=nullptr;
    ~Com(){if(ps)ps->Release();if(object)object->Release();}
    bool connect(){
        CLSID cls{};
        return SUCCEEDED(CLSIDFromProgID(L"Photoshop.Application",&cls)) &&
            SUCCEEDED(GetActiveObject(cls,nullptr,&object)) && object &&
            SUCCEEDED(object->QueryInterface(IID_IDispatch,reinterpret_cast<void**>(&ps))) && ps;
    }
    DISPID method(const wchar_t* name){
        LPOLESTR names[]={const_cast<LPOLESTR>(name)};
        DISPID id=DISPID_UNKNOWN;
        return SUCCEEDED(ps->GetIDsOfNames(IID_NULL,names,1,LOCALE_USER_DEFAULT,&id))?id:DISPID_UNKNOWN;
    }
    std::wstring invoke(DISPID id,const wchar_t* script=nullptr){
        if(id==DISPID_UNKNOWN)return {};
        DISPPARAMS args{};
        VARIANT input{}, result{};
        if(script){
            input.vt=VT_BSTR; input.bstrVal=SysAllocString(script);
            if(!input.bstrVal)return {};
            args.rgvarg=&input;args.cArgs=1;
        }
        EXCEPINFO error{};
        auto hr=ps->Invoke(id,IID_NULL,LOCALE_USER_DEFAULT,script?DISPATCH_METHOD:DISPATCH_PROPERTYGET,
                           &args,&result,&error,nullptr);
        std::wstring out;
        if(SUCCEEDED(hr) && result.vt==VT_BSTR && result.bstrVal)
            out.assign(result.bstrVal,SysStringLen(result.bstrVal));
        VariantClear(&input);VariantClear(&result);
        SysFreeString(error.bstrSource);SysFreeString(error.bstrDescription);SysFreeString(error.bstrHelpFile);
        return out;
    }
};
inline bool sameHost(DWORD pid,std::wstring dir){
    if(dir.empty() || dir.size()>32760)return false;
    Handle list(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W item{};item.dwSize=sizeof(item);
    if(!Process32FirstW(list,&item))return false;
    bool found=false;
    do{
        if(_wcsicmp(item.szExeFile,L"Photoshop.exe"))continue;
        if(item.th32ProcessID!=pid)return false;
        found=true;
    }while(Process32NextW(list,&item));
    if(!found || GetLastError()!=ERROR_NO_MORE_FILES)return false;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    std::wstring path(32768,0);DWORD len=DWORD(path.size());
    if(!process || !QueryFullProcessImageNameW(process,0,path.data(),&len))return false;
    if(dir.back()!=L'\\')dir+=L'\\';
    dir+=L"Photoshop.exe";
    auto open=[](const wchar_t* file){return CreateFileW(file,FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);};
    Handle active(open(path.c_str())),registered(open(dir.c_str()));
    BY_HANDLE_FILE_INFORMATION a{},b{};
    return GetFileInformationByHandle(active,&a) && GetFileInformationByHandle(registered,&b) &&
        a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexHigh==b.nFileIndexHigh && a.nFileIndexLow==b.nFileIndexLow;
}
inline std::wstring wide(const std::string& s){
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,nullptr,0);
    if(n<=1)throw std::runtime_error("Invalid path");
    std::wstring result(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,result.data(),n);
    result.resize(n-1);return result;
}
struct Lease {
    std::string tag,grant,session;
    std::wstring journal;
    DWORD pid=0;
    HWND owner=nullptr;
    ULONGLONG until=0;
    bool selection=false;
    bool current(HWND window,ULONGLONG tick)const{
        auto now=GetTickCount64();
        return window && owner==window && pid && now<=until && now-tick<=450;
    }
};
static std::shared_ptr<const Lease> permission, selectionPermission;
inline std::shared_ptr<const Lease> readLease(const Json& data,bool selection){
    auto key=selection?"native_selection":"native_style";
    std::shared_ptr<const Lease> next;
    if(data.contains(key) && data[key].is_object()){
        const auto& j=data[key];
        Lease lease{j.at("tag"),j.at("grant"),j.at("session"),
            wide(j.at("runtime").get<std::string>())+L"\\native-style-pending.json",j.at("pid"),
            reinterpret_cast<HWND>(j.at("owner").get<uintptr_t>()),j.at("until"),selection};
        next=std::make_shared<const Lease>(std::move(lease));
    }
    return next;
}
inline void configure(const Json& data){
    std::atomic_store(&permission,readLease(data,false));
    std::atomic_store(&selectionPermission,readLease(data,true));
}
inline bool focused(const Lease& lease,ULONGLONG tick,HANDLE grant){
    DWORD actual=0;
    auto current=std::atomic_load(lease.selection?&selectionPermission:&permission);
    return current && current->grant==lease.grant && current->current(lease.owner,tick) &&
        WaitForSingleObject(grant,0)==WAIT_OBJECT_0 && GetForegroundWindow()==lease.owner &&
        GetWindowThreadProcessId(lease.owner,&actual) && actual==lease.pid &&
        IsWindowEnabled(lease.owner) && thumbnailFocusReady(lease.owner,nullptr,false);
}
// Crash evidence only. No Photoshop request, script or reply is transported on disk.
inline bool reserve(const Lease& lease,const Json& request){
    auto bytes=request.dump();
    Handle log(CreateFileW(lease.journal.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    DWORD n=0;
    return log!=INVALID_HANDLE_VALUE && WriteFile(log,bytes.data(),DWORD(bytes.size()),&n,nullptr)
        && n==bytes.size() && FlushFileBuffers(log);
}
inline bool receipt(Json& result,const std::wstring& output){
    if(output==L"expired" || output==L"invalid" || output==L"changed"){
        result["outcome"]=std::string(output.begin(),output.end());return true;
    }
    std::istringstream in(std::string(output.begin(),output.end()));
    std::string code,ids;int doc,active,ms,entered,pre,post;char a,b,c,d,e;
    if(!std::getline(in,code,'|') || (code!="verified" && code!="restored" && code!="locked" && code!="legacy") ||
       !(in>>doc>>a>>active>>b) || doc<=0 || active<=0 || a!='|' || b!='|' ||
       !std::getline(in,ids,'|') || !(in>>ms>>c>>entered>>d>>pre>>e>>post) ||
       ms<0 || c!='|' || d!='|' || e!='|' || !in.eof())return false;
    std::istringstream list(ids);
    std::vector<int> layers;
    int id;bool selected=false;
    while(list>>id){
        if(id<=0 || (!layers.empty() && id<=layers.back()))return false;
        layers.push_back(id);selected|=id==active;
        if(list.eof())break;
        if(list.get()!=',')return false;
    }
    if(!selected || list.fail() || !list.eof())return false;
    result["document_id"]=doc;result["active_layer_id"]=active;
    result["start_ms"]=entered;result["pre_ms"]=pre;result["post_ms"]=post;
    result["layer_ids"]=layers;result[result.value("type","")=="layer.direct"?"select_ms":"paste_ms"]=ms;result["outcome"]=code;
    return true;
}
// Keep COM initialization and teardown out of the per-press path. A proxy
// belongs to exactly one live Photoshop session and is released on idle.
struct Connection {
    Apartment apartment;
    std::unique_ptr<Com> ps;
    DISPID run=DISPID_UNKNOWN;
    std::string session;
    std::wstring path;
    std::unique_ptr<Handle> process;
    DWORD pid=0;
    bool bind(const Lease& lease){
        if(FAILED(apartment.status))return false;
        // The COM proxy is pinned to the process checked at bind time.
        // Never reuse it across a process exit, PID or UXP session change.
        if(ps && session==lease.session && pid==lease.pid && process &&
           WaitForSingleObject(*process,0)==WAIT_TIMEOUT)return true;
        {
            process.reset();
            ps.reset();
            auto candidate=std::make_unique<Com>();
            if(!candidate->connect())return false;
            path=candidate->invoke(candidate->method(L"Path"));
            run=candidate->method(L"DoJavaScript");
            if(run==DISPID_UNKNOWN || path.empty())return false;
            auto live=std::make_unique<Handle>(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,lease.pid));
            if(!live->value || !sameHost(lease.pid,path) || WaitForSingleObject(*live,0)!=WAIT_TIMEOUT)return false;
            process=std::move(live);pid=lease.pid;
            session=lease.session;
            ps=std::move(candidate);
        }
        return true;
    }
};
inline std::wstring actionScript(const std::string& command){
    if(command=="pasteStyle")return wide(
#include "PasteStyle.jsx.inc"
    );
    bool up=command=="selectAbove" || command=="extendAbove";
    if(!up && command!="selectBelow" && command!="extendBelow")throw std::invalid_argument("Unknown selection");
    auto script=wide(
#include "SelectAdjacent.jsx.inc"
    );
    script.replace(script.find(L"__UP__"),6,up?L"true":L"false");
    script.replace(script.find(L"__EXTEND__"),10,command[0]=='e'?L"true":L"false");
    return script;
}
inline void apply(Connection& connection,const Lease& lease,ULONGLONG tick,HANDLE grant,Json& result){
    result["outcome"]="unavailable";
    if(!connection.bind(lease))return;
    result["outcome"]="expired";
    if(!focused(lease,tick,grant))return;
    auto script=actionScript(result.at("command").get<std::string>());
    auto now=std::chrono::system_clock::now().time_since_epoch();
    auto deadline=std::chrono::duration_cast<std::chrono::milliseconds>(now).count()+500-(GetTickCount64()-tick);
    script.replace(script.find(L"__DEADLINE__"),12,std::to_wstring(deadline));
    result["outcome"]="unknown";
    if(!reserve(lease,result))return;
    if(!focused(lease,tick,grant))result["outcome"]="expired";
    else{
        result["dispatch_ms"]=GetTickCount64()-tick;
        auto output=connection.ps->invoke(connection.run,script.c_str());
        result["reply_ms"]=GetTickCount64()-tick;
        if(!receipt(result,output))return;
    }
    if(!DeleteFileW(lease.journal.c_str()))result["outcome"]="unknown";
}
class Worker {
    std::mutex mutex;
    std::condition_variable changed;
    bool stopping=false;
    std::shared_ptr<const Lease> pending,warm;
    const char* operation=nullptr;
    ULONGLONG warmTick=0;
    ULONGLONG pressed=0;
    HANDLE pipe=nullptr;
    std::thread thread;
    std::string superseded;
    static void report(HANDLE output,Json result,ULONGLONG tick){
        result["elapsed_ms"]=GetTickCount64()-tick;
        auto line=result.dump()+"\n";DWORD n=0;
        // Like the action writer, emit one complete record on the synchronous pipe.
        WriteFile(output,line.data(),DWORD(line.size()),&n,nullptr);
    }
    static void execute(Connection& connection,const Lease& lease,ULONGLONG tick,HANDLE output,const char* command){
        Json result={{"type",lease.selection?"layer.direct":"style.direct"},{"command",command},{"session",lease.session},{"owner",reinterpret_cast<uintptr_t>(lease.owner)},
            {"pid",lease.pid},{"tick",tick},{"request",std::to_string(GetCurrentProcessId())+"-"+std::to_string(tick)},
            {"outcome","busy"}};
        Handle gate(OpenSemaphoreA(SYNCHRONIZE|SEMAPHORE_MODIFY_STATE,FALSE,lease.tag.c_str()));
        Handle active(OpenEventA(EVENT_MODIFY_STATE,FALSE,(lease.tag+"-active").c_str()));
        Handle grant(OpenEventA(SYNCHRONIZE,FALSE,lease.grant.c_str()));
        if(gate && active && grant && WaitForSingleObject(gate,0)==WAIT_OBJECT_0){
            result["outcome"]="expired";
            try{
                if(SetEvent(active) && focused(lease,tick,grant))apply(connection,lease,tick,grant,result);
            }catch(...){result["outcome"]="unknown";}
            // A missing reply can mean the write committed. Never retry, and
            // keep the service interlocked even if this worker goes away.
            if(result["outcome"]!="unknown"){
                ResetEvent(active);ReleaseSemaphore(gate,1,nullptr);
            }
        }
        if(result["outcome"]=="legacy" || result["outcome"]=="unavailable")result["grant"]=lease.grant;
        report(output,std::move(result),tick);
    }
public:
    ~Worker(){
        if(thread.joinable()){
            {std::lock_guard<std::mutex> lock(mutex);stopping=true;}
            changed.notify_one();
            thread.join();
        }
    }
    void copying(){
        auto lease=std::atomic_load(&permission);
        if(lease)superseded=lease->grant;
    }
    // Prefix presses can prepare the COM connection, but never execute a command.
    void prepare(HWND owner,ULONGLONG tick){
        auto lease=std::atomic_load(&selectionPermission);
        if(!lease || !lease->current(owner,tick))return;
        std::lock_guard<std::mutex> lock(mutex);
        if(pending || warm)return;
        if(!thread.joinable()){
            try{thread=std::thread([this]{run();});}catch(...){return;}
        }
        warm=lease;warmTick=tick;changed.notify_one();
    }
    bool submit(HWND owner,ULONGLONG tick,HANDLE output,const char* command){
        bool selecting=std::string_view(command)!="pasteStyle";
        auto lease=std::atomic_load(selecting?&selectionPermission:&permission);
        if(!lease || (!selecting && lease->grant==superseded) || !lease->current(owner,tick))return false;
        std::unique_lock<std::mutex> lock(mutex);
        if(pending){
            lock.unlock();
            report(output,{{"type",selecting?"layer.direct":"style.direct"},{"command",command},{"owner",reinterpret_cast<uintptr_t>(owner)},{"outcome","busy"}},tick);
            return true;
        }
        if(!thread.joinable()){
            try{thread=std::thread([this]{run();});}catch(...){return false;}
        }
        warm.reset();pending=lease;pressed=tick;pipe=output;operation=command;
        changed.notify_one();
        return true;
    }
private:
    void run(){
        Connection connection;
        std::unique_lock<std::mutex> lock(mutex);
        for(;;){
            if(!changed.wait_for(lock,std::chrono::seconds(12),[this]{return stopping || pending || warm;})){
                lock.unlock();connection.ps.reset();connection.process.reset();lock.lock();continue;
            }
            if(stopping)return;
            if(!pending){
                auto lease=std::move(warm);auto tick=warmTick;
                lock.unlock();
                try{
                    Handle grant(OpenEventA(SYNCHRONIZE,FALSE,lease->grant.c_str()));
                    if(grant && focused(*lease,tick,grant))connection.bind(*lease);
                }catch(...){connection.ps.reset();}
                lock.lock();continue;
            }
            auto lease=pending;auto tick=pressed;auto output=pipe;auto command=operation;
            lock.unlock();
            try{execute(connection,*lease,tick,output,command);}catch(...){connection.ps.reset();}
            lock.lock();
            pending.reset();
        }
    }
};
}
