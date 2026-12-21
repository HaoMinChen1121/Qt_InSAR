#include "renderers/SarDisplayGrid.h"
#include <cassert>
#include <limits>
int main() {
    using namespace sarDisplay;
    for(int i=0;i<13;++i) {
        assert(gdalIndex(i+0.5,13,13)==i);
        assert(streamIndex(i+0.5,13,1)==i);
    }
    assert(streamIndex(10.9,11,4)==2 && streamIndex(10.5,11,5)==2);
    assert(gdalIndex(7.5,11,3)==2 && gdalIndex(11,11,3)==-1);
    assert(streamIndex(-0.1,11,4)==-1 && streamIndex(11,11,4)==-1);
    assert(magnitude(0)==0 && magnitude(0.01f)>0 && magnitude(std::numeric_limits<float>::infinity())==0);
}
