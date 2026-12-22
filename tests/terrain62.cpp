#include "algorithms/TerrainGrid.h"
#include <cassert>
int main(){
    GDALAllRegister();
    for(int epsg:{4326,32643}){
        OGRSpatialReference source,earth;
        assert(source.importFromEPSG(epsg)==OGRERR_NONE && earth.importFromEPSG(4978)==OGRERR_NONE);
        source.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        auto tr=OGRCreateCoordinateTransformation(&source,&earth);
        assert(tr);
        auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create("/vsimem/test.tif",5,5,1,GDT_Float32,nullptr);
        double step=epsg==4326?.001:80.;
        double gt[6]={epsg==4326?75.:500000.,step,step*.2,epsg==4326?40.:4500000.,-.1*step,-step};
        assert(ds->SetSpatialRef(&source)==CE_None && ds->SetGeoTransform(gt)==CE_None);
        auto b=ds->GetRasterBand(1);float data[25];
        for(int i=0;i<25;++i)data[i]=float(i);
        data[24]=-9999;
        assert(b->SetNoDataValue(-9999)==CE_None);
        assert(b->RasterIO(GF_Write,0,0,5,5,data,5,5,GDT_Float32,0,0)==CE_None);
        GDALClose(ds);
        TerrainProfile profile;profile.datum="ellipsoid";TerrainGrid grid;assert(grid.open("/vsimem/test.tif",profile));
        double value;
        auto sample=[&](double u,double v){
            double x=gt[0]+u*gt[1]+v*gt[2],y=gt[3]+u*gt[4]+v*gt[5],z=2000;
            assert(tr->Transform(1,&x,&y,&z));
            return grid.sample(x,y,z,value);
        };
        assert(sample(1.75,2.25) && std::abs(value-10)<1e-5);
        assert(!sample(4,4) && !sample(-1,1));
        OCTDestroyCoordinateTransformation(tr);
        VSIUnlink("/vsimem/test.tif");
    }
}
