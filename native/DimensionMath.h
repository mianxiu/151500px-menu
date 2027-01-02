#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <random>
#include <optional>
#include <string>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Pure 2D / 3D-XYZ (Perspective Box, Perspective Cylinder, Orthographic/Axonometric)
// multi-rig dimensioning geometry engine.
// All coordinates are in Photoshop document pixel space so live preview and PS vector output match 1:1.
namespace DimensionMath {

struct Vec2 {
    double x = 0.0, y = 0.0;
    Vec2 operator+(Vec2 b) const { return {x + b.x, y + b.y}; }
    Vec2 operator-(Vec2 b) const { return {x - b.x, y - b.y}; }
    Vec2 operator*(double s) const { return {x * s, y * s}; }
    double dot(Vec2 b) const { return x * b.x + y * b.y; }
    double cross(Vec2 b) const { return x * b.y - y * b.x; }
    double lengthSq() const { return x * x + y * y; }
    double length() const { return std::hypot(x, y); }
    Vec2 normalized(Vec2 fallback = {1.0, 0.0}) const {
        const double len = length();
        return len > 1e-9 ? Vec2{x / len, y / len} : fallback;
    }
    Vec2 perp() const { return {-y, x}; }
};

// Hit-test in screen pixels after zoom and perspective. The selected item's
// handles are painted over the label. Only the pencil is painted above them.
template<class Point>
inline int selectedHitPart(Point mouse, Point p1, Point p2, Point diamond,
                           double scale, bool onPencil, bool onLabel) {
    if (onPencil) return 6;
    int part = onLabel ? 5 : 0;
    double nearest = 1e30;
    const auto consider = [&](Point point, int candidate, double radius) {
        const double dx = mouse.x - point.x, dy = mouse.y - point.y;
        const double d2 = dx*dx + dy*dy;
        if (d2 <= radius*radius && d2 < nearest) {
            nearest = d2;
            part = candidate;
        }
    };
    consider(diamond, 4, 13*scale);
    consider(p1, 1, 11*scale);
    consider(p2, 2, 11*scale);
    return part;
}

enum class Projection { OrthoAxes = 0, PerspectiveBox = 1, Cylinder = 2 };
enum class Unit { mm = 0, cm = 1, m = 2, px = 3, inch = 4 };
enum class ArrowStyle { SolidArrow = 0, OpenArrow = 1, Tick = 2, Slash = 3, Dot = 4, Diamond = 5, OpenDot = 6 };
enum class LineStyle { Solid = 0, Dashed = 1, DashDot = 2 };
enum class TextBadge { None = 0, Light = 1, Dark = 2, Accent = 3 };
enum class MeasureKind { Length = 0, Diameter = 1, Radius = 2 };
enum class TextOrientation { Horizontal = 0, ParallelLine = 1, FaceAligned = 2 };

inline const char* lineStyleKey(LineStyle s) {
    switch (s) {
    case LineStyle::Dashed: return "dashed";
    case LineStyle::DashDot: return "dashdot";
    default: return "solid";
    }
}

inline const char* projectionKey(Projection p) {
    switch (p) {
    case Projection::PerspectiveBox: return "perspective";
    case Projection::Cylinder: return "cylinder";
    case Projection::OrthoAxes: return "ortho";
    }
    return "perspective";
}

inline const char* projectionLabel(Projection p) {
    switch (p) {
    case Projection::PerspectiveBox: return "透视盒";
    case Projection::Cylinder: return "圆柱";
    case Projection::OrthoAxes: return "轴测";
    }
    return "透视盒";
}

inline Projection parseProjection(const std::string& s) {
    if (s == "perspective") return Projection::PerspectiveBox;
    if (s == "cylinder") return Projection::Cylinder;
    return Projection::OrthoAxes;
}

inline const char* unitLabel(Unit u, bool uppercase = false) {
    if (uppercase) {
        switch (u) {
        case Unit::mm: return "MM";
        case Unit::cm: return "CM";
        case Unit::m: return "M";
        case Unit::px: return "PX";
        case Unit::inch: return "IN";
        }
    }
    switch (u) {
    case Unit::mm: return "mm";
    case Unit::cm: return "cm";
    case Unit::m: return "m";
    case Unit::px: return "px";
    case Unit::inch: return "in";
    }
    return "mm";
}

inline Unit parseUnit(const std::string& s) {
    if (s == "cm") return Unit::cm;
    if (s == "m") return Unit::m;
    if (s == "px") return Unit::px;
    if (s == "in" || s == "inch") return Unit::inch;
    return Unit::mm;
}

struct VanishingPoint {
    bool finite = false;
    Vec2 pt{};
    Vec2 dir{1.0, 0.0};
};

// Intersect infinite lines (a1,a2) and (b1,b2). Returns false if nearly parallel.
inline bool intersectLines(Vec2 a1, Vec2 a2, Vec2 b1, Vec2 b2, Vec2& out, double minSin = 0.014) {
    const Vec2 da = a2 - a1, db = b2 - b1;
    const double la = da.length(), lb = db.length();
    if (la < 1e-6 || lb < 1e-6) return false;
    const double denom = da.cross(db);
    if (std::abs(denom) / (la * lb) < minSin) return false;
    const double t = (b1 - a1).cross(db) / denom;
    if (!std::isfinite(t)) return false;
    out = a1 + da * t;
    return std::isfinite(out.x) && std::isfinite(out.y);
}

using Ink = std::array<int,3>;
// Serialized values. Classic preserves the placement of pre-layout sources.
enum class LabelLayout { Auto, OutsideArrows, End, Leader, Classic };
enum class LabelSide { Auto, Left, Right };
struct LabelFit {
    LabelLayout layout = LabelLayout::Auto;
    LabelSide side = LabelSide::Auto;
    Json json() const { return Json::array({int(layout), int(side)}); }
    static bool read(const Json& value, LabelFit& fit) {
        if (!value.is_array() || value.size()!=2 || !value[0].is_number_integer() ||
            !value[1].is_number_integer() || value[0]<0 || value[0]>int(LabelLayout::Classic) ||
            value[1]<0 || value[1]>int(LabelSide::Right)) return false;
        fit = {LabelLayout(value[0].get<int>()), LabelSide(value[1].get<int>())};
        return true;
    }
};

struct Style {
    LabelFit labelFit;
    // Session data, shared across history snapshots. Never write screen metrics into XMP.
    Vec2 canvasSize{};
    using TextWidths = std::unordered_map<std::string,double>;
    std::shared_ptr<TextWidths> textWidths;

    std::string fontPS;
    std::optional<Ink> arrowInk,textInk,badgeInk,borderInk;
    std::array<Ink,5> axisInks{{{235,78,72},{62,196,108},{72,148,252},{255,196,54},{242,138,48}}};
    Ink lineInk(int axis,int kind)const{
        return axisColorCoding?axisInks[kind==1 || kind==2?4:std::clamp(axis,0,3)]:color;
    }
    std::array<int, 3> color{255, 68, 68};
    double strokeWidth = 2.0;
    double fontSize = 20.0; // document pixels (converted to pt by 72 / docResolution on PS write)
    ArrowStyle arrow = ArrowStyle::SolidArrow;
    LineStyle lineStyle = LineStyle::Solid;
    TextBadge textBadge = TextBadge::None;
    bool textBold = false;
    bool textHorizontal = false;
    TextOrientation textOrientation = TextOrientation::FaceAligned;
    bool textBreakLine = true;
    bool uppercaseUnits = false;
    bool axisColorCoding = false;
    bool placeInSizeGroup = true;
    bool autoLockGroup = true;
    double extGap = 8.0;
    double extOvershoot = 10.0;
    double arrowSize = 12.0;
};

struct Item {
    int id = 1;
    int rigId = 1; // 0 = standalone Free 2D (no 3D rig), >0 = bound rig ID
    Vec2 p1{}, p2{};
    int axis = 0;        // 0=X (or Cylinder Ø/R), 1=Y, 2=Z (or Cylinder H), 3=Free2D
    int extAxis = 2;     // 0=X, 1=Y, 2=Z, 3=Perpendicular
    double offset = 48.0;
    int measureKind = 0; // 0=Length, 1=Diameter (Ø), 2=Radius (R)
    bool customExt = false;
    Vec2 customExtDir{0.0, -1.0};
    std::string customLabel;
    std::optional<LabelFit> labelFit; // unset follows group
    double ellipseRatio = 0; // Second / first semi-axis. Zero for ordinary dimensions.
    double ellipseAngle = 0; // Parameter of the measured ray in the guide's original axes.
    double ellipseTrueRadius = 0; // Major semi-axis in doc px when measuring a perspective ellipse plane.
};

// An ellipse is a construction aid. Only its measured segment is rendered in
// Photoshop. The second axis survives round trips without duplicating endpoints.
struct EllipseGuide {
    Vec2 center{}, radius{1,0};
    double depth = 1;

    double majorRadius() const { return std::max(radius.length(), depth); }
    Vec2 crossRadius() const { return radius.normalized().perp() * depth; }
    Vec2 point(double t) const { return center + radius * std::cos(t) + crossRadius() * std::sin(t); }
    Vec2 rayVector(double t) const { return radius * std::cos(t) + crossRadius() * std::sin(t); }
    Vec2 tangentVector(double t) const { return radius * (-std::sin(t)) + crossRadius() * std::cos(t); }
    double angleForPoint(Vec2 p) const {
        const auto d = p - center;
        const auto unit = radius.normalized();
        const double u = d.dot(unit) / std::max(1.0, radius.length());
        const double v = d.dot(unit.perp()) / std::max(1.0, depth);
        return std::atan2(v, u);
    }
    bool contains(Vec2 p) const {
        const auto d = p - center, unit = radius.normalized();
        return std::hypot(d.dot(unit) / std::max(1.0, radius.length()),
                          d.dot(unit.perp()) / std::max(1.0, depth)) <= 1.0;
    }
    void fitBox(Vec2 a, Vec2 b, bool circle) {
        center = (a + b) * .5;
        const double w = std::max(1.0, std::abs(b.x-a.x) * .5);
        const double h = std::max(1.0, std::abs(b.y-a.y) * .5);
        radius = h > w && !circle ? Vec2{0,h} : Vec2{std::max(w,h),0};
        depth = circle ? radius.length() : std::min(w,h);
    }
    static EllipseGuide fromItem(const Item& item) {
        const auto c = item.measureKind == 2 ? item.p1 : (item.p1 + item.p2) * .5;
        const Vec2 ray = item.p2-c;
        const double x = std::cos(item.ellipseAngle), y = item.ellipseRatio * std::sin(item.ellipseAngle);
        const Vec2 first = (ray*x - ray.perp()*y) * (1.0 / std::max(1e-12, x*x + y*y));
        return {c, first, first.length() * item.ellipseRatio};
    }
    void measure(Item& item, int kind, double theta = 0.0, bool trueCircle = false) const {
        item.rigId = 0;
        item.axis = item.extAxis = 3;
        item.measureKind = kind;
        const Vec2 ray = std::abs(theta) < 1e-9 ? radius : rayVector(theta);
        item.p1 = kind == 2 ? center : center - ray;
        item.p2 = center + ray;
        if (std::abs(theta) < 1e-9) {
            item.customExt = false;
        } else {
            const Vec2 conj = tangentVector(theta);
            item.customExt = true;
            item.customExtDir = conj.normalized(ray.normalized().perp());
        }
        item.ellipseRatio = depth / std::max(1.0, radius.length());
        item.ellipseAngle = theta;
        item.ellipseTrueRadius = trueCircle ? majorRadius() : 0.0;
    }
};

struct Rig {
    int id = 1;
    std::string name = "物体 1";
    bool visible = true;
    Projection projection = Projection::PerspectiveBox;
    Unit unit = Unit::mm;
    int decimals = 1;
    bool uniformScale = true;
    Vec2 origin{200.0, 320.0};
    // Box/Ortho: 0=X, 1=Y, 2=Z
    // Cylinder:  origin=C0 (bottom center), axisEnd[0]=R0 (bottom right rim),
    //            axisEnd[1]=E0 (bottom front minor-axis point for ellipse tilt/flatness),
    //            axisEnd[2]=C1 (top center), corner[0]=R1 (top right rim for perspective taper)
    std::array<Vec2, 3> axisEnd{{{380.0, 380.0}, {60.0, 380.0}, {200.0, 140.0}}};
    // Box perspective far corners: 0=XY, 1=XZ, 2=YZ (Cylinder uses corner[0]=R1)
    std::array<Vec2, 3> corner{{{240.0, 440.0}, {380.0, 200.0}, {60.0, 200.0}}};
    // Box/Ortho: [0]=X, [1]=Y, [2]=Z; Cylinder: [0]=Bottom Diameter Ø, [1]=Top Diameter (auto), [2]=Height H
    std::array<double, 3> refLength{100.0, 100.0, 100.0};

    void syncOrthoCorners() {
        corner[0] = axisEnd[0] + axisEnd[1] - origin; // XY
        corner[1] = axisEnd[0] + axisEnd[2] - origin; // XZ
        corner[2] = axisEnd[1] + axisEnd[2] - origin; // YZ
    }

