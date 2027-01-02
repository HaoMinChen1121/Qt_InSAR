#pragma once
#include <QLineEdit>
#include "ui/Dialogs/RdRun.h"
#include "ui/Map/GrdWorkbench.h"
#include <QPlainTextEdit>
#include <QDoubleSpinBox>
namespace grdrd {
inline QString summary(QJsonObject r){
    QStringList lines;
    lines<<QString("轨道向量 %1　距离转换记录 %2　定位点 %3").arg(r["orbitCount"].toInt()).arg(r["conversionCount"].toInt()).arg(r["tiePoints"].toInt())
         <<QString("最大地距闭合差 %1 m　最大注释斜距差 %2 m（非地图精度）").arg(r["maxClosureM"].toDouble(),0,'f',4).arg(r["maxAnnotationSlantResidualM"].toDouble(),0,'f',4);
    if(r["startHoldS"].toDouble()>0||r["endHoldS"].toDouble()>0)
        lines<<QString("距离系数端点沿用（秒）　首 %1　尾 %2").arg(r["startHoldS"].toDouble()).arg(r["endHoldS"].toDouble());
    if(r.contains("sourceCrop"))lines<<"已启用源裁剪，DEM 使用选区内 9×9 近似定位抽检。";
    auto check=r["inverse"].toObject();
    lines<<QString("整景注释反算 RMSE　行 %1　列 %2 像元").arg(check["lineRMSE"].toDouble(),0,'f',4).arg(check["columnRMSE"].toDouble(),0,'f',4);
    auto stats=r["rangeDiagnostics"].toObject(),worst=stats["worst"].toObject();
    lines<<QString("斜距 RMSE %1 m，P95 %2 m，P99 %3 m，超限 %4 点")
        .arg(stats["rmseM"].toDouble()).arg(stats["p95AbsM"].toDouble()).arg(stats["p99AbsM"].toDouble()).arg(stats["overLimit"].toInt())
        <<QString("最大差所在行 %1 列 %2（从 1 开始），最近记录最大差 %3 m")
        .arg(worst["line0"].toInt()+1).arg(worst["pixel0"].toInt()+1).arg(stats["nearestMaxM"].toDouble());
    if(stats.contains("lastLineOverLimit"))lines<<QString("整景末行超限 %1 点，其他行最大斜距差 %2 m").arg(stats["lastLineOverLimit"].toInt()).arg(stats["nonLastLineMaxM"].toDouble(),0,'f',4);
    if(r.contains("roiGeometry")){
        auto roi=r["roiGeometry"].toObject();
        lines<<QString("整景 %1 · 框选包围网 %2 点，最大列差 %3 像元 · 当前范围 %4")
            .arg(r["sceneGeometryPassed"].toBool()?"通过":"超限").arg(roi["tiePoints"].toInt())
            .arg(roi["inverse"].toObject()["maxColumn"].toDouble()).arg(r["geometryPassed"].toBool()?"通过":"超限");
    }
    auto example=r["terrain"].toObject()["gridPreflight"].toObject()["example"].toObject();
    if(!example.isEmpty())lines<<QString("抽样正高 %1 m，改正 %2 m，椭球高 %3 m").arg(example["sourceM"].toDouble()).arg(example["offsetM"].toDouble()).arg(example["ellipsoidM"].toDouble());
    if(r["unitReviewRequired"].toBool())lines<<"高程单位需确认，请核查米与英尺。";
    if(!r["geometryPassed"].toBool()){
        lines<<"几何核查超限，禁止正式输出。可导出 JSON 查看逐点结果。";
        if(r["diagnosticEligible"].toBool())lines<<"当前框选区可试算，仅供流程测试。";
    }
    auto tiles=r["grids"].toArray();
    if(tiles.size()>1)lines<<"场景跨 UTM 分带，已分区规划。";
    for(auto item:tiles){
        auto t=item.toObject();
        lines<<QString("EPSG:%1　%2 × %3　间距 %4 m").arg(t["epsg"].toInt()).arg(t["width"].toInt()).arg(t["height"].toInt()).arg(r["pixelSizeM"].toDouble());
    }
    auto s=r["demStatus"].toString();
    if(s=="notProvided")lines<<"未关联处理地形，尚未核验高程。";
    else if(s=="blocked")lines<<"高程配置未通过　"+r["issue"].toString();
    else{
        lines<<QString("DEM 抽检命中 %1 / %2（仅定位点抽检，不保证全域覆盖）").arg(r["demHits"].toInt()).arg(r["demSampleCount"].toInt());
        if(s=="readError")lines<<"DEM 或格网读取错误，禁止继续。";
        else if(s!="allSamplesValid")lines<<"覆盖不完整，请检查 DEM 范围、无效区与格网。";
        if(r.contains("minEllipsoidM"))lines<<QString("抽检椭球高 %1 ～ %2 m").arg(r["minEllipsoidM"].toDouble()).arg(r["maxEllipsoidM"].toDouble());
    }
    lines<<"预检报告不含输出，执行后请查看 rd_quality.json。";
    return lines.join("\n");
}
inline void dialog(QWidget* parent,Request req){
    QDialog d(parent);d.setWindowTitle("Range-Doppler 地形校正预检");d.resize(730,510);
    QFormLayout form(&d);QLineEdit src(req.source);
    if(req.crop.isValid())form.addRow("源影像裁剪",new QLabel(QString("起始列 %1，行 %2　%3 × %4 像元（含 3 km 规划缓冲）")
        .arg(req.crop.x()+1).arg(req.crop.y()+1).arg(req.crop.width()).arg(req.crop.height())));
    QPushButton browse("选择…");QHBoxLayout source;source.addWidget(&src);source.addWidget(&browse);
    form.addRow("原始 ZIP / manifest.safe",&source);
    QObject::connect(&browse,&QPushButton::clicked,&d,[&]{
        auto path=QFileDialog::getOpenFileName(&d,"关联同景 GRD",{},"Sentinel-1 (*.zip manifest.safe)");
        if(!path.isEmpty())src.setText(path);
    });
    QLineEdit dem(req.dem);dem.setReadOnly(true);dem.setPlaceholderText("未关联，可先在 DEM / DSM 页设为处理地形");
    form.addRow("当前处理地形",&dem);
    QDoubleSpinBox step;step.setRange(1,1000);step.setValue(req.step);step.setSuffix(" m");
    form.addRow("目标间距",&step);
    QPlainTextEdit output;output.setReadOnly(true);form.addRow(&output);
    QPushButton warp("执行地形校正…");warp.setEnabled(false);QHBoxLayout actions;QPushButton run("开始预检"),save("导出 JSON"),close("关闭");
    for(auto b:{&run,&save,&warp,&close})actions.addWidget(b);
    form.addRow(&actions);save.setEnabled(false);
    QJsonObject report;

    auto dirty=[&]{save.setEnabled(false);warp.setEnabled(false);output.clear();};
    QObject::connect(&src,&QLineEdit::textChanged,&d,dirty);
    QObject::connect(&step,QOverload<double>::of(&QDoubleSpinBox::valueChanged),&d,dirty);
    QObject::connect(&close,&QPushButton::clicked,&d,&QDialog::reject);
    QObject::connect(&run,&QPushButton::clicked,&d,[&]{
        req.source=src.text().trimmed();req.step=step.value();
        if(!QFileInfo(req.source).isFile()){output.setPlainText("请选择本地同景 ZIP 或 manifest.safe");return;}
        dirty();output.setPlainText("正在核验轨道、距离模型、DEM 与目标格网…");
        for(QWidget* w:QList<QWidget*>{&src,&step,&browse,&run})w->setEnabled(false);
        auto watcher=new QFutureWatcher<QJsonObject>(parent);
        QObject::connect(watcher,&QFutureWatcher<QJsonObject>::finished,watcher,&QObject::deleteLater);
        QObject::connect(watcher,&QFutureWatcher<QJsonObject>::finished,&d,[&,watcher]{
            for(QWidget* w:QList<QWidget*>{&src,&step,&browse,&run})w->setEnabled(true);
            report=watcher->result();
            if(report.contains("error")){save.setEnabled(true);output.setPlainText("预检失败　"+report["error"].toString());return;}
            output.setPlainText(summary(report)+"\n\n"+QString::fromUtf8(QJsonDocument(report).toJson()));
            save.setEnabled(true);
            auto status=report["demStatus"].toString();
            bool trial=report["diagnosticEligible"].toBool();
            warp.setText(trial?"仅框选试算…":"执行地形校正…");
            warp.setEnabled(!req.dem.isEmpty()&&status!="blocked"&&status!="readError"&&(trial||report["geometryPassed"].toBool()));
        });
        watcher->setFuture(QtConcurrent::run([req]()->QJsonObject{
            try{return plan(req);}
            catch(const std::exception& e){return {{"error",QString::fromUtf8(e.what())}};}
            catch(...){return {{"error","预检异常"}};}
        }));
    });
    QObject::connect(&warp,&QPushButton::clicked,&d,[&]{
        auto selected=req;
        if(report["unitReviewRequired"].toBool()){
            if(QMessageBox::warning(&d,"核验高程单位",QString("当前每单位 %1 米，与文件提示冲突或缺少单位声明。GLO-30 原始数据应为 1。确认当前系数正确？").arg(req.profile.metres),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            selected.confirmedUnits=true;
        }
        selected.diagnosticCrop=report["diagnosticEligible"].toBool();
        if(selected.diagnosticCrop&&QMessageBox::warning(&d,"几何核查未通过","仅测试框选流程，结果不可用于精确定位或量测。继续？",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        runDialog(&d,selected,report);
    });
    QObject::connect(&save,&QPushButton::clicked,&d,[&]{
        auto f=QFileDialog::getSaveFileName(&d,"保存预检报告","rd_preflight.json","JSON (*.json)");
        if(f.isEmpty())return;
        if(!f.endsWith(".json",Qt::CaseInsensitive))f+=".json";
        try{grd::save(f,report);}catch(const std::exception& e){QMessageBox::warning(&d,"保存失败",QString::fromUtf8(e.what()));}
    });
    d.exec();
}
}
