#pragma once
#include "dataaccess/terrain/TerrainStore.h"
#include <QMap>

namespace terrain {
struct TerrainMetadataModel {
    struct Field {QString name,value;};
    QMap<QString,QVector<Field>> groups;
    QString caption,safety;
    bool blocked=false;
    QStringList order{"当前质量图层","产品概览","高程统计与显示","身份与识别依据","来源与产品规范","高程基准",
                      "高程来源与转换","栅格结构","空间参考","辅助质量图层","生产与处理历史",
                      "文件与关联资源","QSAR 清单","产品质量与历史"};
    TerrainMetadataModel(const QString& path,const Metadata& m,const TerrainProfile& p,
                         const Identification* known,const TerrainProduct* product,
                         const QString& selectedBand,const QString& issues,const QMap<QString,QString>& bands){
        QString group;
        auto section=[&](QString title){group=title;};
        auto row=[&](QString name,QString value){
            groups[group].push_back(Field{name,value.isEmpty()?QStringLiteral("未声明"):value});
        };
        if(!selectedBand.isEmpty()){
            section(QStringLiteral("当前质量图层"));
            row(QStringLiteral("选中图层"),selectedBand);
            row(QStringLiteral("用途"),QStringLiteral("仅供查看，以下为主高程属性"));
        }
        section("辅助质量图层");
        row("已挂接数量",QString::number(bands.size()));
        for(auto it=bands.cbegin();it!=bands.cend();++it)row(it.key(),it.value());
        if(!issues.isEmpty())row(QStringLiteral("未关联"),issues);
        section("产品概览");
        const auto info=known?*known:terrain::TerrainReaderFactory::identify(path,m);
        caption=terrain::TerrainReaderFactory::shortName(path,info,p.userProduct);
        
        const bool locked=p.gridBlocked||m.evidence.protectedHeight();
        const auto decision=VerticalDecision::resolve(m,info);
        blocked=!decision.problem.isEmpty()||!decision.accepts(p)||m.evidence.conflict()||!m.evidence.allows(p)||isTerrainQuality(path)
            ||(info.candidate()&&!info.matched())||(locked&&p.needsGrid());
        const QString declared=m.verticalCode=="5773"?"EGM96":m.verticalCode=="3855"?"EGM2008":
            m.verticalCode=="5737"?"normal":m.vertical=="3D / ellipsoidal"?"ellipsoid":"";
        if(blocked)safety="仅显示 · 证据或配置冲突，请复核";
        else if(!declared.isEmpty() && p.datum!="unknown" && p.datum!=declared)
            safety="本机基准与文件声明不同 · 请复核";
        else if(!p.ready())safety="仅显示 · 高程设置未确认";
        else if(p.needsGrid())safety="配置已填 · 改正格网及覆盖待验证";
        else safety="已配置椭球高 · 计算前仍需核验";
        if(locked||m.evidence.conflict())safety+="\n禁止叠加改正格网";
        if(!selectedBand.isEmpty())safety.prepend("质量层仅供查看 · 主高程状态\n");
        row("识别状态",info.confidence(p.userProduct));
        row(QStringLiteral("产品名称"),caption);
        row("产品类型",p.kind);
        row(QStringLiteral("文件"),QFileInfo(path).fileName());
        section("高程统计与显示");
        row("统计对象","主高程 · 排除掩膜无效值、NoData 和非有限值");
        section("QSAR 清单");
        if(product){
            row(QStringLiteral("产品 ID"),product->id);
            row("清单显示样式",product->display.isEmpty()?"未保存":QString("已保存 · %1 ～ %2")
                .arg(product->display["lower"].toDouble()).arg(product->display["upper"].toDouble()));
            if(!product->maskDigest.isEmpty())row("外置掩膜 SHA-256",product->maskDigest);
            row(QStringLiteral("清单"),product->manifest);
            row(QStringLiteral("栅格 SHA-256"),product->digest);
            row(QStringLiteral("本机状态"),product->profile.json()==p.json()?QStringLiteral("已加载"):QStringLiteral("设置已改变，需另存"));
        }else row(QStringLiteral("清单"),QStringLiteral("本机栅格，尚未关联清单"));
        
        section("栅格结构");
        row(QStringLiteral("类型"),p.kind+" / "+m.type);
        
        row(QStringLiteral("宽 × 高"),QString("%1 × %2").arg(m.w).arg(m.h));
        row(QStringLiteral("无效值"),m.hasNoData?QString::number(m.noData,'g',12):QString());
        row(QStringLiteral("比例 / 偏移"),QString("%1 / %2").arg(m.scale).arg(m.offset));
        if(!m.evidence.family.isEmpty()||m.evidence.protectedHeight()||m.evidence.orthometric||m.evidence.bad||!m.evidence.source.isEmpty()){
            section("高程来源与转换");
            row(QStringLiteral("原始 DEM"),m.evidence.source.isEmpty()?QStringLiteral("未声明"):m.evidence.source);
            row(QStringLiteral("处理历史"),m.evidence.history());
            section("生产与处理历史");
            for(auto it=m.evidence.details.constBegin();it!=m.evidence.details.constEnd();++it)
                row(it.key(),it.value().toString());
            section("高程来源与转换");
            row(QStringLiteral("改正格网"),p.gridBlocked||m.evidence.protectedHeight()||m.evidence.conflict()?"禁止叠加":"须核实");
            if(!m.evidence.notes.isEmpty())row(QStringLiteral("记录"),m.evidence.notes.join("、"));
        }
        section("来源与产品规范");
        row("数据来源",p.source);
        if(!info.spec["reference"].toString().isEmpty())row("规范链接",info.spec["reference"].toString());
        if(!info.candidate()){section("身份与识别依据");row("识别状态",info.confidence());}
        if(info.candidate()){
            section("身份与识别依据");
            if(info.matched()){
                row(QStringLiteral("识别状态"),info.confidence(p.userProduct));
                if(!info.hints.isEmpty())row(QStringLiteral("目录线索"),info.hints.join("、"));
                if(!info.compatible.isEmpty())row(QStringLiteral("兼容规格"),info.compatible.join(" / "));
                section("来源与产品规范");
                if(info.status(p.userProduct)=="user"){
                    row(QStringLiteral("指定规格"),p.userProduct);
                    row(QStringLiteral("栅格结构"),info.spec["name"].toString());
                    row(QStringLiteral("来源核验"),QStringLiteral("缺少发行标识，用户指定不确认高程基准"));
                }else row(QStringLiteral("产品规格"),info.spec["name"].toString());
                row(QStringLiteral("组织 / 瓦片"),info.format+" / "+info.tile);
                row(QStringLiteral("规范来源"),info.reader=="Copernicus"?QStringLiteral("Copernicus · WorldDEM"):info.spec["provider"].toString("待确认"));
                row(QStringLiteral("标准地表"),(info.inferred()||info.reader=="ASF")?info.spec["surface"].toString():QStringLiteral("待确认"));
                section("高程基准");
                row(QStringLiteral("规范高程"),info.reader=="HGT" && info.status(p.userProduct)=="user"?QStringLiteral("EGM96 正高（指定规格参考，文件基准未核实）"):info.inferred()?QStringLiteral("%1 正高 · EPSG:%2 · 米（推断）").arg(info.model()).arg(info.spec["verticalEPSG"].toInt()):QStringLiteral("待确认"));
                section("身份与识别依据");
                row(QStringLiteral("识别依据"),info.passed.join("、"));
                if(info.reader!="ASF" && m.evidence.source.isEmpty() && !m.evidence.protectedHeight() && !m.evidence.orthometric && !m.evidence.bad){section("高程来源与转换");row("处理历史","第三方转换未核实");}
                section("辅助质量图层");
                if(!info.qualityLayers.isEmpty()){
                    row(QStringLiteral("MSK 质量掩膜"),info.qualityLayers["MSK"].toString());
                    row(QStringLiteral("STK 叠加次数"),info.qualityLayers["STK"].toString());
                }
                section("文件与关联资源");
                if(!info.assets.isEmpty())row(QStringLiteral("相关文件"),info.assets.join("\n"));
                if(info.inferred() && (p.kind!=info.spec["surface"].toString() || (p.datum!="unknown" && (p.datum!=info.model()||p.metres!=1))))
                    {section("身份与识别依据");row("配置提醒","本机配置与规范不同，请复核");}
            }else row(QStringLiteral("识别冲突"),info.errors.join("、"));
        }
        section("空间参考");
        row(QStringLiteral("原始水平坐标系"),m.crs);
        const auto& ref=m.referenceModel;
        if(ref.horizontal()){
            row("参考角色","产品 CRS · GDAL 数据集");
            row("定位模型","仿射格网");
            row("坐标类型",ref.kind==spatial::Kind::Projected?"投影坐标":"地理坐标");
            row("参考标识",ref.authority.isEmpty()?QStringLiteral("无权威代码"):ref.authority);
            row("原始轴顺序",ref.axes);
            row("GIS 数据轴映射",ref.mapping);
            row("单位换算至 SI",QString::number(ref.unitToSI,'g',15)+(ref.kind==spatial::Kind::Projected?" m":" rad"));
            if(ref.hasArea)row("适用范围（西南东北，度）",QString("%1, %2, %3, %4").arg(ref.west).arg(ref.south).arg(ref.east).arg(ref.north));
        }else if(ref.state!=spatial::State::Missing)row("参考状态","未通过水平参考校验");
        row(QStringLiteral("像元约定"),m.pixelConvention);
        row(QStringLiteral("原点"),QString("%1, %2").arg(m.gt[0],0,'g',12).arg(m.gt[3],0,'g',12));
        row(QStringLiteral("像元间距"),QString("%1 × %2 %3").arg(std::hypot(m.gt[1],m.gt[4]),0,'g',10)
            .arg(std::hypot(m.gt[2],m.gt[5]),0,'g',10).arg(m.xyUnit));
        section(QStringLiteral("高程基准"));
        row(QStringLiteral("文件声明"),(m.vertical+" "+m.verticalCode).trimmed());
        row(QStringLiteral("波段单位"),m.unit);
        row("原始基准",decision.original=="unknown"?QStringLiteral("待核实"):decision.original+"（规范推断）");
        row("计算目标","WGS 84 椭球高（米）");
        row("判定依据",decision.problem.isEmpty()?(decision.basis=="unknown"?QStringLiteral("需人工核实"):decision.basis):decision.problem);
        if(!decision.problem.isEmpty())row("交付高程","证据冲突，待核验");
        else if(decision.basis=="产品规范推断")row("交付高程",decision.delivery+" 正高（推荐）");
        else if(m.evidence.completed&&!m.evidence.conflict())row("交付高程","椭球高（处理日志确认）");
        else if(m.evidence.conflict())row("交付高程","证据冲突，待核验");
        else if(m.evidence.ellipsoid)row("交付高程","椭球高（声明）");
        else row("交付高程",declared.isEmpty()?QStringLiteral("待核实"):declared);
        row("输入参考",VerticalReference::name(p.datum));
        row("转换约定",VerticalReference::rule(p.datum));
        row("计算目标","WGS 84 三维 EPSG:4979 · 椭球高（米）");
        row("本机输入基准",p.datum=="unknown"?"未确认":p.datum=="ellipsoid"?"椭球高":p.datum=="normal"?"正常高":p.datum+" 正高");
        row(QStringLiteral("输入单位"),p.metres==1?QStringLiteral("米"):p.metres==.3048?QStringLiteral("国际英尺"):QStringLiteral("美国测量英尺"));
        if(p.ready() && !blocked)row(QStringLiteral("转椭球高"),p.needsGrid()?p.json()["conversion"].toString():QStringLiteral("仅统一为米"));
        if(p.needsGrid())row(QStringLiteral("改正格网"),p.grid);
        section("文件与关联资源");row("路径",path);
        section("空间参考");
        row(QStringLiteral("旋转项 GT2 / GT4"),QString("%1 / %2").arg(m.gt[2]).arg(m.gt[4]));
        if(product){
            section(QStringLiteral("产品质量与历史"));
            row(QStringLiteral("原始垂直声明"),terrain::TerrainProduct::declaredDatum(product->reference));
            row(QStringLiteral("掩膜标志"),QString::number(product->quality.maskFlags));

            if(product->reference.epoch>0)row(QStringLiteral("坐标历元"),QString::number(product->reference.epoch,'g',12));
            if(product->conflict())row(QStringLiteral("基准警告"),QStringLiteral("设置与文件声明冲突，使用前请复核"));
            for(auto item:product->history){
                auto entry=item.toObject();
                row(entry["utc"].toString(),entry["event"].toString()+" · "+entry["software"].toString());
            }
        }
        section("高程基准");
        if(p.needsGrid())row(QStringLiteral("格网状态"),QStringLiteral("未验证模型身份，请人工核实"));
    }
};
}
