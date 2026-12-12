#pragma once

#include <fstream>
#include <vector>

// Keep glyph ranges and cached font bytes alive through ImGui shutdown: the atlas holds their pointers.
class HostFontAtlas {
    ImGuiIO& io;
    std::string font;
    ImVector<ImWchar> glyphs, supplementaryGlyphs;
    std::filesystem::path fontFolder, extensionFont, extensionGFont;
    std::vector<unsigned char> interBytes, cjkBytes, fallbackBytes, extBytes, extGBytes;
    bool bundledLoaded=false, fallbackLoaded=false, extLoaded=false;

    static std::string utf8(const std::filesystem::path& path) {
        return path.u8string();
    }
    static bool readFileBytes(const std::filesystem::path& path, std::vector<unsigned char>& out) {
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        if (!stream) return false;
        const auto size = stream.tellg();
        if (size <= 0) return false;
        out.resize(size_t(size));
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char*>(out.data()), size)) {
            out.clear();
            return false;
        }
        return true;
    }
    void ensureBaseFonts() {
        if (bundledLoaded || fallbackLoaded) return;
        if (readFileBytes(fontFolder/L"Inter.ttf", interBytes) && readFileBytes(fontFolder/L"NotoSansCJK.otf", cjkBytes)) {
            bundledLoaded = true;
            return;
        }
        interBytes.clear(); cjkBytes.clear();
        wchar_t windowsPath[MAX_PATH];
        GetWindowsDirectoryW(windowsPath, MAX_PATH);
        fallbackLoaded = readFileBytes(std::filesystem::path(windowsPath)/L"Fonts/msyh.ttc", fallbackBytes);
    }
    void ensureSupplementaryFonts() {
        if (extLoaded) return;
        extLoaded = true;
        readFileBytes(extensionFont, extBytes);
        readFileBytes(extensionGFont, extGBytes);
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
        wchar_t executable[MAX_PATH]{};
        GetModuleFileNameW(nullptr,executable,MAX_PATH);
        fontFolder=std::filesystem::path(executable).parent_path()/L"fonts";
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
                menuFonts[index]=io.Fonts->AddFontFromMemoryTTF(interBytes.data(),int(interBytes.size()),
                    std::floor(em*scale*(2478.f/2048.f)),&baseCfg);
                ImFontConfig merge; merge.MergeMode=true; merge.FontDataOwnedByAtlas=false;
                io.Fonts->AddFontFromMemoryTTF(cjkBytes.data(),int(cjkBytes.size()),
                    std::floor(em*scale*1.448f),&merge,nullptr);
            } else if (fallbackLoaded) {
                ImFontConfig baseCfg; baseCfg.FontDataOwnedByAtlas=false;
                menuFonts[index]=io.Fonts->AddFontFromMemoryTTF(fallbackBytes.data(),int(fallbackBytes.size()),
                    std::floor(em*scale),&baseCfg,nullptr);
                if (!menuFonts[index]) menuFonts[index]=io.Fonts->AddFontDefault();
            } else {
                menuFonts[index]=io.Fonts->AddFontFromFileTTF(font.c_str(),std::floor(em*scale),nullptr,nullptr);
                if (!menuFonts[index]) menuFonts[index]=io.Fonts->AddFontDefault();
            }
            if(!supplementaryGlyphs.empty()){
                ImFontConfig merge; merge.MergeMode=true; merge.FontDataOwnedByAtlas=false;
                if(!extBytes.empty())
                    io.Fonts->AddFontFromMemoryTTF(extBytes.data(),int(extBytes.size()),std::floor(em*scale),&merge,supplementaryGlyphs.Data);
                if(!extGBytes.empty())
                    io.Fonts->AddFontFromMemoryTTF(extGBytes.data(),int(extGBytes.size()),std::floor(em*scale),&merge,supplementaryGlyphs.Data);
            }
        }
        // Preload glyphs for the active semantic roles so first-frame open is instant
        // without blocking startup rasterizing all 12 font tiers up front.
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
            for(const ImWchar* range=glyphs.Data;range[0];range+=2)
                for(unsigned c=range[0];c<=range[1];++c)baked->FindGlyph(static_cast<ImWchar>(c));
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
