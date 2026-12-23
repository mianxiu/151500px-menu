#pragma once
#include <stdexcept>

// The backend has already shaped these paths and composed the PDF page.
// The canvas only executes the typed geometry, including both PDF clips.
class TableNativeDrawing {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Placement {
        size_t path;
        D2D1::Matrix3x2F at;
    };
    struct Draw {
        Placement placed;
        std::vector<Placement> clips;
        D2D1_COLOR_F color;
        float width;
    };
    std::vector<Ptr<ID2D1PathGeometry>> geometry;
    std::vector<std::optional<D2D1_RECT_F>> rectPaths;
    std::vector<Draw> draws;
    mutable Ptr<ID2D1SolidColorBrush> cachedBrush;
    uint64_t deviceGeneration=0;
    bool loaded=false;

    static float number(const Json& value,float minimum,float maximum){
        if(!value.is_number())throw std::invalid_argument("Invalid table drawing number");
        const auto result=value.get<double>();
        if(!std::isfinite(result) || result<minimum || result>maximum)
            throw std::invalid_argument("Table drawing number is out of range");
        return float(result);
    }

    static D2D1_POINT_2F point(const Json& command,size_t i){
        return D2D1::Point2F(number(command.at(i),-1e6f,1e6f),number(command.at(i+1),-1e6f,1e6f));
    }

    static Placement place(const Json& path,const Json& at,size_t pathCount){
        if(!path.is_number_integer() || path.get<double>()<0 || path.get<double>()>=pathCount ||
           !at.is_array() || at.size()!=3)
            throw std::invalid_argument("Invalid table drawing placement");
        const auto zoom=number(at[0],1e-6f,1e6f);
        return {path.get<size_t>(),D2D1::Matrix3x2F::Scale(zoom,zoom)*
            D2D1::Matrix3x2F::Translation(number(at[1],-1e6f,1e6f),number(at[2],-1e6f,1e6f))};
    }

    static Ptr<ID2D1PathGeometry> makePath(ID2D1Factory& factory,const Json& path,size_t& budget,std::optional<D2D1_RECT_F>& rectOut){
        Ptr<ID2D1PathGeometry> result;
        Ptr<ID2D1GeometrySink> sink;
        const auto& segments=path.at("segments");
        if(!segments.is_array() || segments.empty() || segments.size()>budget ||
           FAILED(factory.CreatePathGeometry(result.GetAddressOf())) || FAILED(result->Open(sink.GetAddressOf())))
            throw std::invalid_argument("Invalid table drawing geometry");
        budget-=segments.size();
        rectOut.reset();
        sink->SetFillMode(path.at("alternate").get<bool>()?D2D1_FILL_MODE_ALTERNATE:D2D1_FILL_MODE_WINDING);
        bool open=false;
        for(const auto& command:segments){
            if(!command.is_array() || command.empty())throw std::invalid_argument("Invalid table path segment");
            const auto kind=command.at(0).get<std::string>();
            if(kind=="m" && command.size()==3){
                if(open)sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->BeginFigure(point(command,1),D2D1_FIGURE_BEGIN_FILLED);open=true;
            }else if(kind=="l" && command.size()==3 && open){
                sink->AddLine(point(command,1));
            }else if(kind=="c" && command.size()==7 && open){
                const D2D1_BEZIER_SEGMENT curve={point(command,1),point(command,3),point(command,5)};
                sink->AddBezier(curve);
            }else if(kind=="h" && command.size()==1 && open){
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);open=false;
            }else if(kind=="re" && command.size()==5 && !open){
                const auto pos=point(command,1);
                const float w=number(command[3],0.f,30000.f),h=number(command[4],0.f,30000.f);
                if(segments.size()==1)rectOut=D2D1::RectF(pos.x,pos.y,pos.x+w,pos.y+h);
                sink->BeginFigure(pos,D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine({pos.x+w,pos.y});
                sink->AddLine({pos.x+w,pos.y+h});
                sink->AddLine({pos.x,pos.y+h});
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            }else throw std::invalid_argument("Unsupported table path segment");
        }
        if(open)sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if(FAILED(sink->Close()))throw std::invalid_argument("Direct2D rejected the table path");
        return result;
    }

public:
    bool current(uint64_t generation)const{return loaded && deviceGeneration==generation;}

    void load(ID2D1DeviceContext& painter,const Json& drawing,uint64_t generation){
        TableNativeDrawing next;
        Ptr<ID2D1Factory> factory;
        painter.GetFactory(factory.GetAddressOf());
        size_t budget=1<<18;
        const auto& paths=drawing.at("paths");
        const auto& operations=drawing.at("draws");
        if(!factory || !paths.is_array() || paths.size()>4096 || !operations.is_array() || operations.size()>4096)
            throw std::invalid_argument("Table drawing exceeds the limit");
        next.geometry.reserve(paths.size());
        next.rectPaths.reserve(paths.size());
        for(const auto& path:paths){
            std::optional<D2D1_RECT_F> rect;
            next.geometry.push_back(makePath(*factory.Get(),path,budget,rect));
            next.rectPaths.push_back(rect);
        }
        next.draws.reserve(operations.size());
        for(const auto& operation:operations){
            const auto& ink=operation.at("color");
            const auto& clipped=operation.at("clip");
            if(!ink.is_array() || ink.size()!=3 || !clipped.is_array() || clipped.size()>8)
                throw std::invalid_argument("Invalid table drawing colors or clips");
            Draw draw{place(operation.at("path"),operation.at("at"),next.geometry.size()),{},
                D2D1::ColorF(number(ink[0],0,1),number(ink[1],0,1),number(ink[2],0,1)),number(operation.at("width"),0,30000)};
            for(const auto& clip:clipped){
                if(!clip.is_array() || clip.size()!=2)throw std::invalid_argument("Invalid table drawing clip");
                draw.clips.push_back(place(clip[0],clip[1],next.geometry.size()));
            }
            next.draws.push_back(std::move(draw));
        }
        // A fully transparent table has no paint. It is still a valid preview.
        next.deviceGeneration=generation;next.loaded=true;
        *this=std::move(next);
    }

