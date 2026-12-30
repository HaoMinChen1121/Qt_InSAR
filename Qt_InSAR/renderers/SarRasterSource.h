#pragma once
#include <QRect>
#include <QString>
#include <QVector>
#include <QTransform>
#include <cmath>

namespace sarDisplay {
enum class Quantity { Amplitude, DN, Power, Mask };
struct BandDescriptor {
    QString id,polarization,channel;
    QSize size;
    Quantity quantity;
};
struct BandCollection {
    QVector<BandDescriptor> bands;
    int peer(int i) const {
        if(i<0||i>=bands.size())return -1;
        const auto& a=bands[i];
        QString target=a.polarization=="VV"?"VH":a.polarization=="VH"?"VV":"";
        if(target.isEmpty()||a.quantity!=Quantity::Power)return -1;
        int match=-1;
        for(int j=0;j<bands.size();++j){
            const auto& b=bands[j];
            if(b.polarization==target&&b.channel==a.channel&&b.quantity==a.quantity){
                if(match>=0)return -1;
                match=j;
            }
        }
        return match;
    }
};
// Non-owning, task-local reader. Output is row-major. ZIP samples from
// the first pixel at fixed strides, GDAL scales the entire source window.
struct ISarRasterSource {
    virtual ~ISarRasterSource()=default;
    virtual BandDescriptor descriptor() const=0;
    virtual int read(QRect area,QSize output,float* dst)=0;
    bool valid(QRect area,QSize output,float* dst)const{
        return dst&&!output.isEmpty()&&!area.isEmpty()&&
            QRect(QPoint(),descriptor().size).contains(area);
    }
};
template<class Decoder,class Feedback>
struct StreamSource final:ISarRasterSource {
    Decoder& decoder;
    Feedback* feedback;
    BandDescriptor band;
    QSize step;
    StreamSource(Decoder& d,Feedback* f,BandDescriptor b,QSize stride)
        :decoder(d),feedback(f),band(b),step(stride){}
    BandDescriptor descriptor()const override{return band;}
    int read(QRect r,QSize out,float* dst)override{
        if(!valid(r,out,dst)||step.isEmpty()||
           (r.width()-1)/step.width()+1!=out.width()||
           (r.height()-1)/step.height()+1!=out.height())return -1;
        return decoder.readWindow(r.x(),r.y(),r.width(),r.height(),
                                  step.height(),step.width(),dst,feedback);
    }
};
struct SourceCoordinates {
    QTransform inverse;
    QSize size;
    QPoint pixel(QPoint screen)const{
        auto p=inverse.map(QPointF(screen)+QPointF(.5,.5));
        if(!(p.x()>=0&&p.x()<size.width()&&p.y()>=0&&p.y()<size.height()))return {-1,-1};
        return {int(std::floor(p.x())),int(std::floor(p.y()))};
    }
    QRect crop(QRect screen)const{
        return inverse.mapRect(QRectF(screen)).intersected(QRectF(QPointF(),size))
            .toAlignedRect().intersected(QRect(QPoint(),size));
    }
};
}
