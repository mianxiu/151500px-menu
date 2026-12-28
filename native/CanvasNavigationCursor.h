#pragma once
#include <optional>

enum class CanvasPointer { normal, focus, zoom, rotate, hand, grabbing };

struct CanvasCursorCache {
    ULONG_PTR gdiplus=0;
    std::map<std::pair<CanvasPointer,int>,HCURSOR> icons;
    CanvasCursorCache(){Gdiplus::GdiplusStartupInput options;Gdiplus::GdiplusStartup(&gdiplus,&options,nullptr);}
    ~CanvasCursorCache(){for(const auto& entry:icons)DestroyCursor(entry.second);if(gdiplus)Gdiplus::GdiplusShutdown(gdiplus);}
};

inline std::optional<CanvasCursorCache>& canvasCursorOwner(){
    static std::optional<CanvasCursorCache> cache;
    return cache;
}

inline HCURSOR canvasNavigationCursor(CanvasPointer tool,UINT dpi){
    if(tool==CanvasPointer::normal)return nullptr;
    auto& owner=canvasCursorOwner();
    if(!owner)owner.emplace();
    auto& cache=*owner;
    const int side=std::clamp(MulDiv(32,int(dpi),96),24,128);
    const auto key=std::make_pair(tool,side);
    if(const auto found=cache.icons.find(key);found!=cache.icons.end())return found->second;
    if(!cache.gdiplus)return nullptr;
    using namespace Gdiplus;
    Bitmap bitmap(side,side,PixelFormat32bppARGB);
    PointF hot(12,12);
    {
        Graphics g(&bitmap);g.Clear(Color::Transparent);g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.ScaleTransform(float(side)/32,float(side)/32);
        GraphicsPath path;
        auto line=[&](std::initializer_list<PointF> points){
            path.StartFigure();path.AddLines(points.begin(),int(points.size()));
        };
        if(tool==CanvasPointer::zoom){
            path.AddEllipse(4,4,15,15);
            line({{17,17},{25,25}});line({{8,11.5f},{15,11.5f}});line({{11.5f,8},{11.5f,15}});
        }else if(tool==CanvasPointer::rotate){
            path.AddArc(4,4,19,19,48,270);
            line({{16,7},{22,7},{22,1}});hot={13.5f,13.5f};
        }else if(tool==CanvasPointer::focus){
            line({{5,11},{5,5},{11,5}});line({{17,5},{23,5},{23,11}});
            line({{23,17},{23,23},{17,23}});line({{11,23},{5,23},{5,17}});
            path.AddEllipse(12,12,4,4);hot={14,14};
        }else{
            if(tool==CanvasPointer::hand)
                line({{11,24},{6,18},{3,14},{4,12},{6,12},{9,15},{7,6},{8,4},{10,5},{12,12},
                      {11,3},{12,2},{14,3},{15,12},{16,4},{18,3},{19,5},{18,13},{21,7},{23,7},
                      {24,9},{22,20},{19,25},{18,27},{12,27}});
            else
                line({{10,23},{5,17},{4,13},{6,11},{9,13},{9,8},{11,6},{14,7},{16,5},{19,6},
                      {21,6},{23,8},{25,9},{25,15},{23,21},{20,24},{19,26},{12,26}});
            path.CloseFigure();hot={14,15};
            SolidBrush fill(Color::White);g.FillPath(&fill,&path);
        }
        Pen contrast(Color::White,3.6f),stroke(Color::Black,1.6f);
        contrast.SetLineJoin(LineJoinRound);stroke.SetLineJoin(LineJoinRound);
        g.DrawPath(&contrast,&path);g.DrawPath(&stroke,&path);
    }
    HICON icon=nullptr;ICONINFO info{};HCURSOR cursor=nullptr;
    if(bitmap.GetHICON(&icon)==Ok && GetIconInfo(icon,&info)){
        info.fIcon=FALSE;
        info.xHotspot=DWORD(std::lround(hot.X*side/32));info.yHotspot=DWORD(std::lround(hot.Y*side/32));
        cursor=CreateIconIndirect(&info);DeleteObject(info.hbmColor);DeleteObject(info.hbmMask);
    }
    if(icon)DestroyIcon(icon);
    if(cursor)cache.icons.emplace(key,cursor);
    return cursor;
}