    static bool clippingSelfTest(ID2D1DeviceContext& painter){
        TableNativeDrawing fixture;
        fixture.load(painter,Json::parse(R"({
            "paths":[{"alternate":true,"segments":[["re",4,4,24,24],["re",12,12,8,8]]},
                     {"alternate":false,"segments":[["re",10,6,18,20]]}],
            "draws":[{"path":0,"at":[1,0,0],"clip":[[1,[1,0,0]]],"color":[1,0,0],"width":0}]
        })"),0);
        constexpr D2D1_SIZE_U size{32,32};
        const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
        Ptr<ID2D1Bitmap1> target,pixels;
        if(FAILED(painter.CreateBitmap(size,nullptr,0,D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,format,96,96),target.GetAddressOf())) ||
           FAILED(painter.CreateBitmap(size,nullptr,0,D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96),pixels.GetAddressOf())))return false;
        Ptr<ID2D1Image> previous;
        D2D1_MATRIX_3X2_F transform;
        painter.GetTarget(previous.GetAddressOf());
        painter.GetTransform(&transform);
        painter.SetTarget(target.Get());
        painter.BeginDraw();
        painter.Clear(D2D1::ColorF(0,0,0,0));
        const bool cleared=SUCCEEDED(painter.EndDraw());
        const bool rendered=cleared && fixture.render(painter,D2D1::Matrix3x2F::Identity(),D2D1::RectF(0,0,32,32));
        painter.SetTarget(previous.Get());
        painter.SetTransform(transform);
        D2D1_MAPPED_RECT mapped{};
        if(!rendered || FAILED(pixels->CopyFromBitmap(nullptr,target.Get(),nullptr)) ||
           FAILED(pixels->Map(D2D1_MAP_OPTIONS_READ,&mapped)))return false;
        const auto pixel=[&](size_t x,size_t y){return mapped.bits+y*mapped.pitch+x*4;};
        const bool passed=pixel(5,10)[3]==0 && pixel(15,15)[3]==0 &&
            pixel(11,10)[2]==255 && pixel(11,10)[3]==255;
        return SUCCEEDED(pixels->Unmap()) && passed;
    }

    bool render(ID2D1DeviceContext& painter,const D2D1::Matrix3x2F& tableToScreen,D2D1_RECT_F screenClip)const{
        if(!cachedBrush && FAILED(painter.CreateSolidColorBrush(D2D1::ColorF(0,0,0),cachedBrush.GetAddressOf())))return false;
        auto* brush=cachedBrush.Get();
        painter.BeginDraw();
        painter.SetTransform(D2D1::Matrix3x2F::Identity());
        painter.PushAxisAlignedClip(screenClip,D2D1_ANTIALIAS_MODE_ALIASED);
        for(const auto& operation:draws){
            // Track whether each pushed clip used a fast axis-aligned clip vs a layer.
            bool axisClip[8]{};
            for(size_t i=0;i<operation.clips.size();++i){
                const auto& clip=operation.clips[i];
                if(rectPaths[clip.path]){
                    painter.SetTransform(clip.at*tableToScreen);
                    painter.PushAxisAlignedClip(*rectPaths[clip.path],D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    axisClip[i]=true;
                }else{
                    painter.SetTransform(tableToScreen);
                    D2D1_RECT_F bounds=D2D1::InfiniteRect();
                    D2D1_RECT_F geomBounds{};
                    if(SUCCEEDED(geometry[clip.path]->GetBounds(clip.at,&geomBounds)))bounds=geomBounds;
                    painter.PushLayer(D2D1::LayerParameters(bounds,geometry[clip.path].Get(),
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,clip.at),nullptr);
                    axisClip[i]=false;
                }
            }
            painter.SetTransform(operation.placed.at*tableToScreen);
            brush->SetColor(operation.color);
            if(operation.width>0)painter.DrawGeometry(geometry[operation.placed.path].Get(),brush,operation.width);
            else painter.FillGeometry(geometry[operation.placed.path].Get(),brush);
            for(size_t i=operation.clips.size();i-->0;){
                if(axisClip[i])painter.PopAxisAlignedClip();
                else painter.PopLayer();
            }
        }
        painter.PopAxisAlignedClip();
        painter.SetTransform(D2D1::Matrix3x2F::Identity());
        return SUCCEEDED(painter.EndDraw());
    }
};
