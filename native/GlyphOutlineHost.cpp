#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>

#include "FontSampleRaster.h"
#include "vendor/json/json.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using Microsoft::WRL::ComPtr;
using nlohmann::json;

constexpr size_t maxRequest = 2 * 1024 * 1024;
constexpr size_t maxResponse = 32 * 1024 * 1024;

struct Unsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void check(HRESULT result, const char* message) {
    if (FAILED(result)) throw Unsupported(message);
}

std::wstring wide(const std::string& input) {
    if (input.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), int(input.size()), nullptr, 0);
    if (!length) throw std::invalid_argument("Invalid UTF-8");
    std::wstring result(length, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), int(input.size()), result.data(), length) != length)
        throw std::invalid_argument("Invalid UTF-8");
    if (result.find(L'\0') != std::wstring::npos) throw std::invalid_argument("Unexpected null character");
    return result;
}

class PdfPath final : public ID2D1SimplifiedGeometrySink {
    ID2D1GeometrySink& geometry;
    D2D1_POINT_2F origin;
    std::ostringstream commands;
    bool alternate = false;

    D2D1_POINT_2F point(D2D1_POINT_2F p) {
        p.x += origin.x;
        p.y += origin.y;
        commands << p.x << ' ' << p.y << ' ';
        return p;
    }

public:
    bool seen = false;

    PdfPath(ID2D1GeometrySink& target, float x, float y) : geometry(target), origin{x, y} {
        commands.imbue(std::locale::classic());
        commands << std::fixed << std::setprecision(6);
    }

    std::string path() const { return commands.str() + (alternate ? "f*\n" : "f\n"); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID2D1SimplifiedGeometrySink)) {
            *value = this;
            return S_OK;
        }
        *value = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE mode) override {
        alternate = mode == D2D1_FILL_MODE_ALTERNATE;
        geometry.SetFillMode(mode);
    }

    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT flags) override { geometry.SetSegmentFlags(flags); }

    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN fill) override {
        seen = true;
        geometry.BeginFigure(point(p), fill);
        commands << "m\n";
    }

    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* vertices, UINT count) override {
        for (UINT i = 0; i < count; ++i) {
            const auto p = point(vertices[i]);
            geometry.AddLines(&p, 1);
            commands << "l\n";
        }
    }

    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* curves, UINT count) override {
        for (UINT i = 0; i < count; ++i) {
            const D2D1_BEZIER_SEGMENT curve{point(curves[i].point1), point(curves[i].point2), point(curves[i].point3)};
            geometry.AddBeziers(&curve, 1);
            commands << "c\n";
        }
    }

    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END end) override {
        geometry.EndFigure(end);
        if (end == D2D1_FIGURE_END_CLOSED) commands << "h\n";
    }

    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }
};

using FaceReference = ComPtr<IDWriteFontFaceReference>;

FaceReference faceReference(IDWriteFontFace* face) {
    ComPtr<IDWriteFontFace3> physical;
    FaceReference result;
    check(face->QueryInterface(IID_PPV_ARGS(physical.GetAddressOf())), "Unable to verify glyph face");
    check(physical->GetFontFaceReference(result.GetAddressOf()), "Unable to read glyph face identity");
    if (result->GetLocality() != DWRITE_LOCALITY_LOCAL) throw Unsupported("The glyph face is not installed locally");
    return result;
}

struct Style {
    DWRITE_TEXT_RANGE range;
    float size, tracking;
    FaceReference face;
    ComPtr<IDWriteTypography> marker;
};

class PathRenderer final : public IDWriteTextRenderer {
    ID2D1Factory& geometry;
    IDWriteFactory2& factory;
    const FaceReference& tableFace;
    const std::vector<Style>& styles;
    std::string tablePath;
    json paths = json::array();
    D2D1_RECT_F bounds{};
    bool hasInk = false;
    size_t pathSize = 0;

