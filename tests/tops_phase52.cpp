#include "services/registration/steps/TopsXml.h"
#include "algorithms/Correlation.h"
#include <cassert>
#include <iostream>
int main(){
    SlcAnnotation a;
    a.samplesPerBurst=128; a.linesPerBurst=64;
    a.azimuthTimeInterval=.002; a.radarFrequency=5.405e9;
    a.slantRangeTime=.005; a.rangeSamplingRate=50e6; a.azimuthSteeringRate=1.6;
    auto time=QDateTime::fromMSecsSinceEpoch(1600000000000LL,Qt::UTC);
    for(int i=0;i<2;++i) {
        BurstData b; b.azimuthTime=time.addSecs(i); b.firstValidSample={-1,3};
        a.burstList.append(b);
        AzimuthFmRate fm; fm.azimuthTime=b.azimuthTime; fm.t0=.005;
        fm.polynomial={-2200.+i*10,100000.,20.}; a.azimuthFmRates.append(fm);
        DopplerEstimate dc; dc.azimuthTime=b.azimuthTime; dc.t0=.005;
        dc.dataDcPoly={20.+i,20000.,0}; a.dopplerEstimates.append(dc);
        OrbitVector v; v.utcTime=time.addSecs(i?5:-5); v.velY=7500;
        a.orbitList.append(v);
    }
    auto table=tops::xmlTable(a,128,64,2);
    assert(table.size()==2 && table[1][0].dc==21 && table[0][127].dc>20);
    tops::BurstCarrier model{128,64,500};
    model.columns=table[0].data();
    const double pi=std::acos(-1.),rot=15000*1.6*pi/180*a.radarFrequency/299792458.;
    const double ka=-2200+100000*6e-8+20*6e-8*6e-8;
    const double ph=-pi*ka*rot/(ka-rot)*.064*.064;
    assert(std::abs(model.phase(3,0)-ph)<1e-10);
    std::vector<float> re(8192,1),im(8192);
    auto check=tops::rotateChecked({re.data(),im.data(),8192},model,0);
    assert(check["samples"].toInt()>0 && check["maxRelativeError"].toDouble()<1e-5);
    for(int i=0;i<8192;++i)
        assert(std::abs(model.restore({re[i],im[i]},i%128,i/128)-1.f)<1e-5);
    a.orbitList.clear();
    assert(tops::xmlTable(a,128,64,2).empty());
    const int n=128;
    std::vector<std::complex<float>> m(n*n),s(n*n);
    auto texture=[&](double x,double y){
        return 5+std::cos(2*pi*(12*x+5*y)/n)+std::sin(2*pi*(15*y-4*x)/n)+std::sin(2*pi*(26*x-9*y)/n);
    };
    for(int j=0;j<n*n;++j) {
        m[j]=texture(j%n,j/n); s[j]=texture(j%n-.18,j/n+.13);
    }
    double x=.16,y=-.12;
    assert(refineTopsDft(m.data(),s.data(),n,x,y));
    std::cout<<"DFT "<<x<<" "<<y<<std::endl;
    assert(std::abs(x-.18)<.005 && std::abs(y+.13)<.005);
    m[7]=0;
    x=.16; y=-.12;
    assert(refineTopsDft(m.data(),s.data(),n,x,y));
    x=-.1; y=.2;
    const char* reason=nullptr;
    assert(!refineTopsDft(m.data(),s.data(),n,x,y,&reason) && x==-.1 && y==.2 && reason);
    std::fill(m.begin(),m.end(),0.f);
    assert(!refineTopsDft(m.data(),s.data(),n,x,y,&reason) && std::string(reason)=="coverage");
}