    // Ensure cylinder ellipse minor-axis point E0 stays perpendicular to R0-C0 with valid flatness,
    // and keep corner[1..2] synced for convenience.
    void syncCylinderHandles(bool preserveTopTaper = true) {
        const Vec2 u0 = axisEnd[0] - origin;
        const double r0 = std::max(8.0, u0.length());
        const Vec2 u0Dir = u0.normalized({1.0, 0.0});
        Vec2 n0 = u0Dir.perp();
        const Vec2 hAxis = (axisEnd[2] - origin).normalized({0.0, -1.0});
        // Orient minor-axis handle toward the "front" (opposite of upward height axis)
        if (n0.dot(hAxis) > 0.0) n0 = n0 * -1.0;
        const double rawB = std::abs((axisEnd[1] - origin).dot(n0));
        const double b0 = std::clamp(rawB > 1.0 ? rawB : r0 * 0.32, r0 * 0.08, r0 * 0.92);
        axisEnd[1] = origin + n0 * b0;
        if (!preserveTopTaper) {
            corner[0] = axisEnd[2] + u0 * 0.94;
        }
        corner[1] = axisEnd[0] + (axisEnd[2] - origin);
        corner[2] = axisEnd[1] + (axisEnd[2] - origin);
    }

    void resetForDocument(double docW, double docH, Projection proj = Projection::PerspectiveBox,
                          double offsetX = 0.0, double offsetY = 0.0) {
        projection = proj;
        const double cx = std::clamp(docW * 0.5 + offsetX, docW * 0.16, docW * 0.84);
        const double cy = std::clamp(docH * 0.62 + offsetY, docH * 0.25, docH * 0.86);
        const double span = std::clamp(std::min(docW, docH) * 0.22, 42.0, 560.0);
        origin = {cx, cy};
        if (proj == Projection::OrthoAxes) {
            const double cos30 = 0.86602540378, sin30 = 0.5;
            axisEnd[0] = {cx + span * cos30, cy - span * sin30};
            axisEnd[1] = {cx - span * cos30, cy - span * sin30};
            axisEnd[2] = {cx, cy - span};
            syncOrthoCorners();
            refLength = {100.0, 100.0, 100.0};
        } else if (proj == Projection::PerspectiveBox) {
            // Natural two-point perspective starter cube (true projective 100x100x100 cube so X/Y/Z all measure 100.0)
            auto p3 = [&](double x, double y, double z) -> Vec2 {
                const double kx = x * 0.86 - y * 0.86;
                const double ky = -x * 0.28 - y * 0.28 - z * 0.96;
                const double kz = 7.2 + x * 0.44 + y * 0.44;
                const double f = (span * 7.2) / kz;
                return {cx + kx * f, cy + ky * f};
            };
            origin = p3(0, 0, 0);
            axisEnd[0] = p3(1, 0, 0);
            axisEnd[1] = p3(0, 1, 0);
            axisEnd[2] = p3(0, 0, 1);
            corner[0] = p3(1, 1, 0);
            corner[1] = p3(1, 0, 1);
            corner[2] = p3(0, 1, 1);
            refLength = {100.0, 100.0, 100.0};
        } else {
            // Perspective Cylinder (upright bottle/can starter with subtle upward perspective taper)
            const double radiusPx = span * 0.44;
            const double heightPx = span * 1.25;
            origin = {cx, cy + span * 0.10};                           // C0 bottom center
            axisEnd[0] = {origin.x + radiusPx, origin.y};              // R0 bottom right rim
            axisEnd[1] = {origin.x, origin.y + radiusPx * 0.32};       // E0 bottom front ellipse point
            axisEnd[2] = {origin.x, origin.y - heightPx};              // C1 top center
            corner[0] = {axisEnd[2].x + radiusPx * 0.94, axisEnd[2].y}; // R1 top right rim (subtle perspective)
            syncCylinderHandles(true);
            refLength = {80.0, 80.0, 160.0};
        }
    }

    // Legacy bool overload kept for compatibility with callers/tests
    void resetForDocument(double docW, double docH, bool perspective) {
        resetForDocument(docW, docH, perspective ? Projection::PerspectiveBox : Projection::OrthoAxes);
    }

    void moveOrigin(Vec2 next) {
        const Vec2 delta = next - origin;
        origin = next;
        for (auto& e : axisEnd) e = e + delta;
        for (auto& c : corner) c = c + delta;
    }

    void translate(Vec2 delta) {
        origin = origin + delta;
        for (auto& e : axisEnd) e = e + delta;
        for (auto& c : corner) c = c + delta;
    }

    Vec2 center() const {
        if (projection == Projection::Cylinder) {
            return (origin + axisEnd[2]) * 0.5;
        }
        return (origin + axisEnd[0] + axisEnd[1] + axisEnd[2] +
                corner[0] + corner[1] + corner[2] + farCornerXYZ()) * 0.125;
    }

    void scaleAround(Vec2 pivot, double factor) {
        if (!std::isfinite(factor) || factor <= 0.0) return;
        const double maxSpan = std::max({
            (axisEnd[0] - origin).length(),
            (axisEnd[1] - origin).length(),
            (axisEnd[2] - origin).length(),
            1.0
        });
        const double clamped = std::clamp(factor, 16.0 / maxSpan, 20000.0 / maxSpan);
        auto sc = [&](Vec2 p) -> Vec2 { return pivot + (p - pivot) * clamped; };
        origin = sc(origin);
        for (auto& e : axisEnd) e = sc(e);
        for (auto& c : corner) c = sc(c);
        if (projection == Projection::Cylinder) syncCylinderHandles(true);
    }

