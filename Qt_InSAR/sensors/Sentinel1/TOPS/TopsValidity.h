#pragma once
#include "io/SAFE/SlcAnnotation.h"
#include "algorithms/Registration/TopsMath.h"

namespace tops {
// Inclusive safe bounds for floor(sourceX) at each floor(sourceY).
// Intersect all rows touched by the separable sinc kernel once per burst.
struct Bounds {
    int lo=0,hi=-1;
    bool contains(int x) const { return x>=lo && x<=hi; }
};
using Mask=std::vector<Bounds>;
inline Mask validRows(const BurstData& b,int lines,int width,int radius) {
    if (b.firstValidSample.isEmpty() && b.lastValidSample.isEmpty()) return {};
    Mask rows(lines);
    if (b.firstValidSample.size()!=lines || b.lastValidSample.size()!=lines) return rows;
    for (int y=radius;y<lines-radius;++y) {
        int lo=0,hi=width-1;
        for (int j=y-radius;j<=y+radius;++j) {
            const int l=b.firstValidSample[j],r=b.lastValidSample[j];
            if(l<0 || r<l || r>=width) { hi=-1; break; }
            lo=std::max(lo,l); hi=std::min(hi,r);
        }
        if (lo+radius<=hi-radius) rows[y]={lo+radius,hi-radius};
    }
    return rows;
}
inline bool valid(const Mask* mask,int y,int x) {
    return !mask || mask->empty() || (y>=0 && y<int(mask->size()) && (*mask)[y].contains(x));
}
}
