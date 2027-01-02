#pragma once
#include <d2d1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <string>

// Lookup by the same PostScript face identity used by Photoshop. Restrict
// the system-font sample to local resources and keep the host proof separate.
class FontSampleRaster {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<IDWriteFactory3> write;
    Ptr<IDWriteFontSet> fonts;
    Ptr<IDWriteFontCollection1> systemCollection;
    struct FaceIndex {
        std::unordered_map<std::wstring,UINT32> exact,preview;
        void addPreview(const std::wstring& name,UINT32 index){
            auto [entry,added]=preview.try_emplace(name,index);
            if(!added && entry->second!=index)entry->second=UINT32_MAX;
        }
    };
    std::shared_ptr<const FaceIndex> postScriptIndex;
    static std::shared_ptr<const FaceIndex> sharedPostScriptIndex(IDWriteFontSet* fontSet){
        static std::mutex cacheLock;
        static UINT32 cachedCount=0;
        static std::shared_ptr<const FaceIndex> cached;
        const UINT32 total=fontSet->GetFontCount();
        // Warmup starts multiple workers together. Build the index only once.
        std::lock_guard guard(cacheLock);
        if(cached && cachedCount==total)return cached;
        auto built=std::make_shared<FaceIndex>();
        built->exact.reserve(total);
        for(UINT32 i=0;i<total;++i){
            Ptr<IDWriteLocalizedStrings> psNames;
            BOOL exists=FALSE;
            if(FAILED(fontSet->GetPropertyValues(i,DWRITE_FONT_PROPERTY_ID_POSTSCRIPT_NAME,&exists,psNames.GetAddressOf())) || !exists || !psNames)
                continue;
            const UINT32 count=psNames->GetCount();
            for(UINT32 j=0;j<count;++j){
                UINT32 len=0;
                if(FAILED(psNames->GetStringLength(j,&len)) || !len || len>512)continue;
                std::wstring ps(len+1,L'\0');
                if(SUCCEEDED(psNames->GetString(j,ps.data(),len+1))){
                    ps.resize(len);
                    built->exact.try_emplace(ps,i);
                    // DirectWrite names some variable instances Noto-Sans-SC-Bold
                    // while Photoshop requests NotoSansSC-Bold. Require both the
                    // family and the named style, including Regular, to match.
                    if(j || ps.find(L'-')==std::wstring::npos)continue;
                    const auto compact=[&](DWRITE_FONT_PROPERTY_ID id){
                        Ptr<IDWriteLocalizedStrings> values;BOOL available=FALSE;
                        wchar_t value[513]{};
                        if(FAILED(fontSet->GetPropertyValues(i,id,&available,values.GetAddressOf())) ||
                           !available || !values || FAILED(values->GetString(0,value,513)))return std::wstring{};
                        std::wstring result(value);
                        result.erase(std::remove(result.begin(),result.end(),L' '),result.end());
                        return result;
                    };
                    const auto family=compact(DWRITE_FONT_PROPERTY_ID_FAMILY_NAME);
                    const auto style=compact(DWRITE_FONT_PROPERTY_ID_FACE_NAME);
                    if(family.empty() || style.empty())continue;
                    ps.erase(std::remove(ps.begin(),ps.end(),L'-'),ps.end());
                    if(ps==family+style || (style==L"Regular" && ps==family))
                        built->addPreview(family+L"-"+style,i);
                }
            }
        }
        cached=built;cachedCount=total;
        return cached;
    }
    Ptr<ID2D1Factory> draw;
    Ptr<IWICImagingFactory> wic;
    Ptr<IWICBitmap> sampleBitmap;
    Ptr<ID2D1RenderTarget> sampleTarget,inkTarget;
    Ptr<ID2D1SolidColorBrush> sampleInk;
    UINT sampleWidth=0,sampleHeight=0;
    std::map<std::tuple<float,DWRITE_TEXT_ALIGNMENT,bool,float>,Ptr<IDWriteTextFormat>> draftFormats;
    std::map<std::array<float,3>,Ptr<ID2D1SolidColorBrush>> draftBrushes;
    struct Face {
        Ptr<IDWriteFontCollection1> collection;
        Ptr<IDWriteFontFace3> physical;
        std::wstring family;
        DWRITE_FONT_WEIGHT weight=DWRITE_FONT_WEIGHT_NORMAL;
        DWRITE_FONT_STYLE style=DWRITE_FONT_STYLE_NORMAL;
        DWRITE_FONT_STRETCH stretch=DWRITE_FONT_STRETCH_NORMAL;
    };
    std::map<std::tuple<std::wstring,bool,bool>,Face> draftFaces;
    std::filesystem::path photoshopFonts;
    bool initializeFonts(){
        if(fonts)return true;
        if(FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory3),
                   reinterpret_cast<IUnknown**>(write.ReleaseAndGetAddressOf()))) ||
           FAILED(write->GetSystemFontSet(fonts.ReleaseAndGetAddressOf())))return false;
        write->GetSystemFontCollection(false,systemCollection.ReleaseAndGetAddressOf(),false);
        postScriptIndex=sharedPostScriptIndex(fonts.Get());
        return true;
    }
    bool initialize(){
        return initializeFonts() && (draw || SUCCEEDED(
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,draw.ReleaseAndGetAddressOf()))) && imagingFactory();
    }
    bool findPhotoshopFace(const std::wstring& name,const DWRITE_FONT_PROPERTY& identity,Ptr<IDWriteFontSet>& match){
        if(photoshopFonts.empty() || name.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.")!=std::wstring::npos)
            return false;
        for(const auto* extension:{L".otf",L".ttf"}){
            const auto path=photoshopFonts/(name+extension);
            Ptr<IDWriteFontFaceReference> reference;
            Ptr<IDWriteFontSetBuilder> builder;
            Ptr<IDWriteFontSet> privateFonts;
            if(SUCCEEDED(write->CreateFontFaceReference(path.c_str(),nullptr,0,DWRITE_FONT_SIMULATIONS_NONE,reference.GetAddressOf())) &&
               SUCCEEDED(write->CreateFontSetBuilder(builder.GetAddressOf())) &&
               SUCCEEDED(builder->AddFontFaceReference(reference.Get())) &&
               SUCCEEDED(builder->CreateFontSet(privateFonts.GetAddressOf())) &&
               SUCCEEDED(privateFonts->GetMatchingFonts(&identity,1,match.ReleaseAndGetAddressOf())) && match->GetFontCount()==1)
                return true;
        }
        return false;
    }
    const Face& draftFace(const std::wstring& name,bool preview=false,bool simulate=false) {
        const auto& exact=postScriptIndex->exact;
        const auto indexed=exact.find(name);
        UINT32 index=indexed==exact.end()?UINT32_MAX:indexed->second;
        if(preview && index==UINT32_MAX){
            const auto alias=postScriptIndex->preview.find(name);
            if(alias!=postScriptIndex->preview.end())index=alias->second;
        }
        const bool alias=indexed==exact.end() && index!=UINT32_MAX;
        const auto key=std::make_tuple(name,alias,simulate);
        if(draftFaces.size()>=256 && !draftFaces.count(key))draftFaces.clear();
        auto [at,inserted]=draftFaces.try_emplace(key);
        auto& face=at->second;
        if(!inserted || name.empty())return face;
        if(index!=UINT32_MAX){
            Ptr<IDWriteFontFaceReference> reference;
            if(SUCCEEDED(fonts->GetFontFaceReference(index,reference.GetAddressOf())) &&
               reference->GetLocality()==DWRITE_LOCALITY_LOCAL &&
               SUCCEEDED(reference->CreateFontFace(face.physical.GetAddressOf()))){
                Ptr<IDWriteLocalizedStrings> names;
                // Photoshop faux styles preserve the selected PostScript face.
                // Limit DirectWrite to that face so it cannot substitute a
                // different installed Bold or Italic with different advances.
                if(!simulate && !alias && systemCollection && SUCCEEDED(face.physical->GetFamilyNames(names.GetAddressOf())) && names && names->GetCount()>0){
                    UINT32 length=0;
                    if(SUCCEEDED(names->GetStringLength(0,&length)) && length>0 && length<=512){
                        std::wstring familyName(length+1,L'\0');
                        if(SUCCEEDED(names->GetString(0,familyName.data(),length+1))){
                            familyName.resize(length);
                            UINT32 famIndex=0;BOOL famExists=FALSE;
                            if(SUCCEEDED(systemCollection->FindFamilyName(familyName.c_str(),&famIndex,&famExists)) && famExists){
                                face.collection=systemCollection;
                                face.family=std::move(familyName);
                                face.weight=face.physical->GetWeight();
                                face.style=face.physical->GetStyle();
                                face.stretch=face.physical->GetStretch();
                                return face;
                            }
                        }
                    }
                }
                // Fallback for faces whose WWS family isn't directly addressable in systemCollection.
                Ptr<IDWriteFontSetBuilder> builder;
                Ptr<IDWriteFontSet> singleSet;
                Ptr<IDWriteFontFamily> family;
                Ptr<IDWriteFont> font;
                if(SUCCEEDED(write->CreateFontSetBuilder(builder.GetAddressOf())) &&
                   SUCCEEDED(builder->AddFontFaceReference(reference.Get())) &&
                   SUCCEEDED(builder->CreateFontSet(singleSet.GetAddressOf())) &&
                   SUCCEEDED(write->CreateFontCollectionFromFontSet(singleSet.Get(),face.collection.GetAddressOf())) &&
                   SUCCEEDED(static_cast<IDWriteFontCollection*>(face.collection.Get())->GetFontFamily(0,family.GetAddressOf())) &&
                   SUCCEEDED(family->GetFamilyNames(names.ReleaseAndGetAddressOf())) &&
                   SUCCEEDED(family->GetFont(0,font.GetAddressOf()))){
                    UINT32 length=0;
                    if(SUCCEEDED(names->GetStringLength(0,&length)) && length<=512){
                        face.family.resize(length+1);
                        if(SUCCEEDED(names->GetString(0,face.family.data(),length+1))){
                            face.family.resize(length);
                            face.weight=font->GetWeight();face.style=font->GetStyle();face.stretch=font->GetStretch();
                            return face;
                        }
                        face.family.clear();
                    }
                }
            }
            face={};
            return face;
        }
        const DWRITE_FONT_PROPERTY identity{DWRITE_FONT_PROPERTY_ID_POSTSCRIPT_NAME,name.c_str(),L"en-us"};
        Ptr<IDWriteFontSet> match;
        Ptr<IDWriteFontFamily> family;
        Ptr<IDWriteLocalizedStrings> names;
        Ptr<IDWriteFont> font;
        if(!findPhotoshopFace(name,identity,match))return face;
        Ptr<IDWriteFontFaceReference> reference;
        if(FAILED(match->GetFontFaceReference(0,reference.GetAddressOf())) || reference->GetLocality()!=DWRITE_LOCALITY_LOCAL ||
           FAILED(reference->CreateFontFace(face.physical.GetAddressOf())))return face;
        if(FAILED(write->CreateFontCollectionFromFontSet(match.Get(),face.collection.GetAddressOf())) ||
           FAILED(static_cast<IDWriteFontCollection*>(face.collection.Get())->GetFontFamily(0,family.GetAddressOf())) ||
           FAILED(family->GetFamilyNames(names.GetAddressOf())) || FAILED(family->GetFont(0,font.GetAddressOf())))return face;
        UINT32 length=0;
        if(FAILED(names->GetStringLength(0,&length)) || length>512)return face;
        face.family.resize(length+1);
        if(FAILED(names->GetString(0,face.family.data(),length+1))){face.family.clear();return face;}
        face.family.resize(length);
        face.weight=font->GetWeight();face.style=font->GetStyle();face.stretch=font->GetStretch();
        return face;
    }
    IDWriteTextFormat* draftFormat(float em,DWRITE_TEXT_ALIGNMENT align,bool wrap,float leading,float autoLeadingRatio=1.2f){
        const float ratio=(std::isfinite(autoLeadingRatio) && autoLeadingRatio>=.5f && autoLeadingRatio<=5.f)?autoLeadingRatio:1.2f;
        const float effectiveLeading=leading>0.f?leading:em*ratio;
        const auto key=std::make_tuple(em,align,wrap,effectiveLeading);
        if(const auto known=draftFormats.find(key);known!=draftFormats.end())return known->second.Get();
        Ptr<IDWriteTextFormat> format;
        if(FAILED(write->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL,em,L"",format.GetAddressOf())) ||
           FAILED(format->SetTextAlignment(align)) ||
           FAILED(format->SetWordWrapping(wrap?DWRITE_WORD_WRAPPING_WRAP:DWRITE_WORD_WRAPPING_NO_WRAP)) ||
           (effectiveLeading>0.f && FAILED(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,effectiveLeading,std::min(effectiveLeading,em*.85f)))))return nullptr;
        if(draftFormats.size()>=128)draftFormats.clear();
        return draftFormats.emplace(key,std::move(format)).first->second.Get();
    }
