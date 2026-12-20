// Shared presentation-only activity geometry for ImGui and the Win32 hint.
// Absolute time keeps the arc continuous through stage/window handoffs.
namespace activity {
inline constexpr unsigned periodMs=1100;
inline constexpr int segments=12;
inline float angle(unsigned long long tick,int segment=0){
    return float(tick%periodMs)*(6.2831853f/periodMs)-1.5707963f+segment*(1.5707963f/segments);
}
inline float stroke(float radius,float unit){return std::max(unit,radius*.28f);}
inline void draw(ImDrawList* list,ImVec2 at,float radius,float unit,ImU32 track,ImU32 accent,unsigned long long tick){
    const float width=stroke(radius,unit);
    list->AddCircle(at,radius,track,40,width);
    list->PathArcTo(at,radius,angle(tick),angle(tick,segments),segments);
    list->PathStroke(accent,0,width);
}

// Render over the canvas without adding a window or a hit target.
inline ImVec2 compactCenter(ImVec2 anchor,ImVec2 origin,ImVec2 size,float unit){
    const float offset=(menuCheckSize+menuCompactGap)*unit;
    const float margin=(menuCheckSize*.5f+menuDenseGap)*unit;
    const auto place=[&](float point,float start,float span,float direction){
        if(span<=2*margin)return start+span*.5f;
        const float lo=start+margin,hi=start+span-margin;
        const float next=point+direction*offset;
        return next>=lo && next<=hi?next:std::clamp(point-direction*offset,lo,hi);
    };
    return {place(anchor.x,origin.x,size.x,1),place(anchor.y,origin.y,size.y,-1)};
}
inline void drawCompact(ImDrawList* list,ImVec2 at,float unit,unsigned long long tick){
    const float radius=menuCheckSize*.5f*unit;
    // A narrow halo separates the track from both light and dark artwork.
    list->AddCircle(at,radius,ImGui::GetColorU32(ImGuiCol_WindowBg),40,stroke(radius,unit)+2*menuControlBorder*unit);
    draw(list,at,radius,unit,ImGui::GetColorU32(ImGuiCol_Border),ImGui::GetColorU32(ImGuiCol_CheckMark),tick);
}
}
