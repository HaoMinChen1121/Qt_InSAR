#pragma once
#include "services/grd/RdGeometry.h"
#include <QRect>
#include <map>
namespace grdrd {
// Approximate a window envelope from the SAFE annotation lattice. Keep the
// original image timing, orbit, SRGR origins and radar indices throughout.
struct CropPlan {
    spatial::UtmFootprint extent;
    std::vector<spatial::XY> samples;
};
inline CropPlan cropPlan(const Geometry& g,QRect roi){
    require(roi.isValid()&&QRect(0,0,g.width,g.height).contains(roi),"裁剪窗口超出源影像");
    using Row=std::map<int,spatial::XY>;
    std::map<int,Row> grid;
    for(auto p:g.points)grid[p.line][p.col]={p.lon,p.lat};
    auto mix=[](spatial::XY a,spatial::XY b,double t){
        return spatial::XY{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};
    };
    auto point=[&](double col,double line){
        auto onRow=[&](const Row& r){
            auto b=r.lower_bound(int(std::ceil(col)));
            require(b!=r.end()&&(b!=r.begin()||b->first==col),"定位网未覆盖选区列");
            if(b->first==col)return b->second;
            auto a=std::prev(b);
            return mix(a->second,b->second,(col-a->first)/(b->first-a->first));
        };
        auto b=grid.lower_bound(int(std::ceil(line)));
        require(b!=grid.end()&&(b!=grid.begin()||b->first==line),"定位网未覆盖选区行");
        if(b->first==line)return onRow(b->second);
        auto a=std::prev(b);
        return mix(onRow(a->second),onRow(b->second),(line-a->first)/(b->first-a->first));
    };
    CropPlan plan;
    for(int j=0;j<=8;++j)for(int i=0;i<=8;++i){
        auto p=point(roi.x()+i*(roi.width()-1)/8.,roi.y()+j*(roi.height()-1)/8.);
        plan.samples.push_back(p);plan.extent.add(p.x,p.y);
    }
    for(auto p:g.points)if(roi.contains(p.col,p.line))plan.extent.add(p.lon,p.lat);
    // Buffer for relief displacement. Only the inverse solution admits pixels.
    auto& f=plan.extent;
    double dy=3000./110000.,dx=dy/std::cos(std::max(std::abs(f.south),std::abs(f.north))*0.017453292519943295);
    f.west=std::max(f.west-dx,g.extent.west);f.east=std::min(f.east+dx,g.extent.east);
    f.south=std::max(f.south-dy,g.extent.south);f.north=std::min(f.north+dy,g.extent.north);
    return plan;
}
inline bool inCrop(QRect r,double col,double line){
    return r.isNull()||(col>=r.left()-.5&&col<r.right()+.5&&line>=r.top()-.5&&line<r.bottom()+.5);
}
}
