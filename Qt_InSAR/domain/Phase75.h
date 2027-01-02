#pragma once
#include "algorithms/Deformation/LosImport.h"
#include "domain/PhaseScope.h"
#include <QSet>
#include <QMap>

namespace audit75 {
namespace phaseDetail {
using stage::ensure;
inline QString local(const QDir& d,QString ref){
    QFileInfo f(d,ref);
    auto path=f.canonicalFilePath();
    auto relative=d.relativeFilePath(path);
    ensure(!path.isEmpty()&&f.isFile()&&relative!=".."&&!relative.startsWith("../")&&!QDir::isAbsolutePath(relative),
           "文件缺失或不在成果目录 "+ref);
    return path;
}
struct Grid {
    int w=0,h=0;
    double gt[6]={};
    QString wkt;
    QVector<float> v;
    int bad=0,n=0,size=0;
    double lo=INFINITY,hi=-INFINITY;
    void match(const Grid& g)const{
        ensure(w==g.w&&h==g.h&&wkt==g.wkt,"波段尺寸或坐标系不一致");
        for(int i=0;i<6;i++)ensure(std::abs(gt[i]-g.gt[i])<1e-7,"仿射格网不一致");
    }
    Grid(const QString& path,const QJsonObject& desc,QString type,bool map){
        const char* drivers[]={"GTiff",nullptr};
        los::DS ds(static_cast<GDALDataset*>(GDALOpenEx(path.toUtf8(),GDAL_OF_RASTER|GDAL_OF_READONLY,drivers,nullptr,nullptr)),GDALClose);
        ensure(ds&&ds->GetRasterCount()==1,"无法读取单波段 GeoTIFF "+path);
        auto b=ds->GetRasterBand(1);
        ensure(!GDALDataTypeIsComplex(b->GetRasterDataType()),"相位或质量波段误用复数 "+path);
        w=ds->GetRasterXSize();h=ds->GetRasterYSize();
        ensure(w>0&&h>0&&desc["width"].toInt(w)==w&&desc["height"].toInt(h)==h,"清单尺寸与影像不符");
        if(map){
            double inv[6];
            ensure(ds->GetSpatialRef()&&ds->GetGeoTransform(gt)==CE_None&&GDALInvGeoTransform(gt,inv),"地图格网无有效空间参考");
            wkt=QString::fromUtf8(ds->GetProjectionRef());
        }
        QString unit=QString::fromUtf8(b->GetUnitType()).toLower();
        if(type=="phase"||type=="wrapped")ensure(unit.isEmpty()||unit=="rad"||unit=="radian"||unit=="radians","相位单位不是弧度");
        size=std::min({64,w,h});
        int has=0;float nd=float(b->GetNoDataValue(&has));
        QVector<unsigned char> mask(size*size,255);
        for(int i=0;i<9;++i){
            int x=int(qint64(w-size)*(i%3)/2),y=int(qint64(h-size)*(i/3)/2);
            if((i%3&&w==size)||(i/3&&h==size))continue;
            int start=v.size();v.resize(start+size*size);
            ensure(b->RasterIO(GF_Read,x,y,size,size,v.data()+start,size,size,GDT_Float32,0,0)==CE_None,"影像读取失败");
            if(!(b->GetMaskFlags()&GMF_ALL_VALID))
                ensure(b->GetMaskBand()->RasterIO(GF_Read,x,y,size,size,mask.data(),size,size,GDT_Byte,0,0)==CE_None,"掩膜读取失败");
            for(int k=0;k<size*size;k++){
                float& z=v[start+k];
                if(!mask[k]||(has&&z==nd)||std::isnan(z)){z=NAN;continue;}
                if(!std::isfinite(z)||(type=="wrapped"&&std::abs(z)>3.141594)||
                   (type=="coherence"&&(z<0||z>1.000001))||(type=="mask"&&z!=0&&z!=1)||
                   (type=="components"&&(z<0||z!=std::floor(z)))){bad++;continue;}
                ++n;lo=std::min(lo,double(z));hi=std::max(hi,double(z));
            }
        }
        ensure(!bad,QString("%1 抽检发现 %2 个越界值").arg(path).arg(bad));
    }
};
inline QJsonObject inspect(QString path,QJsonObject root,int stageId){
    QDir dir=QFileInfo(path).absoluteDir();
    QJsonObject q;
    QStringList warnings;
    auto bands=root["bands"].toArray();
    if(!bands.isEmpty()&&root["report"].isString())
        q=stage::read(local(dir,root["report"].toString()));
    if(bands.isEmpty())q=root;
    if(q.isEmpty()&&stageId>0)warnings<<"缺少质量报告";
    ensure(!q.contains("productType")||q["productType"]==root["productType"],"报告类型冲突");
    bool map=stageId>=2||root["mapGrid"].toBool()||root["coordinateDomain"]=="map";
    QJsonObject metrics;
    if(stageId>=2)ensure(!root["radar"].toBool()&&root["coordinateDomain"]!="radar","地图产品标记为雷达域");
    if(stageId<3){
        ensure(q["unit"].toString("rad")=="rad","相位报告单位不符");
    }else if(!q.isEmpty()){
        ensure(q["unit"]=="mm"&&q["positive"]=="toward_satellite","LOS 必须为毫米，朝向卫星为正");
        if(q["externalLos"].toBool())warnings<<"外部位移，无法复核波长与参考点";
        else{
            double k=los::factor(q["observation"].toObject());
            ensure(q["mmPerRad"].isDouble()&&std::abs(k-q["mmPerRad"].toDouble())<1e-7,"波长、时序与位移比例不符");
            ensure(q["referencePixels"].toDouble()>0&&q["referenceRad"].isDouble()&&q["component"].toInt()>0,"缺少有效参考域");
            metrics["mmPerRad"]=k;
            for(QString key:{"referencePixels","referenceMethod","plane","alignment76","heightDiagnostic","cycleCandidates","correctedProduct","localMinusASF"})
                if(q.contains(key))metrics[key]=q[key];
            if(q["referenceMethod"]=="point")warnings<<"单像元参考，建议用稳定区复核";
            if(q["cycleCandidates"].toObject()["asfPixels"].toDouble()>0)warnings<<"存在近整周 ASF 差异，请查看候选图";
            if(q["heightDiagnostic"].toObject()["status"]=="insufficient")warnings<<"高程偏相关样本或独立变化不足";
        }
    }
    if(stageId==1){
        if(!q["rewrapRmseRad"].isDouble())warnings<<"未提供回缠误差";
        else{
            double rmse=q["rewrapRmseRad"].toDouble();
            ensure(rmse>=0,"回缠误差为负");metrics["rewrapRmseRad"]=rmse;
            if(rmse>0.001)warnings<<"报告回缠误差超过 0.001 rad，建议复核";
        }
        if(q["edgesOverPi"].toDouble()>0)warnings<<"存在超过 π 的相邻边";
        if(q.contains("kept"))ensure(q["kept"].toDouble()>0&&q["kept"].toDouble()<=q["eligible"].toDouble(),"解缠保留数异常");
    }
    if(stageId==2){
        ensure(q["qualityResampling"].toString("nearest")=="nearest","分类波段必须最近邻重采样");
        if(q["phaseResampling"]=="componentBilinear")ensure(q["componentConstraint"].toBool(),"双线性缺少连通域限制");
        else if(q["phaseResampling"]!="nearest")warnings<<"相位重采样方式待核实";
        if(q.contains("validPixels"))ensure(q["validPixels"].toDouble()>0&&q["interpolatedPixels"].toDouble()<=q["validPixels"].toDouble(),"地编像元统计异常");
    }
    if(bands.isEmpty())warnings<<"仅有报告，未核验栅格";
    int checked=0,valid=0,cells=0,residues=0,pairs=0;
    QMap<QString,std::shared_ptr<Grid>> grids;
    QSet<QString> inspected;
    for(auto entry:bands){
        auto b=entry.toObject();auto type=b["layerType"].toString();
        auto name=b["file"].toString();
        if(name.contains("_local_phase")||name.contains("_interp_delta"))continue;
        if(type=="conncomp")type="components";
        if(type=="phase"&&stageId==0)type="wrapped";
        auto add=[&](QString role,QString ref){
            if(ref.isEmpty())return;
            auto file=local(dir,ref);
            if(inspected.contains(file))return;
            inspected.insert(file);
            if(role=="displacement"){
                losimport::Info info;auto ds=losimport::openRaster(file,info);
                ensure((info.unit.isEmpty()||info.unit=="mm")&&(info.positive.isEmpty()||info.positive=="toward_satellite")&&
                    ds->GetRasterBand(1)->GetScale()==1&&ds->GetRasterBand(1)->GetOffset()==0,"位移波段单位、缩放或方向异常");
            }
            auto grid=std::make_shared<Grid>(file,b,role,map||ref.startsWith("geocoded/"));
            if(stageId>0&&!grids.isEmpty())grids.first()->match(*grid);
            grids[role]=grid;
            if(role=="phase"||role=="wrapped"||role=="displacement"){
                ++checked;valid+=grid->n;
                if(!grid->n)warnings<<"主波段采样窗口均无有效值";
                if(map&&q.contains("geoTransform")){
                    auto gt=q["geoTransform"].toArray();ensure(gt.size()==6,"报告仿射参数不完整");
                    for(int j=0;j<6;j++)ensure(gt.at(j).isDouble()&&std::abs(gt.at(j).toDouble()-grid->gt[j])<1e-7,"报告仿射参数不符");
                }
            }
        };
        if(root["productType"]=="Interferogram"){
            if(b.contains("phase")||b.contains("coh"))grids.clear();
            for(QString key:{"phase","flat_phase","diff_phase"})add("wrapped",b[key].toString());
            add("coherence",b["coh"].toString());
            if(type=="coherence"&&!grids.contains(type))add(type,name);
            if(type=="wrapped"&&!b.contains("phase")&&!name.contains("_ifg."))add(type,name);
        }else if(QStringList{"wrapped","phase","coherence","mask","components","displacement"}.contains(type))add(type,name);
        if(grids.contains("wrapped")&&grids.contains("coherence")){
            auto p=grids["wrapped"],c=grids["coherence"];p->match(*c);
            if(!c->n)warnings<<"相干性采样均无有效值";
            for(int off=0;off<p->v.size();off+=p->size*p->size){
                auto result=phaseScope::measure(p->v.constData()+off,c->v.constData()+off,nullptr,p->size,p->size,0.);
                cells+=result["cells"].toInt();residues+=result["residues"].toInt();
            }
            ++pairs;grids.remove("wrapped");grids.remove("coherence");
        }
    }
    if(!bands.isEmpty())ensure(checked>0,"清单缺少可识别主波段");
    if(stageId==0){
        if(!pairs||!cells)warnings<<"无配对的有效相干性与相位单元";
        metrics["cells"]=cells;metrics["residues"]=residues;
    }
    if(stageId==1||stageId==2){
        if(!grids.contains("mask")||!grids.contains("components"))warnings<<"缺少掩膜或连通域";
        else if(grids.contains("phase")){
            auto p=grids["phase"],m=grids["mask"],c=grids["components"];
            for(int j=0;j<p->v.size();++j)if(m->v[j]==1)
                ensure(std::isfinite(p->v[j])&&c->v[j]>0,"有效掩膜内相位或连通域异常");
        }
    }
    metrics["mainBands"]=checked;metrics["validSamples"]=valid;
    warnings.removeDuplicates();
    return {{"status",warnings.isEmpty()?"pass":"warn"},{"detail",warnings.isEmpty()?QString("所检字段及栅格窗口通过抽检"):warnings.join("，")},{"metrics",metrics}};
}
}
inline QJsonArray phaseChecks(const QStringList& files){
    GDALAllRegister();
    QStringList stages={"相位与相干性","解缠","地理编码","LOS 位移"};
    QMap<QString,int> ids={{"Interferogram",0},{"FilteredPhase",0},{"UnwrappedPhase",1},{"GeocodedPhase",2},{"LOSDisplacement",3}};
    QJsonArray out;QSet<int> seen;
    for(auto path:files){
        auto root=stage::read(path);auto type=root["productType"].toString();
        if(!ids.contains(type))continue;
        int i=ids[type];seen.insert(i);
        QJsonObject row;
        try{row=phaseDetail::inspect(path,root,i);}
        catch(const std::exception& e){row={{"status","fail"},{"detail","核验失败 "+QString::fromUtf8(e.what())}};}
        row["stage"]=stages[i];row["file"]=path;out.append(row);
    }
    for(int i=0;i<4;++i)if(!seen.contains(i))
        out.append(QJsonObject{{"stage",stages[i]},{"status","missing"},{"detail","未选择可识别的对应产品"}});
    return out;
}
}
