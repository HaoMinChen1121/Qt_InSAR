#pragma once
#include "RdPlan.h"
#include "RdFacet.h"
#include <thread>
#include <atomic>
#include <mutex>
namespace grdrd {
// Per unit azimuth length. Split each projected strip at GRD slant edges.
struct RangeStrip {
    std::vector<double> edge,area,coverage;
    std::vector<unsigned> flags;
    explicit RangeStrip(int n):edge(n+1),area(n),coverage(n),flags(n){}
    void add(double a,double b,double gamma,unsigned mask){
        if(a>b){std::swap(a,b);mask|=Layover;}
        if(b<edge.front()||a>=edge.back())return;
        int j=std::max(0,int(std::upper_bound(edge.begin(),edge.end(),a)-edge.begin())-1);
        if(b==a){flags[j]|=Layover;return;}
        for(;j<int(area.size())&&edge[j]<b;++j){
            double ds=std::min(b,edge[j+1])-std::max(a,edge[j]);
            if(ds<=0)continue;
            coverage[j]+=ds;
            area[j]+=gamma*ds/(b-a);
            flags[j]|=mask;
        }
    }
    float value(int j)const{
        double w=edge[j+1]-edge[j];
        unsigned m=flags[j];
        if(coverage[j]<w*.99999)m|=Incomplete;
        if(coverage[j]>w*1.00001)m|=Layover;
        if(!m&&!(area[j]>w*.05))m|=Grazing;
        return m?-float(m):float(w/area[j]);
    }
};
struct RangeGrid {
    QRect box;
    std::vector<float> data;
    static tops::Vec anchor(const Geometry& g,int y,int x){
        const Tie *a=nullptr,*b=nullptr;
        for(auto& p:g.points)if(p.col==x){
            if(p.line<=y&&(!a||a->line<p.line))a=&p;
            if(p.line>=y&&(!b||b->line>p.line))b=&p;
        }
        require(a&&b,"定位点未覆盖距离剖面");
        auto start=ecef(a->lon,a->lat,0);
        return start+(ecef(b->lon,b->lat,0)-start)*(double(y-a->line)/std::max(1,b->line-a->line));
    }
    bool line(const Geometry& g,int y,const TerrainGrid& dem,grd::Progress& progress){
        double t=std::min(g.duration,y*g.dt);
        auto s=g.state(t);
        auto v=s.vel*(1./s.vel.norm()),up=s.pos*(1./s.pos.norm());
        auto a=anchor(g,y,0),d=anchor(g,y,g.width-1)-a;
        double length=d.norm();
        require(length>1,"退化距离剖面");
        RangeStrip bins(box.width());
        for(int j=0;j<=box.width();++j){
            bins.edge[j]=g.distance(t,(box.left()+j-.5)*g.spacing,true);
            require(!j||bins.edge[j]>bins.edge[j-1],"非单调雷达格网");
        }
        double horizon=-2,last=0;
        tops::Vec prev{};
        bool connected=false,gap=false;
        constexpr double deg=57.29577951308232;
        for(double x=-3000;x<=length+3030;x+=30){
            if(progress.cancel)return gap;
            auto p=a+d*(x/length);
            double lon=0,lat=0,h=0;
            for(int k=0;k<2;++k){
                p=p-v*((p-s.pos).dot(v));
                lon=deg*std::atan2(p.y,p.x);
                lat=deg*std::atan2(p.z,.9933056200098587*std::hypot(p.x,p.y));
                if(!k)p=ecef(lon,lat,0);
            }
            if(!dem.mapHeight(lon,lat,h)){connected=false;gap=true;continue;}
            p=ecef(lon,lat,h);
            auto ray=p-s.pos;
            double r=ray.norm();
            auto unit=ray*(1./r);
            double angle=unit.dot(up);
            if(connected)bins.add(last,r,std::abs((p-prev).cross(v).dot(unit)),angle<horizon?unsigned(Shadow):0u);
            horizon=std::max(horizon,angle);
            prev=p;last=r;connected=true;
        }
        require(!dem.failed(),"距离向 DEM 读取失败");
        for(int i=0;i<box.width();++i)data[size_t(y-box.top())*box.width()+i]=bins.value(i);
        return gap;
    }
    int build(const Geometry& g,const Request& req,int threads,grd::Progress& progress){
        box=QRect(0,0,g.width,g.height);
        if(req.crop.isValid())box=box.intersected(req.crop.adjusted(-1,-1,1,1));
        require(box.isValid()&&qint64(box.width())*box.height()<=805306368,"距离格网超过 3 GiB，请缩小选区");
        data.resize(size_t(box.width())*box.height());
        std::atomic<int> next{box.top()},gaps{0};
        std::atomic<bool> stop{false};
        std::mutex lock;int done=0;
        std::exception_ptr error;
        auto worker=[&]{
            try{
                OGRSpatialReference geo;geo.importFromEPSG(4326);
                geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                TerrainGrid dem;
                require(dem.open(req.dem,req.profile,&geo),"距离剖面高程初始化失败");
                while(!stop&&!progress.cancel){
                    int y=next++;
                    if(y>box.bottom())break;
                    if(line(g,y,dem,progress))++gaps;
                    std::lock_guard<std::mutex> guard(lock);
                    progress.percent=30*(++done)/box.height();
                }
            }catch(...){std::lock_guard<std::mutex> guard(lock);stop=true;error=std::current_exception();}
        };
        std::vector<std::thread> pool;
        try{for(int i=1;i<threads;++i)pool.emplace_back(worker);}
        catch(...){stop=true;for(auto& th:pool)th.join();throw;}
        worker();for(auto& th:pool)th.join();
        if(error)std::rethrow_exception(error);
        require(!progress.cancel,"已取消");
        return gaps.load();
    }
    void apply(const RadarPoint& p,RtcPixel& out,bool bilinear)const{
        double x=std::clamp(p.col,double(box.left()),double(box.right()));
        double y=std::clamp(p.line,double(box.top()),double(box.bottom()));
        if(!bilinear){x=std::round(x);y=std::round(y);}
        out.factor=0;
        for(int j=int(y);j<=int(std::ceil(y));++j)for(int i=int(x);i<=int(std::ceil(x));++i){
            float f=data[size_t(j-box.top())*box.width()+i-box.left()];
            if(f<0)out.flags|=unsigned(-f);
            else out.factor+=f*(1-std::abs(x-i))*(1-std::abs(y-j));
        }
    }
};
}
