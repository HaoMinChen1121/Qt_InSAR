#pragma once
#include "algorithms/Terrain/VerticalAudit.h"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QtConcurrent/QtConcurrentRun>

namespace terrain {
inline QString auditStatus(QString s){
    static const QMap<QString,QString> labels{
        {"ok","通过"},{"passed","全部检查点通过"},{"partial","部分检查点有效，请核实覆盖范围"},
        {"review","需复核差值或读取错误"},{"noValidSamples","无有效检查点，请复核范围及空洞"},
        {"invalidCoordinate","经纬度无效"},{"noDEM","DEM 范围外、无效像元或坐标转换失败"},
        {"noGrid","改正格网范围外、空洞或坐标转换失败"},{"ioError","读取失败"},
        {"transformFailed","坐标转换失败"},{"invalidOffset","改正量超过 200 米"},
        {"invalidHeight","高程转换失败或超出计算范围"},{"closureExceeded","闭合差超限"},
        {"referenceUnavailable","PROJ 对照不可用"},{"referenceExceeded","PROJ 差值超限"},{"inverseFailed","反算失败"}};
    return labels.value(s,s);
}
inline QString auditSummary(const QJsonObject& doc){
    auto t=doc["terrain"].toObject();
    QStringList text;
    text<<QFileInfo(doc["file"].toString()).fileName()
        <<QStringLiteral("输入基准  %1").arg(VerticalReference::name(t["verticalDatum"].toString()))
        <<"改正格网  "+(t["correctionGrid"].toString().isEmpty()?QStringLiteral("不叠加"):QFileInfo(t["correctionGrid"].toString()).fileName())
        <<"双线性插值  ·  WGS 84 椭球高（米）";
    auto point=doc["point"].toObject();
    auto metric=[&](const QJsonObject& o,QString k,QString title){
        if(o[k].isDouble())text<<title+"  "+QString::number(o[k].toDouble(),'g',13)+" m";
    };
    if(!point.isEmpty()){
        text<<"查询状态  "+auditStatus(point["status"].toString());
        text<<QStringLiteral("经纬度  %1°, %2°").arg(point["longitude"].toDouble(),0,'f',9).arg(point["latitude"].toDouble(),0,'f',9);
        metric(point,"sourceM","输入高程");metric(point,"offsetM","有符号改正量");
        metric(point,"ellipsoidM","计算椭球高");metric(point,"restoredM","反算高程");
        metric(point,"closureM","闭合差");metric(point,"projHeightM","PROJ 椭球高");metric(point,"projDifferenceM","PROJ 绝对差");
    }else{
        text<<"检查结果  "+auditStatus(doc["result"].toString());
        text<<(doc["scope"]=="allPixelCentres"?"全部像元中心":"像元中心抽检，不能代表全域覆盖");
        text<<QStringLiteral("联合有效 %1 / %2（%3%）  通过 %4").arg(doc["valid"].toInt()).arg(doc["samples"].toInt())
            .arg(doc["validPercent"].toDouble(),0,'f',2).arg(doc["passed"].toInt());
        auto counts=doc["counts"].toObject();
        for(auto it=counts.begin();it!=counts.end();++it)text<<auditStatus(it.key())+"  "+QString::number(it.value().toInt());
        metric(doc,"observedMaxClosureM","最大闭合差");metric(doc,"observedMaxProjDifferenceM","最大 PROJ 绝对差");
    }
    text<<"闭合差限值 0.000001 m  ·  PROJ 差值限值 0.001 m";
    text<<(doc["reference"]=="notApplicable"?"未使用官方参考格网，不做 PROJ 对照。":"同格网对照仅检验数值一致性，不能证明实际高程精度。");
    return text.join('\n');
}
inline void showVerticalQuality(QWidget* parent,QString path,TerrainProfile profile,bool batch,double lon=0,double lat=0){
    QDialog dlg(parent);dlg.setWindowTitle(batch?"高程转换质量检查":"单点高程查询");dlg.resize(580,500);
    QFormLayout layout(&dlg);QDoubleSpinBox x,y;
    for(auto field:{&x,&y}){field->setDecimals(10);field->setSingleStep(.001);}
    x.setRange(-180,180);y.setRange(-90,90);x.setValue(lon);y.setValue(lat);
    QPushButton run("查询"),copy("复制结果"),save("导出 JSON…"),close("关闭");
    if(!batch){layout.addRow("WGS 84 经度",&x);layout.addRow("WGS 84 纬度",&y);layout.addRow(&run);}
    QPlainTextEdit summary;summary.setReadOnly(true);layout.addRow(&summary);
    QHBoxLayout buttons;buttons.addWidget(&copy);buttons.addWidget(&save);buttons.addWidget(&close);layout.addRow(&buttons);
    QJsonObject doc;
    auto refresh=[&]{
        double longitude=x.value(),latitude=y.value();
        std::atomic_bool cancel{false};
        QProgressDialog wait("正在校验格网与高程转换…","取消",0,0,&dlg);
        wait.setWindowModality(Qt::ApplicationModal);
        QFutureWatcher<QJsonObject> watcher;
        QObject::connect(&wait,&QProgressDialog::canceled,&wait,[&]{cancel=true;});
        QObject::connect(&watcher,&QFutureWatcherBase::finished,&wait,&QDialog::accept);
        watcher.setFuture(QtConcurrent::run([=,&cancel]()->QJsonObject{
            try{
                VerticalAudit audit;
                if(!audit.open(path,profile))return {{"error",audit.issue}};
                if(batch)return audit.audit(cancel);
                auto point=audit.point(longitude,latitude);
                auto result=audit.report();result["point"]=point;return result;
            }catch(const std::exception& e){return {{"error",QString::fromUtf8(e.what())}};}
        }));
        if(!watcher.isFinished())wait.exec();
        if(!watcher.isFinished())cancel=true;
        doc=watcher.result();
        if(cancel)doc={{"error","已取消"}};
        summary.setPlainText(doc.contains("error")?doc["error"].toString():auditSummary(doc));
        save.setEnabled(!doc.contains("error"));
    };
    for(auto field:{&x,&y})QObject::connect(field,QOverload<double>::of(&QDoubleSpinBox::valueChanged),&dlg,[&]{
        save.setEnabled(false);summary.setPlainText("坐标已变更，请重新查询。");
    });
    QObject::connect(&close,&QPushButton::clicked,&dlg,&QDialog::reject);
    QObject::connect(&run,&QPushButton::clicked,&dlg,refresh);
    QObject::connect(&copy,&QPushButton::clicked,&dlg,[&]{QApplication::clipboard()->setText(summary.toPlainText());});
    QObject::connect(&save,&QPushButton::clicked,&dlg,[&]{
        auto f=QFileDialog::getSaveFileName(&dlg,"导出高程质量报告",QFileInfo(path).dir().filePath(batch?"vertical_quality.json":"vertical_point.json"),"JSON (*.json)");
        if(f.isEmpty())return;
        if(!f.endsWith(".json",Qt::CaseInsensitive)||QFileInfo(f)==QFileInfo(path)||QFileInfo(f)==QFileInfo(profile.grid)){
            QMessageBox::warning(&dlg,"导出","请另选 JSON 文件。");return;
        }
        QSaveFile out(f);auto data=QJsonDocument(doc).toJson();
        if(!out.open(QIODevice::WriteOnly)||out.write(data)!=data.size()||!out.commit())QMessageBox::warning(&dlg,"导出失败",out.errorString());
    });
    refresh();dlg.exec();
}
}
