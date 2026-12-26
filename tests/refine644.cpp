#include "services/interferogram/S1Radar.h"
#include <cassert>
int main(){
    s1ifg::Grid g;
    s1ifg::Map map;
    s1ifg::Reference a{g,map,true,true};
    a.w=3;a.h=2;a.flat.resize(6);a.topo.resize(6);
    a.refine([](int,QString){},[](int x,int y){
        if(x==7&&y==2)return .06;
        if(x==48&&y==4)return .2;
        if(x==36&&y==1)return double(NAN);
        return 0.;
    });
    assert(a.spacing[0]==1&&a.retries==2&&a.failed==1);
    assert(a.sample(a.topo,7,2)==.06&&a.spacing[1]==32);
    assert(a.nodes.size()==33*9&&a.controlAfter.n==2);
}
