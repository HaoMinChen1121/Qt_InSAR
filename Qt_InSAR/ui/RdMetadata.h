#pragma once
#include <QTreeWidget>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QPixmap>
#include <QIcon>
namespace rdDisplay {
struct Key { int value; QColor color; QString label; };
inline int rank(const QString &type){
    if(type=="rtcMask")return 0;
    if(type=="localIncidenceDeg"||type=="projectedIncidenceDeg")return 1;
    return 2;
}
inline QString title(const QString &type){
    if(type=="rtcMask")return "RTC 质量掩膜";
    if(type=="localIncidenceDeg")return "局部入射角";
    if(type=="projectedIncidenceDeg")return "投影入射角";
    return type;
}
inline QList<Key> legend(const QString &type){
    QList<Key> keys;
    if(rank(type)==1){
        keys={{0,QColor("#253494"),"0°"},{20,QColor("#2c7fb8"),"20°"},
              {35,QColor("#41b6c4"),"35°"},{45,QColor("#ffffbf"),"45°"},
              {60,QColor("#fdae61"),"60°"},{90,QColor("#d73027"),"90°"},
              {180,QColor("#560048"),"180°"}};
    }else if(type=="rtcMask"){
        const QStringList labels={"阴影","叠掩","高程或投影覆盖不全","临界坡面"};
        const QColor colors[]={QColor("#2196ff"),QColor("#ed3038"),QColor("#bd56ff"),QColor("#ffdf22")};
        keys.append(Key{0,Qt::transparent,"正常（透明）"});
        for(int code=1;code<16;++code){
            QStringList names;
            QColor color;
            for(int i=0;i<4;++i)if(code&(1<<i)){names<<labels[i];color=colors[i];}
            keys.append(Key{code,names.size()>1?QColor("#ff8414"):color,names.join(" + ")});
        }
        keys.append(Key{255,Qt::transparent,"未评估（透明）"});
    }
    return keys;
}
inline QString algorithm(const QJsonObject &o){
    const auto id=o.value("rtcAlgorithm").toString().trimmed();
    if(!id.isEmpty())return id;
    // Older manifests have free-text method descriptions only.
    const auto method=o.value("rtcMethod").toString();
    if(method.startsWith("map cell TIN projected area ratio"))return "TIN";
    if(method.startsWith("experimental 30m range strips"))return "RangeGrid";
    return {};
}
inline QString algorithmLabel(const QJsonObject &o){
    const auto id=algorithm(o);
    if(id=="Mesh2D")return "Mesh2D · 二维雷达格网";
    if(id=="RangeGrid")return "RangeGrid · 距离格网";
    if(id=="TIN")return "TIN · 地形三角网";
    return id.isEmpty()?QStringLiteral("旧版未标识"):id;
}
inline QString shortGroup(const QJsonObject &o,const QString &manifest){
    const bool rtc=o.value("radiometricFlattening").toBool();
    QString tag=rtc?QStringLiteral("RTC"):QStringLiteral("RD");
    if(o.value("diagnosticOnly").toBool())tag+=" 试算";
    else if(o.value("experimental").toBool())tag+=" 实验";
    if(rtc&&!algorithm(o).isEmpty())tag+=" "+algorithm(o);
    const auto folder=QFileInfo(manifest).dir().dirName();
    return tag+" · "+folder.section('_',-1).left(8);
}
inline QString shortBand(const QJsonObject &b){
    const auto type=b.value("layerType").toString();
    QString label;
    if(type=="rtcMask")label="质量掩膜";
    else if(type=="localIncidenceDeg")label="LIA (°)";
    else if(type=="projectedIncidenceDeg")label="PLIA (°)";
    else{
        label=b.value("polarization").toString();
        if(type.startsWith("sigma",Qt::CaseInsensitive))label+=" σ⁰";
        else if(type.startsWith("beta",Qt::CaseInsensitive))label+=" β⁰";
        else if(type.startsWith("gamma",Qt::CaseInsensitive))label+=" γ⁰";
        else label+=" "+type;
        if(b.value("radiometricFlattening").toBool())label+=" RTC";
        if(b.value("diagnosticOnly").toBool())label+=" 试算";
    }
    if(b.value("epsg").toInt()>0)label+=" · "+QString::number(b.value("epsg").toInt());
    return label.trimmed();
}
inline QJsonObject read(QString path,QString manifest={}){
    QFileInfo fi(path);
    if(!fi.fileName().startsWith("RD_",Qt::CaseInsensitive)&&!fi.fileName().startsWith("RTC_")&&manifest.isEmpty())return {};
    auto dir=fi.dir();
    if(!manifest.endsWith(".qsar",Qt::CaseInsensitive))manifest=dir.filePath("terrain_corrected.qsar");
    for(auto name:QStringList{manifest,dir.filePath("rd_quality.json")}){
        QFile f(name);
        if(!f.open(QIODevice::ReadOnly)||f.size()>64*1024*1024)continue;
        auto o=QJsonDocument::fromJson(f.readAll()).object();
        bool qs=name==manifest;
        if((qs&&o["productType"]!="GRDTerrainCorrected")||o["stage"]!="geometricTerrainCorrection"
            ||o["unit"]!="linear power"||!o["terrainCorrected"].toBool())continue;
        for(auto row:o.value(qs?"bands":"outputs").toArray()){
            auto b=row.toObject();
            if(QFileInfo(QFileInfo(name).dir().absoluteFilePath(b["file"].toString()))!=fi)continue;
            for(auto k:{"polarization","layerType","dem","resampling","source","annotation","radiometricFlattening","geometryScope","geometryPassed","sceneGeometryPassed","diagnosticOnly","rasterMs","experimental","sharedGeometry","azimuthSeedLut","rtcMethod","rtcAlgorithm","inputLayerType","rangeGridMs","profilesWithGaps","rangeGridBytes","meshDiagnostics"})
                if(!b.contains(k))b[k]=o.value(k);
            b["metadata"]=name;
            return b;
        }
    }
    return {};
}
inline bool show(QTreeWidget* panel,QString path,QString manifest){
    auto b=read(path,manifest);
    if(b.isEmpty())return false;
    panel->clear();
    const bool rtc=b["radiometricFlattening"].toBool();
    auto group=new QTreeWidgetItem(panel,QStringList{rtc?"RTC 辐射地形平坦化":"RD 几何地形校正"});
    auto add=[&](QString key,QString value){
        auto item=new QTreeWidgetItem(group,QStringList{key,value});
        item->setToolTip(1,value);return item;
    };
    if(b["diagnosticOnly"].toBool()||QFileInfo(path).fileName().startsWith("RD_TEST_"))add("仅供试算","几何核查未通过，禁止量测");
    if(b.contains("geometryScope"))add("核查范围",b["geometryScope"].toString()=="sourceCrop"?"源影像框选区":(b["geometryScope"].toString()=="scene"?"整景":b["geometryScope"].toString()));
    if(b.contains("geometryPassed"))add("当前范围几何",b["geometryPassed"].toBool()?"通过":"未通过");
    if(b.contains("sceneGeometryPassed"))add("整景几何",b["sceneGeometryPassed"].toBool()?"通过":"未通过");
    if(b.contains("rasterMs"))add("栅格处理（秒）",QString::number(b["rasterMs"].toDouble()/1000.0,'f',2));
    if(rtc)add("RTC 算法",algorithmLabel(b));
    if(rtc&&b["experimental"].toBool())add("实验成果","待独立验证");
    if(b["rtcAux"].toBool()){
        const auto type=b["layerType"].toString();
        add("RTC 辅助波段",title(type));
        add("单位",b["unit"]=="degree"?"度":"位掩膜");
        if(b["unit"]=="bitmask")add("编码","0 正常，1 阴影，2 叠掩，4 高程或投影覆盖不全，8 临界，255 未评估，可组合");
        add("地图坐标系","EPSG:"+QString::number(b["epsg"].toInt()));
        const auto hist=b["rtcQuality"].toObject()["histogram"].toArray();
        if(rank(type)==1)add("角度色带","固定范围，线性渐变");
        for(const auto &entry:legend(type)){
            QString value=entry.label;
            if(type=="rtcMask"&&entry.value<hist.size()){
                if((entry.value&(entry.value-1)) && hist.at(entry.value).toDouble()==0)continue;
                value+=" · "+QString::number(hist.at(entry.value).toDouble(),'f',0);
            }
            auto row=add(type=="rtcMask"?QString::number(entry.value):"角度",value);
            QPixmap swatch(24,14);swatch.fill(entry.color);row->setIcon(0,QIcon(swatch));
        }
        group->setExpanded(true);return true;
    }
    add("波段",b["polarization"].toString()+" · "+b["layerType"].toString());
    add("地图坐标系","EPSG:"+QString::number(b["epsg"].toInt()));
    add("存储单位","线性功率");
    if(rtc){
        const auto lay=b.value("layoverStats").toObject();
        const auto gamma=b.value("gammaStats").toObject();
        auto stat=[&](const QJsonObject &obj,QString key,QString label,int digits){
            const auto value=obj.value(key);
            if(value.isDouble())add(label,QString::number(value.toDouble(),'f',digits));
        };
        stat(lay,"active","主动叠掩（像元）",0);
        stat(lay,"passive","被动叠掩（像元）",0);
        stat(gamma,"count","Gamma⁰ 统计像元",0);
        if(gamma.value("count").toDouble()>0){
            stat(gamma,"meanLinear","Gamma⁰ 均值（线性）",8);
            stat(gamma,"minDb","Gamma⁰ 最小 dB",3);
            stat(gamma,"maxDb","Gamma⁰ 最大 dB",3);
            stat(gamma,"meanDb","Gamma⁰ 均值 dB",3);
            stat(gamma,"stdDb","Gamma⁰ 标准差 dB",3);
        }
    }
    if(b.contains("rtcQuality")){
        add("RTC 方法",b["rtcMethod"].toString("未记录"));
        if(b.contains("meshDiagnostics")){
            auto m=b.value("meshDiagnostics").toObject();
            add("网格高程缺失次数",QString::number(m["missingHeightSamples"].toDouble(),'f',0));
            add("网格节点未收敛次数",QString::number(m["nonConvergentSamples"].toDouble(),'f',0));
            add("雷达格网覆盖不足数",QString::number(m["undercoveredRadarBins"].toDouble(),'f',0));
        }
        if(b.contains("rangeGridMs")){
            add("距离格网计算（秒）",QString::number(b["rangeGridMs"].toDouble()/1000,'f',3));
            add("距离格网（MiB）",QString::number(b["rangeGridBytes"].toDouble()/1048576,'f',1));
            add("剖面高程有缺口（行）",QString::number(b["profilesWithGaps"].toInt()));
        }
        add("输入波段",b["inputLayerType"].toString("旧版记录缺失或格式异常"));
        add("局部入射角 °",b["localIncidenceDeg"].toString());
        add("投影入射角 °",b["projectedIncidenceDeg"].toString());
        add("质量掩膜",b["rtcMask"].toString());
        auto q=b["rtcQuality"].toObject();
        add("阴影（位 1）",QString::number(q["shadow"].toDouble(),'f',0));
        add("叠掩（位 2）",QString::number(q["layover"].toDouble(),'f',0));
        add("高程或投影覆盖不全（位 4）",QString::number(q["incomplete"].toDouble(),'f',0));
        add("临界坡面（位 8）",QString::number(q["grazing"].toDouble(),'f',0));
    }
    if(b.contains("sharedGeometry"))add("双极化共享几何",b["sharedGeometry"].toBool()?"是":"否");
    add("RTC",b["radiometricFlattening"].toBool()?"是":"否");
    add("重采样",b["resampling"].toString());
    add("尺寸",QString("%1 × %2").arg(b["width"].toInt()).arg(b["height"].toInt()));
    auto counts=b["counts"].toObject();
    double n=b["width"].toDouble()*b["height"].toDouble();
    if(n>0&&counts.contains("valid"))add("矩形有效率",QString::number(100*counts["valid"].toDouble()/n,'f',3)+"%");
    double samples=counts["valid"].toDouble()+counts["invalidSource"].toDouble();
    if(samples>0&&counts.contains("invalidSource"))add("源采样有效率",QString::number(100*counts["valid"].toDouble()/samples,'f',3)+"%");
    if(rtc&&counts.contains("invalidFacet")){
        const auto coverage=b["coverage"].toObject();
        const double evaluated=coverage["evaluated"].toDouble(samples+counts["invalidFacet"].toDouble());
        add("已评估像元",QString::number(evaluated,'f',0));
        if(evaluated>0){
            add("RTC 有效率",QString::number(100*counts["valid"].toDouble()/evaluated,'f',3)+"%");
            add("坡面剔除率",QString::number(100*counts["invalidFacet"].toDouble()/evaluated,'f',3)+"%");
        }
    }
    const auto times=b["timings"].toObject();
    const auto metric=[&](QString label,QString key){
        if(times.value(key).isDouble())add(label,QString::number(times.value(key).toDouble(),'f',3));
    };
    metric("分区耗时 ms","wallMs");
    metric("线程累计 ms","workerMs");
    metric("排队累计 ms","queueWaitMs");
    metric("抽样几何均值 μs","sampledGeometryUs");
    metric("抽样 RTC 均值 μs","sampledRtcUs");
    metric("抽样取值均值 μs","sampledSourceUs");
    if(b.contains("writeAndFlushMs")){
        add("写盘与刷新（秒）",QString::number(b["writeAndFlushMs"].toDouble()/1000.,'f',3));
        add("已写分块",QString::number(b["tilesWritten"].toInt()));
        add("队列峰值 / 上限",QString("%1 / %2").arg(b["queuePeak"].toInt()).arg(b["queueLimit"].toInt()));
    }
    for(auto key:counts.keys())add(key,QString::number(counts[key].toDouble(),'f',0));
    for(auto key:{"dem","source","annotation","mask","metadata"})add(key,b[key].toString());
    group->setExpanded(true);
    return true;
}
}
