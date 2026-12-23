#include "algorithms/UnwrapRaster.h"
#include <iostream>
#include <cassert>
int main(int argc,char** argv){
    auto tick=[](int){};
    std::vector<float> q,w;
    for(int i=0;i<5000;++i){
        q.push_back(float(std::remainder(.42*(i%100)-.7*(i/100),2*acos(-1.))));
        w.push_back(i%100==80?0:1);
    }
    auto r=unwrap::solve(q,w,100,50,10,tick);
    assert(r.regions==2 && r.kept==4000 && !r.conflicts && q[99]==-9999);
    for(int i=0;i<5000;++i)if(r.mask[i])
        assert(std::abs(q[i]-(.42*(i%100-r.reference%100)-.7*(i/100-r.reference/100)))<1e-5);
    assert(r.secondLargest==950 && r.components[0]==1 && !r.components[80] && r.components[81]==2);
    assert(r.rightCycles[79]==-2147483647 && r.downCycles[0]==0);
    const double period=2*acos(-1.);
    assert(unwrap::edgeCycles(period+.1,.1)==1 && unwrap::edgeCycles(.1-period,.1)==-1);
    assert(unwrap::edgeCycles(.1,.1-period)==0);
    assert(r.independentKept==4950 && r.islands.size()==2 && r.local[80]==-9999);
    for(auto& a:r.islands){
        assert(r.local[a.reference]==0 && a.conflicts==0);
        for(int i=0;i<5000;++i)if(r.components[i]==a.id)
            assert(std::abs(r.local[i]-(.42*(i%100-a.reference%100)-.7*(i/100-a.reference/100)))<1e-5);
    }
    std::vector<float> tiny={.2f,.3f,0,.5f};
    auto tr=unwrap::solve(tiny,{1,1,0,1},4,1,2,tick);
    assert(tr.independentKept==2 && tr.local[3]==-9999);
    if(argc<3)return 0;
    UnwrappingParams p;
    p.outputDir=argv[2];p.polarization="VV";
    QString base=QString::fromLocal8Bit(argv[1])+"/S1_VV_";
    p.phasePath=base+"wrapped_phase.tif";p.coherencePath=base+"coherence.tif";p.concentrationPath=base+"corr.tif";
    std::cout<<unwrap::run(p,tick).toStdString()<<std::endl;
}
