#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace TableGrid {
inline constexpr int maxRows=24;
inline constexpr int maxColumns=12;
inline constexpr int maxCells=maxRows*maxColumns;
using Grid=std::vector<std::vector<std::string>>;
using ColumnWeights=std::array<int,maxColumns>;
using ColumnEdges=std::array<float,maxColumns+1>;

constexpr int index(int row,int column){return row*maxColumns+column;}
constexpr int row(int cell){return cell/maxColumns;}
constexpr int column(int cell){return cell%maxColumns;}

struct Range {
    int top=0,left=0,bottom=0,right=0; // Bottom and right are exclusive.

    constexpr bool valid(int rows,int columns)const{
        return top>=0 && left>=0 && top<bottom && left<right && bottom<=rows && right<=columns;
    }
    constexpr bool containsRow(int row)const{return row>=top && row<bottom;}
    constexpr bool containsColumn(int column)const{return column>=left && column<right;}
    constexpr bool multiple()const{return bottom-top>1 || right-left>1;}
};

constexpr Range between(int anchor,int focus){
    if(anchor<0 || focus<0 || anchor>=maxCells || focus>=maxCells)return {};
    return {std::min(row(anchor),row(focus)),std::min(column(anchor),column(focus)),
            std::max(row(anchor),row(focus))+1,std::max(column(anchor),column(focus))+1};
}

constexpr Range railRange(bool rowAxis,int item,int rows,int columns){
    return rowAxis?Range{item,0,item+1,columns}:Range{0,item,rows,item+1};
}

constexpr ColumnWeights defaultColumnWeights(){
    ColumnWeights weights{};
    for(auto& weight:weights)weight=1024;
    return weights;
}

inline int railItem(const float* edges,int count,float coordinate){
    if(coordinate<edges[0] || !(coordinate<edges[count]))return -1;
    return int(std::upper_bound(edges,edges+count+1,coordinate)-edges)-1;
}

inline int railInsertion(const float* edges,int count,float coordinate){
    const int item=railItem(edges,count,coordinate);
    if(item<0)return -1;
    const float center=(edges[item]+edges[item+1])*.5f;
    return item+(coordinate>=center);
}

constexpr bool canReorder(int source,int destination,int count,bool pinnedHeader){
    return source>=0 && source<count && destination>=0 && destination<count && source!=destination &&
        (!pinnedHeader || (source>0 && destination>0));
}

template<class Sequence>
void moveItem(Sequence& items,int source,int destination){
    const auto first=items.begin();
    if(source<destination)std::rotate(first+source,first+source+1,first+destination+1);
    else std::rotate(first+destination,first+source,first+source+1);
}

constexpr int movedIndex(int index,int source,int destination){
    if(index==source)return destination;
    if(source<index && index<=destination)return index-1;
    if(destination<=index && index<source)return index+1;
    return index;
}

inline bool valid(const Grid& grid){
    if(grid.empty() || grid.size()>maxRows)return false;
    const auto columns=grid.front().size();
    return columns>0 && columns<=maxColumns && std::all_of(grid.begin(),grid.end(),[columns](const auto& row){
        return row.size()==columns;
    });
}

inline Grid copyRange(const Grid& grid,Range range){
    if(!valid(grid) || !range.valid(int(grid.size()),int(grid.front().size())))return {};
    Grid result;
    result.reserve(range.bottom-range.top);
    for(int row=range.top;row<range.bottom;++row)
        result.emplace_back(grid[row].begin()+range.left,grid[row].begin()+range.right);
    return result;
}

inline bool clearRange(Grid& grid,Range range){
    if(!valid(grid) || !range.valid(int(grid.size()),int(grid.front().size())))return false;
    bool changed=false;
    for(int row=range.top;row<range.bottom;++row)for(int column=range.left;column<range.right;++column){
        auto& cell=grid[row][column];
        if(!cell.empty()){cell.clear();changed=true;}
    }
    return changed;
}

struct Merge {
    int row=0,col=0,rowSpan=1,colSpan=1;
    constexpr int bottom()const{return row+rowSpan;}
    constexpr int right()const{return col+colSpan;}
    constexpr bool contains(int r,int c)const{return r>=row && r<bottom() && c>=col && c<right();}
    constexpr bool isAnchor(int r,int c)const{return r==row && c==col;}
    constexpr bool valid(int rows,int columns)const{
        return row>=0 && col>=0 && rowSpan>=1 && colSpan>=1 && (rowSpan>1 || colSpan>1) &&
            row+rowSpan<=rows && col+colSpan<=columns;
    }
    constexpr bool overlaps(Range range)const{
        return row<range.bottom && bottom()>range.top && col<range.right && right()>range.left;
    }
    constexpr bool operator==(const Merge& other)const{
        return row==other.row && col==other.col && rowSpan==other.rowSpan && colSpan==other.colSpan;
    }
};

inline const Merge* findMerge(const std::vector<Merge>& merges,int r,int c){
    for(const auto& m:merges)if(m.contains(r,c))return &m;
    return nullptr;
}

inline bool isCovered(const std::vector<Merge>& merges,int r,int c){
    const auto* m=findMerge(merges,r,c);
    return m!=nullptr && !m->isAnchor(r,c);
}

inline Range expandRangeForMerges(const std::vector<Merge>& merges,Range range){
    bool grew=true;
    while(grew){
        grew=false;
        for(const auto& m:merges){
            if(m.overlaps(range)){
                if(m.row<range.top){range.top=m.row;grew=true;}
                if(m.col<range.left){range.left=m.col;grew=true;}
                if(m.bottom()>range.bottom){range.bottom=m.bottom();grew=true;}
                if(m.right()>range.right){range.right=m.right();grew=true;}
            }
        }
    }
    return range;
}

inline void pruneMerges(std::vector<Merge>& merges,int rows,int columns){
    std::vector<Merge> kept;
    for(const auto& m:merges){
        if(!m.valid(rows,columns))continue;
        Range r{m.row,m.col,m.bottom(),m.right()};
        bool conflict=false;
        for(const auto& k:kept)if(k.overlaps(r)){conflict=true;break;}
        if(!conflict)kept.push_back(m);
    }
    merges=std::move(kept);
}

inline void remapMergesForStructure(std::vector<Merge>& merges,bool rowAxis,int index,int delta,int rows,int columns){
    std::vector<Merge> next;
    for(auto m:merges){
        int& start=rowAxis?m.row:m.col;
        int& span=rowAxis?m.rowSpan:m.colSpan;
        if(delta>0){
            if(index<=start)start+=delta;
            else if(index<start+span)span+=delta;
        }else if(delta<0){
            if(index<start)start-=1;
            else if(index<start+span)span-=1;
        }
        if(m.valid(rows,columns))next.push_back(m);
    }
    merges=std::move(next);
}
}
