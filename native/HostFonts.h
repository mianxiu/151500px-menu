#pragma once

#include <climits>
#include <fstream>
#include <vector>

// Keep glyph ranges and read-only mapped font views alive through ImGui shutdown:
// the atlas holds their pointers. File mapping shares pages across MenuHost
// processes and avoids pinning 16-58 MB of private heap per process.
class HostFontAtlas {
    struct MappedFontFile {
        HANDLE mapping=nullptr;
        const void* view=nullptr;
        size_t length=0;
        MappedFontFile()=default;
        MappedFontFile(const MappedFontFile&)=delete;
        MappedFontFile& operator=(const MappedFontFile&)=delete;
        ~MappedFontFile(){close();}
        void close() {
            if (view) { UnmapViewOfFile(view); view=nullptr; }
            if (mapping) { CloseHandle(mapping); mapping=nullptr; }
            length=0;
        }
        bool open(const std::filesystem::path& path) {
            close();
            HANDLE file=CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file==INVALID_HANDLE_VALUE) return false;
            LARGE_INTEGER fileSize{};
            if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart<=0 || fileSize.QuadPart>INT_MAX) {
                CloseHandle(file);
                return false;
            }
            HANDLE map=CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
            CloseHandle(file);
            if (!map) return false;
            const void* ptr=MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
            if (!ptr) {
                CloseHandle(map);
                return false;
            }
            mapping=map;
            view=ptr;
            length=static_cast<size_t>(fileSize.QuadPart);
            return true;
        }
        bool empty() const { return !view || !length; }
        void* data() const { return const_cast<void*>(view); }
        int size() const { return static_cast<int>(length); }
    };

    ImGuiIO& io;
    std::string font;
    ImVector<ImWchar> glyphs, supplementaryGlyphs;
    std::filesystem::path fontFolder, extensionFont, extensionGFont;
    MappedFontFile interBytes, cjkBytes, fallbackBytes, extBytes, extGBytes;
    bool bundledLoaded=false, fallbackLoaded=false, extLoaded=false;

    static std::string utf8(const std::filesystem::path& path) {
        return path.u8string();
    }
    void ensureBaseFonts() {
        if (bundledLoaded || fallbackLoaded) return;
        wchar_t windowsPath[MAX_PATH];
        GetWindowsDirectoryW(windowsPath, MAX_PATH);
        fallbackLoaded = fallbackBytes.open(std::filesystem::path(windowsPath)/L"Fonts/msyh.ttc");
        if (interBytes.open(fontFolder/L"Inter.ttf") && cjkBytes.open(fontFolder/L"NotoSansCJK.otf")) {
            bundledLoaded = true;
            return;
        }
        interBytes.close(); cjkBytes.close();
    }
    void ensureSupplementaryFonts() {
        if (extLoaded) return;
        extLoaded = true;
        extBytes.open(extensionFont);
        extGBytes.open(extensionGFont);
    }