    void bounds(Vec2& mn, Vec2& mx) const {
        mn = {1e18, 1e18};
        mx = {-1e18, -1e18};
        auto include = [&](Vec2 p) {
            mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y);
            mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y);
        };
        if (projection == Projection::Cylinder) {
            for (const auto& p : cylEllipsePoints(0.0, 24)) include(p);
            for (const auto& p : cylEllipsePoints(1.0, 24)) include(p);
        } else {
            include(origin);
            for (const auto& e : axisEnd) include(e);
            for (const auto& c : corner) include(c);
            include(farCornerXYZ());
        }
    }

    static bool pointInTri(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
        const double d1 = (p - b).cross(a - b);
        const double d2 = (p - c).cross(b - c);
        const double d3 = (p - a).cross(c - a);
        const bool hasNeg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
        const bool hasPos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
        return !(hasNeg && hasPos);
    }

    static bool pointInQuad(Vec2 p, Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
        return pointInTri(p, a, b, c) || pointInTri(p, a, c, d);
    }

    bool hitBody(Vec2 pt) const {
        if (projection == Projection::Cylinder) {
            auto inEllipse = [&](double t) -> bool {
                const Vec2 c = cylCenter(t);
                const Vec2 u = cylMajorVec(t);
                const Vec2 v = cylMinorVec(t);
                const double lu2 = std::max(1.0, u.lengthSq());
                const double lv2 = std::max(1.0, v.lengthSq());
                const Vec2 rel = pt - c;
                const double nx = rel.dot(u) / lu2;
                const double ny = rel.dot(v) / lv2;
                return (nx * nx + ny * ny) <= 1.05;
            };
            if (inEllipse(0.0) || inEllipse(1.0)) return true;
            const auto b = cylLeftRight(0.0), t = cylLeftRight(1.0);
            return pointInQuad(pt, b[0], b[1], t[1], t[0]);
        }
        const Vec2 xyz = farCornerXYZ();
        return pointInQuad(pt, origin, axisEnd[0], corner[0], axisEnd[1]) ||
               pointInQuad(pt, origin, axisEnd[0], corner[1], axisEnd[2]) ||
               pointInQuad(pt, origin, axisEnd[1], corner[2], axisEnd[2]) ||
               pointInQuad(pt, axisEnd[0], corner[0], xyz, corner[1]) ||
               pointInQuad(pt, axisEnd[1], corner[0], xyz, corner[2]) ||
               pointInQuad(pt, axisEnd[2], corner[1], xyz, corner[2]);
    }

    void moveAxisEnd(int k, Vec2 next) {
        if (k < 0 || k > 2) return;
        if (projection == Projection::Cylinder) {
            if (k == 0) {
                // Dragging R0 scales/rotates bottom radius and preserves top taper ratio + flatness
                const Vec2 oldU0 = axisEnd[0] - origin;
                const Vec2 oldU1 = corner[0] - axisEnd[2];
                const double oldR0 = std::max(8.0, oldU0.length());
                const double taper = std::clamp(oldU1.length() / oldR0, 0.25, 2.5);
                const double oldFlat = cylFlatness();
                Vec2 newU0 = next - origin;
                if (newU0.length() < 8.0) newU0 = oldU0.normalized({1.0, 0.0}) * 8.0;
                axisEnd[0] = origin + newU0;
                corner[0] = axisEnd[2] + newU0 * taper;
                Vec2 n0 = newU0.normalized().perp();
                const Vec2 hAxis = (axisEnd[2] - origin).normalized({0.0, -1.0});
                if (n0.dot(hAxis) > 0.0) n0 = n0 * -1.0;
                axisEnd[1] = origin + n0 * (newU0.length() * oldFlat);
                syncCylinderHandles(true);
            } else if (k == 1) {
                // Dragging E0 adjusts ellipse perspective flatness only
                const Vec2 u0 = axisEnd[0] - origin;
                const double r0 = std::max(8.0, u0.length());
                Vec2 n0 = u0.normalized({1.0, 0.0}).perp();
                const Vec2 hAxis = (axisEnd[2] - origin).normalized({0.0, -1.0});
                if (n0.dot(hAxis) > 0.0) n0 = n0 * -1.0;
                const double b0 = std::clamp((next - origin).dot(n0), r0 * 0.08, r0 * 0.92);
                axisEnd[1] = origin + n0 * b0;
                syncCylinderHandles(true);
            } else {
                // Dragging C1 moves top center and carries R1 smoothly along
                const Vec2 delta = next - axisEnd[2];
                axisEnd[2] = next;
                corner[0] = corner[0] + delta;
                syncCylinderHandles(true);
            }
            return;
        }
        const Vec2 delta = next - axisEnd[k];
        axisEnd[k] = next;
        if (projection == Projection::OrthoAxes) {
            syncOrthoCorners();
        } else {
            if (k == 0) { corner[0] = corner[0] + delta; corner[1] = corner[1] + delta; }
            else if (k == 1) { corner[0] = corner[0] + delta; corner[2] = corner[2] + delta; }
            else { corner[1] = corner[1] + delta; corner[2] = corner[2] + delta; }
        }
    }

    void moveCorner(int k, Vec2 next) {
        if (k < 0 || k > 2) return;
        if (projection == Projection::Cylinder) {
            if (k == 0) {
                // Constrain R1 along bottom major-axis direction from top center C1 so cylinder stays aligned
                const Vec2 u0Dir = (axisEnd[0] - origin).normalized({1.0, 0.0});
                const double r1 = std::max(6.0, (next - axisEnd[2]).dot(u0Dir));
                corner[0] = axisEnd[2] + u0Dir * r1;
                syncCylinderHandles(true);
            }
            return;
        }
        corner[k] = next;
    }

    // --- Cylinder Geometry Helpers ---
    double cylBottomRadiusPx() const { return std::max(4.0, (axisEnd[0] - origin).length()); }
    double cylTopRadiusPx() const { return std::max(4.0, (corner[0] - axisEnd[2]).length()); }
    double cylTopTaper() const { return std::clamp(cylTopRadiusPx() / cylBottomRadiusPx(), 0.15, 4.0); }
    double cylFlatness() const {
        const Vec2 u0 = axisEnd[0] - origin;
        const double r0 = std::max(4.0, u0.length());
        const Vec2 n0 = u0.normalized({1.0, 0.0}).perp();
        return std::clamp(std::abs((axisEnd[1] - origin).dot(n0)) / r0, 0.08, 0.92);
    }
    Vec2 cylCenter(double t) const { return origin * (1.0 - t) + axisEnd[2] * t; }
    Vec2 cylMajorVec(double t) const {
        const Vec2 u0 = axisEnd[0] - origin;
        const Vec2 u1 = corner[0] - axisEnd[2];
        return u0 * (1.0 - t) + u1 * t;
    }
    Vec2 cylMinorVec(double t) const {
        const Vec2 u = cylMajorVec(t);
        Vec2 n = u.normalized({1.0, 0.0}).perp();
        const Vec2 hAxis = (axisEnd[2] - origin).normalized({0.0, -1.0});
        if (n.dot(hAxis) > 0.0) n = n * -1.0;
        return n * (u.length() * cylFlatness());
    }
    Vec2 cylPoint(double t, double angleRad) const {
        return cylCenter(t) + cylMajorVec(t) * std::cos(angleRad) + cylMinorVec(t) * std::sin(angleRad);
    }
    std::array<Vec2, 2> cylLeftRight(double t) const {
        const Vec2 c = cylCenter(t), u = cylMajorVec(t);
        return {c - u, c + u};
    }
    double cylHeightParam(Vec2 p) const {
        const Vec2 axis = axisEnd[2] - origin;
        const double l2 = axis.lengthSq();
        if (l2 < 1e-6) return 0.0;
        return (p - origin).dot(axis) / l2;
    }
    std::vector<Vec2> cylEllipsePoints(double t, int segments = 48) const {
        std::vector<Vec2> pts;
        pts.reserve(segments);
        const double step = 6.283185307179586 / double(segments);
        for (int i = 0; i < segments; ++i) pts.push_back(cylPoint(t, i * step));
        return pts;
    }

    // --- Box / Perspective Vanishing Points ---
    VanishingPoint vanishingPoint(int k) const {
        VanishingPoint vp{};
        if (projection == Projection::Cylinder) {
            if (k == 0) {
                vp.dir = (axisEnd[0] - origin).normalized({1.0, 0.0});
                return vp;
            }
            if (k == 1) {
                vp.dir = (axisEnd[1] - origin).normalized({0.0, 1.0});
                return vp;
            }
            // k == 2: axial vanishing point derived from perspective taper of left/right silhouettes
            vp.dir = (axisEnd[2] - origin).normalized({0.0, -1.0});
            const auto bot = cylLeftRight(0.0);
            const auto top = cylLeftRight(1.0);
            Vec2 out{};
            const double hLen = std::max(1.0, (axisEnd[2] - origin).length());
            if (intersectLines(bot[0], top[0], bot[1], top[1], out, 0.015)) {
                const double d = (out - origin).length();
                if (std::isfinite(d) && d >= hLen * 0.5 && d <= hLen * 350.0) {
                    vp.finite = true;
                    vp.pt = out;
                }
            }
            return vp;
        }

        const Vec2 baseDir = (axisEnd[k] - origin).normalized(k == 0 ? Vec2{1, 0} : k == 1 ? Vec2{-1, 0} : Vec2{0, -1});
        vp.dir = baseDir;
        if (projection != Projection::PerspectiveBox) return vp;

        const double baseLen = std::max(1.0, (axisEnd[k] - origin).length());
        const double maxDist = baseLen * 350.0;
        const double minDist = baseLen * 0.45;
        auto validVp = [&](Vec2 p) {
            const double d = (p - origin).length();
            return std::isfinite(d) && d >= minDist && d <= maxDist;
        };

        Vec2 pA{}, pB{};
        bool okA = false, okB = false;
        if (k == 0) {
            okA = intersectLines(origin, axisEnd[0], axisEnd[1], corner[0], pA) && validVp(pA);
            okB = intersectLines(origin, axisEnd[0], axisEnd[2], corner[1], pB) && validVp(pB);
        } else if (k == 1) {
            okA = intersectLines(origin, axisEnd[1], axisEnd[0], corner[0], pA) && validVp(pA);
            okB = intersectLines(origin, axisEnd[1], axisEnd[2], corner[2], pB) && validVp(pB);
        } else {
            okA = intersectLines(origin, axisEnd[2], axisEnd[0], corner[1], pA) && validVp(pA);
            okB = intersectLines(origin, axisEnd[2], axisEnd[1], corner[2], pB) && validVp(pB);
        }
        if (okA && okB) {
            if ((pA - origin).dot(pB - origin) > 0.0) {
                vp.finite = true;
                vp.pt = (pA + pB) * 0.5;
            } else {
                vp.finite = true;
                vp.pt = pA;
            }
        } else if (okA) {
            vp.finite = true;
            vp.pt = pA;
        } else if (okB) {
            vp.finite = true;
            vp.pt = pB;
        }
        return vp;
    }

    // Solve the 8th corner (XYZ) of the perspective box for wireframe visualization.
    Vec2 farCornerXYZ() const {
        if (projection == Projection::Cylinder) return cylPoint(1.0, 0.0);
        if (projection != Projection::PerspectiveBox) {
            return axisEnd[0] + axisEnd[1] + axisEnd[2] - origin * 2.0;
        }
        const auto vpx = vanishingPoint(0), vpy = vanishingPoint(1), vpz = vanishingPoint(2);
        Vec2 a1 = corner[0], a2 = vpz.finite ? vpz.pt : corner[0] + vpz.dir * 100.0;
        Vec2 b1 = corner[1], b2 = vpy.finite ? vpy.pt : corner[1] + vpy.dir * 100.0;
        Vec2 out{};
        if (intersectLines(a1, a2, b1, b2, out, 0.005)) return out;
        Vec2 c1 = corner[2], c2 = vpx.finite ? vpx.pt : corner[2] + vpx.dir * 100.0;
        if (intersectLines(a1, a2, c1, c2, out, 0.005)) return out;
        return corner[0] + (axisEnd[2] - origin);
    }

    // Unit ray direction from an arbitrary 2D point P along axis k (oriented consistently with O -> axisEnd[k]).
    Vec2 axisDirectionAt(int k, Vec2 p) const {
        if (k < 0 || k > 2) return {1.0, 0.0};
        if (projection == Projection::Cylinder) {
            if (k == 0) return (axisEnd[0] - origin).normalized({1.0, 0.0});
            if (k == 1) return (axisEnd[1] - origin).normalized({0.0, 1.0});
            const auto vp = vanishingPoint(2);
            if (!vp.finite) return vp.dir;
            const Vec2 toVp = vp.pt - p;
            const Vec2 baseToVp = vp.pt - origin;
            const double sign = baseToVp.dot(axisEnd[2] - origin) >= 0.0 ? 1.0 : -1.0;
            return (toVp * sign).normalized(vp.dir);
        }
        const auto vp = vanishingPoint(k);
        if (!vp.finite) return vp.dir;
        const Vec2 toVp = vp.pt - p;
        const Vec2 baseToVp = vp.pt - origin;
        const double sign = baseToVp.dot(axisEnd[k] - origin) >= 0.0 ? 1.0 : -1.0;
        return (toVp * sign).normalized(vp.dir);
    }

    Vec2 constrainToAxis(Vec2 p1, Vec2 rawP2, int axis) const {
        if (axis < 0 || axis > 2) return rawP2;
        const Vec2 dir = axisDirectionAt(axis, p1);
        const double proj = (rawP2 - p1).dot(dir);
        return p1 + dir * proj;
    }

    int nearestAxis(Vec2 p1, Vec2 rawP2, double minCos = 0.86) const {
        const Vec2 d = (rawP2 - p1).normalized({0.0, 0.0});
        if (d.lengthSq() < 0.5) return 0;
        if (projection == Projection::Cylinder) {
            const double cRad = std::abs(d.dot(axisDirectionAt(0, p1)));
            const double cH = std::abs(d.dot(axisDirectionAt(2, p1)));
            if (cRad >= cH && cRad > minCos) return 0; // Diameter / Radius
            if (cH > cRad && cH > minCos) return 2;    // Height
            return 3;
        }
        int best = 3;
        double bestCos = minCos;
        for (int k = 0; k < 3; ++k) {
            const double c = std::abs(d.dot(axisDirectionAt(k, p1)));
            if (c > bestCos) { bestCos = c; best = k; }
        }
        return best;
    }

    int defaultExtAxis(int axis) const {
        if (projection == Projection::Cylinder) {
            if (axis == 0) return 2; // Diameter -> extend along cylinder height axis
            if (axis == 2) return 0; // Height -> extend radially outward
            return 3;
        }
        if (axis == 0) return 2;
        if (axis == 1) return 2;
        if (axis == 2) return 0;
        return 3;
    }

    double pxPerUnit(int axis) const {
        if (projection == Projection::Cylinder) {
            if (axis == 2) {
                return std::max(1e-3, (axisEnd[2] - origin).length()) / std::max(1e-6, refLength[2]);
            }
            return std::max(1e-3, 2.0 * cylBottomRadiusPx()) / std::max(1e-6, refLength[0]);
        }
        const int refIdx = (projection == Projection::OrthoAxes && uniformScale) ? 0 : std::clamp(axis, 0, 2);
        const double px = std::max(1e-3, (axisEnd[refIdx] - origin).length());
        const double len = std::max(1e-6, refLength[refIdx]);
        return px / len;
    }

    double effectiveRefLength(int k) const {
        if (k < 0 || k > 2) return refLength[0];
        if (projection == Projection::Cylinder) {
            if (k == 1) return refLength[0];
            return refLength[k];
        }
        if (projection == Projection::OrthoAxes && uniformScale && k != 0) {
            return (axisEnd[k] - origin).length() / pxPerUnit(0);
        }
        return refLength[k];
    }

    // 1D projective coordinate t(P) along line (O -> E_k) where O -> 0, E_k -> 1, VP_k -> infinity.
    double projectiveCoordOnAxis(int k, Vec2 ptOnLine) const {
        const Vec2 u = (axisEnd[k] - origin).normalized();
        const double sE = (axisEnd[k] - origin).dot(u);
        if (std::abs(sE) < 1e-6) return 0.0;
        const double sP = (ptOnLine - origin).dot(u);
        const auto vp = vanishingPoint(k);
        if (!vp.finite) return sP / sE;
        const double sV = (vp.pt - origin).dot(u);
        const double denom = sE * (sP - sV);
        if (std::abs(denom) < 1e-6) return sP / sE;
        return (sP * (sE - sV)) / denom;
    }

    // Measure physical length between p1 and p2 along axis (0=X/Ø, 1=Y, 2=Z/H, 3=Free2D).
    double measure(Vec2 p1, Vec2 p2, int axis, int extAxis) const {
        if (unit == Unit::px && projection == Projection::OrthoAxes) {
            return (p2 - p1).length();
        }
        if (projection == Projection::Cylinder) {
            if (axis == 0) {
                // Perspective-compensated diameter/radius at local cylinder height t
                const Vec2 mid = (p1 + p2) * 0.5;
                const double t = std::clamp(cylHeightParam(mid), -0.5, 1.5);
                const double localDiamPx = std::max(4.0, 2.0 * cylMajorVec(t).length());
                return ((p2 - p1).length() / localDiamPx) * std::max(1e-6, refLength[0]);
            }
            if (axis == 2) {
                // Height along cylinder axis (with 1D projective cross-ratio if tapered in perspective)
                const Vec2 u = (axisEnd[2] - origin).normalized({0.0, -1.0});
                const double hPx = std::max(1e-3, (axisEnd[2] - origin).length());
                const Vec2 a = origin + u * (p1 - origin).dot(u);
                const Vec2 b = origin + u * (p2 - origin).dot(u);
                const auto vpZ = vanishingPoint(2);
                if (vpZ.finite) {
                    const double t1 = projectiveCoordOnAxis(2, a);
                    const double t2 = projectiveCoordOnAxis(2, b);
                    const double len = std::abs(t2 - t1) * std::max(1e-6, refLength[2]);
                    if (std::isfinite(len) && len < 1e9) return len;
                }
                return ((b - a).length() / hPx) * std::max(1e-6, refLength[2]);
            }
            // Free2D on a cylinder uses bottom diameter scale as reference
            return (p2 - p1).length() / pxPerUnit(0);
        }

        if (axis < 0 || axis > 2 || projection == Projection::OrthoAxes) {
            const double dist = (p2 - p1).length();
            return dist / pxPerUnit(axis < 3 ? axis : 0);
        }
        // PerspectiveBox mode: project p1 & p2 onto the reference line (origin -> axisEnd[axis])
        // using a complementary vanishing point so cross-ratio gives exact 3D physical length!
        const int comp1 = (extAxis >= 0 && extAxis <= 2 && extAxis != axis) ? extAxis : ((axis + 1) % 3);
        const int comp2 = 3 - axis - comp1;
        auto projectToRefAxis = [&](Vec2 p, int comp, Vec2& out) {
            const auto vpC = vanishingPoint(comp);
            const Vec2 target = vpC.finite ? vpC.pt : p + vpC.dir * 100.0;
            return intersectLines(p, target, origin, axisEnd[axis], out, 0.01);
        };
        Vec2 a{}, b{};
        bool ok = projectToRefAxis(p1, comp1, a) && projectToRefAxis(p2, comp1, b);
        if (!ok) ok = projectToRefAxis(p1, comp2, a) && projectToRefAxis(p2, comp2, b);
        if (ok) {
            const double t1 = projectiveCoordOnAxis(axis, a);
            const double t2 = projectiveCoordOnAxis(axis, b);
            const double len = std::abs(t2 - t1) * std::max(1e-6, refLength[axis]);
            if (std::isfinite(len) && len < 1e9) return len;
        }
        return (p2 - p1).length() / pxPerUnit(axis);
    }

    std::string formatLength(double value, int measureKind = 0, bool uppercase = false) const {
        char buf[80];
        const int d = std::clamp(decimals, 0, 2);
        const char* prefix = measureKind == 1 ? "Ø " : measureKind == 2 ? "R " : "";
        std::snprintf(buf, sizeof(buf), "%s%.*f %s", prefix, d, value, unitLabel(unit, uppercase));
        return buf;
    }

    Json toJson() const {
        auto pt = [](Vec2 p) { return Json::array({p.x, p.y}); };
        return {
            {"id", id},
            {"name", name},
            {"visible", visible},
            {"projection", projectionKey(projection)},
            {"unit", unitLabel(unit)},
            {"decimals", decimals},
            {"uniform_scale", uniformScale},
            {"origin", pt(origin)},
            {"axis_end", Json::array({pt(axisEnd[0]), pt(axisEnd[1]), pt(axisEnd[2])})},
            {"corner", Json::array({pt(corner[0]), pt(corner[1]), pt(corner[2])})},
            {"ref_length", Json::array({refLength[0], refLength[1], refLength[2]})}
        };
    }

    static bool fromJson(const Json& r, Rig& out, int fallbackId = 1) {
        if (!r.is_object()) return false;
        auto readPt = [](const Json& a, Vec2& p) {
            if (!a.is_array() || a.size() != 2 || !a[0].is_number() || !a[1].is_number()) return false;
            p = {a[0].get<double>(), a[1].get<double>()};
            return std::isfinite(p.x) && std::isfinite(p.y);
        };
        Rig next;
        next.id = std::max(1, r.value("id", fallbackId));
        next.name = r.value("name", std::string("物体 ") + std::to_string(next.id));
        if (next.name.empty()) next.name = std::string("物体 ") + std::to_string(next.id);
        next.visible = r.value("visible", true);
        next.projection = parseProjection(r.value("projection", std::string("perspective")));
        next.unit = parseUnit(r.value("unit", std::string("mm")));
        next.decimals = std::clamp(r.value("decimals", 1), 0, 2);
        next.uniformScale = r.value("uniform_scale", true);
        if (!readPt(r.value("origin", Json()), next.origin)) return false;
        const auto ends = r.value("axis_end", Json());
        const auto corners = r.value("corner", Json());
        const auto lens = r.value("ref_length", Json());
        if (!ends.is_array() || ends.size() != 3 || !corners.is_array() || corners.size() != 3 ||
            !lens.is_array() || lens.size() != 3) return false;
        for (int k = 0; k < 3; ++k) {
            if (!readPt(ends[k], next.axisEnd[k]) || !readPt(corners[k], next.corner[k])) return false;
            if (!lens[k].is_number() || lens[k].get<double>() <= 0.0) return false;
            next.refLength[k] = lens[k].get<double>();
        }
        out = std::move(next);
        return true;
    }
};

