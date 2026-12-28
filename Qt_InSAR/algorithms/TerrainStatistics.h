#pragma once
#include <gdal_priv.h>
#include <QFileInfo>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <array>
#include <algorithm>
#include <atomic>
#include <memory>
#include <cmath>
#include <random>
#include <vector>

namespace terrain {
struct ElevationStats {
    qint64 total=0,valid=0;
    double low=0,high=0,mean=0,sd=0,p02=0,p50=0,p98=0;
    std::array<qint64,128> bins{};
    QString error,unit;
    bool sampled=false;
    static QString stamp(const QString& path){
        QString key=QFileInfo(path).absoluteFilePath();
        for(const QString& suffix:QStringList{"",".msk",".aux.xml",".msk.aux.xml"}){
            QFileInfo f(path+suffix);
            key+="|"+QString::number(f.size())+"/"+QString::number(f.lastModified().toMSecsSinceEpoch());
        }
        return key;
    }
    static ElevationStats compute(const QString& path,const std::shared_ptr<std::atomic_bool>& stop){
        ElevationStats s;
        auto fail=[&](QString message){s.error=message;return s;};
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        if(!ds||ds->GetRasterCount()!=1)return fail("需要单波段高程栅格");
        auto b=ds->GetRasterBand(1);
        if(GDALDataTypeIsComplex(b->GetRasterDataType()))return fail("不支持复数高程");
        const int w=b->GetXSize(),h=b->GetYSize();
        s.total=qint64(w)*h;
        int has=0;
        double nd=b->GetNoDataValue(&has),scale=b->GetScale(),offset=b->GetOffset();
        s.unit=QString::fromUtf8(b->GetUnitType());
        if(s.unit.isEmpty())s.unit="文件单位未声明";
        const bool masked=!(b->GetMaskFlags()&GMF_ALL_VALID);
        auto mask=masked?b->GetMaskBand():nullptr;
        if(masked&&!mask)return fail("无法读取有效性掩膜");
        constexpr int side=512,limit=262144;
        std::vector<double> buf(side*side),sample;
        std::vector<unsigned char> flags(side*side);
        std::mt19937_64 rng(6629);
        double moment=0;
        auto bin=[&](double z){
            const int i=s.high==s.low?64:std::clamp(int(128*((z-s.low)/(s.high-s.low))),0,127);
            ++s.bins[i];
        };
        auto scan=[&](bool histogram){
            for(qint64 y=0;y<h;y+=side)for(qint64 x=0;x<w;x+=side){
                if(stop->load())return false;
                const int nx=std::min(side,w-int(x)),ny=std::min(side,h-int(y));
                if(b->RasterIO(GF_Read,int(x),int(y),nx,ny,buf.data(),nx,ny,GDT_Float64,0,0)!=CE_None)return false;
                if(mask&&mask->RasterIO(GF_Read,int(x),int(y),nx,ny,flags.data(),nx,ny,GDT_Byte,0,0)!=CE_None)return false;
                for(int i=0;i<nx*ny;++i){
                    const double raw=buf[i],z=raw*scale+offset;
                    if((mask&&!flags[i])||(has&&raw==nd)||!std::isfinite(raw)||!std::isfinite(z))continue;
                    if(histogram){bin(z);continue;}
                    if(!s.valid)s.low=s.high=z;
                    s.low=std::min(s.low,z);s.high=std::max(s.high,z);
                    const double delta=z-s.mean;
                    s.mean+=delta/double(++s.valid);
                    moment+=delta*(z-s.mean);
                    if(s.valid<=limit)sample.push_back(z);
                    else{
                        auto j=std::uniform_int_distribution<qint64>(0,s.valid-1)(rng);
                        if(j<limit)sample[size_t(j)]=z;
                    }
                }
            }
            return true;
        };
        if(!scan(false))return fail(stop->load()?"已取消":"读取失败");
        if(!s.valid)return s;
        if(!std::isfinite(moment)||!std::isfinite(s.high-s.low))return fail("数值范围超限");
        s.sd=std::sqrt(std::max(0.,moment/s.valid));
        s.sampled=s.valid>limit;
        if(s.sampled){
            if(!scan(true))return fail(stop->load()?"已取消":"直方图读取失败");
        }else for(double z:sample)bin(z);
        std::sort(sample.begin(),sample.end());
        auto percentile=[&](double q){
            double pos=q*(sample.size()-1);
            size_t a=size_t(pos),c=size_t(std::ceil(pos));
            return sample[a]+(pos-a)*(sample[c]-sample[a]);
        };
        s.p02=percentile(.02);s.p50=percentile(.5);s.p98=percentile(.98);
        return s;
    }
};
}
