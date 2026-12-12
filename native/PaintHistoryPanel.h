#pragma once

namespace PaintHistory {
static constexpr size_t maxRecent=20;
static std::filesystem::path path;
static std::filesystem::path loadedPath;
static std::filesystem::file_time_type loadedMtime{};
static ULONGLONG lastCheckMs=0;
static bool loadedOnce=false;
static Json items;
static uint64_t revision=0;
static void replaceItems(Json next){
    if(items!=next){items=std::move(next);++revision;}
}
static std::string feedback;
static bool feedbackError=false;

static std::string model(const Json& paint) {
    const auto& color=paint.at("kind")=="solid"?paint:paint.at("stops").at(0);
    return color.contains("native")?color.at("native").at("model").get<std::string>():"rgb";
}
static Json portable(Json paint) {
    paint.erase("enabled");paint.erase("width");
    if(paint.contains("stops"))for(auto& node:paint.at("stops"))node.erase("origin");
    return paint;
}
static bool valid(const Json& p) {
    try {
        if(!p.is_object())return false;
        const auto kind=p.at("kind");
        if(kind!="solid" && kind!="gradient")return false;
        const auto space=model(p);
        const auto color=[&](const Json& node){
            if(space=="rgb")return node.at("rgb").is_array() && node.at("rgb").size()==3 &&
                std::all_of(node.at("rgb").begin(),node.at("rgb").end(),[](const Json& n){return n.is_number() && n>=0 && n<=255;});
            const auto& c=node.at("native");const auto& v=c.at("values");
            const size_t count=space=="gray"?1:space=="lab"?3:space=="cmyk"?4:0;
            if(!count || c.at("model")!=space || !v.is_array() || v.size()!=count)return false;
            for(size_t i=0;i<count;++i){
                const bool chroma=space=="lab" && i>0;
                if(!v[i].is_number() || v[i]<(chroma?-128:0) || v[i]>(chroma?127:100))return false;
            }
            return true;
        };
        if(kind=="solid")return color(p);
        for(const char* lane:{"stops","opacity_stops"}){
            if(!p.contains(lane) && std::string_view(lane)=="opacity_stops")continue;
            const auto& nodes=p.at(lane);
            if(!nodes.is_array() || nodes.empty() || nodes.size()>32)return false;
            int last=-1;
            for(const auto& n:nodes){
                if(!n.at("location").is_number_integer() || n.at("location")<std::max(last,0) || n.at("location")>4096)return false;
                last=n.at("location");
                if(n.contains("midpoint") && (!n.at("midpoint").is_number_integer() || n.at("midpoint")<0 || n.at("midpoint")>100))return false;
                if(std::string_view(lane)=="stops"){if(!color(n))return false;}
                else if(!n.at("opacity").is_number() || n.at("opacity")<0 || n.at("opacity")>100)return false;
                if(p.contains("options") && !n.contains("midpoint"))return false;
            }
        }
        if(p.at("method")!="classic" && p.at("method")!="perceptual" && p.at("method")!="linear")return false;
        if(p.contains("options")){
            if(!p.contains("opacity_stops"))return false;
            const auto& opts=p.at("options");
            if(!opts.is_object())return false;
            for(const auto& [key,v]:opts.items()){
                if(key=="style"){if(v!="linear" && v!="angle" && v!="radial" && v!="reflected" && v!="diamond")return false;}
                else if(key=="align" || key=="dither" || key=="reverse"){if(!v.is_boolean())return false;}
                else if(!v.is_number())return false;
            }
        }
        return true;
    }catch(const Json::exception&){return false;}
}
static bool compatible(const Json& row,const Json& target){
    return valid(row) && row.at("kind")==target.at("kind") && model(row)==model(target);
}
static Json adapt(const Json& row,const Json& target){
    Json out=row;out["enabled"]=true;
    if(target.contains("width"))out["width"]=target.at("width");
    if(target.contains("options")){
        out["options"]=target.at("options");
        if(row.contains("options"))for(auto& [key,value]:out["options"].items())
            if(row.at("options").contains(key))value=row.at("options").at(key);
    }else out.erase("options");
    if(target.contains("opacity_stops") || target.contains("options")){
        if(!out.contains("opacity_stops"))out["opacity_stops"]=Json::array({
            Json{{"location",0},{"midpoint",50},{"opacity",100}},Json{{"location",4096},{"midpoint",50},{"opacity",100}}});
        for(const char* lane:{"stops","opacity_stops"})for(auto& node:out[lane])if(!node.contains("midpoint"))node["midpoint"]=50;
    }else out.erase("opacity_stops");
    return out;
}
static bool load(Json& data){
    data=Json::object();
    if(path.empty())return false;
    std::error_code ec;
    if(!std::filesystem::exists(path,ec))return !ec;
    if(std::filesystem::file_size(path,ec)>2*1024*1024 || ec)return false;
    std::ifstream file(path,std::ios::binary);
    if(!file)return false;
    data=Json::parse(file,nullptr,false);
    if(!data.is_object())return false;
    for(auto& [key,rows]:data.items())if(!rows.is_array() || rows.size()>32)return false;
    return true;
}
static bool save(const Json& value,bool pinned,bool remove=false){
    if(path.empty() || !valid(value)){
        std::cerr<<"PaintHistory::save invalid empty="<<path.empty()<<" valid="<<valid(value)<<std::endl;
        return false;
    }
    const auto lock=CreateFileW((path.wstring()+L".lock").c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(lock==INVALID_HANDLE_VALUE){
        std::cerr<<"PaintHistory::save lock failed win32="<<GetLastError()<<" path="<<path.u8string()<<std::endl;
        return false;
    }
    struct Guard {HANDLE file;~Guard(){CloseHandle(file);}} guard{lock};
    Json data;
    if(!load(data)){
        std::cerr<<"PaintHistory::save load failed path="<<path.u8string()<<std::endl;
        return false;
    }
    const auto key=value.at("kind").get<std::string>()+(pinned?"-saved":"-recent");
    auto& rows=data[key];if(rows.is_null())rows=Json::array();
    auto entry=portable(value);
    if(!remove && !rows.empty() && rows.front()==entry){replaceItems(std::move(data));return true;}
    auto prev=std::find(rows.begin(),rows.end(),entry);
    if(prev!=rows.end())rows.erase(prev);
    if(!remove){
        if(pinned && rows.size()>=32){
            std::cerr<<"PaintHistory::save pinned limit reached"<<std::endl;
            return false;
        }
        rows.insert(rows.begin(),std::move(entry));
    }
    while(!pinned && rows.size()>maxRecent)rows.erase(rows.end()-1);
    const auto tmp=path.wstring()+L".tmp";
    {std::ofstream stream(std::filesystem::path(tmp),std::ios::binary|std::ios::trunc);stream<<data.dump();stream.close();if(!stream){
        std::cerr<<"PaintHistory::save tmp write failed win32="<<GetLastError()<<std::endl;
        return false;
    }}
    // Windows readers can briefly hold the old file without FILE_SHARE_DELETE.
    for(unsigned attempt=0;!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);++attempt){
        const DWORD error=GetLastError();
        const bool locked=error==ERROR_SHARING_VIOLATION || error==ERROR_LOCK_VIOLATION || error==ERROR_ACCESS_DENIED;
        if(attempt==5 || !locked){
            std::cerr<<"Could not replace paint history (Win32 "<<error<<")"<<std::endl;
            return false;
        }
        Sleep(5);
    }
    replaceItems(std::move(data));
    loadedPath=path;loadedOnce=true;lastCheckMs=GetTickCount64();
    {std::error_code ec;if(std::filesystem::exists(path,ec))loadedMtime=std::filesystem::last_write_time(path,ec);}
    return true;
}
static void ensureLoaded(){
    if(path.empty()){replaceItems(Json::object());loadedOnce=false;loadedPath.clear();return;}
    const ULONGLONG now=GetTickCount64();
    if(loadedOnce && loadedPath==path && now-lastCheckMs<500)return;
    lastCheckMs=now;
    std::error_code ec;
    const bool exists=std::filesystem::exists(path,ec);
    if(ec)return;
    const auto mtime=exists?std::filesystem::last_write_time(path,ec):std::filesystem::file_time_type{};
    if(loadedOnce && loadedPath==path && !ec && mtime==loadedMtime)return;
    Json next;
    if(load(next)){replaceItems(std::move(next));loadedPath=path;loadedMtime=mtime;loadedOnce=true;}
    else if(!loadedOnce){replaceItems(Json::object());loadedPath=path;loadedOnce=true;}
}
static const char* gradientType(const std::string& style){
    if(style=="linear")return "线性";
    if(style=="radial")return "径向";
    if(style=="angle")return "角度";
    if(style=="reflected")return "对称";
    if(style=="diamond")return "菱形";
    return "渐变";
}
static float inlineHeight(int rows,float tileHeight,float scale){
    const float gap=3.f*scale;
    return rows*tileHeight*scale+std::max(0,rows-1)*gap;
}
using RampSampler=ImU32(*)(const Json&,const Json&,float,const std::string&);
static constexpr int samples=20;
struct StripEntry {
    Json row;
    bool pinned;
    std::array<ImU32,samples+1> colors{};
};
// Samples depend on the stored paint, not on cursor motion, tile size or DPI.
static const std::vector<StripEntry>& stripEntries(const Json& paint,RampSampler sampleRamp){
    static uint64_t cachedRevision=0;
    static std::string cachedKind,cachedModel;
    static RampSampler cachedSampler=nullptr;
    static std::vector<StripEntry> entries;
    const auto& kind=paint.at("kind").get_ref<const std::string&>();
    static const std::vector<StripEntry> emptyEntries;
    if(kind!="solid" && (kind!="gradient" || !paint.contains("stops") ||
       !paint.at("stops").is_array() || paint.at("stops").empty()))return emptyEntries;
    const auto space=model(paint);
    if(cachedRevision==revision && cachedKind==kind && cachedModel==space && cachedSampler==sampleRamp)
        return entries;
    entries.clear();
    entries.reserve(maxRecent);
    for(bool pinned:{true,false}){
        const auto key=kind+(pinned?"-saved":"-recent");
        if(!items.is_object() || !items.contains(key))continue;
        for(const auto& row:items.at(key)){
            if(entries.size()>=maxRecent)break;
            if(!compatible(row,paint) || std::any_of(entries.begin(),entries.end(),
                [&](const StripEntry& e){return e.row==row;}))continue;
            entries.push_back({row,pinned});
            if(space!="rgb" || kind!="gradient")continue;
            const auto& stops=row.at("stops");
            const Json empty=Json::array();
            const auto& opacity=row.contains("opacity_stops")?row.at("opacity_stops"):empty;
            const auto method=row.at("method").get<std::string>();
            const bool reverse=row.contains("options") && row.at("options").value("reverse",false);
            for(int i=0;i<=samples;++i){
                const float pos=i*4096.f/samples;
                entries.back().colors[i]=sampleRamp(stops,opacity,reverse?4096.f-pos:pos,method);
            }
        }
    }
    cachedRevision=revision;cachedKind=kind;cachedModel=space;cachedSampler=sampleRamp;
    return entries;
}
static bool drawInlineStrip(Json& paint,float scale,RampSampler sampleRamp,
                            int columns,int maxRows,float tileLogicalHeight,const ImRect* surface=nullptr,bool docked=false){
    ensureLoaded();
    const float width=std::max(1.f,ImGui::GetContentRegionAvail().x);
    const float gap=3.f*scale,tileH=tileLogicalHeight*scale;
    const int cols=std::max(1,columns);
    const int rows=std::max(1,maxRows);
    const int capacity=std::min(int(maxRecent),cols*rows);
    const float totalHeight=inlineHeight(rows,tileLogicalHeight,scale);
    const float tileW=std::max(4.f,std::floor((width-(cols-1)*gap)/cols));
    const auto origin=ImGui::GetCursorScreenPos();
    const auto& kind=paint.at("kind").get_ref<const std::string&>();
    const auto& entries=stripEntries(paint,sampleRamp);
    const int count=std::min(capacity,int(entries.size()));

    bool picked=false;
    Json pinAdd,pinRemove,recentRemove;
    auto* draw=ImGui::GetWindowDrawList();
    const float rounding=std::min(ImGui::GetStyle().FrameRounding,3.f*scale);
    const auto* viewport=ImGui::GetMainViewport();
    const float margin=menuCompactGap*scale;
    ImRect tipBounds(viewport->WorkPos,{viewport->WorkPos.x+viewport->WorkSize.x,viewport->WorkPos.y+viewport->WorkSize.y});
    if(surface)tipBounds.ClipWith(*surface);

    ImGui::PushID("##paint-history-inline");
    ImGui::PushID(int(revision));
    if(entries.empty()){
        const ImVec2 end={origin.x+width,origin.y+totalHeight};
        draw->AddRectFilled(origin,end,ImGui::GetColorU32(ImGuiCol_FrameBg,.35f),rounding);
        draw->AddRect(origin,end,ImGui::GetColorU32(ImGuiCol_Border,.45f),rounding,0,menuControlBorder*scale);
        MenuTextStyle sec(MenuTextRole::Secondary);
        const char* emptyMsg=kind=="gradient"?"最近渐变（最多 20 项）":"最近颜色（最多 20 项）";
        const auto ts=ImGui::CalcTextSize(emptyMsg);
        draw->AddText({origin.x+std::max(4.f*scale,(width-ts.x)*.5f),origin.y+(totalHeight-ts.y)*.5f},
            ImGui::GetColorU32(ImGuiCol_TextDisabled),emptyMsg);
    }else{
        for(int idx=0;idx<count;++idx){
            const int r=idx/cols,c=idx%cols;
            const ImVec2 at={origin.x+c*(tileW+gap),origin.y+r*(tileH+gap)};
            const ImVec2 end={at.x+tileW,at.y+tileH};
            const auto& entry=entries[idx];
            const auto& row=entry.row;
            ImGui::PushID(idx);
            ImGui::SetCursorScreenPos(at);
            const bool click=ImGui::InvisibleButton("swatch",{tileW,tileH});
            MenuControls::buttonCursor();
            const bool solid=row.at("kind")=="solid";
            if(model(row)=="rgb"){
                if(solid){
                    const auto& v=row.at("rgb");
                    const auto col=ImGui::ColorConvertFloat4ToU32({v[0].get<float>()/255.f,v[1].get<float>()/255.f,v[2].get<float>()/255.f,1.f});
                    draw->AddRectFilled(at,end,col,rounding);
                }else{
                    const float inset=menuControlBorder*scale;
                    const ImVec2 lo={at.x+inset,at.y+inset},hi={end.x-inset,end.y-inset};
                    ImGui::RenderColorRectWithAlphaCheckerboard(draw,lo,hi,0,std::max(3.f*scale,tileH*.35f),{0,0});
                    for(int s=0;s<samples;++s){
                        const auto left=entry.colors[s],right=entry.colors[s+1];
                        const float x0=lo.x+(hi.x-lo.x)*s/samples,x1=lo.x+(hi.x-lo.x)*(s+1)/samples;
                        draw->AddRectFilledMultiColor({x0,lo.y},{x1,hi.y},left,right,right,left);
                    }
                }
            }else{
                draw->AddRectFilled(at,end,ImGui::GetColorU32(ImGuiCol_FrameBg),rounding);
                const auto colorModel=model(row);
                const auto* lbl=colorModel=="gray"?"灰":colorModel=="cmyk"?"CMYK":"Lab";
                MenuTextStyle sec(MenuTextRole::Secondary);
                const auto ts=ImGui::CalcTextSize(lbl);
                draw->AddText({at.x+std::max(1.f,(tileW-ts.x)*.5f),at.y+(tileH-ts.y)*.5f},ImGui::GetColorU32(ImGuiCol_Text),lbl);
            }
            const bool hovered=ImGui::IsItemHovered();
            draw->AddRect(at,end,ImGui::GetColorU32(hovered?ImGuiCol_CheckMark:ImGuiCol_Border),rounding,0,(hovered?1.5f:1.f)*menuControlBorder*scale);
            if(entry.pinned){
                const float dot=std::max(2.f*scale,tileH*.16f);
                const ImVec2 dc={end.x-dot-1.5f*scale,at.y+dot+1.5f*scale};
                draw->AddCircleFilled(dc,dot+.8f*scale,ImGui::GetColorU32(ImGuiCol_WindowBg,.85f),12);
                draw->AddCircleFilled(dc,dot,ImGui::GetColorU32(ImGuiCol_CheckMark),12);
            }
            if(hovered &&
               !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
               !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup)){
                char label[96];
                if(solid && model(row)=="rgb"){
                    const auto& c=row.at("rgb");
                    std::snprintf(label,sizeof(label),"#%02X%02X%02X",int(c[0]),int(c[1]),int(c[2]));
                }else if(!solid){
                    std::snprintf(label,sizeof(label),"%s · %d 色标",
                        gradientType(row.value("options",Json::object()).value("style",std::string())),int(row.at("stops").size()));
                }else std::snprintf(label,sizeof(label),"纯色");
                auto help=std::string(label)+(docked?" · ":"\n")+(entry.pinned?"右键取消收藏":"右键收藏或移除");
                if(docked){
                    const float used=inlineHeight((count+cols-1)/cols,tileLogicalHeight,scale);
                    tipBounds.Max.y-=menuShortcutHeight*scale;
                    MenuControls::anchoredTip(help.c_str(),scale,&tipBounds,{origin,{origin.x+width,origin.y+used}});
                }else MenuControls::tip(help.c_str(),scale,&tipBounds);
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
                ImGui::OpenPopup("##inline-swatch-menu");
            if(ImGui::BeginPopup("##inline-swatch-menu")){
                {
                    MenuControls::PanelStyle popup(scale,true);
                    if(MenuControls::button(entry.pinned?"取消收藏":"收藏",scale,true)){
                        if(entry.pinned)pinRemove=row;else pinAdd=row;
                        ImGui::CloseCurrentPopup();
                    }
                    if(!entry.pinned && MenuControls::button("移除记录",scale,true)){
                        recentRemove=row;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
            if(click){auto next=adapt(row,paint);if(next!=paint){paint=std::move(next);picked=true;}}
            ImGui::PopID();
        }
    }
    if(!pinRemove.is_null())save(pinRemove,true,true);
    if(!pinAdd.is_null())save(pinAdd,true);
    if(!recentRemove.is_null())save(recentRemove,false,true);
    ImGui::PopID();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({width,totalHeight});
    return picked;
}
static bool button(Json& paint,float scale,ImU32(*sampleRamp)(const Json&,const Json&,float,const std::string&),const ImRect* surface=nullptr){
    if(MenuControls::button("历史",scale,true)){
        feedback.clear();
        Json next;
        feedbackError=!load(next);
        if(feedbackError){next=Json::object();feedback="历史记录读取失败";}
        replaceItems(std::move(next));
        ImGui::OpenPopup("##paint-history");
    }
    if(!ImGui::IsPopupOpen("##paint-history"))return false;
    const auto anchor=ImGui::GetItemRectMax();
    bool picked=false;
    MenuControls::PanelStyle panelStyle(scale);
    const auto& style=ImGui::GetStyle();
    const auto* viewport=ImGui::GetMainViewport();
    const float margin=menuCompactGap*scale;
    ImRect bounds(viewport->WorkPos,{viewport->WorkPos.x+viewport->WorkSize.x,viewport->WorkPos.y+viewport->WorkSize.y});
    if(surface)bounds.ClipWith(*surface);
    const ImVec2 minimum={bounds.Min.x+margin,bounds.Min.y+margin};
    const ImVec2 maximum={bounds.Max.x-margin,bounds.Max.y-margin};
    const ImRect popupBounds(minimum,maximum);
    const float tileWidth=ImGui::GetFrameHeight()*1.6f;
    const float inset=2*style.WindowPadding.x+style.ScrollbarSize;
    const float availableWidth=std::max(1.f,maximum.x-minimum.x);
    const int columns=std::clamp(int((availableWidth-inset+style.ItemSpacing.x)/(tileWidth+style.ItemSpacing.x)),1,5);
    const float width=std::min(availableWidth,inset+columns*tileWidth+(columns-1)*style.ItemSpacing.x);
    const float height=std::max(1.f,std::min(maximum.y-minimum.y,240.f*scale));
    ImGui::SetNextWindowPos({std::clamp(anchor.x-width,minimum.x,std::max(minimum.x,maximum.x-width)),
        std::clamp(anchor.y,minimum.y,std::max(minimum.y,maximum.y-height))});
    ImGui::SetNextWindowSize({width,0});
    ImGui::SetNextWindowSizeConstraints({0,0},{width,height});
    if(ImGui::BeginPopup("##paint-history")){
        if(MenuControls::primaryButton("保存当前")){
            feedbackError=!save(paint,true);feedback=feedbackError?"保存失败或已满":"已保存";
        }
        if(!feedback.empty()){ImGui::SameLine();MenuControls::detailLine(feedback.c_str(),scale,0,feedbackError);}
        Json added,removed;
        for(bool pinned:{true,false}){
            MenuControls::sectionHeading(pinned?"已保存":"最近使用",scale);
            const auto kind=paint.at("kind").get<std::string>(),savedKey=kind+"-saved";
            const auto key=pinned?savedKey:kind+"-recent";
            int count=0;
            if(items.contains(key))for(const auto& row:items.at(key)){
                if(!compatible(row,paint))continue;
                if(count%columns)ImGui::SameLine();
                ImGui::PushID(key.c_str());ImGui::PushID(count++);
                const auto at=ImGui::GetCursorScreenPos();const float height=ImGui::GetFrameHeight(),width=height*1.6f;
                const bool click=ImGui::InvisibleButton("paint",{width,height});
                MenuControls::buttonCursor();
                auto* draw=ImGui::GetWindowDrawList();const bool solid=row.at("kind")=="solid";
                const auto rgb=[](const Json& c){const auto& v=c.at("rgb");return ImGui::ColorConvertFloat4ToU32({v[0].get<float>()/255.f,v[1].get<float>()/255.f,v[2].get<float>()/255.f,1.f});};
                if(model(row)=="rgb"){
                    if(solid)draw->AddRectFilled(at,{at.x+width,at.y+height},rgb(row),ImGui::GetStyle().FrameRounding);
                    else {
                        const auto& stops=row.at("stops");
                        const auto opacity=row.value("opacity_stops",Json::array());
                        const float inset=menuControlBorder*scale;
                        const ImVec2 lo={at.x+inset,at.y+inset},hi={at.x+width-inset,at.y+height-inset};
                        ImGui::RenderColorRectWithAlphaCheckerboard(draw,lo,hi,0,menuCompactGap*scale,{0,0});
                        constexpr int samples=24;
                        const auto method=row.value("method",std::string("classic"));
                        const bool reverse=row.value("options",Json::object()).value("reverse",false);
                        auto left=sampleRamp(stops,opacity,reverse?4096.f:0.f,method);
                        for(int i=0;i<samples;++i){
                            const float pos=(i+1)*4096.f/samples;
                            const auto right=sampleRamp(stops,opacity,reverse?4096.f-pos:pos,method);
                            const float x=lo.x+(hi.x-lo.x)*i/samples,next=lo.x+(hi.x-lo.x)*(i+1)/samples;
                            draw->AddRectFilledMultiColor({x,lo.y},{next,hi.y},left,right,right,left);left=right;
                        }
                    }
                }else {
                    const auto colorModel=model(row);
                    const auto* label=colorModel=="gray"?"灰度":colorModel=="cmyk"?"CMYK":"Lab";
                    draw->AddText({at.x+menuCompactGap*scale,at.y+(height-ImGui::GetTextLineHeight())*.5f},
                        ImGui::GetColorU32(ImGuiCol_Text),label);
                }
                draw->AddRect(at,{at.x+width,at.y+height},ImGui::GetColorU32(ImGui::IsItemHovered()?ImGuiCol_Text:ImGuiCol_Border),ImGui::GetStyle().FrameRounding);
                const bool saved=pinned || (items.contains(savedKey) && std::find(items.at(savedKey).begin(),items.at(savedKey).end(),row)!=items.at(savedKey).end());
                if(ImGui::IsItemHovered()){
                    char label[80];
                    if(solid && model(row)=="rgb"){
                        const auto& c=row.at("rgb");
                        std::snprintf(label,sizeof(label),"#%02X%02X%02X",int(c[0]),int(c[1]),int(c[2]));
                    }else if(!solid)std::snprintf(label,sizeof(label),"%s · %d 色标",
                        gradientType(row.value("options",Json::object()).value("style",std::string())),int(row.at("stops").size()));
                    else std::snprintf(label,sizeof(label),"纯色");
                    auto help=std::string(label)+(saved?"\n右键取消收藏":"\n右键收藏");
                    MenuControls::tip(help.c_str(),scale,&popupBounds);
                }
                constexpr const char* context="##saved-actions";
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
                    ImGui::OpenPopup(context);
                if(ImGui::IsPopupOpen(context)){
                    const auto* action=saved?"取消收藏":"收藏";
                    const auto pad=ImGui::GetStyle().WindowPadding;
                    const auto actionWidth=ImGui::CalcTextSize(action).x+2*(pad.x+ImGui::GetStyle().FramePadding.x);
                    ImGui::SetNextWindowPos(MenuControls::popupPosition(popupBounds,{at,{at.x+tileWidth,at.y+height}},
                        {actionWidth,height+2*pad.y},margin));
                    if(ImGui::BeginPopup(context)){
                        if(MenuControls::button(action,scale,true)){
                            if(saved)removed=row;else added=row;
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::EndPopup();
                    }
                }
                if(click){
                    paint=adapt(row,paint);picked=true;ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();ImGui::PopID();
            }
            if(!count)ImGui::TextDisabled("暂无记录");
        }
        if(!removed.is_null()){
            feedbackError=!save(removed,true,true);feedback=feedbackError?"移除失败":"已移除";
        }
        if(!added.is_null()){
            feedbackError=!save(added,true);feedback=feedbackError?"保存失败或已满":"已保存";
        }
        ImGui::EndPopup();
    }
    return picked;
}
}
