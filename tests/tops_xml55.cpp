// Run with the twelve measurement annotation XML paths from the 2021 pair.
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include "services/registration/steps/TopsXml.h"
#include <cassert>
#include "services/registration/steps/TopsValidity.h"
#include <cstdio>
int main(int n,char** argv) {
    assert(n==13);
    for(int i=1;i<n;i++) {
        SlcAnnotationReader reader;
        assert(reader.open(QString::fromLocal8Bit(argv[i])));
        const auto a=reader.readAll();
        QJsonArray audit;
        auto make=[&](tops::PhaseMode m,QJsonArray* out=nullptr){
            return tops::xmlTable(a,a.samplesPerBurst,a.linesPerBurst,a.burstList.size(),m,out);
        };
        const auto mainTable=make(tops::PhaseMode::Common,&audit);
        const auto local=make(tops::PhaseMode::Local);
        assert(mainTable.size()==9 && local.size()==9 && audit.size()==9);
        assert(make(tops::PhaseMode::Index).size()==9 && make(tops::PhaseMode::SceneSpeed).size()==9);
        const bool iw3=QString::fromLocal8Bit(argv[i]).contains("-iw3-");
        for(int b=0;b<9;++b) {
            const auto row=audit.at(b).toObject();
            const auto timing=row["timing"].toObject();
            assert(timing["hasMicroseconds"].toBool());
            assert(timing["sensingUs"].toString().size()==16);
            assert(timing["firstValidLine"].toInt(-1)>=0 && timing["lastValidLine"].toInt()>1400);
            if(b) assert(timing.contains("utcMinusAnxCyclePx") &&
                         std::abs(timing["utcMinusAnxCyclePx"].toDouble())<0.001);
            const int ref=row["referenceColumn"].toInt();
            assert(ref==audit.at(0).toObject()["referenceColumn"].toInt());
            assert(row["fm"].toInt()==b+(iw3?1:2) && row["dc"].toInt()==row["fm"].toInt());
            assert(std::abs(mainTable[b][ref].reference-a.linesPerBurst*a.azimuthTimeInterval/2)<1e-12);
            const auto mask=tops::validRows(a.burstList[b],a.linesPerBurst,a.samplesPerBurst,8);
            assert(mask.size()==size_t(a.linesPerBurst));
            int usable=0;
            for (auto bounds:mask) if(bounds.hi>=bounds.lo) ++usable;
            assert(usable>1400 && usable<a.linesPerBurst);
            assert(mask[a.linesPerBurst/2].contains(a.samplesPerBurst/2));
            auto c=mainTable[b][a.samplesPerBurst/2];
            printf("%s %d %d %.12f %.12f %.12f\n",argv[i],b+1,ref,c.kt,c.dc,c.reference);
        }
    }
}
