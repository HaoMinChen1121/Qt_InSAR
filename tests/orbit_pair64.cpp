#include "algorithms/BaselineEstimator.h"
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include "dataaccess/impl/QsarIO.h"
#include "services/registration/OrbitPair.h"
#include "services/interferogram/S1Grid.h"
#include <QCoreApplication>
#include <QDebug>
#include <QTemporaryDir>
#include <QtConcurrent>
#include <cassert>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    auto f = QtConcurrent::run([&]() {
        QTemporaryDir home;
        assert(home.isValid());
        auto input = [&](QString utc) {
            auto t = QDateTime::fromString(utc, Qt::ISODateWithMs);
            return orbitpair::Input{
                {"S1A", "IW", "129", t, t.addSecs(27)}, home.filePath("input.zip"), {}};
        };
        auto m = input("2021-11-18T12:50:26.481Z"), s = input("2021-11-30T12:50:25.000Z");
        QMap<QString, SlcAnnotation> ma, sa;
        if (argc == 8) {
            for (int k = 2; k < 8; ++k) {
                SlcAnnotationReader reader;
                assert(reader.open(QString::fromLocal8Bit(argv[k])));
                auto a = reader.readAll();
                (k % 2 == 0 ? ma : sa).insert(a.identity.swath, a);
            }
            m.scene = orbitpair::sceneFor(ma);
            s.scene = orbitpair::sceneFor(sa);
            assert(m.scene.valid() && s.scene.valid() && ma.size() == 3 && sa.size() == 3);
        }
        auxdata::Settings options{argc > 1 ? QString(argv[1]) : home.path(), argc > 1, false, false};
        std::atomic_bool stop{false};
        auto run = [&]() {
            return orbitpair::resolve(m, s, options, stop, [](QString s) { qDebug() << s; });
        };
        auto p = run();
        assert(p.source == "precise" && p.master.file != p.slave.file);
        if (!ma.isEmpty()) {
            auto first = ma.first();
            orbitpair::applyArc(first, p.master);
            assert(first.orbitList.first().posX == p.master.vectors.first().x);
        }
        auto baseline = sar::computeBaseline(p.master.vectors, p.slave.vectors, m.scene.start,
                                             s.scene.start, 799519, 958822);
        qDebug() << "baseline" << baseline.valid << baseline.perpBaseline;
        assert(baseline.valid);
        options.offline = true;
        auto q = run();
        assert(q.master.audit["origin"] == "本地" &&
               q.master.audit["sha256"] == p.master.audit["sha256"]);
        QsarProduct product;
        auto &om = product.metadata.orbitMaster;
        auto &os = product.metadata.orbitSlave;
        om.source=os.source=p.source;
        om.orbitFile=p.master.file;
        os.orbitFile=p.slave.file;
        os.audit=p.slave.audit;
        os.stateVectors=p.slave.vectors.toVector();
        om.audit = p.master.audit;
        om.stateVectors = p.master.vectors.toVector();
        assert(QsarIO::write(home.filePath("reg.qsar"), product));
        auto read = QsarIO::read(home.filePath("reg.qsar"));
        assert(read.metadata.orbitMaster.audit == om.audit &&
               read.metadata.orbitMaster.stateVectors.size() == om.stateVectors.size());
        assert(read.metadata.orbitSlave.audit==os.audit);
        if (!ma.isEmpty()){
            std::vector<s1ifg::Scene> scenes;
            for (auto it=ma.begin();it!=ma.end();++it)scenes.push_back({it.value(),"","",it.key()});
            s1ifg::Grid grid;
            grid.init(scenes,20,4,read.metadata.orbitSlave,read.metadata.orbitMaster);
            tops::State state;
            assert(grid.master(12,state));
        }
        m.annotation = p.master.vectors;
        s.annotation = p.slave.vectors;
        s.scene.mission = "S1B";
        auto refused = [&]() {
            try {
                run();
                return false;
            } catch (const std::exception &) {
                return true;
            }
        };
        assert(refused());
        options.annotation = true;
        assert(run().source == "annotation");
        stop = true;
        assert(refused());
        qInfo() << "PAIR OK";
    });
    f.waitForFinished();
}