    void draw(FLOAT x, FLOAT y, DWRITE_MEASURING_MODE measuring, const DWRITE_GLYPH_RUN& run,
              const DWRITE_GLYPH_RUN_DESCRIPTION* description, IUnknown* effect) {
        const auto style = std::find_if(styles.begin(), styles.end(), [effect](const Style& s) {
            return static_cast<IUnknown*>(s.marker.Get()) == effect;
        });
        const bool pointText = !styles.empty();
        if (pointText && (style == styles.end() || !description || run.bidiLevel || run.isSideways))
            throw Unsupported("Unsupported run direction or style");
        const auto& expected = pointText ? style->face : tableFace;
        if (expected && !expected->Equals(faceReference(run.fontFace).Get()))
            throw Unsupported("The selected face cannot shape this text without fallback");
        if (std::find(run.glyphIndices, run.glyphIndices + run.glyphCount, 0) != run.glyphIndices + run.glyphCount)
            throw Unsupported("Missing glyph in text");

        ComPtr<IDWriteColorGlyphRunEnumerator> color;
        const auto colored = factory.TranslateColorGlyphRun(x, y, &run, description, measuring, nullptr, 0, color.GetAddressOf());
        if (colored != DWRITE_E_NOCOLOR) throw Unsupported("Color glyphs require the original renderer");

        ComPtr<ID2D1PathGeometry> shape;
        ComPtr<ID2D1GeometrySink> sink;
        check(geometry.CreatePathGeometry(shape.GetAddressOf()), "Unable to create glyph geometry");
        check(shape->Open(sink.GetAddressOf()), "Unable to write glyph geometry");
        PdfPath path(*sink.Get(), x, y);
        check(run.fontFace->GetGlyphRunOutline(run.fontEmSize, run.glyphIndices, run.glyphAdvances,
            run.glyphOffsets, run.glyphCount, run.isSideways, run.bidiLevel % 2, &path), "Glyph outline unavailable");
        check(sink->Close(), "Invalid glyph geometry");
        if (!path.seen) return;
        D2D1_RECT_F box{};
        check(shape->GetBounds(nullptr, &box), "Unable to read glyph bounds");
        if (!std::isfinite(box.left) || !std::isfinite(box.top) || !std::isfinite(box.right) ||
            !std::isfinite(box.bottom) || box.left >= box.right || box.top >= box.bottom)
            throw Unsupported("Invalid glyph bounds");
        if (hasInk) {
            bounds = {std::min(bounds.left, box.left), std::min(bounds.top, box.top),
                      std::max(bounds.right, box.right), std::max(bounds.bottom, box.bottom)};
        } else {
            bounds = box;
            hasInk = true;
        }
        auto pdf = path.path();
        pathSize += pdf.size();
        if (pathSize > maxResponse) throw Unsupported("Glyph outlines exceed the size limit");
        if (pointText) paths.push_back({{"run", size_t(style - styles.begin())}, {"path", std::move(pdf)}});
        else tablePath += pdf;
    }

public:
    PathRenderer(ID2D1Factory& geometry, IDWriteFactory2& factory, const FaceReference& tableFace,
                 const std::vector<Style>& styles)
        : geometry(geometry), factory(factory), tableFace(tableFace), styles(styles) {}

    json result(float baseline, float advance) {
        if (!hasInk || !std::isfinite(baseline) || !std::isfinite(advance))
            throw Unsupported("Incomplete visible glyph geometry or spacing");
        json value{{"bounds", {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top}},
                   {"baseline", baseline}, {"advance", advance}};
        if (styles.empty()) value["path"] = std::move(tablePath);
        else value["runs"] = std::move(paths);
        return value;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteTextRenderer) || iid == __uuidof(IDWritePixelSnapping)) {
            *value = this;
            return S_OK;
        }
        *value = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override { *disabled = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* matrix) override { *matrix = {1, 0, 0, 1, 0, 0}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* value) override { *value = 1; return S_OK; }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode,
        const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION* description, IUnknown* effect) override {
        if (!run->glyphCount) return S_OK;
        try { draw(x, y, mode, *run, description, effect); }
        catch (const std::exception&) { return E_FAIL; }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return E_NOTIMPL; }
};

