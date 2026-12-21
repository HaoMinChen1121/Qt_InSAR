#pragma once
#include <cmath>

namespace sarDisplay {
// Inverse geotransform gives pixel-edge coordinates, centres at n+0.5.
// TIFF stream takes samples 0,stride,...; GDAL scales the whole window.
inline int streamIndex(double pos,int span,int stride) {
    if(!(pos>=0 && pos<span) || stride<=0) return -1;
    const int idx=int(std::floor((pos-0.5)/stride+0.5));
    const int last=(span-1)/stride;
    return idx>last ? last : idx;
}
inline int gdalIndex(double pos,int span,int count) {
    if(!(pos>=0 && pos<span) || count<=0) return -1;
    const int idx=int(std::floor(pos*count/span));
    return idx<count ? idx : count-1;
}
inline float magnitude(float value) {
    return std::isfinite(value) && value>0 ? value : 0.f;
}
}
