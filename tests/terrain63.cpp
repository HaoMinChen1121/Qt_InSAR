#include "algorithms/TerrainGrid.h"
#include <cassert>
#include <iostream>

int main(){
    GDALAllRegister();
    OGRSpatialReference map;assert(map.importFromEPSG(32643)==OGRERR_NONE);
    auto make=[&](const char* path,int w,int h,float z,bool compound){
        char* options[]={const_cast<char*>("TILED=YES"),const_cast<char*>("SPARSE_OK=YES"),nullptr};
        auto d=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path,w,h,1,GDT_Float32,options);
        double gt[]={400000,10,0,4500000,0,-10};
        OGRSpatialReference s;
        if(compound){
            OGRSpatialReference vert;assert(vert.importFromEPSG(3855)==OGRERR_NONE);
            assert(s.SetCompoundCS("UTM + EGM2008",&map,&vert)==OGRERR_NONE);
        }else s=map;
        assert(d && d->SetSpatialRef(&s)==CE_None && d->SetGeoTransform(gt)==CE_None);
        auto b=d->GetRasterBand(1);assert(b->SetNoDataValue(-9999)==CE_None);
        if(w<2000){
            assert(b->Fill(z)==CE_None);
            if(compound){b->SetScale(2);b->SetOffset(10);}
        }else{
            float a[4]={10,20,30,40};
            assert(b->RasterIO(GF_Write,255,255,2,2,a,2,2,GDT_Float32,0,0)==CE_None);
            assert(b->RasterIO(GF_Write,w-2,h-2,2,2,a,2,2,GDT_Float32,0,0)==CE_None);
        }
        GDALClose(d);
    };
    make("/vsimem/KS.tif",30111,17186,0,false);
    TerrainProfile p;TerrainGrid t;
    assert(!t.open("/vsimem/KS.tif",p,&map));
    p.datum="ellipsoid";assert(t.open("/vsimem/KS.tif",p,&map));
    double h;
    auto sample=[&](double u,double v){return t.mapHeight(400000+10*u,4500000-10*v,h);};
    assert(sample(256,256) && h==25);
    assert(sample(30110,17185) && h==25);
    for(int i=0;i<100;++i)sample(i*256+.5,.5);
    assert(t.report()["cachedTiles"].toInt()==64);
    assert(sample(256,256) && h==25);
    std::cout<<"30111x17186 block loads "<<t.report()["tileReads"].toInt()<<" cached "<<t.report()["cachedTiles"].toInt()<<std::endl;
    make("/vsimem/d.tif",600,600,100,true);
    make("/vsimem/n.tif",300,300,-35,false);
    p.datum="EGM2008";assert(!t.open("/vsimem/d.tif",p,&map));
    p.grid="/vsimem/n.tif";assert(t.open("/vsimem/d.tif",p,&map));
    assert(sample(256,256) && h==175);
    assert(!sample(450,450) && t.report()["missingCorrection"].toInt()==1);
    p.datum="normal";p.metres=.3048;
    assert(t.open("/vsimem/d.tif",p,&map) && sample(2,2) && std::abs(h-(210*.3048-35))<1e-6);
    p.datum="ellipsoid";p.metres=1;
    assert(t.open("/vsimem/d.tif",p,&map) && sample(2,2) && h==210);
    std::cout<<"height checks passed"<<std::endl;
}