class Outlines {
    ComPtr<IDWriteFactory3> write;
    ComPtr<ID2D1Factory> geometry;
    FontSampleRaster lookup;
    ComPtr<IDWriteFontFallback> noFallback;

    ComPtr<IDWriteTextFormat> format(const std::wstring& family, float size, const wchar_t* locale,
                                      DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
        ComPtr<IDWriteTextFormat> result;
        check(write->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, locale, result.GetAddressOf()), "Font format unavailable");
        return result;
    }

    FaceReference tableFace(const std::wstring& family, DWRITE_FONT_WEIGHT weight) {
        ComPtr<IDWriteFontCollection> system;
        ComPtr<IDWriteFontFamily> found;
        ComPtr<IDWriteFont> face;
        ComPtr<IDWriteFontFace> physical;
        UINT32 index;
        BOOL exists;
        check(static_cast<IDWriteFactory*>(write.Get())->GetSystemFontCollection(system.GetAddressOf()),
            "System font collection unavailable");
        check(system->FindFamilyName(family.c_str(), &index, &exists), "Font family lookup failed");
        if (!exists) throw Unsupported("The selected table family is not installed");
        check(system->GetFontFamily(index, found.GetAddressOf()), "Font family unavailable");
        check(found->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, face.GetAddressOf()), "Table font face unavailable");
        if (weight == DWRITE_FONT_WEIGHT_BOLD && face->GetWeight() < weight &&
            !(face->GetSimulations() & DWRITE_FONT_SIMULATIONS_BOLD))
            throw Unsupported("The selected family has no usable bold face");
        check(face->CreateFontFace(physical.GetAddressOf()), "Table font face unavailable");
        return faceReference(physical.Get());
    }

    ComPtr<IDWriteTextLayout> layout(const std::wstring& text, IDWriteTextFormat& base, bool strict,
                                      float width=10000000.f, bool wrap=false) {
        ComPtr<IDWriteTextLayout> value;
        check(write->CreateTextLayout(text.data(), UINT32(text.size()), &base, width, 10000000.f,
            value.GetAddressOf()), "Text layout unavailable");
        check(value->SetWordWrapping(wrap?DWRITE_WORD_WRAPPING_WRAP:DWRITE_WORD_WRAPPING_NO_WRAP),
            "Unable to set text wrapping");
        if (strict) {
            ComPtr<IDWriteTextLayout2> exact;
            check(value.As(&exact), "Exact font layout unavailable");
            check(exact->SetFontFallback(noFallback.Get()), "Unable to disable font substitution");
        }
        return value;
    }

    json capture(IDWriteTextLayout& layout, const FaceReference& expected, const std::vector<Style>& styles = {},
                 bool allowMultiLine = false) {
        DWRITE_TEXT_METRICS metrics{};
        check(layout.GetMetrics(&metrics), "Text metrics unavailable");
        if (!metrics.lineCount || metrics.lineCount > 256 || (!styles.empty() && !allowMultiLine && metrics.lineCount != 1))
            throw Unsupported("Unsupported number of text lines");
        std::vector<DWRITE_LINE_METRICS> lines(metrics.lineCount);
        UINT32 count = 0;
        check(layout.GetLineMetrics(lines.data(), UINT32(lines.size()), &count), "Line baseline unavailable");
        if (count != lines.size()) throw Unsupported("Text line count changed");
        PathRenderer renderer(*geometry.Get(), *write.Get(), expected, styles);
        check(layout.Draw(nullptr, &renderer, 0, 0), "Unable to reproduce vector glyphs or spacing");
        auto result = renderer.result(lines.front().baseline, metrics.widthIncludingTrailingWhitespace);
        if (allowMultiLine) {
            result["height"] = metrics.height;
            result["line_count"] = metrics.lineCount;
        }
        return result;
    }

    json table(const json& cells, const json& familyValue, bool bold, const json& wraps) {
        if (!cells.is_array() || cells.size() > 96) throw std::invalid_argument("Invalid table cells");
        const bool wrap = !wraps.is_null();
        if (wrap && (!wraps.is_array() || wraps.size() != cells.size()))
            throw std::invalid_argument("Invalid table wrapping options");
        const bool explicitFamily = !familyValue.is_null();
        const auto family = explicitFamily ? wide(familyValue.get<std::string>()) : L"Microsoft YaHei";
        if (family.empty() || family.size() > 256) throw std::invalid_argument("Invalid table font family");
        const auto weight = bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
        const auto expected = explicitFamily ? tableFace(family, weight) : FaceReference{};
        const auto base = format(family, 100, L"zh-CN", weight);
        json results = json::array();
        size_t bytes = 0;
        for (size_t index=0; index<cells.size(); ++index) {
            const auto text = wide(cells.at(index).get<std::string>());
            if (text.empty() || text.size() > (explicitFamily ? 2048u : 256u))
                throw std::invalid_argument("Invalid table cell length");
            float width = 10000000.f;
            auto alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
            if (wrap) {
                const auto& options = wraps.at(index);
                if (!options.is_object() || options.size()!=2 || !options.at("width").is_number())
                    throw std::invalid_argument("Invalid wrapped cell geometry");
                width=options.at("width").get<float>();
                if (!std::isfinite(width) || width<.01f || width>10000000.f)
                    throw std::invalid_argument("Invalid wrapped cell width");
                const auto align=options.at("align").get<std::string>();
                if (align=="center") alignment=DWRITE_TEXT_ALIGNMENT_CENTER;
                else if (align=="right") alignment=DWRITE_TEXT_ALIGNMENT_TRAILING;
                else if (align!="left") throw std::invalid_argument("Invalid wrapped cell alignment");
            }
            auto shaped = layout(text, *base.Get(), explicitFamily, width, wrap);
            if (wrap) {
                check(shaped->SetTextAlignment(alignment), "Wrapped cell alignment unavailable");
                check(shaped->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,120.f,85.f),
                    "Wrapped cell line spacing unavailable");
            }
            ComPtr<IDWriteTextLayout1> spacing;
            check(shaped.As(&spacing), "Table spacing unavailable");
            check(spacing->SetPairKerning(TRUE, {0, UINT32(text.size())}), "Table font kerning unavailable");
            auto result = capture(*shaped.Get(), expected);
            if (wrap) {
                DWRITE_TEXT_METRICS metrics{};
                check(shaped->GetMetrics(&metrics), "Wrapped cell metrics unavailable");
                if (metrics.width>width+.01f)
                    throw Unsupported("The selected column is too narrow for a text cluster");
                result["height"]=metrics.height;
                result["line_count"]=metrics.lineCount;
            }
            bytes += result["path"].get_ref<const std::string&>().size();
            if (bytes > maxResponse) throw Unsupported("Table glyph outlines exceed the size limit");
            results.push_back(std::move(result));
        }
        return results;
    }

    static std::vector<float> advances(IDWriteTextLayout& layout, UINT32 length) {
        std::vector<DWRITE_CLUSTER_METRICS> clusters(length);
        UINT32 actual = 0, start = 0;
        check(layout.GetClusterMetrics(clusters.data(), length, &actual), "Unable to measure spacing clusters");
        std::vector<float> widths(length, -1);
        for (UINT32 i = 0; i < actual; ++i) {
            const auto& cluster = clusters[i];
            if (!cluster.length || cluster.length > length - start)
                throw Unsupported("Incomplete spacing clusters");
            if (cluster.length == 1 && !cluster.isRightToLeft) widths[start] = cluster.width;
            start += cluster.length;
        }
        if (start != length) throw Unsupported("Incomplete spacing clusters");
        return widths;
    }

    json point(const json& line, const std::filesystem::path& directory) {
        const auto text = wide(line.at("text").get<std::string>());
        const auto& runs = line.at("runs");
        const auto& pairs = line.at("kerns");
        if (text.empty() || text.size() > 2048 || !runs.is_array() || runs.empty() || runs.size() > 1024 ||
            !pairs.is_array() || pairs.size() >= text.size() || text.find_first_of(L"\r\n\t") != std::wstring::npos)
            throw std::invalid_argument("Invalid point text line");
        const bool wrap = line.contains("width");
        float wrapWidth = 10000000.f;
        auto alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
        if (wrap) {
            if (!line.at("width").is_number()) throw std::invalid_argument("Invalid paragraph wrap width");
            wrapWidth = line.at("width").get<float>();
            if (!std::isfinite(wrapWidth) || wrapWidth < 1.f || wrapWidth > 10000000.f)
                throw std::invalid_argument("Invalid paragraph wrap width");
            const auto align = line.value("align", std::string("left"));
            if (align == "center") alignment = DWRITE_TEXT_ALIGNMENT_CENTER;
            else if (align == "right") alignment = DWRITE_TEXT_ALIGNMENT_TRAILING;
            else if (align != "left") throw std::invalid_argument("Invalid paragraph alignment");
        }
        const auto base = format(L"Segoe UI", 12, L"zh-CN");
        auto shaped = layout(text, *base.Get(), true, wrapWidth, wrap);
        if (wrap) check(shaped->SetTextAlignment(alignment), "Paragraph alignment unavailable");
        ComPtr<IDWriteTextLayout1> spacing;
        check(shaped.As(&spacing), "Character spacing unavailable");
        std::vector<Style> styles;
        UINT32 end = 0;
        for (const auto& run : runs) {
            const auto left = run.at("from").get<UINT32>(), right = run.at("to").get<UINT32>();
            const float size = run.at("size").get<float>(), tracking = run.at("tracking").get<float>();
            const auto name = wide(run.at("font").get<std::string>());
            const auto locale = wide(run.at("locale").get<std::string>());
            if (left != end || right <= left || right > text.size() || !std::isfinite(size) || size <= 0 || size > 8192 ||
                !std::isfinite(tracking) || std::abs(tracking) > 1000 || name.empty() || name.size() > 128 ||
                (locale != L"zh-CN" && locale != L"en-US"))
                throw std::invalid_argument("Invalid point text style range");
            end = right;
            ComPtr<IDWriteFontFace3> physical;
            ComPtr<IDWriteFactory3> faceFactory;
            ComPtr<IDWriteTextFormat> faceFormat;
            if (!lookup.outlineFace(name, directory, physical, faceFactory, faceFormat))
                throw Unsupported("The exact Photoshop font is unavailable");
            ComPtr<IDWriteFontCollection> collection;
            check(faceFormat->GetFontCollection(collection.GetAddressOf()), "Exact font collection unavailable");
            const auto length = faceFormat->GetFontFamilyNameLength();
            std::wstring family(length + 1, L'\0');
            check(faceFormat->GetFontFamilyName(family.data(), length + 1), "Exact font family unavailable");
            Style style{{left, right - left}, size, tracking, faceReference(physical.Get()), {}};
            const auto range = style.range;
            check(shaped->SetFontCollection(collection.Get(), range), "Cannot set exact font collection");
            check(shaped->SetFontFamilyName(family.c_str(), range), "Cannot set exact font family");
            check(shaped->SetFontWeight(faceFormat->GetFontWeight(), range), "Cannot set exact font weight");
            check(shaped->SetFontStyle(faceFormat->GetFontStyle(), range), "Cannot set exact font style");
            check(shaped->SetFontStretch(faceFormat->GetFontStretch(), range), "Cannot set exact font stretch");
            check(shaped->SetFontSize(size, range), "Cannot set exact font size");
            check(shaped->SetLocaleName(locale.c_str(), range), "Cannot set exact text locale");
            check(spacing->SetPairKerning(TRUE, range), "Automatic pair spacing unavailable");
            if (tracking) check(spacing->SetCharacterSpacing(0, size * tracking / 1000, 0, range),
                "Tracking unavailable");
            // The drawing effect identifies the color run without imposing a different font feature.
            check(write->CreateTypography(style.marker.GetAddressOf()), "Text drawing run unavailable");
            check(shaped->SetDrawingEffect(style.marker.Get(), range), "Cannot bind text drawing run");
            styles.push_back(std::move(style));
        }
        if (end != text.size()) throw std::invalid_argument("Incomplete point text style range");
        struct Adjustment { UINT32 left; float tracking, delta; };
        std::vector<Adjustment> manual;
        for (const auto& pair : pairs) {
            if (!pair.is_array() || pair.size() != 2) throw std::invalid_argument("Invalid manual spacing pair");
            const auto left = pair[0].get<UINT32>();
            const auto value = pair[1].get<int>();
            if (left >= text.size() - 1 || value < -1000 || value > 1000 ||
                (!manual.empty() && manual.back().left >= left))
                throw std::invalid_argument("Invalid manual spacing boundary");
            const auto style = std::find_if(styles.begin(), styles.end(), [left](const Style& s) {
                return s.range.startPosition <= left && left + 1 < s.range.startPosition + s.range.length;
            });
            if (style == styles.end()) throw Unsupported("Manual spacing crosses style boundaries");
            manual.push_back({left, style->size * style->tracking / 1000, style->size * value / 1000});
        }
        if (!manual.empty()) {
            const auto length = UINT32(text.size());
            // A DirectWrite kerning range can affect the pair on either side of its boundary.
            // Only use a single unkerned baseline when every pair has an explicit override.
            if (styles.size() != 1 || manual.size() != length - 1)
                throw Unsupported("Manual spacing requires complete coverage of one text style");
            check(spacing->SetPairKerning(FALSE, {0, length}), "Manual pair mode unavailable");
            ComPtr<IDWriteTypography> typography;
            check(write->CreateTypography(typography.GetAddressOf()), "Manual pair typography unavailable");
            check(typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_KERNING, 0}),
                "Cannot disable font kerning for manual pairs");
            check(shaped->SetTypography(typography.Get(), {0, length}), "Cannot apply manual pair typography");
            const auto before = advances(*shaped.Get(), length);
            if (std::any_of(before.begin(), before.end(), [](float width) {
                    return !std::isfinite(width) || width < 0;
                }))
                throw Unsupported("Manual spacing crosses a shaped text cluster");
            for (const auto& pair : manual) {
                check(spacing->SetCharacterSpacing(0, pair.tracking + pair.delta, 0, {pair.left, 1}),
                    "Manual pair spacing unavailable");
            }
            const auto after = advances(*shaped.Get(), length);
            for (UINT32 index = 0; index < length; ++index) {
                const float delta = index < manual.size() ? manual[index].delta : 0;
                if (!std::isfinite(after[index]) || after[index] < 0 ||
                    std::abs(after[index] - before[index] - delta) > .01f)
                    throw Unsupported("The requested manual pair advance could not be reproduced");
            }
        }
        if (wrap && line.contains("leading")) {
            if (!line.at("leading").is_number()) throw std::invalid_argument("Invalid paragraph leading");
            const float lineSpacing = line.at("leading").get<float>();
            if (!std::isfinite(lineSpacing) || lineSpacing <= 0.f || lineSpacing > 16384.f)
                throw std::invalid_argument("Invalid paragraph leading");
            DWRITE_TEXT_METRICS natural{};
            check(shaped->GetMetrics(&natural), "Natural line metrics unavailable");
            if (!natural.lineCount || natural.lineCount > 256)
                throw Unsupported("Unsupported number of wrapped lines");
            std::vector<DWRITE_LINE_METRICS> naturalLines(natural.lineCount);
            UINT32 naturalCount = 0;
            check(shaped->GetLineMetrics(naturalLines.data(), UINT32(naturalLines.size()), &naturalCount),
                "Natural line baseline unavailable");
            const float firstBaseline = naturalCount ? naturalLines.front().baseline : lineSpacing * .8f;
            if (!std::isfinite(firstBaseline) || firstBaseline <= 0.f)
                throw Unsupported("Invalid paragraph baseline");
            check(shaped->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, lineSpacing, firstBaseline),
                "Paragraph line spacing unavailable");
        }
        return capture(*shaped.Get(), {}, styles, wrap);
    }