struct ComputedDimension {
    Vec2 q1{}, q2{};
    Vec2 ext1A{}, ext1B{};
    Vec2 ext2A{}, ext2B{};
    Vec2 textPos{};
    Vec2 angleHandlePos{};
    Vec2 extDirUsed{0.0, -1.0};
    double textAngleDeg = 0.0;
    // Full 2x2 screen-space affine transform [xx, xy, yx, yy] for auto face-aligned 3D text
    std::array<double, 4> textMatrix{1.0, 0.0, 0.0, 1.0};
    double measuredValue = 0.0;
    std::string displayText;
    std::string planeLabel;
    std::array<int, 3> effectiveColor{255, 68, 68};
    std::array<int, 3> textColor{255, 68, 68};
    bool hasBadge = false;
    std::array<int, 3> badgeFillColor{255, 255, 255};
    bool hasBadgeStroke = false;
    std::array<int, 3> badgeStrokeColor{200, 200, 200};
    std::vector<Vec2> badgePolygon;
    bool arrowsOutside=false;
    LabelLayout placement=LabelLayout::Auto;
    LabelSide labelSide=LabelSide::Auto;
    size_t extraLineStart=0, arrowStart=0;
    std::vector<std::array<Vec2, 2>> strokeSegments;
    std::vector<std::vector<Vec2>> fillPolygons;
};

inline std::string describeFacePlane(const Rig& rig, const Item& item) {
    if (item.rigId == 0 || item.axis == 3) {
        return item.customExt ? "自定义斜面" : "2D 平面";
    }
    if (item.customExt) return "自定义斜面";
    if (rig.projection == Projection::Cylinder) {
        return item.axis == 0 ? "圆柱径向面" : "圆柱轴向面";
    }
    const int a = item.axis, e = item.extAxis;
    if ((a == 0 && e == 1) || (a == 1 && e == 0)) return "XY 水平面";
    if ((a == 0 && e == 2) || (a == 2 && e == 0)) return "XZ 正立面";
    if ((a == 1 && e == 2) || (a == 2 && e == 1)) return "YZ 侧立面";
    return "2D 平面";
}

inline std::array<int, 3> axisColorRgb(int axis, int measureKind = 0) {
    if (measureKind == 1 || measureKind == 2) return {242, 138, 48}; // Cylinder Ø / R orange
    switch (axis) {
    case 0: return {235, 78, 72};  // X red
    case 1: return {62, 196, 108}; // Y green
    case 2: return {72, 148, 252}; // Z blue
    default: return {255, 196, 54}; // 2D amber
    }
}

inline bool parseBarePositiveNumber(const std::string& raw, double& out) {
    size_t a = 0, b = raw.size();
    while (a < b && (raw[a] == ' ' || raw[a] == '\t')) ++a;
    while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t')) --b;
    if (a >= b) return false;
    const std::string s = raw.substr(a, b - a);
    bool seenDigit = false, seenDot = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') { seenDigit = true; continue; }
        if (c == '.' && !seenDot) { seenDot = true; continue; }
        return false;
    }
    if (!seenDigit) return false;
    char* endPtr = nullptr;
    const double v = std::strtod(s.c_str(), &endPtr);
    if (!endPtr || *endPtr != '\0' || !std::isfinite(v) || v <= 0.0) return false;
    out = v;
    return true;
}

inline std::string formatCustomLabel(const Rig& rig, const std::string& raw, int measureKind, bool uppercase = false) {
    size_t a = 0, b = raw.size();
    while (a < b && (raw[a] == ' ' || raw[a] == '\t')) ++a;
    while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t')) --b;
    if (a >= b) return {};
    const std::string trimmed = raw.substr(a, b - a);
    double num = 0.0;
    if (parseBarePositiveNumber(trimmed, num)) {
        const char* prefix = measureKind == int(MeasureKind::Diameter) ? "Ø " :
                             measureKind == int(MeasureKind::Radius) ? "R " : "";
        return std::string(prefix) + trimmed + " " + unitLabel(rig.unit, uppercase);
    }
    if (!uppercase) return trimmed;
    // Only change complete dimension unit tokens after numbers. Keep the source
    // label untouched so toggling off restores the exact spelling and spacing.
    std::string label = trimmed;
    for (size_t i = 1; i < label.size(); ++i) {
        if (label[i-1] < '0' || label[i-1] > '9') continue;
        size_t start = i;
        while (start < label.size() && (label[start] == ' ' || label[start] == '\t')) ++start;
        size_t end = start;
        while (end < label.size() && ((label[end] >= 'a' && label[end] <= 'z') ||
               (label[end] >= 'A' && label[end] <= 'Z'))) ++end;
        if (end == start || end-start > 2) continue;
        std::string token = label.substr(start, end-start);
        for (auto& c : token) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
        const auto unit = parseUnit(token);
        if (token == unitLabel(unit)) label.replace(start, end-start, unitLabel(unit, true));
    }
    return label;
}

