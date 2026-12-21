#include "services/registration/steps/TopsPairAudit.h"
#include <QFile>
#include <QJsonDocument>
#include <cassert>
#include <cstdio>
// Replay the supplied V5.4 report independently of the registration pipeline.
int main(int argc,char** argv) {
    assert(argc==2);
    QFile input(QString::fromLocal8Bit(argv[1]));
    assert(input.open(QIODevice::ReadOnly));
    const auto pairs=QJsonDocument::fromJson(input.readAll()).object()["pairs"].toArray();
    const auto result=tops::comparePolarizations(pairs);
    assert(result.size()==3);
    for(auto entry:result) {
        const auto item=entry.toObject();
        auto shared=item["sharedSuspectBursts"].toArray();
        if(item["subSwath"]=="IW1") {
            assert(shared.isEmpty());
            assert(!item["seams"].toArray().at(7).toObject()["paired"].toBool());
        } else assert(shared.size()==1 && shared.at(0).toInt()==(item["subSwath"]=="IW2"?4:8));
    }
    puts(QJsonDocument(result).toJson().constData());
}