public:
    Outlines() {
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory3),
            reinterpret_cast<IUnknown**>(write.GetAddressOf())), "DirectWrite unavailable");
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, geometry.GetAddressOf()), "Direct2D unavailable");
        ComPtr<IDWriteFontFallbackBuilder> builder;
        check(write->CreateFontFallbackBuilder(builder.GetAddressOf()), "Exact font fallback control unavailable");
        check(builder->CreateFontFallback(noFallback.GetAddressOf()), "Exact font fallback control unavailable");
    }

    json read(const json& request) {
        if (request.contains("cells")) {
            if (request.contains("wraps") && !request.at("wraps").is_array())
                throw std::invalid_argument("Invalid table wrapping options");
            return table(request.at("cells"), request.at("family"), request.value("bold", false),
                         request.value("wraps", json()));
        }
        if (request.contains("bold") || request.contains("wraps"))
            throw std::invalid_argument("Table options apply to cell requests");
        const auto& lines = request.at("lines");
        if (!lines.is_array() || lines.empty() || lines.size() > 256) throw std::invalid_argument("Invalid point text request");
        const auto directory = std::filesystem::u8path(request.at("directory").get<std::string>());
        json results = json::array();
        size_t bytes = 0;
        for (const auto& line : lines) {
            auto result = point(line, directory);
            for (const auto& run : result["runs"]) bytes += run["path"].get_ref<const std::string&>().size();
            if (bytes > maxResponse) throw Unsupported("Point text glyph outlines exceed the size limit");
            results.push_back(std::move(result));
        }
        return results;
    }
};