inline ComputedDimension computeGeometry(const Rig& rig, const Item& item, const Style& style) {
    ComputedDimension out{};
    const bool useRig = item.rigId != 0;
    const double directPxLen = (!useRig && item.ellipseTrueRadius > 0.0 && (item.measureKind == 1 || item.measureKind == 2))
        ? item.ellipseTrueRadius * (item.measureKind == 1 ? 2.0 : 1.0)
        : (item.p2 - item.p1).length();
    out.measuredValue = useRig
        ? rig.measure(item.p1, item.p2, item.axis, item.extAxis)
        : (rig.unit == Unit::px ? directPxLen
                                : directPxLen / std::max(1e-6, rig.pxPerUnit(0)));
    const std::string formattedCustom = formatCustomLabel(rig, item.customLabel, item.measureKind, style.uppercaseUnits);
    out.displayText = formattedCustom.empty()
        ? rig.formatLength(out.measuredValue, item.measureKind, style.uppercaseUnits)
        : formattedCustom;
    out.planeLabel = describeFacePlane(rig, item);
    out.effectiveColor = style.lineInk(useRig ? item.axis : 3,item.measureKind);

    const Vec2 segDir = (item.p2 - item.p1).normalized({1.0, 0.0});
    Vec2 extDir1 = segDir.perp();
    Vec2 extDir2 = extDir1;
    const bool useAxisExt = useRig && !item.customExt && item.extAxis >= 0 && item.extAxis <= 2 && item.extAxis != item.axis;
    if (item.customExt) {
        extDir1 = item.customExtDir.normalized(segDir.perp());
        extDir2 = extDir1;
    } else if (useAxisExt) {
        extDir1 = rig.axisDirectionAt(item.extAxis, item.p1);
        extDir2 = rig.axisDirectionAt(item.extAxis, item.p2);
    }

    const double sign = item.offset >= 0.0 ? 1.0 : -1.0;
    const double absOff = std::abs(item.offset);
    out.q1 = item.p1 + extDir1 * item.offset;

    // Solve q2 with true perspective convergence when PerspectiveBox + axis-aligned,
    // or Cylinder height dimension converging toward cylinder axial VP.
    bool solvedQ2 = false;
    if (useRig && !item.customExt && rig.projection == Projection::PerspectiveBox && item.axis >= 0 && item.axis <= 2 && useAxisExt) {
        const auto vpMain = rig.vanishingPoint(item.axis);
        const auto vpExt = rig.vanishingPoint(item.extAxis);
        const Vec2 mTarget = vpMain.finite ? vpMain.pt : out.q1 + vpMain.dir * 100.0;
        const Vec2 eTarget = vpExt.finite ? vpExt.pt : item.p2 + vpExt.dir * 100.0;
        Vec2 q2Candidate{};
        if (intersectLines(out.q1, mTarget, item.p2, eTarget, q2Candidate, 0.01) &&
            (q2Candidate - item.p2).length() < std::max(4000.0, (item.p2 - item.p1).length() * 12.0 + absOff * 6.0)) {
            out.q2 = q2Candidate;
            solvedQ2 = true;
        }
    } else if (useRig && !item.customExt && rig.projection == Projection::Cylinder && item.axis == 2 && item.extAxis == 0) {
        const auto vpZ = rig.vanishingPoint(2);
        const Vec2 mTarget = vpZ.finite ? vpZ.pt : out.q1 + vpZ.dir * 100.0;
        const Vec2 eTarget = item.p2 + extDir2 * 100.0;
        Vec2 q2Candidate{};
        if (intersectLines(out.q1, mTarget, item.p2, eTarget, q2Candidate, 0.01) &&
            (q2Candidate - item.p2).length() < std::max(4000.0, (item.p2 - item.p1).length() * 10.0 + absOff * 6.0)) {
            out.q2 = q2Candidate;
            solvedQ2 = true;
        }
    }
    if (!solvedQ2) {
        out.q2 = item.p2 + extDir2 * item.offset;
    }

    // Extension lines with gap & overshoot
    const Vec2 e1Dir = (out.q1 - item.p1).normalized(extDir1 * sign);
    const Vec2 e2Dir = (out.q2 - item.p2).normalized(extDir2 * sign);
    out.extDirUsed = ((e1Dir + e2Dir) * 0.5).normalized(e1Dir);
    const double e1Len = (out.q1 - item.p1).length();
    const double e2Len = (out.q2 - item.p2).length();
    const double gap1 = std::min(style.extGap, e1Len * 0.45);
    const double gap2 = std::min(style.extGap, e2Len * 0.45);
    out.ext1A = item.p1 + e1Dir * gap1;
    out.ext1B = out.q1 + e1Dir * style.extOvershoot;
    out.ext2A = item.p2 + e2Dir * gap2;
    out.ext2B = out.q2 + e2Dir * style.extOvershoot;
    if (e1Len > 1.0) out.strokeSegments.push_back({out.ext1A, out.ext1B});
    if (e2Len > 1.0) out.strokeSegments.push_back({out.ext2A, out.ext2B});

    // Dimension main line + text placement + automatic 3D face-aligned text affine transform
    const Vec2 mainVec = out.q2 - out.q1;
    const double mainLen = mainVec.length();
    const Vec2 mainDir = mainVec.normalized(segDir);
    const Vec2 mid = (out.q1 + out.q2) * 0.5;
    out.angleHandlePos = mid + out.extDirUsed * std::max(18.0, style.extOvershoot + 14.0);

    // Readable text X-axis vector u (never upside down)
    Vec2 uText = mainDir;
    if (uText.x < -0.05 || (std::abs(uText.x) <= 0.05 && uText.y > 0.0)) uText = uText * -1.0;
    double rawDeg = std::atan2(uText.y, uText.x) * (180.0 / 3.14159265358979323846);
    while (rawDeg > 90.0) rawDeg -= 180.0;
    while (rawDeg <= -90.0) rawDeg += 180.0;

    const TextOrientation orient = style.textHorizontal ? TextOrientation::Horizontal : style.textOrientation;
    if (orient == TextOrientation::Horizontal) {
        out.textAngleDeg = 0.0;
        out.textMatrix = {1.0, 0.0, 0.0, 1.0};
    } else if (orient == TextOrientation::ParallelLine) {
        out.textAngleDeg = rawDeg;
        const Vec2 vPerp = {-uText.y, uText.x};
        out.textMatrix = {uText.x, uText.y, vPerp.x, vPerp.y};
    } else {
        // FaceAligned: X-axis follows main dimension line uText, Y-axis follows face extension axis!
        out.textAngleDeg = rawDeg;
        Vec2 vFace = out.extDirUsed;
        // Orient vFace so uText x vFace > 0 (right-handed screen coordinates -> readable, never mirrored)
        if (uText.cross(vFace) < 0.0) vFace = vFace * -1.0;
        const Vec2 vPerp = {-uText.y, uText.x}; // uText x vPerp == +1
        const double det = uText.cross(vFace);
        if (det < 0.36) {
            // Avoid extreme near-collinear shear so text always remains crisp & legible
            const double blend = std::clamp((0.36 - det) / 0.36, 0.0, 1.0);
            vFace = (vFace * (1.0 - blend) + vPerp * blend).normalized(vPerp);
        }
        out.textMatrix = {uText.x, uText.y, vFace.x, vFace.y};
    }

    const LabelFit fit=item.labelFit.value_or(style.labelFit);
    const bool classic=fit.layout==LabelLayout::Classic;
    double approxChars=0.;
    if (!classic && !style.fontPS.empty() && style.textWidths) {
        const auto width=style.textWidths->find(style.fontPS+"\n"+out.displayText);
        if (width!=style.textWidths->end()) approxChars=width->second;
    }
    if (approxChars<=0.) {
        for (unsigned char c : out.displayText) {
            if (classic) approxChars+=(c>=0x80 ? .55 : .60);
            else if (c<0x80) approxChars+=(c=='W' || c=='M' || c=='m' ? .9 : .60);
            else if ((c&0xc0)!=0x80) approxChars+=1.;
        }
    }
    if (!classic && style.textBold) approxChars*=1.05;
    const double estTextW = std::max(style.fontSize * 1.25, approxChars * style.fontSize) + style.fontSize * 0.42;

    // Local 3D face transverse vector at any endpoint (parallel to the face extension line,
    // gracefully guarded only when nearly collinear so endpoints never collapse to zero width).
    auto faceSideAt = [&](Vec2 extDir) -> Vec2 {
        Vec2 v = extDir.normalized(mainDir.perp());
        const Vec2 vPerp = mainDir.perp();
        if (mainDir.cross(v) < 0.0) v = v * -1.0;
        const double det = mainDir.cross(v);
        if (det < 0.28) {
            const double blend = std::clamp((0.28 - det) / 0.28, 0.0, 1.0);
            v = (v * (1.0 - blend) + vPerp * blend).normalized(vPerp);
        }
        return v;
    };

    // Project the entire label (including its badge and face shear) onto the local axes.
    const Vec2 normal = mainDir.perp() * (mainDir.perp().dot(out.extDirUsed)<0 ? -1. : 1.);
    const bool badge = style.textBadge != TextBadge::None;
    const double halfW = estTextW*.5 + (badge ? style.fontSize*.18 : 0.);
    const double halfH = style.fontSize*(badge ? .68 : .55);
    const Vec2 tx{out.textMatrix[0],out.textMatrix[1]}, ty{out.textMatrix[2],out.textMatrix[3]};
    auto extent = [&](Vec2 dir) { return std::abs(tx.dot(dir))*halfW + std::abs(ty.dot(dir))*halfH; };
    const double clearance = std::max(style.strokeWidth,style.fontSize*.12);
    const double halfGap = classic ? estTextW*.5 : extent(mainDir)+clearance;
    const bool canCenter = mainLen >= 2*halfGap;
    const bool hasArrowSpace = mainLen >= style.arrowSize*2.1 + 2*clearance;
    const bool directional = style.arrow==ArrowStyle::SolidArrow || style.arrow==ArrowStyle::OpenArrow ||
                             style.arrow==ArrowStyle::Diamond;
    auto placement = fit.layout;
    if (placement==LabelLayout::Auto) {
        if (!hasArrowSpace && !canCenter) placement=LabelLayout::Leader;
        else if (!canCenter) placement=LabelLayout::End;
        else if (directional && (!hasArrowSpace ||
                 (style.textBreakLine && mainLen < 2*halfGap + style.arrowSize*2.1)))
            placement=LabelLayout::OutsideArrows;
    }
    out.arrowsOutside = !classic && directional && mainLen>.5 &&
        (placement==LabelLayout::OutsideArrows || !hasArrowSpace);
    const double aLen = out.arrowsOutside ? style.arrowSize :
        (mainLen > 2.0 ? std::min(style.arrowSize, mainLen * 0.35) : 0.0);
    const double dotR = std::max(2.0, aLen * 0.24);
    const double lineInset = (style.arrow == ArrowStyle::SolidArrow) ? (aLen * 0.82)
                           : (style.arrow == ArrowStyle::OpenArrow)  ? std::min(aLen * 0.25, style.strokeWidth * 0.55)
                           : (style.arrow == ArrowStyle::Diamond)    ? (aLen * 0.68)
                           : (style.arrow == ArrowStyle::OpenDot)    ? dotR
                           : 0.0;
    const bool inset = !out.arrowsOutside && mainLen > lineInset*2.2;
    const Vec2 q1Line = inset ? out.q1 + mainDir * lineInset : out.q1;
    const Vec2 q2Line = inset ? out.q2 - mainDir * lineInset : out.q2;
    const bool detached = placement==LabelLayout::End || placement==LabelLayout::Leader;
    const bool breakLine = style.textBreakLine && !detached &&
        (classic ? mainLen > estTextW + aLen * 2.1 :
            mainLen >= 2*halfGap + (out.arrowsOutside ? 0. : aLen*2.1));
    if (breakLine) {
        out.textPos = mid;
        const Vec2 leftStop = mid - mainDir * halfGap;
        const Vec2 rightStop = mid + mainDir * halfGap;
        if ((leftStop - q1Line).dot(mainDir) > 0.5) out.strokeSegments.push_back({q1Line, leftStop});
        if ((q2Line - rightStop).dot(mainDir) > 0.5) out.strokeSegments.push_back({rightStop, q2Line});
    } else {
        if ((q2Line - q1Line).dot(mainDir) > 0.5) out.strokeSegments.push_back({q1Line, q2Line});
        if (classic) {
            Vec2 n = faceSideAt(out.extDirUsed);
            if (n.dot(out.extDirUsed) < 0.0) n = n * -1.0;
            out.textPos = mid + n * (style.fontSize * 0.72 + style.strokeWidth + (badge ? style.fontSize*.22 : 0.));
        } else {
            out.textPos = mid + normal * (extent(normal) + clearance + style.strokeWidth + aLen*.23);
        }
    }

    out.extraLineStart=out.strokeSegments.size();
    const double tail = out.arrowsOutside ? aLen + std::max(style.fontSize*.4, clearance*2) : 0.;
    if (out.arrowsOutside) {
        out.strokeSegments.push_back({out.q1 - mainDir*lineInset, out.q1 - mainDir*tail});
        out.strokeSegments.push_back({out.q2 + mainDir*lineInset, out.q2 + mainDir*tail});
    }
    if (detached) {
        // Screen left/top and right/bottom are stable even when drawn backwards.
        const bool firstLeft = std::abs(mainDir.x)<.05 ? mainDir.y>0 : mainDir.x>0;
        const double rx=extent({1,0}), ry=extent({0,1});
        auto overflow = [&](Vec2 c) {
            if (style.canvasSize.x<=0 || style.canvasSize.y<=0) return 0.;
            return std::max(0.,rx-c.x)+std::max(0.,c.x+rx-style.canvasSize.x)
                 + std::max(0.,ry-c.y)+std::max(0.,c.y+ry-style.canvasSize.y);
        };
        const double run = std::max(style.fontSize*.6, clearance*2);
        const double rise = std::max(style.fontSize*1.3, extent(normal)+style.extOvershoot+clearance);
        double best = -1.;
        Vec2 start, elbow, stop;
        auto consider = [&](LabelSide side, bool leader, double sign) {
            if (fit.layout!=LabelLayout::Auto && fit.side!=LabelSide::Auto && fit.side!=side) return;
            const bool first = (side==LabelSide::Left)==firstLeft;
            const Vec2 dir = first ? mainDir*(-1.) : mainDir;
            const Vec2 a = (first ? out.q1 : out.q2) + dir*tail;
            const Vec2 b = leader ? a + dir*run + normal*(sign*rise) : a;
            const Vec2 c = b + dir*run;
            const Vec2 center = c + dir*halfGap;
            const double score = overflow(center);
            if (best>=0. && best<=score) return;
            best=score;
            start=a; elbow=b; stop=c;
            out.textPos=center;
            out.labelSide=side;
            placement=leader ? LabelLayout::Leader : LabelLayout::End;
        };
        if (placement==LabelLayout::End) {
            consider(LabelSide::Right,false,0.);
            consider(LabelSide::Left,false,0.);
        }
        if (placement==LabelLayout::Leader || (fit.layout==LabelLayout::Auto && best>0.)) {
            for (double sign : {1.,-1.}) {
                consider(LabelSide::Right,true,sign);
                consider(LabelSide::Left,true,sign);
            }
        }
        if (placement==LabelLayout::Leader) out.strokeSegments.push_back({start,elbow});
        out.strokeSegments.push_back({elbow,stop});
    }
    out.placement=placement;

    // Text color & optional vector badge background (Light / Dark / Accent capsule)
    out.textColor = out.effectiveColor;
    if (style.textBadge != TextBadge::None) {
        out.hasBadge = true;
        const double lum = 0.299 * out.effectiveColor[0] + 0.587 * out.effectiveColor[1] + 0.114 * out.effectiveColor[2];
        if (style.textBadge == TextBadge::Light) {
            out.badgeFillColor = {255, 255, 255};
            out.hasBadgeStroke = true;
            out.badgeStrokeColor = lum > 220.0 ? std::array<int, 3>{150, 155, 165} : out.effectiveColor;
            out.textColor = lum > 215.0 ? std::array<int, 3>{28, 32, 38} : out.effectiveColor;
        } else if (style.textBadge == TextBadge::Dark) {
            out.badgeFillColor = {24, 28, 34};
            out.hasBadgeStroke = false;
            out.textColor = {255, 255, 255};
        } else { // Accent capsule
            out.badgeFillColor = out.effectiveColor;
            out.hasBadgeStroke = false;
            out.textColor = lum > 175.0 ? std::array<int, 3>{20, 24, 30} : std::array<int, 3>{255, 255, 255};
        }
        const double bw = estTextW * 0.5 + style.fontSize * 0.18;
        const double bh = style.fontSize * 0.68;
        auto xform = [&](double lx, double ly) -> Vec2 {
            return {
                out.textPos.x + lx * out.textMatrix[0] + ly * out.textMatrix[2],
                out.textPos.y + lx * out.textMatrix[1] + ly * out.textMatrix[3]
            };
        };
        out.badgePolygon = {
            xform(-bw, -bh), xform(bw, -bh), xform(bw, bh), xform(-bw, bh)
        };
    }

    if(out.hasBadge && style.badgeInk){
        out.badgeFillColor=*style.badgeInk;
        const auto& c=out.badgeFillColor;
        out.textColor=(299*c[0]+587*c[1]+114*c[2]>158000)?Ink{20,24,30}:Ink{255,255,255};
    }
    if(out.hasBadge && style.borderInk){
        out.hasBadgeStroke=true;
        out.badgeStrokeColor=*style.borderInk;
    }
    if(style.textInk)out.textColor=*style.textInk;
    out.arrowStart=out.strokeSegments.size();
    // Endpoints (CAD-slender arrows / ticks / slashes / dots / diamonds / open dots) aligned to local 3D parallel face!
    if (mainLen > 2.0 || out.arrowsOutside) {
        const double aHalfW = aLen * 0.19; // True ISO/CAD ~3:1 slender dart (~21.5 deg)
        auto addEndpoint = [&](Vec2 tip, Vec2 inward, Vec2 extDir) {
            const Vec2 vSide = faceSideAt(extDir);
            if (style.arrow == ArrowStyle::SolidArrow) {
                const Vec2 base = tip + inward * aLen;
                out.fillPolygons.push_back({tip, base + vSide * aHalfW, base - vSide * aHalfW});
            } else if (style.arrow == ArrowStyle::OpenArrow) {
                const Vec2 base = tip + inward * aLen;
                const double openW = aLen * 0.22;
                out.strokeSegments.push_back({base + vSide * openW, tip});
                out.strokeSegments.push_back({base - vSide * openW, tip});
            } else if (style.arrow == ArrowStyle::Tick) {
                out.strokeSegments.push_back({tip - vSide * (aLen * 0.45), tip + vSide * (aLen * 0.45)});
            } else if (style.arrow == ArrowStyle::Slash) {
                const Vec2 diag = (inward * 0.70710678 + vSide * 0.70710678) * (aLen * 0.55);
                out.strokeSegments.push_back({tip - diag, tip + diag});
            } else if (style.arrow == ArrowStyle::Dot) {
                const double r = std::max(2.0, aLen * 0.22);
                std::vector<Vec2> ellipse;
                ellipse.reserve(12);
                for (int i = 0; i < 12; ++i) {
                    const double theta = i * (6.283185307179586 / 12.0);
                    ellipse.push_back(tip + inward * (std::cos(theta) * r) + vSide * (std::sin(theta) * r));
                }
                out.fillPolygons.push_back(std::move(ellipse));
            } else if (style.arrow == ArrowStyle::Diamond) {
                const double dLen = aLen * 0.72;
                const double dW = aLen * 0.24;
                const Vec2 midD = tip + inward * (dLen * 0.5);
                out.fillPolygons.push_back({tip, midD + vSide * dW, tip + inward * dLen, midD - vSide * dW});
            } else if (style.arrow == ArrowStyle::OpenDot) {
                const int segs = 12;
                for (int i = 0; i < segs; ++i) {
                    const double t0 = i * (6.283185307179586 / segs);
                    const double t1 = (i + 1) * (6.283185307179586 / segs);
                    const Vec2 p0 = tip + inward * (std::cos(t0) * dotR) + vSide * (std::sin(t0) * dotR);
                    const Vec2 p1 = tip + inward * (std::cos(t1) * dotR) + vSide * (std::sin(t1) * dotR);
                    out.strokeSegments.push_back({p0, p1});
                }
            }
        };
        const Vec2 inward=out.arrowsOutside ? mainDir*(-1.) : mainDir;
        addEndpoint(out.q1, inward, e1Dir);
        addEndpoint(out.q2, inward*(-1.), e2Dir);
    }
    return out;
}

