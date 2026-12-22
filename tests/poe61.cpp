#include "dataaccess/annotation/PreciseOrbit.h"
#include <QDebug>
#include <cassert>
// Run from the directory containing POEORB/ with no override.
int main(){
    for(auto stamp:{"2021-11-18T12:50:26Z","2021-11-30T12:50:25Z","2026-06-05T10:35:08Z","2026-06-17T10:35:07Z"}){
        auto start=QDateTime::fromString(stamp,Qt::ISODate);
        auto arc=poe::find("fixture.zip","S1A",start);
        qDebug()<<stamp<<arc.file<<arc.vectors.size();
        assert(!arc.file.isEmpty());
        assert(poe::find("fixture.zip","S1B",start).vectors.isEmpty());
    }
}
