#pragma once
#include "renderers/SarDisplayEngine.h"
#include <QTemporaryDir>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <cpl_string.h>
namespace sarDisplay {
// RGB is a display derivative in the original radar grid, never calibrated power.
inline QString exportRgb(Recipe recipe,QString file,Cancel stop,bool rd=false){
    QFileInfo dest(file);
    QTemporaryDir tmp(dest.dir().filePath(".rgb-XXXXXX"));
    if(!tmp.isValid()||dest.exists())return "输出文件已存在或目录不可写";
    auto src=openDisplay(recipe.a.path);
    auto b=openDisplay(recipe.b.path);
    if(!aligned(src.get(),b.get()))return "波段格网不一致";
    int w=src->GetRasterXSize(),h=src->GetRasterYSize();
    auto stage=tmp.filePath("display.tif");
    CPLStringList opts;
    opts.AddString("TILED=YES");opts.AddString("COMPRESS=DEFLATE");opts.AddString("BIGTIFF=IF_SAFER");
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
    if(!driver)return "缺少 GTiff 驱动";
    Raster out(driver->Create(stage.toUtf8(),w,h,4,GDT_Byte,opts.List()),GDALClose);
    if(!out)return "无法创建 RGB 文件";
    double gt[6];
    if(src->GetGCPCount()){
        if(out->SetGCPs(src->GetGCPCount(),src->GetGCPs(),src->GetGCPSpatialRef())!=CE_None)return "定位点写入失败";
    }else if(src->GetGeoTransform(gt)==CE_None){
        if(out->SetGeoTransform(gt)!=CE_None||out->SetProjection(src->GetProjectionRef())!=CE_None)return "空间参考写入失败";
    }
    out->SetMetadataItem("SAR_DISPLAY",rd?"VV_dB,VH_dB,VV_minus_VH_dB; geometric terrain correction":"VV_dB,VH_dB,VV_minus_VH_dB; not terrain corrected");
    for(int k=1;k<=4;k++)out->GetRasterBand(k)->SetColorInterpretation(GDALColorInterp(GCI_RedBand+k-1));
    recipe.mode=1;
    for(int y=0;y<h;y+=256)for(int x=0;x<w;x+=2048){
        QRect r(x,y,qMin(2048,w-x),qMin(256,h-y));
        auto im=paint(recipe,r,r.size(),stop).convertToFormat(QImage::Format_RGBA8888);
        if(stop->load())return "已取消";
        if(im.isNull()||out->RasterIO(GF_Write,x,y,r.width(),r.height(),im.bits(),r.width(),r.height(),
           GDT_Byte,4,nullptr,4,im.bytesPerLine(),1)!=CE_None)return "读写 RGB 分块失败";
    }
    QVector<int> levels;
    for(int i=2;qMax(w,h)/i>=128;i*=2)levels.append(i);
    if(!levels.isEmpty()&&out->BuildOverviews("NEAREST",levels.size(),levels.data(),0,nullptr,progress,stop.get())!=CE_None)
        return stop->load()?"已取消":"构建概览失败";
    CPLErrorReset();out.reset();
    if(stop->load())return "已取消";
    if(CPLGetLastErrorType()>=CE_Failure||!QFile::rename(stage,file))return "无法提交输出文件";
    return {};
}
}