inline double computeOffset(const Rig& rig, Vec2 p1, Vec2 p2, int axis, int extAxis, Vec2 pointer,
                            bool customExt = false, Vec2 customExtDir = {0.0, -1.0}) {
    const Vec2 segDir = (p2 - p1).normalized({1.0, 0.0});
    Vec2 extDir = segDir.perp();
    if (customExt) {
        extDir = customExtDir.normalized(segDir.perp());
    } else if (extAxis >= 0 && extAxis <= 2 && extAxis != axis) {
        extDir = rig.axisDirectionAt(extAxis, p1);
    }
    const Vec2 mid = (p1 + p2) * 0.5;
    return (pointer - mid).dot(extDir);
}

// Interactive dashed-line face angle adjustment: snaps to 3D rig face directions (XY/XZ/YZ)
// within ~12 degrees (unless freeAngle/Alt is held), or sets a smooth custom face direction.
inline void adjustItemFaceFromPointer(const Rig& rig, Item& item, Vec2 pointer, bool freeAngle, bool keepOffset = false) {
    const Vec2 mid = (item.p1 + item.p2) * 0.5;
    const Vec2 raw = pointer - mid;
    const double dist = raw.length();
    if (dist < 4.0) return;
    const Vec2 dir = raw * (1.0 / dist);
    const Vec2 segDir = (item.p2 - item.p1).normalized({1.0, 0.0});
    const double prevAbsOff = std::abs(item.offset);

    // Candidate 3D face extension axes from the bound rig
    int bestAxis = -1;
    double bestCos = 0.978; // ~12 degrees snap cone
    double bestDot = 1.0;
    if (!freeAngle && item.rigId != 0) {
        for (int k = 0; k < 3; ++k) {
            if (k == item.axis) continue;
            if (rig.projection == Projection::Cylinder && k == 1) continue;
            const Vec2 cand = rig.axisDirectionAt(k, mid);
            if (std::abs(cand.cross(segDir)) < 0.16) continue;
            const double d = dir.dot(cand);
            if (std::abs(d) > bestCos) {
                bestCos = std::abs(d);
                bestAxis = k;
                bestDot = d;
            }
        }
        // Also snap to geometric perpendicular for clean 2D callouts
        const Vec2 perp = segDir.perp();
        const double dp = dir.dot(perp);
        if (bestAxis < 0 && std::abs(dp) > 0.985) {
            item.customExt = false;
            item.extAxis = 3;
            item.offset = (keepOffset ? prevAbsOff : dist) * (dp >= 0.0 ? 1.0 : -1.0);
            return;
        }
    } else if (!freeAngle && item.rigId == 0) {
        // Direct 2D mode: snap cleanly to perpendicular, horizontal, or vertical extension lines
        const Vec2 perp = segDir.perp();
        const double dp = dir.dot(perp);
        if (std::abs(dp) > 0.978) {
            item.customExt = false;
            item.extAxis = 3;
            item.offset = (keepOffset ? prevAbsOff : dist) * (dp >= 0.0 ? 1.0 : -1.0);
            return;
        }
        const Vec2 cardinals[2] = {{1.0, 0.0}, {0.0, 1.0}};
        for (const Vec2& c : cardinals) {
            if (std::abs(c.cross(segDir)) < 0.20) continue;
            const double dc = dir.dot(c);
            if (std::abs(dc) > 0.978) {
                item.customExt = true;
                item.customExtDir = c * (dc >= 0.0 ? 1.0 : -1.0);
                item.offset = keepOffset ? prevAbsOff : dist;
                return;
            }
        }
    }

    if (bestAxis >= 0) {
        item.customExt = false;
        item.extAxis = bestAxis;
        item.offset = (keepOffset ? prevAbsOff : dist) * (bestDot >= 0.0 ? 1.0 : -1.0);
    } else {
        // Avoid near-collinear extension line
        if (std::abs(dir.cross(segDir)) < (freeAngle ? 1e-6 : 0.18)) return;
        item.customExt = true;
        item.customExtDir = dir;
        item.offset = keepOffset ? prevAbsOff : dist;
    }
}

// Positive degrees point up on a canvas with Y increasing downwards.
inline double directionDegrees(Vec2 v) {
    return std::atan2(-v.y, v.x) * (180.0 / 3.14159265358979323846);
}
inline Vec2 directionFromDegrees(double degrees) {
    const double a = degrees * (3.14159265358979323846 / 180.0);
    return {std::cos(a), -std::sin(a)};
}
inline void rotateDirectDimension(Item& item, double degrees) {
    if (item.rigId != 0 || !std::isfinite(degrees)) return;
    const Vec2 d = item.p2 - item.p1;
    const Vec2 next = directionFromDegrees(degrees);
    if (item.customExt)
        item.customExtDir = directionFromDegrees(directionDegrees(item.customExtDir) + degrees - directionDegrees(d));
    item.p2 = item.p1 + next * d.length();
}
// The diamond extends beyond the dimension line. Measure its displacement
// relative to mouse-down so grabbing off-centre cannot change the offset.
inline void dragFaceHandle(const Rig& rig, Item& item, Vec2 initialRay, Vec2 delta, bool shift, bool alt) {
    const Vec2 mid = (item.p1 + item.p2) * 0.5;
    const Vec2 ray = initialRay + delta * (alt ? 0.1 : 1.0);
    if (ray.lengthSq() < 1e-12) return;
    adjustItemFaceFromPointer(rig, item, mid + ray.normalized() * 100.0, alt || !shift, true);
}

// Generate standard L / W / H dimensions for Box/Ortho, or Ø + H for Cylinder!
inline std::vector<Item> generateTriadDimensions(const Rig& rig, int& nextId, double offsetPx = 42.0) {
    std::vector<Item> items;
    if (rig.projection == Projection::Cylinder) {
        const auto bot = rig.cylLeftRight(0.0);
        const auto top = rig.cylLeftRight(1.0);
        const double bottomClear = rig.cylBottomRadiusPx() * rig.cylFlatness() + offsetPx * 0.85;
        items.push_back({nextId++, rig.id, bot[0], bot[1], 0, 2, -bottomClear, int(MeasureKind::Diameter), false, {0, 1}, ""});
        items.push_back({nextId++, rig.id, bot[1], top[1], 2, 0, offsetPx, int(MeasureKind::Length), false, {1, 0}, ""});
        return items;
    }
    const Vec2 center = (rig.origin + rig.farCornerXYZ()) * 0.5;
    auto outwardSign = [&](Vec2 a, Vec2 b, int ext) {
        const Vec2 mid = (a + b) * 0.5;
        const Vec2 dir = rig.axisDirectionAt(ext, mid);
        return (mid - center).dot(dir) >= 0.0 ? 1.0 : -1.0;
    };
    items.push_back({nextId++, rig.id, rig.origin, rig.axisEnd[0], 0, 1, offsetPx * outwardSign(rig.origin, rig.axisEnd[0], 1), 0, false, {0, 1}, ""});
    items.push_back({nextId++, rig.id, rig.origin, rig.axisEnd[1], 1, 0, offsetPx * outwardSign(rig.origin, rig.axisEnd[1], 0), 0, false, {0, 1}, ""});
    items.push_back({nextId++, rig.id, rig.axisEnd[0], rig.corner[1], 2, 0, offsetPx * outwardSign(rig.axisEnd[0], rig.corner[1], 0), 0, false, {1, 0}, ""});
    return items;
}

inline std::string generateUid() {
    static std::atomic<uint64_t> seq{1};
    const auto sysNow = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(sysNow);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    const uint64_t hrNow = uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::random_device rd;
    const uint64_t r = (uint64_t(rd()) << 32) ^ uint64_t(rd());
    const uint64_t mix = (hrNow ^ (r * 0x9e3779b97f4a7c15ULL) ^ (seq.fetch_add(1) * 0xbf58476d1ce4e5b9ULL));
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d-%012llx",
        tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
        tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec,
        static_cast<unsigned long long>(mix & 0xffffffffffffULL));
    return buf;
}

// A single projective transform for the group. Measurements stay in the
// unwarped model. Preserve native text with the local affine transform at its centre.
struct GroupPerspective {
    bool enabled=false;
    Vec2 origin{}, size{1,1};
    std::array<Vec2,4> corners{}; // TL, TR, BR, BL
    Vec2 du{},dv{},den{};

    bool solve(){
        if(!std::isfinite(size.x) || !std::isfinite(size.y) || size.x<1 || size.y<1 ||
           size.x>2e6 || size.y>2e6 || !std::isfinite(origin.x) || !std::isfinite(origin.y) ||
           std::abs(origin.x)>1e6 || std::abs(origin.y)>1e6)return false;
        for(int i=0;i<4;++i){
            const Vec2 a=corners[i],b=corners[(i+1)%4],c=corners[(i+2)%4];
            if(!std::isfinite(a.x) || !std::isfinite(a.y) || std::abs(a.x)>1e6 || std::abs(a.y)>1e6 ||
               (b-a).length()<1 || (b-a).cross(c-b)<size.x*size.y*.015)return false;
        }
        const Vec2 e=corners[1]-corners[2],f=corners[3]-corners[2],k=corners[0]-corners[1]+corners[2]-corners[3];
        const double det=e.cross(f);
        if(std::abs(det)<1e-8)return false;
        den={k.cross(f)/det,e.cross(k)/det};
        for(double z:{1+den.x,1+den.y,1+den.x+den.y})if(z<.08 || z>12)return false;
        du=(corners[1]-corners[0])*(1+den.x);
        dv=(corners[3]-corners[0])*(1+den.y);
        return true;
    }
    Vec2 normalized(Vec2 pt)const{return {(pt.x-origin.x)/size.x,(pt.y-origin.y)/size.y};}
    bool covers(Vec2 pt)const{return !enabled || 1+den.dot(normalized(pt))>.025;}
    Vec2 map(Vec2 pt)const{
        if(!enabled)return pt;
        const auto uv=normalized(pt);
        return corners[0]+(du*uv.x+dv*uv.y)*(1/std::max(.025,1+den.dot(uv)));
    }
    bool inverse(Vec2 pt,Vec2& out)const{
        if(!enabled){out=pt;return true;}
        const Vec2 q=pt-corners[0],a=du-q*den.x,b=dv-q*den.y;
        const double det=a.cross(b);
        if(det<1e-8)return false;
        out=origin+Vec2{q.cross(b)*size.x/det,a.cross(q)*size.y/det};
        return covers(out) && std::abs(out.x)<1e6 && std::abs(out.y)<1e6;
    }
    std::array<double,4> textMatrix(const ComputedDimension& g)const{
        auto m=g.textMatrix;
        if(!enabled)return m;
        const double z=std::max(.025,1+den.dot(normalized(g.textPos)));
        const Vec2 v=map(g.textPos)-corners[0];
        for(int i:{0,2}){
            const Vec2 axis{m[i]/size.x,m[i+1]/size.y};
            const Vec2 d=(du*axis.x+dv*axis.y-v*den.dot(axis))*(1/z);
            m[i]=d.x;m[i+1]=d.y;
        }
        return m;
    }
    bool supports(const ComputedDimension& g)const{
        if(!enabled)return true;
        if(!covers(g.textPos))return false;
        for(auto& seg:g.strokeSegments)for(auto pt:seg)if(!covers(pt))return false;
        for(auto& poly:g.fillPolygons)for(auto pt:poly)if(!covers(pt))return false;
        for(auto pt:g.badgePolygon)if(!covers(pt))return false;
        const auto m=textMatrix(g);
        for(auto d:m)if(!std::isfinite(d) || std::abs(d)>7.99)return false;
        return m[0]*m[3]-m[1]*m[2]>.052;
    }
};