public:
    explicit HostFontAtlas(ImGuiIO& io) : io(io) {
        wchar_t windowsPath[MAX_PATH];
        GetWindowsDirectoryW(windowsPath,MAX_PATH);
        const auto fontPath=std::wstring(windowsPath)+L"/Fonts/msyh.ttc";
        const int size=WideCharToMultiByte(CP_UTF8,0,fontPath.c_str(),-1,nullptr,0,nullptr,nullptr);
        font.resize(size);
        WideCharToMultiByte(CP_UTF8,0,fontPath.c_str(),-1,font.data(),size,nullptr,nullptr);
        requiredGlyphs.AddRanges(io.Fonts->GetGlyphRangesDefault());
        for (ImWchar c:menuStaticGlyphs) requiredGlyphs.AddChar(c);
        wchar_t modulePath[MAX_PATH]{};
        HMODULE selfModule=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&menuStaticGlyphs),&selfModule)) {
            selfModule=nullptr;
        }
        GetModuleFileNameW(selfModule,modulePath,MAX_PATH);
        fontFolder=std::filesystem::path(modulePath).parent_path()/L"fonts";
        const auto windowsFonts=std::filesystem::path(windowsPath)/L"Fonts";
        extensionFont=windowsFonts/L"simsunb.ttf";
        extensionGFont=windowsFonts/L"SimsunExtG.ttf";
    }

    void load() {
        const ULONGLONG fontStart=GetTickCount64();
        ensureBaseFonts();
        io.FontDefault=nullptr;
        io.Fonts->Clear();
        glyphs.clear();requiredGlyphs.BuildRanges(&glyphs);
        supplementaryGlyphs.clear();
        for(const ImWchar* range=glyphs.Data;range[0];range+=2){
            if(range[1]<=0xffff)continue;
            supplementaryGlyphs.push_back(std::max<ImWchar>(range[0],0x10000));
            supplementaryGlyphs.push_back(range[1]);
        }
        if(!supplementaryGlyphs.empty()){
            supplementaryGlyphs.push_back(0);
            ensureSupplementaryFonts();
        }
        for (int index=0;index<int(std::size(menuFontEms));++index) {
            const float em=menuFontEms[index];
            if (bundledLoaded) {
                // stb_truetype sizes by ascent-descent; Blender/FreeType sizes by
                // em. Convert hhea metrics; apply monitor DPI exactly once.
                ImFontConfig baseCfg; baseCfg.FontDataOwnedByAtlas=false;
                if (scale>=1.5f) { baseCfg.OversampleH=1; baseCfg.OversampleV=1; }
                menuFonts[index]=io.Fonts->AddFontFromMemoryTTF(interBytes.data(),int(interBytes.size()),
                    std::floor(em*scale*(2478.f/2048.f)),&baseCfg);
                // CJK ideographs are full-width; 2x horizontal oversampling doubles
                // RGBA32 atlas memory (CPU + WARP copy) without visible benefit.
                ImFontConfig merge; merge.MergeMode=true; merge.FontDataOwnedByAtlas=false;
                merge.OversampleH=1; merge.OversampleV=1;
                io.Fonts->AddFontFromMemoryTTF(cjkBytes.data(),int(cjkBytes.size()),
                    std::floor(em*scale*1.448f),&merge,nullptr);
                // Fall back to read-only mapped Windows YaHei for rare glyphs outside
                // the compact SC subset of NotoSansCJK.otf (0 MB private RAM).
                if (fallbackLoaded) {
                    io.Fonts->AddFontFromMemoryTTF(fallbackBytes.data(),int(fallbackBytes.size()),
                        std::floor(em*scale),&merge,nullptr);
                }
            } else if (fallbackLoaded) {
                ImFontConfig baseCfg; baseCfg.FontDataOwnedByAtlas=false;
                baseCfg.OversampleH=1; baseCfg.OversampleV=1;
                menuFonts[index]=io.Fonts->AddFontFromMemoryTTF(fallbackBytes.data(),int(fallbackBytes.size()),
                    std::floor(em*scale),&baseCfg,nullptr);
                if (!menuFonts[index]) menuFonts[index]=io.Fonts->AddFontDefault();
            } else {
                ImFontConfig baseCfg; baseCfg.OversampleH=1; baseCfg.OversampleV=1;
                menuFonts[index]=io.Fonts->AddFontFromFileTTF(font.c_str(),std::floor(em*scale),&baseCfg,nullptr);
                if (!menuFonts[index]) menuFonts[index]=io.Fonts->AddFontDefault();
            }
            if(!supplementaryGlyphs.empty()){
                ImFontConfig merge; merge.MergeMode=true; merge.FontDataOwnedByAtlas=false;
                merge.OversampleH=1; merge.OversampleV=1;
                if(!extBytes.empty())
                    io.Fonts->AddFontFromMemoryTTF(extBytes.data(),int(extBytes.size()),std::floor(em*scale),&merge,supplementaryGlyphs.Data);
                if(!extGBytes.empty())
                    io.Fonts->AddFontFromMemoryTTF(extGBytes.data(),int(extGBytes.size()),std::floor(em*scale),&merge,supplementaryGlyphs.Data);
            }
        }
        // ImGui 1.92 bakes glyphs dynamically on first render. Preload ASCII
        // across active roles and core pie-menu CJK glyphs on Body/Control so
        // first-frame open stays instant while keeping the RGBA32 atlas compact
        // (512x512 / 1024x512 instead of 2048x2048 = 32 MB CPU+WARP).
        const int activeIndices[]={
            menuFontIndex(MenuTextRole::Body),
            menuFontIndex(MenuTextRole::Control),
            menuFontIndex(MenuTextRole::Secondary),
            menuFontIndex(MenuTextRole::Shortcut),
        };
        for(int idx:activeIndices) {
            auto* cached=menuFonts[idx];
            if(!cached)continue;
            auto* baked=cached->GetFontBaked(cached->LegacySize);
            for(unsigned c=0x20;c<=0x7E;++c)baked->FindGlyph(static_cast<ImWchar>(c));
        }
        // Preload core pie-menu UI glyphs on Body & Control for instant first-frame draw.
        static constexpr const char* piePreloadText=
            "图层组内相邻选区上下移置顶底颜色标签纯色渐变图案羽化密度样式复制粘贴剪贴板"
            "新建空白文档文字形状智能对象合并拆分查找搜索画布编辑蒙版描边填充透明";
        const int pieIndices[]={menuFontIndex(MenuTextRole::Body),menuFontIndex(MenuTextRole::Control)};
        for(int idx:pieIndices){
            auto* cached=menuFonts[idx];
            if(!cached)continue;
            auto* baked=cached->GetFontBaked(cached->LegacySize);
            const char* p=piePreloadText;
            while(*p){
                unsigned int c=0;int n=ImTextCharFromUtf8(&c,p,nullptr);
                if(n<=0)break;p+=n;
                if(c<=IM_UNICODE_CODEPOINT_MAX)baked->FindGlyph(static_cast<ImWchar>(c));
            }
        }
        // Build CPU glyph data explicitly. GPU creation can fail before its
        // implicit font build (e.g. a removed device); NewFrame must never
        // receive the cleared, unbuilt atlas in that case.
        if (!io.Fonts->Build() || !io.Fonts->IsBuilt())
            throw std::runtime_error("Unable to build menu font atlas");
        fontDirty=false;
        ++fontBuilds;io.FontDefault=menuFont(MenuTextRole::Body);
        std::cerr<<"Font atlas prepared: semantic cached sizes, "<<(GetTickCount64()-fontStart)<<" ms, "
                 <<io.Fonts->TexData->Width<<"x"<<io.Fonts->TexData->Height<<", builds="<<fontBuilds<<"\n";
    }
};
