#pragma once
#include <QString>
#include <QByteArray>
#include <array>

namespace terrain {
struct GeoidEntry {
    QString model,file,spacing;
    qint64 bytes;
    QByteArray digest;
    bool gtx;
    QString url()const{return gtx?QString():"https://cdn.proj.org/"+file;}
};
struct GeoidModels {
    static const std::array<GeoidEntry,3>& entries(){
        static const std::array<GeoidEntry,3> data{{
            {"EGM96","us_nga_egm96_15.tif","15′",2710815,"db493027562c9b004d7220fa881f5603adada4e1c5029b933fa7de4547b0e78d",false},
            {"EGM2008","us_nga_egm08_25.tif","2.5′",80585622,"4191d471eefebf24091b56dbc604353cb3b8cf8cc70e448bb9ae56a272bef17a",false},
            {"EGM96","egm96_15.gtx","15′",4153000,"c02a6eb70a7a78efebe5adf3ade626eb75390e170bb8b3f36136a2c28f5326a0",true}
        }};
        return data;
    }
};
}