struct DocumentModel {
    static constexpr size_t maxItems = 512;
    bool canAdd(size_t count = 1) const {
        return items.size() <= maxItems && count <= maxItems - items.size();
    }
    GroupPerspective perspective;
    GroupPerspective perspectiveFrame()const{
        if(perspective.enabled || items.empty())return perspective;
        Vec2 lo=items[0].p1,hi=lo;
        auto include=[&](Vec2 pt){
            lo={std::min(lo.x,pt.x),std::min(lo.y,pt.y)};
            hi={std::max(hi.x,pt.x),std::max(hi.y,pt.y)};
        };
        for(const auto& it:items){
            const auto g=computeGeometry(rigForItem(it),it,style);
            include(it.p1);include(it.p2);
            for(auto& seg:g.strokeSegments)for(auto pt:seg)include(pt);
            for(auto& poly:g.fillPolygons)for(auto pt:poly)include(pt);
            for(auto pt:g.badgePolygon)include(pt);
            const double half=std::max(1.,double(g.displayText.size())*.32)*style.fontSize;
            for(double x:{-half,half})for(double y:{-style.fontSize*.6,style.fontSize*.6})
                include(g.textPos+Vec2{x*g.textMatrix[0]+y*g.textMatrix[2],x*g.textMatrix[1]+y*g.textMatrix[3]});
        }
        const double pad=std::max(6.,style.fontSize*.5);
        lo=lo-Vec2{pad,pad};hi=hi+Vec2{pad,pad};
        GroupPerspective frame;
        frame.origin=lo;frame.size=hi-lo;
        frame.corners={lo,Vec2{hi.x,lo.y},hi,Vec2{lo.x,hi.y}};
        frame.enabled=frame.solve();
        return frame;
    }
    bool acceptsPerspective(const GroupPerspective& frame)const{
        if(!frame.enabled)return true;
        for(const auto& it:items)if(!frame.covers(it.p1) || !frame.covers(it.p2) ||
            !frame.supports(computeGeometry(rigForItem(it),it,style)))return false;
        return true;
    }
    std::vector<Rig> rigs{Rig{}};
    Rig directRig{};
    int activeRigId = 1;
    int nextRigId = 2;
    Style style;
    std::vector<Item> items;
    int nextId = 1;
    std::string groupUid;
    std::string groupName = "尺寸标注 · 透视盒";
    std::vector<std::string> existingGroupNames;
    bool groupNameUserEdited = false;
    bool compactLabels = false;

    // rigId 0 denotes independent measurements, not one shared rig.
    struct MoveBlock {
        int rigId = 0, itemIndex = -1;
        bool contains(const Item& it, int index) const {
            return rigId > 0 ? it.rigId == rigId : it.rigId == 0 && itemIndex == index;
        }
    };
    MoveBlock moveBlock(int selected, bool editingRig) const {
        if (!editingRig && selected >= 0 && selected < int(items.size()))
            return {items[selected].rigId, selected};
        if (!rigs.empty() && activeRigId > 0) return {activeRigId};
        return items.empty() ? MoveBlock{} : MoveBlock{items.front().rigId, 0};
    }

    // Translate in model space. The perspective belongs to every block and must
    // remain fixed, otherwise moving one object displaces its neighbours.
    bool translateBlock(MoveBlock block, Vec2 delta) {
        Rig* rig = block.rigId > 0 ? findRig(block.rigId) : nullptr;
        if (block.rigId > 0 && !rig) return false;
        const auto valid=[&](Vec2 p){
            p = p + delta;
            return std::abs(p.x)<=1e6 && std::abs(p.y)<=1e6 && perspective.covers(p);
        };
        if (rig) {
            if (!valid(rig->origin)) return false;
            for (auto v : rig->axisEnd) if (!valid(v)) return false;
            for (auto v : rig->corner) if (!valid(v)) return false;
        }
        bool matched = false;
        for (int i=0;i<int(items.size());++i) {
            const auto& it = items[i];
            if (!block.contains(it,i)) continue;
            if (!valid(it.p1) || !valid(it.p2)) return false;
            matched = true;
        }
        if (!rig && !matched) return false;
        if (rig) rig->translate(delta);
        for (int i=0;i<int(items.size());++i) {
            auto& it = items[i];
            if (block.contains(it,i)) { it.p1=it.p1+delta; it.p2=it.p2+delta; }
        }
        return true;
    }

    DocumentModel() : groupUid(generateUid()) {
        setDirectScale(Unit::mm, 1, defaultPxPerUnit(Unit::mm, 72.0));
        groupName = suggestUniqueGroupName();
    }

    static double defaultPxPerUnit(Unit u, double docRes) {
        const double dpi = std::max(1.0, docRes);
        switch (u) {
        case Unit::px: return 1.0;
        case Unit::inch: return dpi;
        case Unit::mm: return dpi / 25.4;
        case Unit::cm: return dpi / 2.54;
        case Unit::m: return dpi / 0.0254;
        }
        return dpi / 25.4;
    }

    void setDirectScale(Unit u, int dec, double pxPerUnit) {
        directRig.id = 0;
        directRig.name = "直接2D";
        directRig.visible = true;
        directRig.projection = Projection::OrthoAxes;
        directRig.unit = u;
        directRig.decimals = std::clamp(dec, 0, 2);
        directRig.uniformScale = true;
        directRig.origin = {0.0, 0.0};
        const double ppu = (u == Unit::px) ? 1.0 : std::clamp(pxPerUnit, 1e-4, 1e6);
        directRig.axisEnd[0] = {ppu * 100.0, 0.0};
        directRig.axisEnd[1] = {0.0, ppu * 100.0};
        directRig.axisEnd[2] = {0.0, -ppu * 100.0};
        directRig.refLength = {100.0, 100.0, 100.0};
        directRig.syncOrthoCorners();
    }

    double directPxPerUnit() const {
        return directRig.unit == Unit::px ? 1.0 : directRig.pxPerUnit(0);
    }

    bool hasRigs() const { return !rigs.empty(); }

    Rig* activeRigPtr() {
        if (rigs.empty()) { activeRigId = 0; return nullptr; }
        for (auto& r : rigs) if (r.id == activeRigId) return &r;
        activeRigId = rigs[0].id;
        return &rigs[0];
    }

    const Rig* activeRigPtr() const {
        if (rigs.empty()) return nullptr;
        for (const auto& r : rigs) if (r.id == activeRigId) return &r;
        return &rigs[0];
    }

    Rig& activeRig() {
        if (auto* p = activeRigPtr()) return *p;
        return directRig;
    }

    const Rig& activeRig() const {
        if (const auto* p = activeRigPtr()) return *p;
        return directRig;
    }

    const Rig& rigForItem(const Item& it) const {
        if (it.rigId == 0) return directRig;
        for (const auto& r : rigs) if (r.id == it.rigId) return r;
        return directRig;
    }

    Rig* findRig(int rigId) {
        for (auto& r : rigs) if (r.id == rigId) return &r;
        return nullptr;
    }

    Rig& addRig(Projection proj, double docW, double docH) {
        Rig nr;
        nr.id = nextRigId++;
        nr.name = std::string("物体 ") + std::to_string(nr.id);
        const auto& base = hasRigs() ? activeRig() : directRig;
        nr.unit = base.unit;
        nr.decimals = base.decimals;
        // Stagger position cleanly across canvas so multiple rigs don't overlap
        const int idx = int(rigs.size());
        const double stepX = std::min(docW * 0.18, 220.0);
        const double stepY = std::min(docH * 0.10, 90.0);
        const double ox = idx == 0 ? 0.0 : (((idx % 2 == 1) ? 1.0 : -1.0) * stepX * ((idx + 1) / 2));
        const double oy = idx == 0 ? 0.0 : (((idx % 3) - 1) * stepY);
        nr.resetForDocument(docW, docH, proj, ox, oy);
        rigs.push_back(std::move(nr));
        activeRigId = rigs.back().id;
        return rigs.back();
    }

    Rig* addRigFromPreset(const Json& rigJson, const std::string& presetName) {
        Rig parsed;
        if (!Rig::fromJson(rigJson, parsed, nextRigId)) return nullptr;
        parsed.id = nextRigId++;
        parsed.visible = true;
        parsed.name = !presetName.empty() ? presetName : (std::string("物体 ") + std::to_string(parsed.id));
        rigs.push_back(std::move(parsed));
        activeRigId = rigs.back().id;
        return &rigs.back();
    }

    bool removeRig(int rigId) {
        auto it = std::find_if(rigs.begin(), rigs.end(), [&](const Rig& r) { return r.id == rigId; });
        if (it == rigs.end()) return false;
        rigs.erase(it);
        items.erase(std::remove_if(items.begin(), items.end(),
            [&](const Item& item) { return item.rigId == rigId; }), items.end());
        if (rigs.empty()) activeRigId = 0;
        else if (activeRigId == rigId) activeRigId = rigs.front().id;
        return true;
    }

    static std::string deduplicateGroupName(const std::string& desired, const std::vector<std::string>& existing) {
        const std::string base = desired.empty() ? std::string("尺寸标注") : desired;
        std::unordered_set<std::string> used(existing.begin(), existing.end());
        if (!used.count(base)) return base;
        for (int n = 2; n <= 999; ++n) {
            char suffix[16];
            std::snprintf(suffix, sizeof(suffix), " #%d", n);
            const std::string cand = base + suffix;
            if (!used.count(cand)) return cand;
        }
        return base + " #" + generateUid().substr(0, 4);
    }

    std::string suggestUniqueGroupName() const {
        const std::string tag = rigs.empty() ? "直接" : (rigs.size() > 1 ? "多物体" : projectionLabel(activeRig().projection));
        const std::string prefix = std::string("尺寸标注 · ") + tag;
        const std::string uid = groupUid.size() >= 6 ? groupUid : generateUid();
        const std::string primary = prefix + " [" + uid + "]";
        return deduplicateGroupName(primary, existingGroupNames);
    }

    void refreshAutoGroupName() {
        if (!groupNameUserEdited) {
            groupName = suggestUniqueGroupName();
        }
    }

    Json toJson() const {
        auto pt = [](Vec2 p) { return Json::array({p.x, p.y}); };
        Json jRigs = Json::array();
        for (const auto& r : rigs) jRigs.push_back(r.toJson());
        Json jItems = Json::array();
        for (const auto& it : items) {
            jItems.push_back({
                {"id", it.id},
                {"rig_id", it.rigId},
                {"p1", pt(it.p1)},
                {"p2", pt(it.p2)},
                {"axis", it.axis},
                {"ext_axis", it.extAxis},
                {"offset", it.offset},
                {"measure_kind", it.measureKind},
                {"custom_ext", it.customExt},
                {"custom_ext_dir", pt(it.customExtDir)},
                {"custom_label", it.customLabel}
            });
            if (it.labelFit) jItems.back()["label_fit"] = it.labelFit->json();
            if (it.ellipseRatio > 0) jItems.back()["ellipse_ratio"] = it.ellipseRatio;
            if (it.ellipseRatio > 0 && it.ellipseAngle != 0) jItems.back()["ellipse_angle"] = it.ellipseAngle;
            if (it.ellipseTrueRadius > 0) jItems.back()["ellipse_true_radius"] = it.ellipseTrueRadius;
        }
        Json out{
            {"schema", 2},
            {"group_uid", groupUid},
            {"group_name", groupName},
            {"compact_labels", compactLabels},
            {"active_rig_id", rigs.empty() ? 0 : activeRigId},
            {"rigs", std::move(jRigs)},
            {"direct_unit", unitLabel(directRig.unit)},
            {"direct_decimals", directRig.decimals},
            {"direct_px_per_unit", std::round(directPxPerUnit() * 10000.0) / 10000.0},
            {"style", {
                {"color", Json::array({style.color[0], style.color[1], style.color[2]})},
                {"stroke_width", style.strokeWidth},
                {"font_size", style.fontSize},
                {"arrow", int(style.arrow)},
                {"line_style", int(style.lineStyle)},
                {"text_badge", int(style.textBadge)},
                {"text_bold", style.textBold},
                {"text_horizontal", style.textOrientation == TextOrientation::Horizontal},
                {"text_orientation", int(style.textOrientation)},
                {"text_break_line", style.textBreakLine},
                {"uppercase_units", style.uppercaseUnits},
                {"label_fit", style.labelFit.json()},
                {"axis_color_coding", style.axisColorCoding},
                {"place_in_size_group", style.placeInSizeGroup},
                {"auto_lock_group", style.autoLockGroup},
                {"ext_gap", style.extGap},
                {"ext_overshoot", style.extOvershoot},
                {"arrow_size", style.arrowSize}
            }},
            {"items", std::move(jItems)}
        };
        auto& appearance=out["style"];
        if(!style.fontPS.empty())appearance["font_ps"]=style.fontPS;
        if(style.axisInks!=Style{}.axisInks)appearance["axis_inks"]=style.axisInks;
        if(style.arrowInk)appearance["arrow_ink"]=*style.arrowInk;
        if(style.textInk)appearance["text_ink"]=*style.textInk;
        if(style.badgeInk)appearance["badge_ink"]=*style.badgeInk;
        if(style.borderInk)appearance["border_ink"]=*style.borderInk;
        if(perspective.enabled){
            auto exact=[](Vec2 v){return Json::array({v.x,v.y});};
            Json points=Json::array();
            for(auto v:perspective.corners)points.push_back(exact(v));
            out["perspective"]={{"origin",exact(perspective.origin)},{"size",exact(perspective.size)},{"corners",points}};
        }
        if (!rigs.empty()) out["rig"] = activeRig().toJson();
        return out;
    }

