#pragma once
#include <shobjidl.h>
#include <string_view>
#include "ManagerDiagnosticClock.h"
#include "ShortcutRecorder.h"

static std::string shortcut(const std::string& raw);
static ImU32 healthToneColor(const std::string& tone);
static ImU32 healthToneTextColor(const std::string& tone);

namespace ManagerPanel {
inline constexpr wchar_t title[]=L"151500px-menu — 后台管理";
inline constexpr float minWidth=560, minHeight=320;
inline constexpr char shortcutCheckAction[]="settings.shortcuts.validate";

struct Label {
    const char* chinese;
    const char* english;
    const char* get(bool englishMode)const{return englishMode?english:chinese;}
};
enum class Page { Overview, Shortcuts, Settings, Updates, Logs, Diagnostics, Tasks, Stability };
inline constexpr Label groups[]={{"概览","Overview"},{"快捷键","Shortcuts"},{"设置","Settings"},{"更新","Updates"},{"日志","Logs"}};
inline constexpr Label logTabs[]={{"日志","Logs"},{"体检与诊断","Health & Diagnostics"},{"最近任务","Tasks"},{"稳定性测试","Stability"}};

inline IFileDialog* activeDialog=nullptr;
inline void cancelDialog(){if(activeDialog)activeDialog->Close(HRESULT_FROM_WIN32(ERROR_CANCELLED));}

inline std::string chooseFile(HWND owner,bool save,const wchar_t* extension,const wchar_t* suggested) {
    if(GetForegroundWindow()!=owner)return {};
    IFileDialog* dialog=nullptr;
    const CLSID& cls=save?CLSID_FileSaveDialog:CLSID_FileOpenDialog;
    if(FAILED(CoCreateInstance(cls,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return {};
    auto release=[](auto* object){if(object)object->Release();};
    std::unique_ptr<IFileDialog,decltype(release)> owned(dialog,release);
    const std::wstring pattern=L"*."+std::wstring(extension);
    const COMDLG_FILTERSPEC filter{extension,pattern.c_str()};
    FILEOPENDIALOGOPTIONS options=0;
    if(FAILED(dialog->GetOptions(&options)) || FAILED(dialog->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|
        FOS_NOCHANGEDIR|FOS_STRICTFILETYPES|(save?FOS_OVERWRITEPROMPT:FOS_FILEMUSTEXIST))) ||
        FAILED(dialog->SetFileTypes(1,&filter)) || FAILED(dialog->SetDefaultExtension(extension)))return {};
    if(save && FAILED(dialog->SetFileName(suggested)))return {};
    activeDialog=dialog;
    const HRESULT result=dialog->Show(owner);
    activeDialog=nullptr;
    if(FAILED(result) || !IsWindow(owner))return {};
    IShellItem* item=nullptr;
    if(FAILED(dialog->GetResult(&item)))return {};
    std::unique_ptr<IShellItem,decltype(release)> selection(item,release);
    PWSTR name=nullptr;
    if(FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&name)))return {};
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> filename(name,&CoTaskMemFree);
    return std::filesystem::path(name).u8string();
}

inline const Json& valueAt(const Json& base,std::initializer_list<const char*> keys){
    static const Json missing;
    const Json* cursor=&base;
    for(const char* key:keys){
        if(!cursor->is_object())return missing;
        const auto at=cursor->find(key);
        if(at==cursor->end())return missing;
        cursor=&*at;
    }
    return *cursor;
}
inline std::string text(const Json& value){
    return value.is_string()?value.get<std::string>():value.is_primitive() && !value.is_null()?value.dump():std::string{};
}
inline bool yes(const Json& value){return value.is_boolean() && value.get<bool>();}

inline bool canCancelTask(const Json& row){
    if(yes(valueAt(row,{"restored"})) || text(valueAt(row,{"id"})).empty())return false;
    const auto& phase=valueAt(row,{"state"});
    return phase=="queued" || phase=="capturing" || (phase=="running" && yes(valueAt(row,{"pre_dispatch"})));
}
inline std::string taskReport(const Json& row,bool english){
    const auto field=[](const Json& item,const char* key){return text(valueAt(item,{key}));};
    const auto get=[&](const char* key){return field(row,key);};
    std::string out=get("label")+"   "+get("state_label")+"   "+get("elapsed_ms")+" ms\n";
    if(yes(valueAt(row,{"restored"})))out+=english?"Read-only history. No automatic retry.\n":"上次服务的历史记录，只读，不自动重跑。\n";
    if(get("state")=="queued" && !get("queue_timeout_seconds").empty())
        out+=std::string(english?"Waiting for the previous operation, up to ":"等待前一项操作，最多 ")+get("queue_timeout_seconds")+" s\n";
    if(!get("error").empty())out+=get("error")+"\n";
    if(!get("message").empty() && get("message")!=get("error"))out+=get("message")+"\n";
    if(!get("wait_error").empty() && get("wait_error")!=get("error"))
        out+=(english?"Earlier wait error  ":"曾停止等待  ")+get("wait_error")+"\n";
    const auto& issue=valueAt(row,{"predecessor_issue"});
    if(issue.is_object()){
        out+=(english?"Step that stopped the workflow  ":"中止后续操作的步骤  ")+field(issue,"label")+"   "+field(issue,"state_label")+
             "   "+field(issue,"elapsed_ms")+" ms\n"+field(issue,"reason")+"\n"+get("predecessor_id")+"\n";
    }
    const auto& steps=valueAt(row,{"completed_steps"});
    if(steps.is_array() && !steps.empty()){
        out+=(english?"Completed prior steps  ":"已完成的前置步骤  ")+get("completed_step_count")+"\n";
        if(std::to_string(steps.size())!=get("completed_step_count"))
            out+=english?"Only the most recent steps are listed.\n":"仅列出最近的步骤。\n";
        for(const auto& step:steps)out+=field(step,"label")+"   "+field(step,"elapsed_ms")+" ms   "+field(step,"message")+"\n";
    }
    const auto& phases=valueAt(row,{"timeline"});
    if(phases.is_array() && !phases.empty()){
        out+=english?"\nStage     Start offset     Duration\n":"\n阶段     开始于     耗时\n";
        for(const auto& phase:phases)out+=field(phase,"state_label")+"     +"+field(phase,"start_elapsed_ms")+" ms     "+
            field(phase,"duration_ms")+" ms"+(yes(valueAt(phase,{"active"}))?(english?" · In progress":" · 进行中"):"")+"\n";
    }else out+=english?"Older history has no stage timing.\n":"旧版本记录未采集阶段耗时。\n";
    return out+"\n"+get("id")+"   "+get("channel")+"\n"+get("created_at");
}

class Pipe {
    static constexpr DWORD maxRequest=32768;
    static constexpr size_t maxResponse=8*1024*1024;
    const HANDLE input=GetStdHandle(STD_INPUT_HANDLE),output=GetStdHandle(STD_OUTPUT_HANDLE);
    const DWORD parent;
    unsigned requestId=0;
    std::string buffer;
public:
    bool failed=false;
    explicit Pipe(DWORD parent):parent(parent){failed=GetFileType(input)!=FILE_TYPE_PIPE || GetFileType(output)!=FILE_TYPE_PIPE;}

    bool send(const std::string& action,const Json& args){
        if(failed)return false;
        const std::string request=Json{{"id",requestId+1},{"action",action},{"args",args}}.dump()+'\n';
        if(request.size()>maxRequest)return false;
        ++requestId;
        DWORD wrote=0;
        if(!WriteFile(output,request.data(),DWORD(request.size()),&wrote,nullptr) || wrote!=request.size()){
            failed=true;
            return false;
        }
        return true;
    }

    Json poll(){
        if(failed)return {};
        DWORD available=0;
        if(!PeekNamedPipe(input,nullptr,0,nullptr,&available,nullptr)){failed=true;return {};}
        if(!available)return {};
        std::array<char,16384> incoming{};
        DWORD read=0;
        if(!ReadFile(input,incoming.data(),std::min(available,DWORD(incoming.size())),&read,nullptr)){
            failed=true;return {};
        }
        buffer.append(incoming.data(),read);
        if(buffer.size()>maxResponse){failed=true;return {};}
        const size_t end=buffer.find('\n');
        if(end==std::string::npos)return {};
        Json response=Json::parse(buffer.begin(),buffer.begin()+end,nullptr,false);
        if(end+1!=buffer.size() || !response.is_object() || valueAt(response,{"pid"})!=parent ||
            valueAt(response,{"id"})!=requestId || !valueAt(response,{"ok"}).is_boolean()){
            failed=true;return {};
        }
        buffer.clear();
        return response;
    }
};

class Panel {
    using Rows=std::vector<std::pair<std::string,std::string>>;
    using Clock=std::chrono::steady_clock;
    HWND owner;
    DWORD backendPid;
    Pipe pipe;
    float scale=1.f;
    Json state=Json::object(),draft=Json::object();
    Json requestedShortcuts,checkedShortcuts,shortcutRowIssues;
    int group=0,tab=0,diagnosticScope=0,testProfile=0;
    std::string pending,notice,photoshopPath,logText,packageToken,packageKind,packageDescription,taskId,comId,comDetails,comDefaultName,comDefaultPath;
    std::string releaseNotesVersion,lastUpdatePhase,queuedAction,shortcutFilter,expandedAuditSection;
    Json queuedArgs=Json::object();
    Rows comVersions;
    Clock::time_point refresh{},sent{},shortcutCheckAfter{};
    ManagerDiagnosticClock diagnosticClock;
    int lastDiagnosticSeconds=0;
    bool isEnglish=false,showTaskRaw=false,reportedTransportFailure=false,slow=false;
    bool showDiagnosticDetails=false,showComDetails=false,showUxpDetails=false,showFilterDetails=false,showCanvasDetails=false,showAllAuditChecks=false;
    bool showAdvancedExtensions=false,confirmClosePsForInstall=false;
    bool comCanRestore=false,comLoaded=false,logsLoaded=false,expectingDisconnect=false;