public:
    IWICImagingFactory* imagingFactory(){
        if(!wic)CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(wic.GetAddressOf()));
        return wic.Get();
    }
    void warmup(HWND owner){
        if(owner)setPhotoshopOwner(owner);
        initialize();
    }
    void trimIdle(){
        draftFaces.clear();
        draftFormats.clear();
        draftBrushes.clear();
        inkTarget.Reset();
        sampleInk.Reset();
        sampleTarget.Reset();
        sampleBitmap.Reset();
        sampleWidth=0;
        sampleHeight=0;
    }
    void setPhotoshopOwner(HWND owner){
        DWORD pid=0;
        GetWindowThreadProcessId(owner,&pid);
        std::wstring path(32768,L'\0');
        DWORD length=DWORD(path.size());
        const HANDLE process=pid?OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid):nullptr;
        const bool found=process && QueryFullProcessImageNameW(process,0,path.data(),&length);
        if(process)CloseHandle(process);
        std::filesystem::path directory;
        if(found){
            path.resize(length);
            const std::filesystem::path exe(path);
            if(_wcsicmp(exe.filename().c_str(),L"Photoshop.exe")==0)
                directory=exe.parent_path()/L"Required"/L"PDFL"/L"Resource"/L"Fonts";
        }
        if(directory!=photoshopFonts){photoshopFonts=std::move(directory);draftFaces.clear();}
    }
    bool outlineFace(const std::wstring& name,const std::filesystem::path& directory,
                     Ptr<IDWriteFontFace3>& physical,Ptr<IDWriteFactory3>& factory,Ptr<IDWriteTextFormat>& format) {
        if(!initializeFonts())return false;
        if(directory!=photoshopFonts){photoshopFonts=directory;draftFaces.clear();}
        const auto& face=draftFace(name);
        if(!face.physical || face.family.empty() || FAILED(write->CreateTextFormat(face.family.c_str(),
            face.collection.Get(),face.weight,face.style,face.stretch,1000.f,L"en-US",format.ReleaseAndGetAddressOf())) ||
            FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)))return false;
        physical=face.physical;factory=write;
        return true;
    }
    enum class Result { pixels, noFace, missingGlyph, unavailable };
    Result render(const std::wstring& name,const std::wstring& sample,UINT width,UINT height,float em,std::vector<unsigned char>& pixels,float* measuredWidth=nullptr){
        if(!initialize())return Result::unavailable;
        if(name.empty() || sample.empty() || width<8 || width>2048 || height<8 || height>256)return Result::unavailable;
        const auto& face=draftFace(name,true);
        if(!face.physical || face.family.empty())return Result::noFace;
        std::wstring supported;
        supported.reserve(sample.size());
        bool hasInk=false;
        for(size_t index=0;index<sample.size();++index){
            UINT32 code=sample[index];
            size_t len=1;
            if(code>=0xd800 && code<=0xdbff && index+1<sample.size()){
                const UINT32 low=sample[index+1];
                if(low>=0xdc00 && low<=0xdfff){code=0x10000+((code-0xd800)<<10)+low-0xdc00;len=2;}
            }
            if(face.physical->HasCharacter(code)){
                supported.append(sample,index,len);
                if(code!=L' ' && code!=L'\t' && code!=0x3000)hasInk=true;
            }
            if(len==2)++index;
        }
        if(!hasInk || (measuredWidth && supported!=sample))return Result::missingGlyph;
        const auto first=supported.find_first_not_of(L" \t\u3000");
        if(first!=std::wstring::npos && first>0)supported.erase(0,first);
        Ptr<IDWriteTextFormat> format;
        Ptr<IDWriteTextLayout> layout;
        if(FAILED(write->CreateTextFormat(face.family.c_str(),face.collection.Get(),face.weight,face.style,face.stretch,em,L"",format.GetAddressOf())) ||
           FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)) ||
           FAILED(format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER)) ||
           FAILED(write->CreateTextLayout(supported.data(),UINT32(supported.size()),format.Get(),float(width)-2,float(height),layout.GetAddressOf())))return Result::unavailable;
        if(measuredWidth){
            DWRITE_TEXT_METRICS m{};
            if(FAILED(layout->GetMetrics(&m)) || m.width+4>width || m.height>height)return Result::unavailable;
            *measuredWidth=m.width+4;
        }
        if(!sampleInk || sampleWidth!=width || sampleHeight!=height){
            sampleInk.Reset();sampleTarget.Reset();sampleBitmap.Reset();
            const auto properties=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
            if(FAILED(wic->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,sampleBitmap.GetAddressOf())) ||
               FAILED(draw->CreateWicBitmapRenderTarget(sampleBitmap.Get(),properties,sampleTarget.GetAddressOf())) ||
               FAILED(sampleTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White),sampleInk.GetAddressOf())))return Result::unavailable;
            sampleWidth=width;sampleHeight=height;
            sampleTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        }
        sampleTarget->BeginDraw();sampleTarget->Clear(D2D1::ColorF(0,0));
        sampleTarget->DrawTextLayout({2,0},layout.Get(),sampleInk.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if(FAILED(sampleTarget->EndDraw())){sampleInk.Reset();return Result::unavailable;}
        pixels.resize(width*height*4);
        if(FAILED(sampleBitmap->CopyPixels(nullptr,width*4,UINT(pixels.size()),pixels.data())))return Result::unavailable;
        for(size_t offset=0;offset<pixels.size();offset+=4)pixels[offset]=pixels[offset+1]=pixels[offset+2]=255;
        return Result::pixels;
    }
    struct DraftRun {
        DWRITE_TEXT_RANGE range;
        std::wstring font;
        float em,spacing;
        std::array<float,3> rgb;
        bool bold,italic,underline,strike;
        std::vector<DWRITE_FONT_FEATURE> features;
    };
    struct DraftParagraph {
        std::wstring text;
        std::vector<DraftRun> runs;
        float left=0,right=0,before=0,after=0,first=0,leading=0,autoLeadingRatio=1.2f;
        UINT32 markerEnd=0;
        size_t listLevel=0;
        DWRITE_TEXT_ALIGNMENT align=DWRITE_TEXT_ALIGNMENT_LEADING;
    };
    struct DraftFragment {
        Ptr<IDWriteTextLayout> text;
        UINT32 start=0,length=0;
        float x=0,y=0,height=0;
    };
    struct DraftLayout : DraftFragment {
        DraftFragment marker;
        float firstLineBottom=0,bottom=0;
        bool clipToLayout=false;
    };
    bool layoutDraft(const std::vector<DraftParagraph>& paragraphs,float width,float height,float em,bool wrap,
                     ID2D1RenderTarget& target,std::vector<DraftLayout>& positions){
        if(!initialize() || paragraphs.empty() || width<=0 || height<=0)return false;
        if(inkTarget.Get()!=&target){draftBrushes.clear();inkTarget=&target;}
        float y=0;
        UINT32 start=0;
        const auto fragment=[&](const DraftParagraph& paragraph,UINT32 from,UINT32 to,bool marker,float layoutWidth){
            DraftFragment result;
            float firstRunEm=0.f;
            for(const auto& run:paragraph.runs){
                if(std::max(from,run.range.startPosition)<std::min(to,run.range.startPosition+run.range.length)){
                    firstRunEm=run.em;
                    break;
                }
            }
            const float formatEm=firstRunEm>0.f?firstRunEm:em;
            const auto format=draftFormat(formatEm,marker?DWRITE_TEXT_ALIGNMENT_LEADING:paragraph.align,wrap&&!marker,paragraph.leading,paragraph.autoLeadingRatio);
            if(!format)return result;
            Ptr<IDWriteTextLayout> layout;
            auto text=paragraph.text.substr(from,to-from);
            if(marker)text.back()=L' ';
            if(text.empty())text=L" ";
            if(FAILED(write->CreateTextLayout(text.c_str(),UINT32(text.size()),format,
                                              layoutWidth,height,layout.GetAddressOf())))return result;
            Ptr<IDWriteTextLayout1> spacing;layout.As(&spacing);
            for(const auto& run:paragraph.runs){
                const UINT32 first=std::max(from,run.range.startPosition);
                const UINT32 last=std::min(to,run.range.startPosition+run.range.length);
                if(first>=last)continue;
                const DWRITE_TEXT_RANGE range{first-from,last-first};
                const auto& face=draftFace(run.font,true,run.bold || run.italic);
                if(!face.family.empty()){
                    layout->SetFontCollection(face.collection.Get(),range);
                    layout->SetFontFamilyName(face.family.c_str(),range);
                    layout->SetFontWeight(run.bold?DWRITE_FONT_WEIGHT_BOLD:face.weight,range);
                    layout->SetFontStyle(run.italic?DWRITE_FONT_STYLE_ITALIC:face.style,range);
                    layout->SetFontStretch(face.stretch,range);
                }else{
                    if(run.bold)layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD,range);
                    if(run.italic)layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC,range);
                }
                layout->SetFontSize(run.em,range);
                layout->SetUnderline(run.underline,range);layout->SetStrikethrough(run.strike,range);
                if(spacing && run.spacing)spacing->SetCharacterSpacing(0,run.spacing,0,range);
                Ptr<IDWriteTypography> typography;
                if(!run.features.empty() && SUCCEEDED(write->CreateTypography(typography.GetAddressOf()))){
                    for(const auto& feature:run.features)typography->AddFontFeature(feature);
                    layout->SetTypography(typography.Get(),range);
                }
                if(draftBrushes.size()>=128 && !draftBrushes.count(run.rgb))draftBrushes.clear();
                auto& ink=draftBrushes[run.rgb];
                if(!ink && FAILED(target.CreateSolidColorBrush(D2D1::ColorF(run.rgb[0],run.rgb[1],run.rgb[2]),ink.GetAddressOf())))return result;
                layout->SetDrawingEffect(ink.Get(),range);
            }
            DWRITE_TEXT_METRICS metrics{};
            if(FAILED(layout->GetMetrics(&metrics)))return result;
            return DraftFragment{layout,from,to-from,0,0,metrics.height};
        };
        std::array<float,6> columns{};
        positions.clear();positions.resize(paragraphs.size());
        for(size_t i=0;i<paragraphs.size();++i){
            const auto& paragraph=paragraphs[i];
            if(!paragraph.markerEnd)continue;
            auto& marker=positions[i].marker;
            marker=fragment(paragraph,0,paragraph.markerEnd,true,width);
            DWRITE_TEXT_METRICS metrics{};
            if(!marker.text || FAILED(marker.text->GetMetrics(&metrics)))return false;
            auto& column=columns[paragraph.listLevel];
            column=std::max(column,metrics.widthIncludingTrailingWhitespace);
        }
        std::vector<DWRITE_LINE_METRICS> lines;
        const auto firstLine=[&](IDWriteTextLayout& layout,DWRITE_LINE_METRICS& line){
            UINT32 count=0;
            if(SUCCEEDED(layout.GetLineMetrics(&line,1,&count)))return count!=0;
            lines.resize(count);
            if(!count || FAILED(layout.GetLineMetrics(lines.data(),count,&count)))return false;
            line=lines.front();return true;
        };
        for(size_t i=0;i<paragraphs.size();++i){
            const auto& paragraph=paragraphs[i];
            auto& row=positions[i];
            const auto length=UINT32(paragraph.text.size());
            y+=paragraph.before;
            const float firstX=std::max(0.f,paragraph.left+paragraph.first);
            const float bodyX=row.marker.text?std::max(paragraph.left,firstX+columns[paragraph.listLevel]):firstX;
            auto body=fragment(paragraph,paragraph.markerEnd,length,false,std::max(.01f,width-bodyX-paragraph.right));
            if(!body.text)return false;
            body.start+=start;body.x=bodyX;body.y=y;
            if(row.marker.text){
                auto& marker=row.marker;
                DWRITE_LINE_METRICS markerLine{},bodyLine{};
                if(!firstLine(*marker.text.Get(),markerLine)||!firstLine(*body.text.Get(),bodyLine))return false;
                marker.start=start;marker.x=firstX;
                marker.y=y+std::max(0.f,bodyLine.baseline-markerLine.baseline);
                body.y=y+std::max(0.f,markerLine.baseline-bodyLine.baseline);
                row.firstLineBottom=std::max(marker.y+markerLine.height,body.y+bodyLine.height);
            }
            row.bottom=std::max(body.y+body.height,row.marker.y+row.marker.height);
            static_cast<DraftFragment&>(row)=std::move(body);
            start+=length+1;
            y=row.bottom+paragraph.after;
        }
        return true;
    }
};