std::string reply(Outlines& shaper, const std::string& line) {
    try {
        const auto request = json::parse(line);
        auto outlines = shaper.read(request);
        json response{{"status", 0}, {"outlines", std::move(outlines)}};
        if (request.value("bold", false)) response["bold"] = true;
        if (request.contains("wraps")) response["wraps"] = true;
        auto value = response.dump();
        if (value.size() >= maxResponse) throw Unsupported("Glyph response exceeds the size limit");
        return value;
    } catch (const Unsupported& e) {
        return json{{"status", 3}, {"message", e.what()}}.dump();
    } catch (const std::invalid_argument& e) {
        return json{{"status", 2}, {"message", e.what()}}.dump();
    } catch (const json::exception& e) {
        return json{{"status", 2}, {"message", e.what()}}.dump();
    } catch (const std::exception&) {
        return R"({"status":1,"message":"Glyph layout failed"})";
    }
}
}

int main(int argc, char** argv) {
    std::ios_base::sync_with_stdio(false);
    std::cin.tie(nullptr);
    if (argc != 2 || (std::string_view(argv[1]) != "--glyph-outlines" &&
                      std::string_view(argv[1]) != "--glyph-outlines-daemon")) return 2;
    const bool daemon = std::string_view(argv[1]) == "--glyph-outlines-daemon";
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized)) return 1;
    const auto run = [&] {
        try {
            Outlines shaper;
            std::string line;
            char ch = 0;
            do {
                line.clear();
                while (line.size() <= maxRequest && std::cin.get(ch) && ch != '\n') line.push_back(ch);
                if (line.size() > maxRequest) return 2;
                if (line.empty() && !std::cin) break;
                std::cout << reply(shaper, line) << std::endl;
                if (!std::cout) return 1;
            } while (daemon && std::cin);
            return 0;
        } catch (const std::exception&) {
            return 1;
        }
    };
    const int result = run();
    CoUninitialize();
    return result;
}