    const char* t(Label label)const{return label.get(isEnglish);}
    auto value(std::initializer_list<const char*> keys)const->const Json&{return valueAt(state,keys);}
    std::string s(std::initializer_list<const char*> keys)const{return text(value(keys));}
    bool flag(std::initializer_list<const char*> keys)const{return yes(value(keys));}
    bool connected()const{return !state.empty() && !pipe.failed;}
    bool canAct()const{return connected() && (pending.empty() || pending=="status" || pending==shortcutCheckAction) && queuedAction.empty();}
    bool idle()const{return !flag({"photoshop","busy"}) && !flag({"photoshop_start","active"});}
    bool canQuit()const{return (!flag({"photoshop","busy"}) || flag({"photoshop","uxp_recovery","active"})) && !flag({"photoshop_start","active"});}
    bool canOpenOrStartPhotoshop()const{
        return !flag({"photoshop","busy"}) && (!flag({"photoshop_start","active"}) ||
            (flag({"photoshop","connected"}) && value({"photoshop_start","phase"})=="unknown"));
    }
    std::string startupMessage()const{
        const auto phase=s({"photoshop_start","phase"});
        if(phase.empty() || phase=="idle" || phase=="ready" || phase=="already-running")return {};
        if(phase=="started" && (!flag({"photoshop","connected"}) || flag({"photoshop","uxp_ready"})))return {};
        return s({"photoshop_start","message"});
    }
    bool uxp()const{return value({"photoshop","execution_backend"})=="uxp-local-files";}
    Page page()const{
        if(group==0)return Page::Overview;
        if(group==1)return Page::Shortcuts;
        if(group==2)return Page::Settings;
        if(group==3)return Page::Updates;
        return static_cast<Page>(int(Page::Logs)+tab);
    }
    bool navigation(Label name,int toGroup,int toTab){
        if(!button(name))return false;
        group=toGroup;tab=toTab;return true;
    }
    template<size_t N> bool tabs(const char* id,const Label (&labels)[N],int& selected,bool inlineGroup=false){
        const char* names[N];
        for(size_t i=0;i<N;++i)names[i]=t(labels[i]);
        for(const char* name:names)requireText(name);
        return MenuControls::segments(id,names,selected,scale,inlineGroup);
    }
    bool button(Label label,bool enabled=true){
        const char* name=t(label);requireText(name);
        ImGui::BeginDisabled(!enabled);
        const bool pressed=MenuControls::button(name,scale);
        ImGui::EndDisabled();
        return pressed && enabled;
    }
    bool primaryButton(Label label,bool enabled=true){
        const char* name=t(label);requireText(name);
        ImGui::BeginDisabled(!enabled);
        ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(MenuControls::primaryFill));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImGui::GetStyleColorVec4(MenuControls::primaryHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImGui::GetStyleColorVec4(MenuControls::primaryActive));
        ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(MenuControls::primaryText));
        const bool pressed=MenuControls::button(name,scale);
        ImGui::PopStyleColor(4);
        ImGui::EndDisabled();
        return pressed && enabled;
    }
    void continueRow(const char* label){
        const auto& style=ImGui::GetStyle();
        const float width=ImGui::CalcTextSize(label).x+2*style.FramePadding.x+style.ItemSpacing.x;
        if(ImGui::GetCurrentWindow()->WorkRect.Max.x-ImGui::GetItemRectMax().x>=width)ImGui::SameLine();
    }

    void line(const std::string& value,MenuTextRole role=MenuTextRole::Body){
        if(value.empty())return;
        requireText(value);
        MenuTextStyle typography(role);
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(value.c_str());
        ImGui::PopTextWrapPos();
    }
    void fieldLine(Label label,const std::string& value,MenuTextRole role=MenuTextRole::Body){
        line(std::string(t(label))+"  "+(value.empty()?"—":value),role);
    }
    void action(Label label,const char* command,bool enabled=true,const Json& args=Json::object()){
        if(button(label,enabled && canAct()))submit(command,args);
    }
    void primaryAction(Label label,const char* command,bool enabled=true,const Json& args=Json::object()){
        if(primaryButton(label,enabled && canAct()))submit(command,args);
    }
    template<class Body>
    void extensionCard(const char* id,Label title,const std::string& statusText,bool warnStatus,Label description,Body&& body){
        ImGui::PushID(id);
        if(ImGui::BeginChild(id,{0,0},ImGuiChildFlags_Borders|ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding)){
            const char* titleText=t(title);
            requireText(titleText);
            requireText(statusText);
            {
                MenuTextStyle typography(MenuTextRole::Body);
                ImGui::TextUnformatted(titleText);
            }
            if(!statusText.empty()){
                MenuTextStyle typography(MenuTextRole::Control);
                const float badgeWidth=ImGui::CalcTextSize(statusText.c_str()).x;
                const float avail=ImGui::GetContentRegionAvail().x;
                if(avail>badgeWidth+ImGui::GetStyle().ItemSpacing.x)
                    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-badgeWidth);
                if(warnStatus)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(MenuControls::warningText));
                ImGui::TextUnformatted(statusText.c_str());
                if(warnStatus)ImGui::PopStyleColor();
            }
            line(t(description),MenuTextRole::Secondary);
            ImGui::Spacing();
            body();
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Spacing();
    }
    void submit(const char* action,const Json& args=Json::object()){
        if((std::string_view(action)=="service.restart" || std::string_view(action)=="service.restart.desktop")
            && !draft.empty()){
            notice=t({"请先保存或取消设置改动。","Save or cancel your settings first."});
            return;
        }
        if(!pending.empty()){
            const std::string_view req(action);
            if((pending=="status" || pending==shortcutCheckAction) &&
               req!="status" && req!=shortcutCheckAction && queuedAction.empty()){
                queuedAction=action;
                queuedArgs=args;
            }
            return;
        }
        if((std::string_view(action)=="photoshop.start" || std::string_view(action)=="extensions.install_all") && backendPid && GetForegroundWindow()==owner)
            AllowSetForegroundWindow(backendPid);
        if(!pipe.send(action,args)){
            if(!pipe.failed && std::string_view(action)!=shortcutCheckAction)
                notice=t({"管理请求超出长度限制","Management request is too large"});
            return;
        }
        pending=action;
        sent=Clock::now();
        if(pending!="status" && pending!=shortcutCheckAction)notice=t({"正在处理…","Working…"});
    }
    void rememberPackage(const Json& data){
        packageToken=text(valueAt(data,{"token"}));
        packageDescription=packageToken.empty()?t({"未取得包预览","Package preview unavailable"}):
            std::string(t({"待安装","Ready to install"}))+"  "+text(valueAt(data,{"manifest","id"}))+"  "+
            text(valueAt(data,{"manifest","version"}));
        notice=packageDescription;
    }
    void handle(const Json& response){
        std::string action=std::move(pending);
        pending.clear();
        if(action==shortcutCheckAction){
            if(requestedShortcuts.is_null() || requestedShortcuts!=shortcutDraft()){
                requestedShortcuts=Json{};
                return;
            }
            const auto& issues=valueAt(response,{"data","issues"});
            if(yes(valueAt(response,{"ok"})) && issues.is_object()){
                checkedShortcuts=requestedShortcuts;
                shortcutRowIssues=issues;
            }
            return;
        }
        const auto now=Clock::now();
        refresh=now+std::chrono::milliseconds(action=="status"?2500:0);
        if(!yes(valueAt(response,{"ok"}))){notice=text(valueAt(response,{"error"}));return;}
        const auto& data=valueAt(response,{"data"});
        if(action=="status"){
            if(!data.is_object())return;
            state=data;
            const auto updatePhase=s({"application_update","phase"});
            if((lastUpdatePhase=="checking" || lastUpdatePhase=="downloading") &&
                updatePhase!="checking" && updatePhase!="downloading")
                notice.clear();
            lastUpdatePhase=updatePhase;
            updateDiagnosticClock(now);
            if(page()==Page::Diagnostics && value({"diagnostics","phase"})=="collecting")
                refresh=now+std::chrono::milliseconds(500);
            else if(updatePhase=="checking" || updatePhase=="downloading" || flag({"extension_install","active"}))
                refresh=now+std::chrono::milliseconds(400);
            if(draft.empty())isEnglish=value({"language"})=="en";
            return;
        }
        if(action=="diagnostics.start" && data.is_object()){
            state["diagnostics"]=data;
            updateDiagnosticClock(now);
            notice.clear();
            return;
        }
        if(action=="health.audit" && data.is_object()){
            state["health_audit"]=data;
        }
        notice=text(valueAt(data,{"message"}));
        if(isEnglish && !text(valueAt(data,{"message_en"})).empty())notice=text(valueAt(data,{"message_en"}));
        if(action=="photoshop.start"){
            const auto& startup=valueAt(data,{"photoshop_start"});
            if(startup.is_object())state["photoshop_start"]=startup;
            if(startup.is_object() && !notice.empty() && notice==s({"photoshop_start","message"})){
                notice.clear();
                return;
            }
        }
        if(notice.empty())notice=t({"操作完成","Done"});
        if(action=="settings.patch" || action=="settings.shortcuts.import"){
            draft.clear();
            checkedShortcuts=requestedShortcuts=Json{};
        }
        if(action=="package.preview" || action=="plugin.download")rememberPackage(data);
        if(action=="logs.read")logText=text(valueAt(data,{"text"}));
        if(action=="service.quit" || action=="service.restart" || action=="service.restart.desktop" ||
           action=="service.restart.clean" || action=="application.update.install" ||
           (action=="recovery.force" && yes(valueAt(data,{"restarting"}))))
            expectingDisconnect=true;
        if(action=="photoshop.com.status"){
            comVersions.clear();
            const auto& versions=valueAt(data,{"versions"});
            if(versions.is_array())for(const auto& item:versions){
                const auto id=text(valueAt(item,{"id"}));
                if(!id.empty())comVersions.emplace_back(text(valueAt(item,{"name"}))+"  "+text(valueAt(item,{"version"})),id);
            }
            const auto defName=text(valueAt(data,{"default","name"}));
            const auto defVer=text(valueAt(data,{"default","version"}));
            comDefaultName=defName.empty()?std::string{}:(defVer.empty()?defName:defName+"  "+defVer);
            comDefaultPath=text(valueAt(data,{"default","path"}));
            comCanRestore=yes(valueAt(data,{"can_restore"}));
            const auto defId=text(valueAt(data,{"default","id"}));
            if(!defId.empty() && comId.empty())comId=defId;
            if(!comVersions.empty() && std::none_of(comVersions.begin(),comVersions.end(),[&](const auto& item){return item.second==comId;}))
                comId=comVersions.front().second;
            comDetails=data.dump(2);
        }
    }
    void report(const char* id,const std::string& content){
        if(content.empty())return;
        requireText(content);
        if(button({"复制内容","Copy contents"}))ImGui::SetClipboardText(content.c_str());
        MenuControls::textPreview(id,content.c_str(),std::max(ImGui::GetFrameHeight(),ImGui::GetContentRegionAvail().y));
    }
    std::string details(std::initializer_list<const char*> keys)const{
        Json data=Json::object();
        for(const char* key:keys)if(!value({key}).is_null())data[key]=value({key});
        return data.empty()?std::string{}:data.dump(2);
    }
    void exportReport(Label label,const char* reportName,bool enabled=true){
        if(!button(label,enabled && canAct()))return;
        const std::string suggestion=std::string(reportName)+".json";
        const auto path=chooseFile(owner,true,L"json",std::wstring(suggestion.begin(),suggestion.end()).c_str());
        if(!path.empty())submit("report.export",{{"report",reportName},{"path",path}});
    }
    void choose(const char* id,const Rows& rows,std::string& selected){
        const auto current=std::find_if(rows.begin(),rows.end(),[&](const auto& item){return item.second==selected;});
        const char* label=current==rows.end()?t({"未选择","Select an item"}):current->first.c_str();
        requireText(label);
        const int result=MenuControls::listChoice(id,label,rows,nullptr,nullptr,nullptr,{},scale,t({"无可用项目","No items available"}),
            t({"筛选","Filter"}),selected.c_str());
        if(result>=0)selected=rows[size_t(result)].second;
    }
    const Json& field(const char* key,const char* binding=nullptr)const{
        const auto found=draft.find(key);
        if(found!=draft.end())return *found;
        return binding?value({"settings","shortcuts",binding}):value({"settings",key});
    }
    void editField(const char* id,Label label,std::string& value){
        line(t(label),MenuTextRole::Control);
        std::array<char,8193> buffer{};
        value.copy(buffer.data(),buffer.size()-1);
        MenuControls::input(id,"",buffer.data(),buffer.size());
        if(ImGui::IsItemEdited())value=buffer.data();
    }
    void editInline(const char* key,const char* binding=nullptr){
        ImGui::PushID(key);
        const auto current=text(field(key,binding));
        auto edited=current;
        std::array<char,256> buffer{};
        edited.copy(buffer.data(),buffer.size()-1);
        MenuControls::input("##setting","",buffer.data(),buffer.size());
        if(ImGui::IsItemEdited()){
            edited=buffer.data();
            if(current!=edited){
                draft[key]=std::move(edited);
                if(binding)shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(180);
            }
        }
        ImGui::PopID();
    }
    static bool isSupportedSingleKey(const std::string& key){
        if(key=="xbutton1" || key=="xbutton2" || key=="tab" || key=="`" || key=="capslock" || key=="esc" || key=="space")return true;
        if(key.size()>=2 && key[0]=='f'){
            try{
                size_t used=0;
                const int n=std::stoi(key.substr(1),&used);
                return used==key.size()-1 && n>=1 && n<=24;
            }catch(...){return false;}
        }
        return false;
    }
    static bool isSupportedComboKey(const std::string& key){
        if(key.size()==1 && ((key[0]>='a' && key[0]<='z') || (key[0]>='0' && key[0]<='9')))return true;
        if(key=="`" || key=="tab" || key=="space" || key=="esc")return true;
        return key!="capslock" && isSupportedSingleKey(key);
    }
    static std::string keyDisplayLabel(const std::string& key){
        if(key=="xbutton1")return "XButton1";
        if(key=="xbutton2")return "XButton2";
        if(key=="tab")return "Tab";
        if(key=="`")return "`";
        if(key=="capslock")return "CapsLock";
        if(key=="esc")return "Esc";
        if(key=="space")return "Space";
        std::string out=key;
        for(char& ch:out)if(ch>='a' && ch<='z')ch=char(ch-'a'+'A');
        return out;
    }
    void applyRolePrefix(const std::string& next){
        const auto old=text(field("shortcut_prefix"));
        if(old.empty() || next==old)return;
        draft["shortcut_prefix"]=next;
        for(const auto& item:value({"settings","shortcuts"}).items()){
            const auto key="shortcuts."+item.key();
            auto v=text(field(key.c_str(),item.key().c_str()));
            const auto pos=("+"+v).find("+"+old+"+");
            if(pos!=std::string::npos)draft[key]=v.replace(pos,old.size(),next);
        }
        shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
    }
    void recordButton(const char* key){
        auto& recorder=shortcutRecorder;
        const bool recording=recorder.active() && recorder.field==key;
        if(button(recording?Label{"取消","Cancel"}:Label{"录入","Record"})){
            if(recording)recorder.clear();
            else recorder.begin(key,text(field("shortcut_prefix")));
        }
    }
    void editRolePrefix(){
        const auto old=text(field("shortcut_prefix"));
        Rows choices;
        for(std::string k:{"capslock","tab","`","space","xbutton1","xbutton2"})
            choices.emplace_back(keyDisplayLabel(k),k);
        for(int n=1;n<=24;++n)choices.emplace_back("F"+std::to_string(n),"f"+std::to_string(n));
        line(t({"组合功能键（自动替换关联组合键）","Combo key (updates linked shortcuts)"}),MenuTextRole::Control);
        const int idx=MenuControls::listChoice("##combo-key",keyDisplayLabel(old).c_str(),choices,nullptr,nullptr,nullptr,{},scale,
            t({"无可用项目","No items available"}),t({"筛选","Filter"}),old.c_str(),{},std::min(240.f*scale,ImGui::GetContentRegionAvail().x));
        ImGui::SameLine();
        ImGui::PushID("shortcut_prefix");
        recordButton("shortcut_prefix");
        ImGui::PopID();
        if(idx>=0)applyRolePrefix(choices[size_t(idx)].second);
    }
    void editShortcut(const char* key,const char* binding){
        ImGui::PushID(key);
        recordButton(key);
        ImGui::SameLine(0,4*scale);
        const bool required=std::string_view(binding)=="toggle" || std::string_view(binding)=="hide";
        std::string current=text(field(key,binding));
        for(char& ch:current)if(ch>='A' && ch<='Z')ch=char(ch-'A'+'a');
        while(!current.empty() && current.front()==' ')current.erase(current.begin());
        while(!current.empty() && current.back()==' ')current.pop_back();

        const bool empty=current.empty();
        std::string prefixPart,triggerPart;
        if(!empty){
            const auto pos=current.rfind('+');
            if(pos==std::string::npos){triggerPart=current;}
            else{prefixPart=current.substr(0,pos);triggerPart=current.substr(pos+1);}
        }

        struct PrefixOpt{const char* value;Label label;};
        static constexpr PrefixOpt prefixes[]={
            {"",{"单键","Single"}},
            {"capslock",{"CapsLock+","CapsLock+"}},
            {"shift+capslock",{"Shift+Caps+","Shift+Caps+"}},
            {"ctrl",{"Ctrl+","Ctrl+"}},
            {"alt",{"Alt+","Alt+"}},
            {"shift",{"Shift+","Shift+"}},
            {"ctrl+shift",{"Ctrl+Shift+","Ctrl+Shift+"}},
            {"ctrl+alt",{"Ctrl+Alt+","Ctrl+Alt+"}},
            {"alt+shift",{"Alt+Shift+","Alt+Shift+"}},
            {"tab",{"Tab+","Tab+"}},
            {"shift+tab",{"Shift+Tab+","Shift+Tab+"}},
        };
        std::string prefixPreview;
        if(empty)prefixPreview=t({"未设置","Unset"});
        else{
            const auto* found=std::find_if(std::begin(prefixes),std::end(prefixes),[&](const PrefixOpt& p){return prefixPart==p.value;});
            prefixPreview=found!=std::end(prefixes)?std::string(t(found->label)):(prefixPart+"+");
        }
        const float gap=4.f*scale;
        const float avail=std::max(120.f*scale,ImGui::GetContentRegionAvail().x);
        const float prefixW=empty?avail:std::round((avail-gap)*0.56f);
        const float triggerW=empty?0.f:std::max(56.f*scale,avail-gap-prefixW);
        auto setBinding=[&](std::string next){
            if(next!=current){
                draft[key]=std::move(next);
                shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
            }
        };

        Rows prefixRows;
        prefixRows.reserve(std::size(prefixes)+1);
        if(!required)prefixRows.emplace_back(t({"未设置","Unset"}),"__unset__");
        const auto role=text(field("shortcut_prefix"));
        for(const auto& opt:prefixes){
            const std::string old=opt.value;
            if(old=="capslock" || old=="shift+capslock"){
                const bool shift=old!="capslock";
                prefixRows.emplace_back((shift?"Shift+":"")+keyDisplayLabel(role)+"+",(shift?"shift+":"")+role);
            }else if(!(role=="tab" && (old=="tab" || old=="shift+tab")))
                prefixRows.emplace_back(t(opt.label),opt.value);
        }
        const std::string selectedPrefix=empty?std::string("__unset__"):prefixPart;
        requireText(prefixPreview);
        const int chosenPrefix=MenuControls::listChoice("##prefix",prefixPreview.c_str(),prefixRows,nullptr,nullptr,nullptr,{},scale,
            t({"无可用项目","No items available"}),t({"筛选","Filter"}),selectedPrefix.c_str(),{},prefixW);
        if(chosenPrefix>=0){
            const std::string& nextPrefix=prefixRows[size_t(chosenPrefix)].second;
            if(nextPrefix=="__unset__")setBinding("");
            else if(nextPrefix.empty()){
                std::string nextKey=triggerPart;
                if(!isSupportedSingleKey(nextKey)){
                    if(std::string_view(binding)=="toggle")nextKey="tab";
                    else if(std::string_view(binding)=="hide")nextKey="esc";
                    else nextKey="f5";
                }
                setBinding(nextKey);
            }else{
                const bool prefixUsesTab=nextPrefix=="tab" || nextPrefix=="shift+tab";
                std::string nextKey=triggerPart;
                if(!isSupportedComboKey(nextKey) || (prefixUsesTab && nextKey=="tab"))nextKey="a";
                setBinding(nextPrefix+"+"+nextKey);
            }
        }

        if(!empty){
            ImGui::SameLine(0,gap);
            const std::string keyPreview=triggerPart.empty()?std::string(t({"选择按键","Key"})):keyDisplayLabel(triggerPart);
            Rows triggerRows;
            if(prefixPart.empty()){
                static constexpr const char* singleKeys[]={
                    "tab","`","capslock","esc","space",
                    "f1","f2","f3","f4","f5","f6","f7","f8","f9","f10","f11","f12","f13","f14","f15","f16","f17","f18","f19","f20","f21","f22","f23","f24"
                };
                triggerRows.reserve(std::size(singleKeys));
                for(const char* k:singleKeys)triggerRows.emplace_back(keyDisplayLabel(k),k);
                if(std::string_view(binding)=="toggle")
                    for(const char* k:{"xbutton1","xbutton2"})triggerRows.emplace_back(keyDisplayLabel(k),k);
            }else{
                static constexpr const char* comboKeys[]={
                    "a","b","c","d","e","f","g","h","i","j","k","l","m",
                    "n","o","p","q","r","s","t","u","v","w","x","y","z",
                    "0","1","2","3","4","5","6","7","8","9",
                    "f1","f2","f3","f4","f5","f6","f7","f8","f9","f10","f11","f12","f13","f14","f15","f16","f17","f18","f19","f20","f21","f22","f23","f24",
                    "`","tab","space","esc"
                };
                const bool prefixUsesTab=prefixPart=="tab" || prefixPart=="shift+tab";
                triggerRows.reserve(std::size(comboKeys));
                for(const char* k:comboKeys){
                    if(prefixUsesTab && std::string_view(k)=="tab")continue;
                    triggerRows.emplace_back(keyDisplayLabel(k),k);
                }
            }
            requireText(keyPreview);
            const int chosenTrigger=MenuControls::listChoice("##trigger",keyPreview.c_str(),triggerRows,nullptr,nullptr,nullptr,{},scale,
                t({"无可用项目","No items available"}),t({"筛选","Filter"}),triggerPart.c_str(),{},triggerW);
            if(chosenTrigger>=0){
                const std::string& chosenKey=triggerRows[size_t(chosenTrigger)].second;
                setBinding(prefixPart.empty()?chosenKey:(prefixPart+"+"+chosenKey));
            }
        }
        ImGui::PopID();
    }
    void edit(const char* key,Label label,const char* binding=nullptr){
        ImGui::PushID(key);
        const auto current=text(field(key,binding));
        auto edited=current;
        editField("##setting",label,edited);
        if(current!=edited){
            draft[key]=std::move(edited);
            if(binding)shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(180);
        }
        ImGui::PopID();
    }
    Json shortcutDraft()const{
        static constexpr std::string_view prefix="shortcuts.";
        Json shortcuts;
        for(const auto& item:draft.items()){
            const auto& key=item.key();
            if(key.compare(0,prefix.size(),prefix)!=0)continue;
            if(shortcuts.is_null()){
                shortcuts=value({"settings","shortcuts"});
                if(!shortcuts.is_object())return {};
                shortcuts.erase("moveUp");
                shortcuts.erase("moveDown");
            }
            shortcuts[key.substr(prefix.size())]=item.value();
        }
        if(draft.contains("shortcut_prefix")){
            if(shortcuts.is_null()){
                shortcuts=value({"settings","shortcuts"});
                shortcuts.erase("moveUp");shortcuts.erase("moveDown");
            }
            shortcuts["_prefix"]=draft.at("shortcut_prefix");
        }
        return shortcuts;
    }
    bool shortcutDraftAllowsSave(const Json& shortcuts)const{
        return shortcuts.is_null() || (shortcuts==checkedShortcuts && shortcutRowIssues.empty());
    }
    void shortcutIssueLine(Label label){
        ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(MenuControls::warningText));
        line(t(label),MenuTextRole::Secondary);
        ImGui::PopStyleColor();
    }
    void shortcutRowIssue(const char* binding){
        const auto& issue=valueAt(shortcutRowIssues,{binding});
        if(issue=="conflict")shortcutIssueLine({"快捷键不能重复","Shortcut already assigned"});
        else if(issue=="required")shortcutIssueLine({"唤出与收起快捷键不能为空","Open and close shortcuts are required"});
        else if(issue=="incomplete")shortcutIssueLine({"请选择触发键","Choose a trigger key"});
        else if(issue=="invalid")shortcutIssueLine({"快捷键包含不支持的按键或组合","Unsupported shortcut key or combination"});
    }
    void compactSwitchCell(const char* key,Label label){
        const bool on=flag({"settings",key});
        ImGui::PushID(key);
        if(on){
            primaryAction({"开","On"},"settings.patch",draft.empty(),{{"settings",{{key,false}}}});
        }else{
            action({"关","Off"},"settings.patch",draft.empty(),{{"settings",{{key,true}}}});
        }
        ImGui::SameLine();
        line(t(label),MenuTextRole::Control);
        ImGui::PopID();
    }
    void editNumber(const char* key,Label label,int fallback,double low,double high){
        ImGui::PushID(key);
        line(t(label),MenuTextRole::Control);
        const auto& current=field(key);
        double number=current.is_number()?current.get<double>():fallback;
        if(MenuControls::number("##number",number,ImGui::GetContentRegionAvail().x,1,low,high,"%.0f"))draft[key]=int(number);
        ImGui::PopID();
    }

    static Label installationStatus(const std::string& status){
        if(status=="installed")return {"已安装","Installed"};
        if(status=="missing" || status=="not_installed")return {"未安装","Not installed"};
        if(status=="invalid" || status=="partial")return {"安装不完整","Installation incomplete"};
        if(status=="outdated")return {"待更新","Update needed"};
        if(status=="unsupported")return {"不适用","Unsupported"};
        return {"尚未核实","Unverified"};
    }
    void uxpStatus(bool showDetails){
        if(!uxp())return;
        const auto installation=s({"uxp","installation"});
        auto status=std::string(t(installationStatus(installation)));
        if(installation=="installed"){
            const auto version=s({"uxp","version"});
            if(!version.empty())status+="  "+version;
            status+="  ";
            status+=t(flag({"uxp","enabled"})?Label{"已启用","Enabled"}:Label{"已暂停","Paused"});
        }
        fieldLine({"UXP 执行插件","UXP execution plugin"},status,MenuTextRole::Control);
        if(showDetails){
            line(s({"uxp","plugin_dir"}),MenuTextRole::Secondary);
            const auto error=s({"uxp","error"});
            if(!error.empty())line(error,MenuTextRole::Secondary);
            if(installation=="missing" || installation=="invalid")
                line(t({"关闭 Photoshop 后可安装内置插件。","Close Photoshop to install the built-in plugin."}),MenuTextRole::Secondary);
        }
    }
    void componentSection(Label title){
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        line(t(title),MenuTextRole::Control);
    }
    void hostList(const char* sectionKey){
        const auto detail=s({sectionKey,"detail"});
        if(!detail.empty())line(detail,MenuTextRole::Secondary);
        const auto& hosts=value({sectionKey,"hosts"});
        if(!hosts.is_array() || hosts.empty())return;
        for(const auto& host:hosts){
            const auto path=text(valueAt(host,{"path"}));
            const auto name=text(valueAt(host,{"name"}));
            if(name.empty() && path.empty())continue;
            const auto status=installationStatus(text(valueAt(host,{"installation"})));
            line("· "+(name.empty()?path:name)+"  "+t(status),MenuTextRole::Secondary);
            if(!name.empty() && !path.empty())line("  "+path,MenuTextRole::Secondary);
        }
    }
    void filterStatus(bool showHosts){
        const auto installation=s({"filter_install","installation"});
        fieldLine({"诊断滤镜","Diagnostic filter"},t(installationStatus(installation)),MenuTextRole::Control);
        const auto phase=s({"filter_install","phase"});
        if(phase=="waiting")line(t({"保存并关闭 Photoshop 以继续安装。","Save and close Photoshop to continue installation."}),MenuTextRole::Secondary);
        else if(phase=="permission")line(t({"安装需要管理员授权。","Installation requires administrator approval."}),MenuTextRole::Secondary);
        else if(phase=="authorizing")line(t({"请在 Windows 授权窗口确认。","Confirm in the Windows approval dialog."}),MenuTextRole::Secondary);
        else if(phase=="error")line(t({"滤镜安装未完成。","Filter installation did not complete."}),MenuTextRole::Secondary);
        else if(phase=="disabled")line(t({"已关闭自动安装。","Auto-install is off."}),MenuTextRole::Secondary);
        if(showHosts)hostList("filter_install");
    }
    void canvasStatus(bool showHosts){
        const auto installation=s({"canvas_install","installation"});
        fieldLine({"画布背景组件","Canvas background"},t(installationStatus(installation)),MenuTextRole::Control);
        const auto phase=s({"canvas_install","phase"});
        if(phase=="waiting")line(t({"保存并关闭 Photoshop 以继续安装画布组件。","Save and close Photoshop to install the canvas component."}),MenuTextRole::Secondary);
        else if(phase=="permission")line(t({"画布组件安装需要管理员授权。","Canvas installation requires administrator approval."}),MenuTextRole::Secondary);
        else if(phase=="authorizing")line(t({"请在 Windows 授权窗口确认。","Confirm in the Windows approval dialog."}),MenuTextRole::Secondary);
        else if(phase=="error")line(t({"画布组件安装未完成。","Canvas installation did not complete."}),MenuTextRole::Secondary);
        else if(phase=="disabled")line(t({"已关闭画布组件自动安装。","Canvas auto-install is off."}),MenuTextRole::Secondary);
        if(showHosts)hostList("canvas_install");
    }
    void uxpRecovery(){
        if(!uxp())return;
        if(!flag({"photoshop","uxp_recovery","active"})){
            line(s({"photoshop","uxp_recovery","message"}),MenuTextRole::Secondary);
            return;
        }
        const bool invalid=s({"photoshop","uxp_recovery","state"})=="invalid";
        line(t(invalid?Label{"UXP 待核对记录异常","UXP recovery record is invalid"}:
            Label{"UXP 结果待核对","UXP result needs verification"}),MenuTextRole::Control);
        if(invalid)line(s({"photoshop","uxp_recovery","message"}),MenuTextRole::Secondary);
        else if(flag({"photoshop","uxp_recovery","execution_exited"}))
            line(t({"原脚本已退出。","The original script has exited."}),MenuTextRole::Secondary);
        else if(!flag({"photoshop","uxp_recovery","session_current"}))
            line(t({"原 UXP 会话当前无法核验。","The original UXP session cannot be verified."}),MenuTextRole::Secondary);
        line(t({"仅核对原请求，期间暂停插件写入。","Verifies the original request while plugin writes remain paused."}),MenuTextRole::Secondary);
        action({"核对 UXP 任务结果","Reconcile UXP task result"},"tasks.reconcile");
        if(invalid || !flag({"photoshop","uxp_recovery","session_current"})){
            ImGui::SameLine();
            action({"归档并解除锁定","Archive and unlock"},"tasks.reconcile.dismiss");
        }
    }
    void healthDot(const std::string& tone,float radius=4.5f){
        const float lineH=ImGui::GetTextLineHeight();
        const float r=radius*scale;
        const ImVec2 pos=ImGui::GetCursorScreenPos();
        ImGui::Dummy({r*2.f+2.f*scale,lineH});
        ImGui::GetWindowDrawList()->AddCircleFilled({pos.x+r+scale,pos.y+lineH*.5f},r,healthToneColor(tone),16);
        ImGui::SameLine();
    }
    void healthBar(const Json& sections){
        if(!sections.is_array() || sections.empty())return;
        const float avail=std::max(120.f*scale,ImGui::GetContentRegionAvail().x);
        const float barH=8.f*scale;
        const float gap=4.f*scale;
        const int count=int(sections.size());
        const float segW=std::max(8.f*scale,(avail-gap*float(count-1))/float(count));
        const ImVec2 origin=ImGui::GetCursorScreenPos();
        ImGui::Dummy({avail,barH+4.f*scale});
        auto* draw=ImGui::GetWindowDrawList();
        const ImVec2 mouse=ImGui::GetIO().MousePos;
        for(int i=0;i<count;++i){
            const auto& sec=sections[size_t(i)];
            const std::string st=text(valueAt(sec,{"status"}));
            const float x0=origin.x+float(i)*(segW+gap);
            const float y0=origin.y+2.f*scale;
            const ImVec2 p0{x0,y0},p1{x0+segW,y0+barH};
            draw->AddRectFilled(p0,p1,healthToneColor(st),3.f*scale);
            if(ImGui::IsWindowHovered() && mouse.x>=p0.x && mouse.x<=p1.x && mouse.y>=p0.y-2.f*scale && mouse.y<=p1.y+2.f*scale){
                const std::string secTitle=text(valueAt(sec,{isEnglish?"title_en":"title"}));
                const std::string tip=secTitle+" · "+text(valueAt(sec,{"score"}))+"/"+text(valueAt(sec,{"max_score"}));
                requireText(tip);
                ImGui::SetTooltip("%s",tip.c_str());
            }
        }
    }
    void healthAuditOverviewCard(){
        const auto& audit=value({"health_audit"});
        if(!audit.is_object())return;
        const std::string grade=text(valueAt(audit,{"grade"}));
        const bool allGreen=yes(valueAt(audit,{"all_green"}));
        const bool offlineGreen=yes(valueAt(audit,{"offline_all_green"}));
        const bool psOnline=yes(valueAt(audit,{"ps_connected"}));
        const int score=valueAt(audit,{"score"}).is_number_integer()?valueAt(audit,{"score"}).get<int>():0;
        const int maxScore=valueAt(audit,{"max_score"}).is_number_integer()?valueAt(audit,{"max_score"}).get<int>():100;
        const int appScore=valueAt(audit,{"applicable_score"}).is_number_integer()?valueAt(audit,{"applicable_score"}).get<int>():score;
        const int appMax=valueAt(audit,{"applicable_max"}).is_number_integer()?valueAt(audit,{"applicable_max"}).get<int>():maxScore;
        std::string badge;
        if(allGreen)badge=std::to_string(score)+"/"+std::to_string(maxScore)+" · "+std::string(t({"全绿正常","All Green"}));
        else if(!psOnline && offlineGreen)badge=std::string(t({"离线 ","Offline "}))+std::to_string(appScore)+"/"+std::to_string(appMax)+" · "+std::string(t({"全绿","All Green"}));
        else badge=std::to_string(appScore)+"/"+std::to_string(appMax)+" · "+std::string(t(grade=="red"?Label{"存在异常","Issues Found"}:Label{"需关注","Attention"}));

        ImGui::PushID("##card-health-ov");
        if(ImGui::BeginChild("##card-health-ov",{0,0},ImGuiChildFlags_Borders|ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding)){
            healthDot(grade);
            {
                const char* titleText=t({"系统健康体检","System Health Audit"});
                requireText(titleText);
                MenuTextStyle typography(MenuTextRole::Body);
                ImGui::TextUnformatted(titleText);
            }
            {
                requireText(badge);
                MenuTextStyle typography(MenuTextRole::Control);
                const float badgeWidth=ImGui::CalcTextSize(badge.c_str()).x;
                if(ImGui::GetContentRegionAvail().x>badgeWidth+ImGui::GetStyle().ItemSpacing.x)
                    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-badgeWidth);
                ImGui::PushStyleColor(ImGuiCol_Text,healthToneTextColor(grade));
                ImGui::TextUnformatted(badge.c_str());
                ImGui::PopStyleColor();
            }
            healthBar(valueAt(audit,{"sections"}));
            const std::string summary=text(valueAt(audit,{"summary"}));
            if(!summary.empty())line(summary,MenuTextRole::Secondary);
            ImGui::Spacing();
            if(grade=="red")
                primaryAction({"开始全面体检","Run Full Audit"},"health.audit",true);
            else
                action({"开始全面体检","Run Full Audit"},"health.audit",true);
            ImGui::SameLine();
            navigation({"查看 6 项评分详情","View 6-Section Scorecard"},4,1);
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Spacing();
    }
    void healthAuditFullPanel(){
        const auto& audit=value({"health_audit"});
        if(!audit.is_object())return;
        const std::string grade=text(valueAt(audit,{"grade"}));
        const bool allGreen=yes(valueAt(audit,{"all_green"}));
        const bool offlineGreen=yes(valueAt(audit,{"offline_all_green"}));
        const bool psOnline=yes(valueAt(audit,{"ps_connected"}));
        const int score=valueAt(audit,{"score"}).is_number_integer()?valueAt(audit,{"score"}).get<int>():0;
        const int maxScore=valueAt(audit,{"max_score"}).is_number_integer()?valueAt(audit,{"max_score"}).get<int>():100;
        const int appScore=valueAt(audit,{"applicable_score"}).is_number_integer()?valueAt(audit,{"applicable_score"}).get<int>():score;
        const int appMax=valueAt(audit,{"applicable_max"}).is_number_integer()?valueAt(audit,{"applicable_max"}).get<int>():maxScore;
        std::string scoreLabel;
        if(allGreen)scoreLabel=std::to_string(score)+" / "+std::to_string(maxScore)+" · "+std::string(t({"全绿通过","All Green"}));
        else if(!psOnline && offlineGreen)scoreLabel=std::string(t({"离线 ","Offline "}))+std::to_string(appScore)+" / "+std::to_string(appMax)+" · "+std::string(t({"已测项全绿","Offline Green"}));
        else scoreLabel=std::to_string(appScore)+" / "+std::to_string(appMax)+(psOnline?std::string{}:std::string(t({"（PS 未启动）"," (PS offline)"})));

        ImGui::PushID("##audit-banner");
        if(ImGui::BeginChild("##audit-banner",{0,0},ImGuiChildFlags_Borders|ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding)){
            healthDot(grade,5.5f);
            {
                const char* head=t({"自动化健康体检（6 项 100 分制）","Automated Health Audit (6 Sections / 100 pts)"});
                requireText(head);
                MenuTextStyle typography(MenuTextRole::Body);
                ImGui::TextUnformatted(head);
            }
            {
                requireText(scoreLabel);
                MenuTextStyle typography(MenuTextRole::Control);
                const float w=ImGui::CalcTextSize(scoreLabel.c_str()).x;
                if(ImGui::GetContentRegionAvail().x>w+ImGui::GetStyle().ItemSpacing.x)
                    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-w);
                ImGui::PushStyleColor(ImGuiCol_Text,healthToneTextColor(grade));
                ImGui::TextUnformatted(scoreLabel.c_str());
                ImGui::PopStyleColor();
            }
            healthBar(valueAt(audit,{"sections"}));
            line(text(valueAt(audit,{"summary"})),MenuTextRole::Secondary);
            if(yes(valueAt(audit,{"hotkey_selftest_ran"})))
                line(t({"已包含 HotkeyHost 实机自检（--self-test）结果。","Includes live HotkeyHost --self-test verification."}),MenuTextRole::Secondary);
            else
                line(t({"当前为即时快照，点击「开始全面体检」将额外运行 HotkeyHost 实机按键自检。","Live snapshot shown; click Run Full Audit to also run HotkeyHost --self-test."}),MenuTextRole::Secondary);
            ImGui::Spacing();
            primaryAction({"开始全面体检","Run Full Audit"},"health.audit",true);
            ImGui::SameLine();
            exportReport({"导出体检报告","Export Audit Report"},"health.audit.export",true);
            ImGui::SameLine();
            if(button(showAllAuditChecks?Label{"收起绿项细则","Collapse Green Details"}:Label{"展开全部细项","Expand All Checks"}))
                showAllAuditChecks=!showAllAuditChecks;
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Spacing();

        const auto& sections=valueAt(audit,{"sections"});
        if(!sections.is_array())return;
        for(size_t i=0;i<sections.size();++i){
            const auto& sec=sections[i];
            const std::string secId=text(valueAt(sec,{"id"}));
            const std::string st=text(valueAt(sec,{"status"}));
            const std::string secTitle=text(valueAt(sec,{isEnglish?"title_en":"title"}));
            const int sc=valueAt(sec,{"score"}).is_number_integer()?valueAt(sec,{"score"}).get<int>():0;
            const int mx=valueAt(sec,{"max_score"}).is_number_integer()?valueAt(sec,{"max_score"}).get<int>():0;
            const std::string scoreText=(st=="pending")?std::string(t({"待联机","Pending"})):(std::to_string(sc)+" / "+std::to_string(mx));
            const std::string fixAct=text(valueAt(sec,{"fix_action"}));
            const std::string fixLbl=text(valueAt(sec,{isEnglish?"fix_label_en":"fix_label"}));
            const bool expanded=showAllAuditChecks || st!="green" || expandedAuditSection==secId;

            ImGui::PushID(int(i));
            if(ImGui::BeginChild("##audit-sec",{0,0},ImGuiChildFlags_Borders|ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding)){
                healthDot(st);
                {
                    requireText(secTitle);
                    MenuTextStyle typography(MenuTextRole::Control);
                    ImGui::TextUnformatted(secTitle.c_str());
                }
                {
                    requireText(scoreText);
                    MenuTextStyle typography(MenuTextRole::Control);
                    const float w=ImGui::CalcTextSize(scoreText.c_str()).x;
                    if(ImGui::GetContentRegionAvail().x>w+ImGui::GetStyle().ItemSpacing.x)
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x-w);
                    ImGui::PushStyleColor(ImGuiCol_Text,healthToneTextColor(st));
                    ImGui::TextUnformatted(scoreText.c_str());
                    ImGui::PopStyleColor();
                }
                line(text(valueAt(sec,{"summary"})),MenuTextRole::Secondary);
                const bool hasFixBtn=!fixAct.empty() && !fixLbl.empty();
                if(hasFixBtn){
                    const Json& fixArgs=valueAt(sec,{"fix_args"});
                    const Json sendArgs=fixArgs.is_object()?fixArgs:Json::object();
                    if(st=="red")primaryAction({fixLbl.c_str(),fixLbl.c_str()},fixAct.c_str(),true,sendArgs);
                    else action({fixLbl.c_str(),fixLbl.c_str()},fixAct.c_str(),true,sendArgs);
                }
                if(!showAllAuditChecks && st=="green"){
                    if(hasFixBtn)ImGui::SameLine();
                    if(button(expanded?Label{"收起细项","Hide Checks"}:Label{"查看细项","Show Checks"}))
                        expandedAuditSection=(expanded?std::string{}:secId);
                }
                if(expanded){
                    const auto& checks=valueAt(sec,{"checks"});
                    if(checks.is_array() && !checks.empty()){
                        ImGui::Spacing();
                        for(const auto& chk:checks){
                            const std::string sev=text(valueAt(chk,{"severity"}));
                            const char* icon=sev=="ok"?"[✓]":sev=="warn"?"[!]":sev=="fail"?"[✕]":"[○]";
                            const std::string chkName=text(valueAt(chk,{"name"}));
                            const std::string chkDetail=text(valueAt(chk,{"detail"}));
                            const std::string pts=text(valueAt(chk,{"earned"}))+"/"+text(valueAt(chk,{"points"}));
                            const std::string row=std::string(icon)+" "+chkName+" ("+pts+")  "+chkDetail;
                            requireText(row);
                            ImGui::PushStyleColor(ImGuiCol_Text,healthToneTextColor(sev));
                            line(row,MenuTextRole::Secondary);
                            ImGui::PopStyleColor();
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopID();
            ImGui::Spacing();
        }
    }
    void recoveryCard(){
        const auto& recovery=value({"extension_recovery"});
        if(!recovery.is_object())return;
        const auto issue=s({"extension_recovery","advice"});
        const auto mode=s({"extension_recovery","mode"});
        const bool running=flag({"extension_recovery","active"}) || pending=="recovery.reconnect";
        const bool ready=issue=="ready" || issue=="waiting";
        const auto hint=text(valueAt(recovery,{isEnglish?"hint_en":"hint"}));
        const auto status=t(running?Label{"重连中","Reconnecting"}:
            ready?Label{"按需恢复","On demand"}:Label{"请查看提示","Check status"});
        extensionCard("##card-recovery",{"故障恢复","Recovery"},status,!ready,{"",""},[&]{
            line(hint,MenuTextRole::Secondary);
            const bool available=!running && !flag({"menu","visible"});
            const Label reconnect{"重连快捷键和输入法","Reconnect keys & IME"};
            const Label restart{"重启后台","Restart backend"};
            const Label audit{"查看诊断","Diagnostics"};
            primaryAction(reconnect,"recovery.reconnect",available && idle() && issue!="pending" &&
                          issue!="paused" && flag({"menu","native_hotkeys"}));
            continueRow(t(restart));
            action(restart,"service.restart",available && canQuit() && draft.empty());
            continueRow(t(audit));
            navigation(audit,4,1);
            if(!draft.empty())line(t({"重启前请保存或取消设置改动。","Save or cancel edits before restarting."}),MenuTextRole::Secondary);
            if(issue=="pending")action({"核对原任务","Check original task"},"tasks.reconcile");
            const Label modes[]={{"仅手动","Manual"},{"自动重连","Auto reconnect"},{"仍异常时重启后台","Restart if needed"}};
            const char* values[]={"manual","reconnect","restart"};
            int selected=mode=="restart"?2:mode=="reconnect"?1:0;
            ImGui::BeginDisabled(!canAct() || running);
            if(tabs("##recovery-mode",modes,selected) && canAct() && !running)
                submit("recovery.configure",{{"mode",values[selected]}});
            ImGui::EndDisabled();
            line(text(valueAt(recovery,{isEnglish?"description_en":"description"})),MenuTextRole::Secondary);
            const auto last=text(valueAt(recovery,{isEnglish?"last_en":"last"}));
            if(!last.empty())fieldLine({"最近恢复","Last recovery"},last,MenuTextRole::Secondary);
        });
    }
    void overview(){
        const bool active=flag({"photoshop","connected"});
        const bool psRunning=active || flag({"extension_install","photoshop_running"});
        const bool uxpReady=flag({"photoshop","uxp_ready"});
        const bool busy=flag({"photoshop","busy"});
        const bool paused=!flag({"settings","enabled"});
        const bool extInstalling=flag({"extension_install","active"}) || pending=="extensions.install_all";
        const auto recIssue=s({"extension_recovery","advice"});
        const bool recRunning=flag({"extension_recovery","active"}) || pending=="recovery.reconnect" || pending=="recovery.force" || pending=="service.restart.clean";
        const bool recHealthy=recIssue.empty() || recIssue=="ready" || recIssue=="waiting";
        if(!psRunning)confirmClosePsForInstall=false;
        std::string connection=t(paused?Label{"扩展已暂停","Extension paused"}:
            !active?Label{"未连接","Disconnected"}:
            busy?Label{"操作进行中","Working"}:
            uxpReady?Label{"已就绪","Ready"}:Label{"等待插件加载","Waiting for plugin"});
        const auto message=startupMessage();
        if(!paused && !message.empty() && message!=connection)connection+=" · "+message;
        const auto phase=s({"photoshop_start","phase"});
        const bool starting=flag({"photoshop_start","active"}) && (phase=="starting" || phase=="waiting-uxp");

        // 1. Photoshop 与服务状态（自动维护 + 一键强制恢复）
        extensionCard("##card-ps",{"Photoshop 状态","Photoshop Status"},connection,paused || !active || !uxpReady || !recHealthy,
            !connected()?Label{"正在连接后台服务…","Connecting to background service…"}:
                paused?Label{"扩展已暂停，后台保持运行","Extension paused while service stays running."}:Label{"",""},
            [&]{
                if(ImGui::BeginTable("##ps-grid",2,ImGuiTableFlags_SizingStretchSame)){
                    const auto doc=s({"photoshop","document"});
                    const auto psVer=s({"photoshop","photoshop_version"});
                    const auto uxpVer=s({"photoshop","uxp_version"});
                    const auto toggleKey=s({"settings","shortcuts","toggle"});
                    std::string versions=psVer.empty()?std::string("-"):("PS "+psVer);
                    if(!uxpVer.empty())versions+=" · UXP "+uxpVer;
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);fieldLine({"文档","Doc"},doc.empty()?t({"首页","Home"}):doc,MenuTextRole::Control);
                    ImGui::TableSetColumnIndex(1);fieldLine({"唤出键","Trigger"},toggleKey,MenuTextRole::Control);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);fieldLine({"版本","Version"},versions,MenuTextRole::Control);
                    ImGui::TableSetColumnIndex(1);fieldLine({"服务","Service"},t(connected()?Label{"在线 · 自动维护","Online · Auto"}:Label{"连接中","Connecting"}),MenuTextRole::Control);
                    ImGui::EndTable();
                }
                if(!recHealthy){
                    const auto hint=text(valueAt(value({"extension_recovery"}),{isEnglish?"hint_en":"hint"}));
                    if(!hint.empty())shortcutIssueLine({hint.c_str(),hint.c_str()});
                }else{
                    line(t({"已开启自动维护：自动补齐插件、对齐 COM 并在异常时自动重连恢复。",
                            "Auto-maintenance active: installs plugins, aligns COM, and recovers shortcuts automatically."}),
                        MenuTextRole::Secondary);
                }
                if(s({"settings","shortcuts","toggle"})=="capslock"){
                    ImGui::Spacing();
                    shortcutIssueLine({"提示：当前唤出键为旧版 capslock，新版默认为 tab。",
                        "Note: Open key is legacy 'capslock' (default is 'tab')."});
                    primaryAction({"一键改为 Tab","Switch to Tab"},"settings.patch",draft.empty(),
                        {{"settings",{{"shortcuts.toggle","tab"}}}});
                }
                if(flag({"photoshop","uxp_recovery","active"})){
                    ImGui::Spacing();
                    uxpRecovery();
                }
                ImGui::Spacing();
                const bool canForceRecover=!recRunning && !extInstalling && !flag({"menu","visible"}) && !paused;
                const bool canCleanRestart=!recRunning && !extInstalling && !flag({"menu","visible"}) && canQuit() && draft.empty();
                primaryAction(active?Label{"打开 Photoshop","Open Photoshop"}:starting?Label{"正在启动…","Starting…"}:
                    Label{"启动 Photoshop","Start Photoshop"},"photoshop.start",canOpenOrStartPhotoshop() && !extInstalling);
                continueRow(t({"一键强制恢复","Force Recover"}));
                if(!recHealthy && !paused)
                    primaryAction({"一键强制恢复","Force Recover"},"recovery.force",canForceRecover);
                else
                    action({"一键强制恢复","Force Recover"},"recovery.force",canForceRecover);
                continueRow(t({"彻底重启后台","Clean Restart"}));
                action({"彻底重启后台","Clean Restart"},"service.restart.clean",canCleanRestart);
                continueRow(t(paused?Label{"恢复扩展","Resume"}:Label{"暂停扩展","Pause"}));
                if(paused)primaryAction({"恢复扩展","Resume"},"settings.patch",draft.empty(),{{"settings",{{"enabled",true}}}});
                else action({"暂停扩展","Pause"},"settings.patch",draft.empty(),{{"settings",{{"enabled",false}}}});
                continueRow(t({"退出后台","Quit"}));
                action({"退出后台","Quit"},"service.quit",canQuit() && !extInstalling);
            });

        // 2. 插件与组件（自动安装 + 一键强制安装，PS 运行时主动请求关闭并在装完后自动重开）
        const auto uxpInst=s({"uxp","installation"});
        const bool uxpInstalled=flag({"uxp","installed"});
        const bool uxpEnabled=flag({"uxp","enabled"});
        const bool uxpMatchesBuiltin=flag({"uxp","matches_builtin"});
        const bool autoUxp=flag({"uxp_auto_update","enabled"});
        const bool needsRepair=flag({"uxp","registration","needs_repair"});
        const bool langPending=flag({"uxp","language_pending"});
        const auto filterInst=s({"filter_install","installation"});
        const auto filterPhase=s({"filter_install","phase"});
        const bool autoFilter=flag({"filter_install","enabled"});
        const bool filterNeedAuth=autoFilter && filterPhase=="permission";
        const auto canvasInst=s({"canvas_install","installation"});
        const auto canvasPhase=s({"canvas_install","phase"});
        const bool autoCanvas=flag({"canvas_install","enabled"});
        const bool canvasNeedAuth=canvasPhase=="permission";
        const bool allReady=(!uxp() || (uxpInst=="installed" && uxpEnabled && !needsRepair)) &&
            filterInst=="installed" && canvasInst=="installed" && !flag({"photoshop","uxp_recovery","active"});
        const auto extStatus=t(extInstalling?Label{"处理中","Installing"}:
            allReady?Label{"全部就绪","All ready"}:Label{"待安装","Needs install"});
        extensionCard("##card-ext",{"插件与组件","Plugins & Components"},
            extStatus,!allReady || extInstalling,{"",""},
            [&]{
                // 紧凑单行总览
                std::string summary;
                if(uxp()){
                    summary+=t({"UXP 插件：","UXP: "});
                    summary+=t(installationStatus(uxpInst));
                    if(uxpInstalled){
                        const auto v=s({"uxp","version"});
                        if(!v.empty())summary+=" v"+v;
                        if(!uxpEnabled){summary+=" (";summary+=t({"已暂停","Paused"});summary+=")";}
                    }
                    summary+="   ·   ";
                }
                summary+=t({"诊断滤镜：","Filter: "});
                summary+=t(installationStatus(filterInst));
                summary+="   ·   ";
                summary+=t({"画布背景：","Canvas: "});
                summary+=t(installationStatus(canvasInst));
                line(summary,MenuTextRole::Control);

                if(extInstalling){
                    const auto msg=s({"extension_install","message"});
                    if(!msg.empty())line(msg,MenuTextRole::Secondary);
                }else if(!allReady && psRunning){
                    line(t({"组件已设为自动安装；关闭 Photoshop 后会自动补齐，或点击下方直接关闭 PS 并强制安装。",
                            "Auto-install is on; closing Photoshop installs automatically, or click below to close PS and force install."}),
                        MenuTextRole::Secondary);
                }else{
                    line(t({"所有组件默认自动安装与更新；若插件异常或需覆盖重装，可点击下方一键强制安装。",
                            "Plugins install and update automatically; use Force Install below to reinstall all components."}),
                        MenuTextRole::Secondary);
                }

                if(confirmClosePsForInstall && psRunning && !extInstalling){
                    ImGui::Spacing();
                    shortcutIssueLine({
                        "检测到 Photoshop 正在运行，强制安装插件需要先关闭 Photoshop（未保存文档会由 PS 弹出保存提示，装完后自动重新打开 PS）。",
                        "Photoshop is currently running. Force-installing requires closing Photoshop first (PS will prompt for unsaved files, then relaunch automatically)."
                    });
                    if(primaryButton({"关闭 Photoshop 并强制安装","Close Photoshop & Force Install"},canAct() && idle())){
                        confirmClosePsForInstall=false;
                        submit("extensions.install_all",{{"photoshop_exe",photoshopPath},{"force",true},{"close_photoshop",true},{"relaunch",true}});
                    }
                    ImGui::SameLine();
                    if(button({"取消","Cancel"}))confirmClosePsForInstall=false;
                }else if(uxp()){
                    ImGui::Spacing();
                    const bool canInstall=canAct() && idle() && !extInstalling;
                    const Label installLabel=allReady?Label{"强制重装全部插件","Force Reinstall All Plugins"}:
                        Label{"强制安装 / 修复全部插件","Force Install / Repair All Plugins"};
                    const bool clicked=!allReady?primaryButton(installLabel,canInstall):button(installLabel,canInstall);
                    if(clicked){
                        if(psRunning)confirmClosePsForInstall=true;
                        else submit("extensions.install_all",{{"photoshop_exe",photoshopPath},{"force",true}});
                    }
                    ImGui::SameLine();
                    if(button(showAdvancedExtensions?Label{"收起高级","Hide Advanced"}:Label{"高级","Advanced"}))
                        showAdvancedExtensions=!showAdvancedExtensions;
                }

                if(showAdvancedExtensions){
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::Spacing();
                    if(ImGui::BeginTable("##ext-grid",3,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_BordersInnerH)){
                        ImGui::TableSetupColumn("name",ImGuiTableColumnFlags_WidthFixed,120*scale);
                        ImGui::TableSetupColumn("status",ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("act",ImGuiTableColumnFlags_WidthFixed,255*scale);
                        if(uxp()){
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::AlignTextToFramePadding();
                            line(t({"UXP 执行插件","UXP Plugin"}),MenuTextRole::Control);
                            ImGui::TableSetColumnIndex(1);
                            ImGui::AlignTextToFramePadding();
                            std::string st=t(installationStatus(uxpInst));
                            if(uxpInstalled){
                                const auto v=s({"uxp","version"});
                                if(!v.empty())st+=" · v"+v;
                                st+=" · ";st+=t(uxpEnabled?Label{"已启用","Enabled"}:Label{"已暂停","Paused"});
                            }
                            line(st,MenuTextRole::Secondary);
                            ImGui::TableSetColumnIndex(2);
                            ImGui::PushID("ov-uxp");
                            action(uxpInstalled?Label{"重装","Reinstall"}:Label{"安装","Install"},
                                "uxp.install",idle() && !extInstalling,{{"photoshop_exe",photoshopPath}});
                            ImGui::SameLine();
                            action(uxpEnabled?Label{"暂停","Pause"}:Label{"启用","Enable"},
                                uxpEnabled?"uxp.disable":"uxp.enable",idle() && uxpInstalled && !extInstalling);
                            ImGui::SameLine();
                            if(button(showUxpDetails?Label{"收起","Less"}:Label{"详情","Details"}))
                                showUxpDetails=!showUxpDetails;
                            ImGui::PopID();
                        }
                        {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::AlignTextToFramePadding();
                            line(t({"诊断滤镜","Diagnostic Filter"}),MenuTextRole::Control);
                            ImGui::TableSetColumnIndex(1);
                            ImGui::AlignTextToFramePadding();
                            std::string st=t(installationStatus(filterInst));
                            if(filterPhase=="permission")st+=" · "+std::string(t({"需要授权","Approval needed"}));
                            else if(filterPhase=="waiting")st+=" · "+std::string(t({"关闭 PS 后完成","Close PS to finish"}));
                            else if(filterPhase=="authorizing")st+=" · "+std::string(t({"等待确认","Authorizing"}));
                            line(st,MenuTextRole::Secondary);
                            ImGui::TableSetColumnIndex(2);
                            ImGui::PushID("ov-filter");
                            action(filterNeedAuth?Label{"授权安装","Authorize"}:Label{"检查 / 重装","Reinstall"},
                                "filter.authorize",idle() && !extInstalling);
                            ImGui::SameLine();
                            if(button(showFilterDetails?Label{"收起","Less"}:Label{"详情","Details"}))
                                showFilterDetails=!showFilterDetails;
                            ImGui::PopID();
                        }
                        {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::AlignTextToFramePadding();
                            line(t({"画布背景组件","Canvas Background"}),MenuTextRole::Control);
                            ImGui::TableSetColumnIndex(1);
                            ImGui::AlignTextToFramePadding();
                            std::string st=t(installationStatus(canvasInst));
                            if(canvasPhase=="permission")st+=" · "+std::string(t({"需要授权","Approval needed"}));
                            else if(canvasPhase=="waiting")st+=" · "+std::string(t({"关闭 PS 后完成","Close PS to finish"}));
                            else if(canvasPhase=="authorizing")st+=" · "+std::string(t({"等待确认","Authorizing"}));
                            line(st,MenuTextRole::Secondary);
                            ImGui::TableSetColumnIndex(2);
                            ImGui::PushID("ov-canvas");
                            action(canvasNeedAuth?Label{"授权安装","Authorize"}:Label{"检查 / 重装","Reinstall"},
                                "canvas.authorize",idle() && !extInstalling);
                            ImGui::SameLine();
                            if(button(showCanvasDetails?Label{"收起","Less"}:Label{"详情","Details"}))
                                showCanvasDetails=!showCanvasDetails;
                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                    if(uxp() && showUxpDetails){
                        ImGui::Spacing();
                        const auto error=s({"uxp","error"});
                        if(!error.empty())line(error,MenuTextRole::Secondary);
                        const auto dir=s({"uxp","plugin_dir"});
                        if(!dir.empty())fieldLine({"UXP 目录","UXP dir"},dir,MenuTextRole::Secondary);
                        action(autoUxp?Label{"UXP 自动更新：开","UXP Auto-update: On"}:Label{"UXP 自动更新：关","UXP Auto-update: Off"},
                            "uxp.auto",true,{{"enabled",!autoUxp}});
                        if(needsRepair){
                            ImGui::SameLine();
                            primaryAction({"修复登记","Repair registration"},"uxp.repair-registration",idle());
                        }
                        if(langPending){
                            ImGui::SameLine();
                            action({"应用语言","Apply language"},"uxp.apply-language",idle());
                        }
                        ImGui::SameLine();
                        action({"回退版本","Roll back"},"uxp.rollback",idle() && flag({"uxp","can_rollback"}));
                        ImGui::SameLine();
                        action({"卸载 UXP","Uninstall"},"uxp.uninstall",idle() && uxpInstalled);
                        editField("##photoshop-path",{"自定义 Photoshop.exe 路径（留空自动检测）","Custom Photoshop.exe path (optional)"},photoshopPath);
                        packages();
                    }
                    if(showFilterDetails){
                        ImGui::Spacing();
                        action(autoFilter?Label{"滤镜自动安装：开","Filter auto-install: On"}:Label{"滤镜自动安装：关","Filter auto-install: Off"},
                            "filter.auto",true,{{"enabled",!autoFilter}});
                        hostList("filter_install");
                    }
                    if(showCanvasDetails){
                        ImGui::Spacing();
                        action(autoCanvas?Label{"画布组件自动安装：开","Canvas auto-install: On"}:Label{"画布组件自动安装：关","Canvas auto-install: Off"},
                            "canvas.auto",true,{{"enabled",!autoCanvas}});
                        hostList("canvas_install");
                    }
                    if(flag({"input_service","registered"})){
                        ImGui::Spacing();
                        action({"移除旧版服务（管理员）","Remove legacy service (admin)"},"input.service.remove",idle());
                    }
                }
            });
    }
    void settings(Page selected){
        const auto shortcuts=shortcutDraft();
        const bool checked=!shortcuts.is_null() && shortcuts==checkedShortcuts;
        const bool editingAllowed=pending.empty() || pending=="status" || pending==shortcutCheckAction;
        const bool canSave=!shortcutRecorder.active() && !draft.empty() && canAct() && shortcutDraftAllowsSave(shortcuts);
        bool save=false;
        if(selected==Page::Shortcuts){
            const auto currentToggle=text(field("shortcuts.toggle","toggle"));
            save=canSave?primaryButton({"保存","Save"},true):button({"保存","Save"},false);
            ImGui::SameLine();
            if(button({"取消","Cancel"},!draft.empty() && editingAllowed)){
                draft.clear();
                checkedShortcuts=requestedShortcuts=Json{};
            }
            ImGui::BeginDisabled(!connected() || !editingAllowed);
            ImGui::SameLine();
            if(currentToggle=="capslock"){
                if(primaryButton({"设为 Tab","Use Tab"})){
                    draft["shortcuts.toggle"]="tab";
                    shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
                }
            }else{
                if(button({"设为 Tab","Use Tab"},currentToggle!="tab")){
                    draft["shortcuts.toggle"]="tab";
                    shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
                }
            }
            ImGui::SameLine();
            if(button({"设为 `","Use `"},currentToggle!="`")){
                draft["shortcuts.toggle"]="`";
                shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
            }
            ImGui::SameLine();
            if(button({"设为 CapsLock","Use CapsLock"},currentToggle!="capslock")){
                draft["shortcuts.toggle"]="capslock";
                shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
            }
            ImGui::SameLine();
            if(button({"恢复默认","Reset defaults"})){
                static constexpr std::pair<const char*,const char*> defaults[]={
                    {"shortcuts.toggle","tab"},{"shortcuts.hide","esc"},{"shortcuts.select","capslock+a"},
                    {"shortcuts.color",""},{"shortcuts.moveToTop",""},{"shortcuts.moveToBottom",""},
                    {"shortcuts.selectAbove","capslock+w"},{"shortcuts.selectBelow","capslock+s"},
                    {"shortcuts.extendAbove","shift+capslock+w"},{"shortcuts.extendBelow","shift+capslock+s"},
                    {"shortcuts.copyShapeFill","capslock+d"},{"shortcuts.copyStyle","capslock+c"},
                    {"shortcuts.pasteStyle","capslock+v"},{"shortcuts.editStyle","capslock+f"},
                    {"shortcuts.convertSmartObject","f5"},{"shortcuts.cutMove","capslock+x"},
                    {"shortcuts.renameLayer","f2"},{"shortcuts.collapseGroups","capslock+g"},
                };
                draft["shortcut_prefix"]="capslock";
                for(const auto& item:defaults)draft[item.first]=item.second;
                shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
            }
            ImGui::SameLine();
            if(button({"导出","Export"},canAct())){
                const auto path=chooseFile(owner,true,L"json",L"shortcuts.json");
                if(!path.empty())submit("settings.shortcuts.export",{{"path",path}});
            }
            ImGui::SameLine();
            if(button({"导入","Import"},canAct())){
                const auto path=chooseFile(owner,false,L"json",nullptr);
                if(!path.empty())submit("settings.shortcuts.import",{{"path",path}});
            }
            ImGui::SameLine();
            action({"勾选选项/工具","Check Options/Tools"},"ui.restore_tab_chrome",idle());
            editRolePrefix();
            if(shortcutRecorder.active())
                line(t({"请按键或组合键，点击取消可退出录入。","Press a key or chord. Click Cancel to stop recording."}),MenuTextRole::Secondary);
            else if(shortcutRecorder.invalid)
                shortcutIssueLine({"不支持该按键。字母和数字需搭配组合功能键或修饰键。","Unsupported key. Use a prefix or modifier with letters and digits."});
            const auto roleKey=text(field("shortcut_prefix"));
            auto assigned=[&](const char* name){
                if(currentToggle==name || roleKey==name)return true;
                for(const auto& item:draft.items())
                    if(item.key().rfind("shortcuts.",0)==0 && item.value()==name)return true;
                return false;
            };
            if(assigned("space"))
                shortcutIssueLine({"空格用于 Photoshop 临时抓手。绑定后，菜单在工作区会优先使用空格。","Space normally pans in Photoshop. This binding takes priority in the workspace."});
            if(assigned("tab"))
                line(t({"Tab 原本切换 Photoshop 面板显示。绑定后，菜单在工作区优先响应。","Tab normally toggles Photoshop panels. The menu takes priority in the workspace."}),MenuTextRole::Secondary);
            if(assigned("`"))
                shortcutIssueLine({"反引号可能占用 Photoshop 画笔临时擦除。","Backtick can override Photoshop's temporary brush eraser."});
            if(currentToggle.rfind("f",0)==0 || roleKey.rfind("f",0)==0)
                shortcutIssueLine({"功能键可能已分配给 Photoshop 面板或动作。","A function key may already control a Photoshop panel or action."});
            if(assigned("ctrl+space") || assigned("alt+space"))
                shortcutIssueLine({"该组合可能与画布缩放或系统菜单冲突。","This chord may conflict with zoom or the system menu."});
            if(assigned("ctrl+g") || assigned("ctrl+shift+g"))
                shortcutIssueLine({"该组合可能与 Photoshop 编组或取消编组冲突。","This chord may override Photoshop Group or Ungroup."});
            if(!draft.empty() && !shortcutDraftAllowsSave(shortcuts)){
                if(checked)shortcutIssueLine({"保存前请修正标黄快捷键","Fix highlighted shortcuts before saving"});
                else if(shortcuts==requestedShortcuts && pending!=shortcutCheckAction){
                    shortcutIssueLine({"未能检查快捷键，请缩短或修正后重试","Could not check shortcuts. Shorten or fix them and retry."});
                    if(button({"重试检查","Retry check"},canAct()))requestedShortcuts=Json{};
                }else line(t({"正在检查快捷键…","Checking shortcuts…"}),MenuTextRole::Secondary);
            }
            ImGui::Spacing();
            {
                std::array<char,256> filterBuf{};
                shortcutFilter.copy(filterBuf.data(),filterBuf.size()-1);
                const char* clearText=t({"清空","Clear"});
                const float clearW=shortcutFilter.empty()?0.f:(ImGui::CalcTextSize(clearText).x+2*ImGui::GetStyle().FramePadding.x+ImGui::GetStyle().ItemSpacing.x);
                const float avail=ImGui::GetContentRegionAvail().x;
                const char* hint=t({"快速过滤：输入功能名或按键（如 f2 / 图层 / capslock）…","Quick filter: name or key (e.g. f2 / layer)…"});
                requireText(hint);
                MenuControls::input("##shortcut-filter",hint,filterBuf.data(),filterBuf.size(),MenuControls::Emphasis::Accent,clearW>0?std::max(120*scale,avail-clearW):-1);
                if(ImGui::IsItemEdited())shortcutFilter=filterBuf.data();
                if(!shortcutFilter.empty()){
                    ImGui::SameLine();
                    if(button({"清空","Clear"}))shortcutFilter.clear();
                }
            }
            ImGui::Spacing();
            struct Shortcut{const char* key;Label caption;};
            constexpr Shortcut items[]={
                {"toggle",{"按住唤出 / 松开执行","Hold to open / release"}},
                {"hide",{"收起菜单","Close menu"}},
                {"renameLayer",{"重命名图层","Rename layer"}},
                {"convertSmartObject",{"转换为智能对象","Convert to smart object"}},
                {"selectAbove",{"单选上一个图层","Select previous layer"}},
                {"selectBelow",{"单选下一个图层","Select next layer"}},
                {"extendAbove",{"向上扩展多选","Extend selection up"}},
                {"extendBelow",{"向下扩展多选","Extend selection down"}},
                {"moveToTop",{"移到顶部","Move to top"}},
                {"moveToBottom",{"移到底部","Move to bottom"}},
                {"select",{"选择组内图层","Select layers in group"}},
                {"collapseGroups",{"折叠 / 展开所在组","Collapse / expand groups"}},
                {"color",{"橙色图层标签","Orange layer label"}},
                {"copyStyle",{"复制图层样式","Copy layer style"}},
                {"pasteStyle",{"粘贴样式 / 填充","Paste style / fill"}},
                {"editStyle",{"打开图层样式","Open layer style"}},
                {"copyShapeFill",{"复制填充/文字样式","Copy fill / text style"}},
                {"cutMove",{"剪切移动图层","Cut and move layers"}},
            };
            auto lowerAscii=[](std::string v){
                for(char& ch:v)if(ch>='A' && ch<='Z')ch=char(ch-'A'+'a');
                return v;
            };
            const std::string needle=lowerAscii(shortcutFilter);
            std::string capsFilter=needle;
            capsFilter.erase(std::remove(capsFilter.begin(),capsFilter.end(),' '),capsFilter.end());
            const bool showCaps=std::string_view("切换大小写 shift+capslock ctrl+alt+capslock togglecapslock").find(capsFilter)!=std::string_view::npos;
            if(showCaps && text(field("shortcut_prefix"))=="capslock"){
                line(t({"切换大小写    Shift+CapsLock    /    Ctrl+Alt+CapsLock",
                        "Toggle Caps Lock    Shift+CapsLock    /    Ctrl+Alt+CapsLock"}),MenuTextRole::Control);
                line(t({"松开 CapsLock 时切换大小写。按住 Shift+CapsLock 再按 W 或 S 可扩展图层多选，大小写保持不变。",
                        "Release CapsLock to toggle. Hold Shift+CapsLock and press W or S to extend selection without toggling."}),MenuTextRole::Secondary);
                ImGui::Spacing();
            }
            std::vector<const Shortcut*> visibleItems;
            visibleItems.reserve(std::size(items));
            for(const auto& item:items){
                if(needle.empty()){visibleItems.push_back(&item);continue;}
                const auto val=lowerAscii(text(field((std::string("shortcuts.")+item.key).c_str(),item.key)));
                const auto zh=lowerAscii(item.caption.chinese);
                const auto en=lowerAscii(item.caption.english);
                const auto k=lowerAscii(item.key);
                if(zh.find(needle)!=std::string::npos || en.find(needle)!=std::string::npos ||
                   k.find(needle)!=std::string::npos || val.find(needle)!=std::string::npos)
                    visibleItems.push_back(&item);
            }
            if(visibleItems.empty()){
                if(!showCaps)
                    line(t({"未找到匹配的快捷键","No matching shortcuts"}),MenuTextRole::Secondary);
            }else if(ImGui::GetContentRegionAvail().x>=790*scale){
                if(ImGui::BeginTable("##shortcuts-grid",4,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_BordersInnerH)){
                    ImGui::TableSetupColumn("lbl-l",ImGuiTableColumnFlags_WidthStretch,1.0f);
                    ImGui::TableSetupColumn("in-l",ImGuiTableColumnFlags_WidthFixed,238*scale);
                    ImGui::TableSetupColumn("lbl-r",ImGuiTableColumnFlags_WidthStretch,1.0f);
                    ImGui::TableSetupColumn("in-r",ImGuiTableColumnFlags_WidthFixed,238*scale);
                    for(size_t i=0;i<visibleItems.size();i+=2){
                        ImGui::TableNextRow();
                        for(size_t side=0;side<2 && i+side<visibleItems.size();++side){
                            const auto& item=*visibleItems[i+side];
                            ImGui::TableSetColumnIndex(int(side*2));
                            ImGui::AlignTextToFramePadding();
                            line(t(item.caption),MenuTextRole::Control);
                            ImGui::TableSetColumnIndex(int(side*2+1));
                            editShortcut((std::string("shortcuts.")+item.key).c_str(),item.key);
                            if(checked && !draft.empty())shortcutRowIssue(item.key);
                        }
                    }
                    ImGui::EndTable();
                }
            }else{
                if(ImGui::BeginTable("##shortcuts-list",2,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_BordersInnerH)){
                    ImGui::TableSetupColumn("lbl",ImGuiTableColumnFlags_WidthStretch,1.f);
                    ImGui::TableSetupColumn("in",ImGuiTableColumnFlags_WidthFixed,245*scale);
                    for(const auto* itemPtr:visibleItems){
                        const auto& item=*itemPtr;
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::AlignTextToFramePadding();
                        line(t(item.caption),MenuTextRole::Control);
                        ImGui::TableSetColumnIndex(1);
                        editShortcut((std::string("shortcuts.")+item.key).c_str(),item.key);
                        if(checked && !draft.empty())shortcutRowIssue(item.key);
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndDisabled();
        }else{
            if(!draft.empty()){
                save=canSave?primaryButton({"保存","Save"},true):button({"保存","Save"},false);
                ImGui::SameLine();
                if(button({"取消","Cancel"},editingAllowed)){
                    draft.clear();
                    checkedShortcuts=requestedShortcuts=Json{};
                }
                ImGui::Spacing();
            }
            ImGui::BeginDisabled(!connected() || !editingAllowed);
            extensionCard("##card-behavior-core",{"功能开关","Toggles"},
                t({"点击即生效","Applies immediately"}),false,{"",""},
                [&]{
                    if(ImGui::BeginTable("##beh-core",2,ImGuiTableFlags_SizingStretchSame)){
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);compactSwitchCell("enabled",{"操作菜单与快捷键","Menu & shortcuts"});
                        ImGui::TableSetColumnIndex(1);compactSwitchCell("ime_hook",{"输入法防干扰","IME hook"});
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);compactSwitchCell("remote_compatibility",{"远程操作兼容","Remote compatibility"});
                        ImGui::TableSetColumnIndex(1);compactSwitchCell("shortcut_corner_tip",{"组合键角落提示","Combo key corner tip"});
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);compactSwitchCell("right_click_hide",{"在菜单内右键收起","Right-click to dismiss"});
                        ImGui::TableSetColumnIndex(1);compactSwitchCell("open_control_on_start",{"启动时打开后台管理","Open manager on launch"});
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);compactSwitchCell("auto_restore_tab_chrome",{"Tab 漏键自动勾选选项/工具","Auto-check Options & Tools"});
                        ImGui::EndTable();
                    }
                });
            recoveryCard();
            extensionCard("##card-advanced",{"显示与高级","Display & Advanced"},
                t({"修改后点保存","Save after editing"}),!draft.empty(),{"",""},
                [&]{
                    line(t({"菜单渲染","Menu rendering"}),MenuTextRole::Control);
                    const Label modes[]={{"CPU","CPU"},{"自动","Automatic"},{"GPU","GPU"}};
                    const char* values[]={"cpu","auto","gpu"};
                    const auto& mode=field("render_mode");
                    int selectedMode=mode=="gpu"?2:mode=="auto"?1:0;
                    if(tabs("##render",modes,selectedMode))draft["render_mode"]=values[selectedMode];
                    edit("gradient_layer_tint",{"渐变图层高亮颜色","Gradient layer highlight"});
                    edit("update_url",{"更新清单 HTTPS 地址","HTTPS update manifest address"});
                    if(ImGui::BeginTable("##menu-dims",2,ImGuiTableFlags_SizingStretchSame)){
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        editNumber("menu_width",{"菜单宽度","Menu width"},360,300,1200);
                        ImGui::TableSetColumnIndex(1);
                        editNumber("menu_height",{"菜单高度","Menu height"},300,240,1000);
                        ImGui::EndTable();
                    }
                });
            extensionCard("##card-com",{"Photoshop 默认版本 (COM)","Default Photoshop (COM)"},
                comDefaultName.empty()?std::string(t({"读取中","Loading"})):comDefaultName,false,{"",""},
                [&]{ com(); });
            ImGui::EndDisabled();
        }
        if(save && !draft.empty() && canAct() && shortcutDraftAllowsSave(shortcutDraft()))
            submit("settings.patch",{{"settings",draft}});
    }
    void packages(){
        if(button({"导入离线包","Import offline package"},canAct())){
            const auto path=chooseFile(owner,false,L"zip",nullptr);
            if(!path.empty()){
                packageToken.clear();packageDescription.clear();packageKind=uxp()?"uxp":"plugins";
                submit("package.preview",{{"kind",packageKind},{"path",path}});
            }
        }
        if(button({"安装已核验的包","Install verified package"},canAct() && idle() && !packageToken.empty())){
            submit(packageKind=="uxp"?"uxp.install":"plugin.install",{{"token",packageToken},{"photoshop_exe",photoshopPath}});
            packageToken.clear();packageDescription.clear();
        }
        if(button({"导出安装包","Export package"},canAct())){
            const auto path=chooseFile(owner,true,L"zip",L"PhotoshopMenu.zip");
            if(!path.empty())submit("package.export",{{"kind",uxp()?"uxp":"plugins"},{"path",path}});
        }
        action({"检查脚本更新","Check script updates"},"plugin.check",!uxp() && !s({"settings","update_url"}).empty());
        if(button({"下载并预览","Download and preview"},canAct() && !uxp())){
            packageToken.clear();packageDescription.clear();packageKind="plugins";submit("plugin.download");
        }
        fieldLine({"内置版本","Bundled version"},s({"uxp","bundled_version"}));
        fieldLine({"已安装版本","Installed version"},s({"uxp","version"}));
        line(packageDescription);
    }
    void com(){
        fieldLine({"当前默认版本","Current default"},comDefaultName,MenuTextRole::Control);
        if(!comDefaultPath.empty())line(comDefaultPath,MenuTextRole::Secondary);
        choose("##com-versions",comVersions,comId);
        action({"刷新","Refresh"},"photoshop.com.status");
        ImGui::SameLine();
        action({"设为默认","Set as default"},"photoshop.com.switch",idle() && !comId.empty(),{{"id",comId}});
        ImGui::SameLine();
        action({"恢复原设置","Restore original default"},"photoshop.com.restore",idle() && comCanRestore);
        if(!comDetails.empty()){
            if(button(showComDetails?Label{"收起详情","Hide details"}:Label{"查看详情","Show details"}))
                showComDetails=!showComDetails;
            if(showComDetails)report("##com-report",comDetails);
        }
    }
    static Label updateStatus(const std::string& phase){
        if(phase=="checking")return {"正在检查","Checking"};
        if(phase=="downloading")return {"正在下载","Downloading"};
        if(phase=="available")return {"有可用更新","Update available"};
        if(phase=="ready")return {"已下载并核验","Downloaded and verified"};
        if(phase=="current")return {"已是最新版本","Up to date"};
        if(phase=="installing")return {"正在退出后台以安装更新","Closing service to install update"};
        if(phase=="completed")return {"更新完成","Update complete"};
        if(phase=="rolled-back")return {"已回退上次更新","Update rolled back"};
        if(phase=="error")return {"更新未完成","Update incomplete"};
        return {"等待检查","Ready to check"};
    }
    void updates(){
        const auto phase=s({"application_update","phase"});
        const bool updating=phase=="checking" || phase=="downloading" || phase=="installing";
        const bool supported=flag({"application_update","supported"});
        const auto available=s({"application_update","available_version"});
        const auto release=s({"application_update","release","version"});
        const auto stagedVersion=s({"application_update","staged","version"});
        const bool staged=value({"application_update","staged","version"}).is_string() && !stagedVersion.empty();
        const auto current=s({"application_update","current"});
        const auto message=s({"application_update","message"});
        const auto error=s({"application_update","error"});
        std::string status=phase=="ready" && !staged?t({"需要重新下载","Download needed"}):
            message.empty()?t(updateStatus(phase)):message=="当前版本高于最新正式版"?
            t({"当前版本高于最新正式版","The current version is newer than the latest stable release"}):message;
        const auto& progress=value({"application_update","progress"});
        if(phase=="downloading" && progress.is_number_integer() && progress>=0 && progress<=100){
            status+="  "+progress.dump()+"%";
            const auto& speed=value({"application_update","speed_bps"});
            if(speed.is_number_integer() && speed.get<long long>()>0){
                const double bps=double(speed.get<long long>());
                char buf[32]{};
                if(bps>=1048576.0)std::snprintf(buf,sizeof(buf)," · %.1f MB/s",bps/1048576.0);
                else std::snprintf(buf,sizeof(buf)," · %.0f KB/s",bps/1024.0);
                status+=buf;
            }
        }
        const bool hasAvailable=flag({"application_update","available"});
        const bool autoCheck=flag({"application_update","auto_check"});

        extensionCard("##card-update",{"应用版本与更新","Application Updates"},status,phase=="error" || hasAvailable,
            {"检查并安装 GitHub 正式版本更新，更新期间保持 Photoshop 运行","Check and install official GitHub releases while Photoshop stays open."},
            [&]{
                if(ImGui::BeginTable("##upd-grid",2,ImGuiTableFlags_SizingStretchSame)){
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);fieldLine({"当前版本","Current version"},current.empty()?s({"version"}):current);
                    ImGui::TableSetColumnIndex(1);
                    if(!available.empty())fieldLine({"可更新至","Available"},available);
                    else if(!release.empty())fieldLine({"最新正式版","Latest release"},release);
                    if(staged){
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        if(staged)fieldLine({"待安装版本","Downloaded"},stagedVersion,MenuTextRole::Control);
                    }
                    ImGui::EndTable();
                }
                if(staged && !supported)line(t({"当前启动方式不支持安装更新。","Updates cannot be installed from this launch mode."}),MenuTextRole::Secondary);
                if(staged && !draft.empty())line(t({"安装前请保存或取消设置改动。","Save or cancel settings changes before installing."}),MenuTextRole::Secondary);
                if(error!=message)line(error,MenuTextRole::Secondary);
                ImGui::Spacing();
                if(staged || hasAvailable){
                    if(staged){
                        primaryAction({"安装并重启后台","Install & restart"},"application.update.install",
                            !updating && supported && staged && draft.empty() && idle() && !flag({"menu","visible"})
                            && !flag({"photoshop","uxp_recovery","active"}));
                        ImGui::SameLine();
                    }else{
                        primaryAction({"下载并校验","Download & verify"},"application.update.download",!updating && hasAvailable);
                        ImGui::SameLine();
                    }
                }
                if(!hasAvailable && !staged)
                    primaryAction({"检查应用更新","Check for updates"},"application.update.check",!updating);
                else
                    action({"重新检查","Recheck"},"application.update.check",!updating);
                ImGui::SameLine();
                action(autoCheck?Label{"自动检查：开","Auto-check: On"}:Label{"自动检查：关","Auto-check: Off"},
                    "application.update.auto",phase!="installing",{{"enabled",!autoCheck}});
            });

        const auto& notes=value({"application_update","release","notes"});
        if(release.empty() || !notes.is_string() || notes.get_ref<const std::string&>().empty()){
            releaseNotesVersion.clear();
            return;
        }
        const bool expanded=releaseNotesVersion==release;
        if(button(expanded?Label{"收起发行说明","Hide release notes"}:Label{"查看发行说明","Release notes"}))
            releaseNotesVersion=expanded?std::string{}:release;
        if(releaseNotesVersion==release)line(notes.get_ref<const std::string&>(),MenuTextRole::Secondary);
    }
    static int diagnosticCount(const Json& value,int maximum){
        return value.is_number_integer() && value>=0 && value<=maximum?value.get<int>():-1;
    }
    void updateDiagnosticClock(Clock::time_point now){
        diagnosticClock.observe(value({"diagnostics","phase"})=="collecting",
            diagnosticCount(value({"diagnostics","remaining_ms"}),30000),now);
    }
    static Label diagnosticStatus(const Json& phase,const Json& stage,bool partial){
        if(phase=="collecting"){
            if(stage=="prepare")return {"准备切回 Photoshop","Get ready to switch to Photoshop"};
            if(stage=="sampling")return {"正在采集按键与窗口状态","Collecting shortcut and window activity"};
            if(stage=="processing")return {"正在整理诊断报告","Preparing the diagnostic report"};
            if(stage=="uxp")return {"正在检查 UXP 安装与加载","Checking UXP installation and loading"};
            if(stage=="runtime")return {"正在检查运行状态和图层读取","Checking runtime and layer reads"};
            return {"正在准备只读诊断","Preparing read-only checks"};
        }
        if(phase=="completed")return partial?Label{"部分检测未完成，可导出已有报告","Some checks did not complete. Report available."}:
            Label{"诊断完成，可导出报告","Diagnostics complete. Report available."};
        if(phase=="failed")return {"诊断未完成，请查看运行日志","Diagnostics failed. Check the service log."};
        if(phase=="cancelled")return {"诊断已取消","Diagnostics cancelled"};
        return {"尚未采集诊断","No diagnostics collected"};
    }
    static Label diagnosticFinding(const Json& value){
        if(value=="uxp_loaded")return {"UXP 已连接","UXP is connected"};
        if(value=="uxp_files_missing")return {"未找到当前用户的 UXP 插件文件","UXP plugin files for this user were not found"};
        if(value=="uxp_registration_missing")return {"缺少插件加载登记，请保存并关闭 Photoshop 后修复",
            "Plugin registration is missing. Save and close Photoshop before repairing it."};
        if(value=="uxp_registration_disabled")return {"插件加载登记已禁用，可在插件管理中修复并启用",
            "Plugin registration is disabled. Repair and enable it in Plugins."};
        if(value=="uxp_registration_invalid")return {"插件加载登记异常，已保留原文件，请在插件管理中核对",
            "Plugin registration is invalid. Review it in Plugins. Existing files were retained."};
        if(value=="uxp_registration_outdated")return {"插件加载登记待同步，请保存并关闭 Photoshop 后修复",
            "Plugin registration needs updating. Save and close Photoshop before repairing it."};
        if(value=="uxp_current_host_logs_unavailable")return {"未取得本次 Photoshop 启动后的加载日志",
            "Plugin loading logs since the current Photoshop launch are unavailable"};
        if(value=="uxp_user_external_scan_not_observed")return {"本次启动日志未记录 External 目录扫描，加载原因待核对",
            "The launch log has no External folder scan entry. The loading cause remains unconfirmed."};
        return {"插件加载尚待核对，请查看报告","Plugin loading is unconfirmed. Review the report."};
    }
    void diagnostics(){
        healthAuditFullPanel();
        ImGui::Separator();
        ImGui::Spacing();
        line(t({"深度交互采样与只读诊断","Deep Interactive Sampling & Read-Only Diagnostics"}),MenuTextRole::Control);
        const Label scopes[]={{"综合检测","Full check"},{"菜单与快捷键","Menu and shortcuts"},{"UXP安装与加载","UXP installation and loading"},
            {"运行与图层读取","Runtime and layer reads"}};
        const char* scopeIds[]={"all","menu","uxp","runtime"};
        const auto& phase=value({"diagnostics","phase"});
        const auto& stage=value({"diagnostics","stage"});
        const bool collecting=phase=="collecting";
        const bool mayStart=!collecting && !flag({"stability","active"});
        ImGui::BeginDisabled(!mayStart || !canAct());
        tabs("##diagnostics-scope",scopes,diagnosticScope);
        ImGui::EndDisabled();

        const auto scope=collecting?s({"diagnostics","scope"}):std::string(scopeIds[diagnosticScope]);
        if((scope=="all" || scope=="menu") && (!collecting || stage=="prepare" || stage=="starting" || stage=="sampling")){
            line(t(collecting?Label{"切回 Photoshop，点击画布或图层列表，采集时依次按下方两个键。",
                "Switch to Photoshop and click the canvas or Layers panel. Press these keys in order during sampling."}:
                Label{"开始后有 5 秒切回 Photoshop。点击画布或图层列表，采集时依次按下方两个键。",
                "After starting, you have 5 seconds to switch to Photoshop. Click the canvas or Layers panel, then press these keys during sampling."}),
                MenuTextRole::Secondary);
            const auto trigger=::shortcut(s({"settings","shortcuts","toggle"}));
            if(!trigger.empty())line(trigger+"  /  F",MenuTextRole::Shortcut);
        }
        std::string summary=t(diagnosticStatus(phase,stage,flag({"diagnostics","partial"})));
        const int seconds=diagnosticClock.seconds(Clock::now());
        if(seconds>0)summary+="  "+std::to_string(seconds)+t({" 秒"," s"});
        line(summary,MenuTextRole::Control);
        if(collecting && stage=="sampling"){
            const int total=diagnosticCount(value({"diagnostics","samples_total"}),10);
            const int done=diagnosticCount(value({"diagnostics","samples_done"}),total);
            if(total>0 && done>=0)fieldLine({"采样","Samples"},std::to_string(done)+" / "+std::to_string(total),
                MenuTextRole::Secondary);
        }
        struct Component{const char* id;Label label;};
        const Component components[]={{"menu",scopes[1]},{"uxp",scopes[2]},{"runtime",scopes[3]},
            {"input",{"Hook 与输入保护","Hook and input protection"}}};
        const auto& states=value({"diagnostics","components"});
        for(const auto& component:components){
            const auto& result=valueAt(states,{component.id});
            if(result.is_string())fieldLine(component.label,t(result=="collecting"?Label{"检测中","Checking"}:
                result=="completed"?Label{"已完成","Completed"}:result=="failed"?Label{"未完成","Incomplete"}:
                Label{"待核对","Unconfirmed"}),MenuTextRole::Secondary);
        }
        const auto& findings=value({"diagnostics","findings"});
        if(findings.is_array())for(const auto& finding:findings)
            if(finding.is_string())line(t(diagnosticFinding(finding)),MenuTextRole::Secondary);
        if(flag({"input_diagnostics","integrity","mismatch"})){
            const auto msg=s({"input_diagnostics","integrity","message"});
            if(!msg.empty())line(msg,MenuTextRole::Control);
            if(!flag({"input_diagnostics","integrity","elevated_photoshop"}))
                action({"通过桌面重新启动后台","Restart via Desktop"},"service.restart.desktop");
        } else if(flag({"input_diagnostics","hook_blocked"})){
            line(t({"快捷键通道被系统阻止，请检查权限并通过桌面重启后台。","Shortcut hook is blocked by Windows; restart from desktop."}),MenuTextRole::Control);
            action({"通过桌面重新启动后台","Restart via Desktop"},"service.restart.desktop");
        }
        if(flag({"input_diagnostics","slow_external_hook","active"})){
            const auto slowMsg=s({"input_diagnostics","slow_external_hook","message"});
            if(!slowMsg.empty())line(slowMsg,MenuTextRole::Control);
            line(t({"排查建议：逐个退出输入法以外的常驻工具（远程控制、截图、键鼠驱动、宏工具、游戏覆盖层），对照提示是否消失。",
                "Tip: Exit non-IME resident tools one by one (remote control, screenshot, input drivers, macro tools, overlays) and check whether the warning clears."}),
                MenuTextRole::Secondary);
        }
        const auto& hookHealth=value({"input_diagnostics","health"});
        if(hookHealth.is_object() && hookHealth.contains("hook_thread_gap_ms")){
            const auto hookGap=text(valueAt(hookHealth,{"hook_thread_gap_ms"}));
            const auto ctrlGap=hookHealth.contains("control_thread_gap_ms")?text(valueAt(hookHealth,{"control_thread_gap_ms"})):"-";
            std::string gapText=hookGap+" ms / "+ctrlGap+" ms";
            if(hookHealth.contains("hook_gap_in_next_ms") && hookHealth.contains("hook_gap_other_ms")){
                gapText+=" (next "+text(valueAt(hookHealth,{"hook_gap_in_next_ms"}))+" / other "+text(valueAt(hookHealth,{"hook_gap_other_ms"}))+")";
            }
            fieldLine({"钩子 / 控制线程间隔","Hook / Control thread gap"},gapText,MenuTextRole::Secondary);
            if(hookHealth.contains("power_throttling_disabled"))
                fieldLine({"电源节流保护","Power throttling off"},
                    t(flag({"input_diagnostics","health","power_throttling_disabled"})?Label{"已关闭节能节流","Disabled"}:Label{"未关闭","Active"}),
                    MenuTextRole::Secondary);
        }
        if(value({"input_diagnostics","second_channel_attached"}).is_boolean())
            fieldLine({"PS 第二通道","PS second channel"},
                t(flag({"input_diagnostics","second_channel_attached"})?Label{"已附着（只观察）","Attached (observe-only)"}:Label{"未附着","Unavailable"}),
                MenuTextRole::Secondary);
        const auto& lastMissed=value({"input_diagnostics","last_missed_in_ps"});
        if(lastMissed.is_object())
            fieldLine({"最近 PS 内漏键","Last PS missed Caps"},
                text(valueAt(lastMissed,{"window_class"}))+" · PID "+text(valueAt(lastMissed,{"pid"})),MenuTextRole::Secondary);
        const auto& lastDeaf=value({"input_diagnostics","last_deaf"});
        if(lastDeaf.is_object())
            fieldLine({"最近 Hook 失聪","Last hook deafness"},
                "L"+text(valueAt(lastDeaf,{"level"}))+" · "+text(valueAt(lastDeaf,{"duration_ms"}))+" ms",MenuTextRole::Secondary);
        const auto& lastRec=value({"input_diagnostics","last_reconciled"});
        if(lastRec.is_object())
            fieldLine({"最近键态自愈","Last key reconcile"},
                text(valueAt(lastRec,{"reason"}))+" · "+text(valueAt(lastRec,{"count"})),MenuTextRole::Secondary);

        action({"开始只读诊断","Run read-only diagnostics"},"diagnostics.start",mayStart,{{"scope",scopeIds[diagnosticScope]}});
        exportReport({"导出统一报告","Export diagnostics report"},"diagnostics.export",flag({"diagnostics","ready"}));
        exportReport({"导出自检报告","Export health report"},"version.health.export",flag({"version_health","ready"}));
        if(flag({"version_health","attention"}) && !flag({"version_health","acknowledged"}))
            action({"标为已读","Mark as read"},"version.health.acknowledge");
        if(button(showDiagnosticDetails?Label{"收起诊断详情","Hide diagnostic details"}:
            Label{"诊断详情","Diagnostic details"}))showDiagnosticDetails=!showDiagnosticDetails;
        if(showDiagnosticDetails)report("##diagnostic-report",details({"diagnostics","input_diagnostics","version_health"}));
    }
    void stability(){
        const Label profiles[]={{"标准：3轮，24次新增图层","Standard: 3 rounds, 24 new layers"},
            {"持续：10轮，80次新增图层","Extended: 10 rounds, 80 new layers"}};
        tabs("##stability-profile",profiles,testProfile);
        action({"开始测试","Start tests"},"stability.start",idle() && !flag({"stability","active"}),{{"profile",testProfile?"extended":"standard"}});
        action({"停止后续测试","Stop further tests"},"stability.stop",flag({"stability","active"}));
        action({"清理测试文档","Clean up test documents"},"stability.cleanup",flag({"stability","cleanup_available"}));
        exportReport({"导出测试报告","Export stability report"},"stability.export");
        line(t({"使用临时文档测试菜单和图层操作。测试期间请勿操作 Photoshop。",
            "The tests use temporary documents. Leave Photoshop idle while they run."}),MenuTextRole::Secondary);
        report("##stability-report",details({"stability"}));
    }
    void tasks(){
        Rows rows;
        const auto& tasks=value({"tasks","items"});
        if(tasks.is_array())for(const auto& task:tasks){
            const auto id=text(valueAt(task,{"id"}));
            if(!id.empty())rows.emplace_back(text(valueAt(task,{"label"}))+"  "+text(valueAt(task,{"state_label"})),id);
        }
        if(rows.empty())taskId.clear();
        else if(taskId.empty())taskId=rows.front().second;
        choose("##task-list",rows,taskId);
        const Json* selected=nullptr;
        if(tasks.is_array())for(const auto& task:tasks)if(valueAt(task,{"id"})==taskId){selected=&task;break;}
        action({"取消任务","Cancel task"},"tasks.cancel",selected && canCancelTask(*selected),{{"id",taskId}});
        uxpRecovery();
        exportReport({"导出任务诊断","Export task diagnostics"},"tasks.list");
        if(selected && button(showTaskRaw?Label{"任务详情","Task details"}:Label{"原始记录","Raw record"}))showTaskRaw=!showTaskRaw;
        auto content=s({"tasks","persistence_error"});
        if(!content.empty())content+="\n";
        if(selected)content+=showTaskRaw?selected->dump(2):taskReport(*selected,isEnglish);
        else content+=rows.empty()?t({"尚无任务记录。","No task history."}):t({"请选择任务","Select a task"});
        report("##task-report",content);
    }
    void logs(){
        action({"刷新日志","Refresh logs"},"logs.read");
        report("##log-report",logText);
    }
public:
    explicit Panel(HWND window,DWORD parent):owner(window),backendPid(parent),pipe(parent){}
    void showUpdates(){group=3;tab=0;}
    bool recordShortcutMessage(const MSG& event){
        auto& recorder=shortcutRecorder;
        if(!recorder.active())return false;
        if(event.hwnd!=owner || page()!=Page::Shortcuts || GetForegroundWindow()!=owner ||
           !canAct() || !IsWindowVisible(owner) || IsIconic(owner)){
            if(event.hwnd==owner)recorder.clear();
            return false;
        }
        const UINT msg=event.message;
        if(msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_MBUTTONDOWN){
            recorder.clear();
            // Cancel the pending capture before any other click is processed.
            return true;
        }
        bool used=false;
        if(msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN || msg==WM_KEYUP || msg==WM_SYSKEYUP){
            const bool down=msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN;
            used=recorder.key(int(event.wParam),down,down && (event.lParam&(1LL<<30)));
        }else if(msg==WM_XBUTTONDOWN || msg==WM_XBUTTONUP)
            used=recorder.key(GET_XBUTTON_WPARAM(event.wParam)==XBUTTON1?VK_XBUTTON1:VK_XBUTTON2,msg==WM_XBUTTONDOWN);
        if(!recorder.candidate.empty()){
            if(recorder.field=="shortcut_prefix")applyRolePrefix(recorder.candidate);
            else{
                draft[recorder.field]=recorder.candidate;
                shortcutCheckAfter=Clock::now()+std::chrono::milliseconds(50);
            }
            recorder.clear();
        }
        return used;
    }
    bool tick(bool visible){
        bool changed=false;
        if(!shortcutRecorder.field.empty() && (!visible || page()!=Page::Shortcuts || GetForegroundWindow()!=owner)){
            shortcutRecorder.clear();changed=true;
        }
        const auto response=pipe.poll();
        if(!response.is_null()){handle(response);changed=true;}
        if(pipe.failed && !reportedTransportFailure){
            reportedTransportFailure=true;
            if(expectingDisconnect){
                PostMessageW(owner,WM_CLOSE,0,0);
                return false;
            }
            notice=t({"后台连接已断开，请核对操作结果后重新打开管理窗口。",
                      "The service connection closed. Verify the result before reopening management."});
            return true;
        }
        if(!pending.empty() && Clock::now()-sent>std::chrono::seconds(52) && !slow){
            slow=true;
            notice=t({"仍在等候结果，请勿重复执行。","Still waiting for the result. Avoid repeating the action."});
            return true;
        }
        if(pending.empty())slow=false;
        const auto now=Clock::now();
        if(visible && page()==Page::Diagnostics){
            const int seconds=diagnosticClock.seconds(now);
            if(seconds!=lastDiagnosticSeconds){
                changed=true;
                lastDiagnosticSeconds=seconds;
            }
        }
        if(visible && !pipe.failed && pending.empty()){
            if(!queuedAction.empty()){
                const std::string act=std::move(queuedAction);
                const Json args=std::move(queuedArgs);
                queuedAction.clear();queuedArgs=Json::object();
                submit(act.c_str(),args);
                changed=true;
            }else if(now>=refresh)submit("status");
            else if(connected() && page()==Page::Settings && !comLoaded){
                comLoaded=true;
                submit("photoshop.com.status");
                changed=true;
            }else if(connected() && page()==Page::Logs && !logsLoaded){
                logsLoaded=true;
                submit("logs.read");
                changed=true;
            }else if(now>=shortcutCheckAfter){
                const auto shortcuts=shortcutDraft();
                if(!shortcuts.is_null() && shortcuts!=checkedShortcuts && shortcuts!=requestedShortcuts){
                    requestedShortcuts=shortcuts;
                    auto payload=shortcuts;
                    payload.erase("_prefix");
                    submit(shortcutCheckAction,{{"shortcuts",payload},{"shortcut_prefix",field("shortcut_prefix")}});
                    changed=true;
                }
            }
        }
        return changed;
    }
    std::string currentTheme()const{return s({"photoshop","ui_theme"});}
    std::string fontSize()const{return s({"photoshop","ui_font_size"});}
    void render(ImVec2 size,float dpi){
        scale=dpi;
        ImGui::SetNextWindowPos({0,0});
        ImGui::SetNextWindowSize(size);
        MenuControls::PanelStyle controls(scale);
        ImGui::Begin("##manager",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar);
        if(tabs("##manager-groups",groups,group,true))tab=0;
        const char* languageButton=isEnglish?"中文":"EN";
        const std::string version=s({"version"});
        const std::string verLabel=version.empty()?std::string{}:("v"+version);
        {
            const auto& style=ImGui::GetStyle();
            const float langW=ImGui::CalcTextSize(languageButton).x+2*style.FramePadding.x;
            const float verW=verLabel.empty()?0.f:(ImGui::CalcTextSize(verLabel.c_str()).x+2*style.FramePadding.x+style.ItemSpacing.x);
            const float rightTotal=langW+verW;
            const float targetX=ImGui::GetWindowContentRegionMax().x-rightTotal;
            if(targetX>ImGui::GetItemRectMax().x-ImGui::GetWindowPos().x+style.ItemSpacing.x)
                ImGui::SameLine(targetX);
            else ImGui::SameLine();
            if(!verLabel.empty()){
                navigation({verLabel.c_str(),verLabel.c_str()},3,0);
                ImGui::SameLine();
            }
            action({languageButton,languageButton},"language.set",draft.empty(),{{"language",isEnglish?"zh-CN":"en"}});
        }
        if(group==4)tabs("##manager-logs",logTabs,tab);
        float footer=0;
        if(!notice.empty()){
            MenuTextStyle typography(MenuTextRole::Secondary);
            footer=ImGui::CalcTextSize(notice.c_str(),nullptr,false,ImGui::GetContentRegionAvail().x).y+ImGui::GetStyle().ItemSpacing.y;
        }
        const auto selected=page();
        ImGui::PushID(int(selected));
        ImGui::BeginChild("##management-page",{0,footer>0?-footer:0},ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
        switch(selected){
        case Page::Overview: overview();break;
        case Page::Shortcuts:case Page::Settings: settings(selected);break;
        case Page::Updates: updates();break;
        case Page::Logs: logs();break;
        case Page::Diagnostics: diagnostics();break;
        case Page::Tasks: tasks();break;
        case Page::Stability: stability();break;
        }
        ImGui::EndChild();
        ImGui::PopID();
        line(notice,MenuTextRole::Secondary);
        ImGui::End();
    }
};
} // namespace ManagerPanel