    bool fromJson(const Json& j) {
        if (!j.is_object()) return false;
        const int schema = j.value("schema", j.value("version", 0));
        if (schema != 1 && schema != 2) return false;
        auto readPt = [](const Json& a, Vec2& out) {
            if (!a.is_array() || a.size() != 2 || !a[0].is_number() || !a[1].is_number()) return false;
            out = {a[0].get<double>(), a[1].get<double>()};
            return std::isfinite(out.x) && std::isfinite(out.y);
        };

        std::vector<Rig> nextRigs;
        int maxRigId = 0;
        const bool explicitEmptyRigs = (schema == 2 && j.contains("rigs") && j["rigs"].is_array() && j["rigs"].empty());
        if (j.contains("rigs") && j["rigs"].is_array() && !j["rigs"].empty()) {
            for (const auto& rj : j["rigs"]) {
                if (nextRigs.size() >= 16) break;
                Rig parsed;
                if (Rig::fromJson(rj, parsed, maxRigId + 1)) {
                    maxRigId = std::max(maxRigId, parsed.id);
                    nextRigs.push_back(std::move(parsed));
                }
            }
        }
        if (nextRigs.empty() && !explicitEmptyRigs && j.contains("rig") && j["rig"].is_object()) {
            Rig parsed;
            if (!Rig::fromJson(j["rig"], parsed, 1)) return false;
            maxRigId = std::max(maxRigId, parsed.id);
            nextRigs.push_back(std::move(parsed));
        }
        if (nextRigs.empty() && !explicitEmptyRigs) return false;

        Unit nextDirectUnit = parseUnit(j.value("direct_unit", std::string("mm")));
        int nextDirectDec = std::clamp(j.value("direct_decimals", 1), 0, 2);
        double nextDirectPpu = j.value("direct_px_per_unit", directPxPerUnit());
        if (!std::isfinite(nextDirectPpu) || nextDirectPpu <= 0.0) nextDirectPpu = directPxPerUnit();

        GroupPerspective nextPerspective;
        if(j.contains("perspective")){
            const auto& t=j["perspective"];
            if(!t.is_object() || !t.contains("origin") || !t.contains("size") || !t.contains("corners") ||
               !readPt(t["origin"],nextPerspective.origin) || !readPt(t["size"],nextPerspective.size) ||
               !t["corners"].is_array() || t["corners"].size()!=4)return false;
            for(int i=0;i<4;++i)if(!readPt(t["corners"][i],nextPerspective.corners[i]))return false;
            if(!nextPerspective.solve())return false;
            nextPerspective.enabled=true;
        }
        Style nextStyle;
        nextStyle.canvasSize = style.canvasSize;
        nextStyle.textWidths = style.textWidths;
        nextStyle.labelFit.layout = LabelLayout::Classic;
        if (j.contains("style") && j["style"].is_object()) {
            const auto& s = j["style"];
            if (s.contains("color") && s["color"].is_array() && s["color"].size() == 3) {
                for (int c = 0; c < 3; ++c) nextStyle.color[c] = std::clamp(s["color"][c].get<int>(), 0, 255);
            }
            if(s.contains("font_ps")){
                if(!s["font_ps"].is_string())return false;
                nextStyle.fontPS=s["font_ps"].get<std::string>();
                if(nextStyle.fontPS.size()>200 || std::any_of(nextStyle.fontPS.begin(),nextStyle.fontPS.end(),
                    [](unsigned char c){return c<32 || c==127;}))return false;
            }
            auto ink=[](const Json& a,Ink& rgb){
                if(!a.is_array() || a.size()!=3)return false;
                for(int i=0;i<3;++i){
                    if(!a[i].is_number_integer() || a[i]<0 || a[i]>255)return false;
                    rgb[i]=a[i].get<int>();
                }
                return true;
            };
            if(s.contains("axis_inks")){
                const auto& a=s["axis_inks"];
                if(!a.is_array() || a.size()!=5)return false;
                for(int i=0;i<5;++i)if(!ink(a[i],nextStyle.axisInks[i]))return false;
            }
            auto readInk=[&](const char* key,std::optional<Ink>& dst){
                if(!s.contains(key))return true;
                Ink c{};
                if(!ink(s[key],c))return false;
                dst=c;return true;
            };
            if(!readInk("arrow_ink",nextStyle.arrowInk) || !readInk("text_ink",nextStyle.textInk) ||
               !readInk("badge_ink",nextStyle.badgeInk) || !readInk("border_ink",nextStyle.borderInk))return false;
            nextStyle.strokeWidth = std::clamp(s.value("stroke_width", 2.0), 0.5, 40.0);
            nextStyle.fontSize = std::clamp(s.value("font_size", 20.0), 6.0, 400.0);
            nextStyle.arrow = ArrowStyle(std::clamp(s.value("arrow", 0), 0, 6));
            nextStyle.lineStyle = LineStyle(std::clamp(s.value("line_style", 0), 0, 2));
            nextStyle.textBadge = TextBadge(std::clamp(s.value("text_badge", 0), 0, 3));
            nextStyle.textBold = s.value("text_bold", false);
            if (s.contains("text_orientation") && s["text_orientation"].is_number_integer()) {
                nextStyle.textOrientation = TextOrientation(std::clamp(s["text_orientation"].get<int>(), 0, 2));
                nextStyle.textHorizontal = nextStyle.textOrientation == TextOrientation::Horizontal;
            } else {
                nextStyle.textHorizontal = s.value("text_horizontal", false);
                nextStyle.textOrientation = nextStyle.textHorizontal
                    ? TextOrientation::Horizontal : TextOrientation::FaceAligned;
            }
            nextStyle.textBreakLine = s.value("text_break_line", true);
            nextStyle.uppercaseUnits = s.value("uppercase_units", false);
            if (s.contains("label_fit") && !LabelFit::read(s["label_fit"], nextStyle.labelFit)) return false;
            nextStyle.axisColorCoding = s.value("axis_color_coding", false);
            nextStyle.placeInSizeGroup = s.value("place_in_size_group", true);
            nextStyle.autoLockGroup = s.value("auto_lock_group", true);
            nextStyle.extGap = std::clamp(s.value("ext_gap", 8.0), 0.0, 100.0);
            nextStyle.extOvershoot = std::clamp(s.value("ext_overshoot", 10.0), 0.0, 100.0);
            nextStyle.arrowSize = std::clamp(s.value("arrow_size", 12.0), 2.0, 100.0);
        }

        const int defaultRigId = nextRigs.empty() ? 0 : nextRigs.front().id;
        std::unordered_set<int> validRigIds;
        for (const auto& nr : nextRigs) validRigIds.insert(nr.id);
        std::vector<Item> nextItems;
        int maxId = 0;
        if (j.contains("items") && j["items"].is_array()) {
            if (j["items"].size() > maxItems) return false;
            nextItems.reserve(j["items"].size());
            for (const auto& row : j["items"]) {
                if (!row.is_object()) return false;
                Item it;
                it.id = row.value("id", maxId + 1);
                it.rigId = row.value("rig_id", defaultRigId);
                if (it.rigId > 0 && !validRigIds.count(it.rigId)) it.rigId = 0;
                if (!readPt(row.value("p1", Json()), it.p1) || !readPt(row.value("p2", Json()), it.p2)) return false;
                it.axis = std::clamp(row.value("axis", it.rigId == 0 ? 3 : 0), 0, 3);
                it.extAxis = std::clamp(row.value("ext_axis", it.rigId == 0 ? 3 : 2), 0, 3);
                it.offset = row.value("offset", 48.0);
                it.measureKind = std::clamp(row.value("measure_kind", 0), 0, 2);
                if (!it.rigId && it.measureKind && row.contains("ellipse_ratio")) {
                    it.ellipseAngle = row.value("ellipse_angle", 0.);
                    if (!std::isfinite(it.ellipseAngle)) return false;
                    it.ellipseRatio = row.value("ellipse_ratio", 0.);
                    if (!std::isfinite(it.ellipseRatio) || it.ellipseRatio <= 0 || it.ellipseRatio > 200000.) return false;
                }
                if (!it.rigId && it.measureKind && row.contains("ellipse_true_radius")) {
                    it.ellipseTrueRadius = row.value("ellipse_true_radius", 0.);
                    if (!std::isfinite(it.ellipseTrueRadius) || it.ellipseTrueRadius < 0 || it.ellipseTrueRadius > 200000.) it.ellipseTrueRadius = 0.;
                }
                it.customExt = row.value("custom_ext", false);
                if (row.contains("custom_ext_dir")) readPt(row["custom_ext_dir"], it.customExtDir);
                it.customLabel = row.value("custom_label", std::string());
                if (row.contains("label_fit") && !LabelFit::read(row["label_fit"], it.labelFit.emplace())) return false;
                maxId = std::max(maxId, it.id);
                nextItems.push_back(std::move(it));
            }
        }

        rigs = std::move(nextRigs);
        setDirectScale(nextDirectUnit, nextDirectDec, nextDirectPpu);
        activeRigId = rigs.empty() ? 0 : j.value("active_rig_id", defaultRigId);
        if (!rigs.empty() && !findRig(activeRigId)) activeRigId = rigs.front().id;
        nextRigId = maxRigId + 1;
        perspective=nextPerspective;
        style = nextStyle;
        items = std::move(nextItems);
        nextId = maxId + 1;
        groupUid = j.value("group_uid", std::string());
        if (groupUid.empty()) groupUid = generateUid();
        groupName = j.value("group_name", std::string());
        if (groupName.empty()) groupName = suggestUniqueGroupName();
        groupNameUserEdited = true;
        compactLabels = j.contains("compact_labels") && j["compact_labels"] == true;
        return true;
    }

    // Build exact render payload for Photoshop UXP (native vector paths + native text layers + source model).
    Json toCommitPayload(double docResolution = 72.0, bool editingExisting = false) const {
        auto pt = [&](Vec2 p) { p=perspective.map(p);return Json::array({std::round(p.x * 100.0) / 100.0, std::round(p.y * 100.0) / 100.0}); };
        Json rendered = Json::array();
        const double fontPt = std::clamp(style.fontSize * 72.0 / std::max(1.0, docResolution), 4.0, 1296.0);
        const bool multiRig = rigs.size() > 1;
        for (const auto& it : items) {
            const auto& r = rigForItem(it);
            auto g = computeGeometry(r, it, style);
            g.textMatrix=perspective.textMatrix(g);
            Json segs = Json::array();
            Json arrowSegs=Json::array();
            const bool separate=style.arrowInk && *style.arrowInk!=g.effectiveColor;
            for(size_t i=0;i<g.strokeSegments.size();++i){
                const auto& seg=g.strokeSegments[i];
                (separate && i>=g.arrowStart?arrowSegs:segs).push_back(Json::array({pt(seg[0]),pt(seg[1])}));
            }
            Json polys = Json::array();
            for (const auto& poly : g.fillPolygons) {
                Json pts = Json::array();
                for (const auto& v : poly) pts.push_back(pt(v));
                polys.push_back(std::move(pts));
            }
            const char* axisNames[] = {"X", "Y", "Z", "2D"};
            std::string tag = it.measureKind == 1 ? "Ø" : it.measureKind == 2 ? "R" : axisNames[std::clamp(it.axis, 0, 3)];
            std::string layerName = (multiRig ? (r.name + " · ") : std::string()) + tag + ": " + g.displayText;
            Json entry = {
                {"id", it.id},
                {"name", layerName},
                {"color", Json::array({g.effectiveColor[0], g.effectiveColor[1], g.effectiveColor[2]})},
                {"text_color", Json::array({g.textColor[0], g.textColor[1], g.textColor[2]})},
                {"stroke_width", style.strokeWidth},
                {"line_style", lineStyleKey(style.lineStyle)},
                {"text_bold", style.textBold},
                {"stroke_segments", std::move(segs)},
                {"fill_polygons", std::move(polys)},
                {"text", g.displayText},
                {"text_pos", pt(g.textPos)},
                {"text_angle", std::round(g.textAngleDeg * 100.0) / 100.0},
                {"text_matrix", Json::array({
                    std::round(g.textMatrix[0] * 10000.0) / 10000.0,
                    std::round(g.textMatrix[1] * 10000.0) / 10000.0,
                    std::round(g.textMatrix[2] * 10000.0) / 10000.0,
                    std::round(g.textMatrix[3] * 10000.0) / 10000.0
                })},
                {"font_pt", std::round(fontPt * 100.0) / 100.0}
            };
            if(!style.fontPS.empty())entry["font_ps"]=style.fontPS;
            if(separate)entry["arrow_color"]=*style.arrowInk;
            if(!arrowSegs.empty())entry["arrow_segments"]=std::move(arrowSegs);
            if (g.hasBadge && g.badgePolygon.size() >= 3) {
                Json bPoly = Json::array();
                for (const auto& bv : g.badgePolygon) bPoly.push_back(pt(bv));
                entry["badge_polygon"] = std::move(bPoly);
                entry["badge_fill"] = Json::array({g.badgeFillColor[0], g.badgeFillColor[1], g.badgeFillColor[2]});
                if (g.hasBadgeStroke) {
                    entry["badge_stroke"] = Json::array({g.badgeStrokeColor[0], g.badgeStrokeColor[1], g.badgeStrokeColor[2]});
                }
            }
            rendered.push_back(std::move(entry));
        }
        const std::string finalName = editingExisting
            ? groupName
            : deduplicateGroupName(groupName, existingGroupNames);
        Json src = toJson();
        src["group_name"] = finalName;
        return {
            {"group_name", finalName},
            {"group_uid", groupUid},
            {"parent_group_name", style.placeInSizeGroup ? "SIZE" : ""},
            {"lock_group", style.autoLockGroup},
            {"source", std::move(src)},
            {"rendered", std::move(rendered)}
        };
    }
};

} // namespace DimensionMath
