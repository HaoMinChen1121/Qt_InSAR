#pragma once
#include "algorithms/Deformation/Los.h"

// Map-domain LOS processing shared by the dialog and registered service.
namespace los {
inline QString run(const Options& o,std::function<bool(int)> progress=[](int){return true;}){
    const double k=factor(o.obs);
    auto root=stage::read(o.input);
    ensure(root["productType"]=="GeocodedPhase"&&!root["radar"].toBool(),"Select geocoded.qsar");
    ensure(root["coordinateDomain"]!="radar"&&root["unit"].toString("rad")=="rad","Expected map phase in radians");
    const QString sensor=root["sensor"]=="ALOS1"?"ALOS1":"S1";
    auto file=band(o.input,"unw_phase");
    auto pol=QFileInfo(file).fileName().section('_',1,1);
    ensure(pol=="VV"||pol=="VH"||pol=="HH"||pol=="HV","Missing map phase");
    Raster phase(file),mask(band(o.input,"mask"),&phase),grade(band(o.input,"reliability"),&phase);
    auto target=spatial::inheritedGrid(phase.ds.get(),root["outputGrid"].toObject());
    auto ccPath=band(o.input,"conncomp");
    Raster cc(ccPath.isEmpty()?band(o.input,"components"):ccPath,&phase);
    auto unit=QString::fromUtf8(phase.ds->GetRasterBand(1)->GetUnitType());
    ensure(unit.isEmpty()||unit=="rad","Phase must be radians");
    const int w=phase.w,h=phase.h;
    ensure(o.grade>=2&&o.grade<=5,"Invalid reference or quality");
    QTemporaryDir cache;
    QJsonObject alignment;
    auto aligned=[&](QString file,QString key){
        ensure(cache.isValid(),"无法创建对齐临时目录");
        QJsonObject info;
        auto name=los76::align(file,phase.ds.get(),cache.filePath(key+".tif"),info);
        alignment[key]=info;
        return std::make_unique<Raster>(name,&phase);
    };
    std::unique_ptr<Raster> ap,ad,dem,delay;
    if(!o.dem76.isEmpty())dem=aligned(o.dem76,"heightM");
    if(!o.delay76.isEmpty())delay=aligned(o.delay76,"differentialLosBiasMm");
    if(!o.asfLos.isEmpty()||!o.asfPhase.isEmpty()){
        ensure(!o.asfPhase.isEmpty()&&!o.asfLos.isEmpty(),"请同时提供 ASF 解缠相位和 LOS");
        ap=aligned(o.asfPhase,"asfPhase");ad=aligned(o.asfLos,"asfLos");
    }
    auto read=[&](int y){
        phase.read(y);mask.read(y);grade.read(y);cc.read(y);
        if(ap){ap->read(y);ad->read(y);}
    };
    auto why=[&](int x){
        if(!std::isfinite(phase[x])||phase[x]==-9999||mask[x]!=1)return 1;
        if(!(grade[x]>=o.grade&&grade[x]<=5))return 2;
        return cc[x]>0&&std::isfinite(cc[x])?0:3;
    };
    V refs,asfRefs,commonRefs;
    std::unique_ptr<Raster> coh;
    double id=0,score=-1;
    QRect all(0,0,w,h);
    QRegion selection;
    QJsonArray regions;
    auto include=[&](QRect r){
        ensure(r.isValid()&&all.contains(r),"参考区超出影像范围");
        selection+=r;regions.append(QJsonArray{r.x(),r.y(),r.width(),r.height()});
    };
    if(o.mode76==1){
        include(all);QMap<double,qint64> counts;
        for(int y=0;y<h;++y){
            ensure(progress(0),"Cancelled");read(y);
            for(int x=0;x<w;++x)if(!why(x))++counts[cc[x]];
        }
        qint64 best=0;
        for(auto i=counts.begin();i!=counts.end();++i)if(i.value()>best){id=i.key();best=i.value();}
    }else if(o.mode76==2){
        for(auto r:o.areas76)include(r);
        ensure(!selection.isEmpty(),"请先添加参考区");
    }else if(o.mode76==3){
        ensure(!o.coherence76.isEmpty(),"请选择同一干涉对的地图相干性 TIFF");
        coh=aligned(o.coherence76,"coherence");
        struct Block{int n=0;double id=0,mean=0,m2=0,c=0;bool mixed=false;};
        constexpr int size=25;
        QRect candidate;
        for(int top=0;top+size<=h;top+=size){
            ensure(progress(0),"Cancelled");std::vector<Block> blocks(w/size);
            for(int y=top;y<top+size;y++){
                read(y);coh->read(y);
                for(int x=0;x<w/size*size;x++){
                    double c=(*coh)[x];
                    if(why(x)||!(c>=.7&&c<=1))continue;
                    auto& t=blocks[x/size];
                    if(t.n&&t.id!=cc[x])t.mixed=true;
                    t.id=cc[x];double d=phase[x]-t.mean;
                    t.mean+=d/++t.n;t.m2+=d*(phase[x]-t.mean);t.c+=c;
                }
            }
            for(int i=0;i<w/size;i++){
                auto& t=blocks[i];if(t.mixed||t.n<.9*size*size)continue;
                double rank=t.c/(size*size)/(1+std::abs(k)*std::sqrt(t.m2/t.n));
                if(rank>score){score=rank;candidate=QRect(i*size,top,size,size);id=t.id;}
            }
        }
        ensure(score>=0,"没有满足相干度和覆盖要求的候选区，请手动选择");
        include(candidate);
    }else include(o.roi);
    auto roi=selection.boundingRect();
    auto inRef=[&](int x,int y){
        return selection.contains(QPoint(x,y))&&(!coh||((*coh)[x]>=.7&&(*coh)[x]<=1));
    };
    double area=0;
    for(auto r:selection)area+=double(r.width())*r.height();
    for(int y=roi.top();y<=roi.bottom();++y){
        ensure(progress(0),"Cancelled");read(y);if(coh)coh->read(y);
        for(int x=roi.left();x<=roi.right();++x)if(inRef(x,y)&&!why(x)){
            if(!id)id=cc[x];
            if(o.mode76==1||o.mode76==3){if(id!=cc[x])continue;}
            ensure(id==cc[x],"参考区跨越解缠连通域，请重新选择");
            refs.push_back(phase[x]);
            if(ap&&std::isfinite((*ad)[x])&&std::isfinite((*ap)[x])){
                asfRefs.push_back(1000*(*ad)[x]);commonRefs.push_back(phase[x]);
            }
        }
    }
    ensure(!ap||!commonRefs.empty(),"参考区与 ASF 没有共同有效像元，请检查范围及参考区");
    double ref=quantile(refs,.5),ar=ap?quantile(asfRefs,.5):0,cr=ap?quantile(commonRefs,.5):0;
    ensure(QDir().mkpath(o.output),"Invalid output directory");
    productdir::Run dir(o.output,sensor,"07_LOS",o.input);ensure(dir.isValid(),"Cannot create output");
    QJsonArray bands;std::vector<DS> out;
    auto create=[&](QString tag,QString type,bool real=false){
        auto name=sensor+"_"+pol+"_los_"+tag+".tif";
        DS ds(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(dir.filePath(name).toUtf8(),w,h,1,real?GDT_Float32:GDT_Byte,nullptr),GDALClose);
        ensure(ds&&ds->SetGeoTransform(phase.gt)==CE_None&&ds->SetSpatialRef(phase.ds->GetSpatialRef())==CE_None,"Cannot create "+name);
        if(target["pixelRegistration"]=="Point")
            ensure(ds->SetMetadataItem("AREA_OR_POINT","Point")==CE_None,"无法写入位移像元约定");
        auto b=ds->GetRasterBand(1);
        if(type=="displacement")ds->SetMetadataItem("LOS_POSITIVE","toward_satellite");
        if(real){b->SetNoDataValue(NAN);b->SetUnitType("mm");}
        else b->SetNoDataValue(0);
        auto entry=stage::band(name,pol,type,w,h,out.empty());
        if(sensor=="ALOS1")entry.remove("subSwath");
        bands.append(entry);out.push_back(std::move(ds));
    };
    create("disp_mm","displacement",true);create("mask","mask");create("reliability","grade");
    create("reason","reason");create("reference","reference");
    if(ap)create("minus_asf_mm","difference",true);
    const int flagIndex=int(out.size());
    create("cycle_candidates","cycleCandidates");
    out.back()->GetRasterBand(1)->SetNoDataValue(255);
    if(delay)create("atmosphere_corrected_mm","correctedLos",true);
    V prev(w,NAN),biasRefs;
    double period=2*pi*std::abs(k),edges=0,asfCycles=0,biasRef=0;
    los76::Height heightFit;
    Stats corrected;
    if(delay){
        for(int y=0;y<h;++y){
            ensure(progress(0),"Cancelled");read(y);if(coh)coh->read(y);delay->read(y);
            for(int x=0;x<w;++x)if(!why(x)&&cc[x]==id&&inRef(x,y)){
                ensure(std::isfinite((*delay)[x]),"大气改正数据未完整覆盖参考区");
                biasRefs.push_back(k*phase[x]-(*delay)[x]);
            }
        }
        biasRef=quantile(biasRefs,.5);
    }
    std::vector<V> rows(out.size(),V(w));V sample,errors;
    Plane local,common,external,delta;
    auto sr=phase.ds->GetSpatialRef();
    const double km=sr->IsProjected()?sr->GetLinearUnits()/1000.:0.;
    Stats disp,diff,identity;double hist[5]={},sx=0,sy=0,sxx=0,sxy=0;
    const auto stride=std::max<qint64>(1,qint64(w)*h/300000);
    for(int y=0;y<h;++y){
        ensure(progress(100LL*y/h),"Cancelled");read(y);
        if(coh)coh->read(y);
        if(dem)dem->read(y);
        if(delay)delay->read(y);
        for(int x=0;x<w;++x){
            int reason=why(x);if(!reason&&cc[x]!=id)reason=4;
            ++hist[reason];bool use=!reason;
            double mm=use?k*(phase[x]-ref):NAN;
            const auto* geo=phase.gt;
            double east=km*(geo[0]+(x+.5)*geo[1]+(y+.5)*geo[2]);
            double north=km*(geo[3]+(x+.5)*geo[4]+(y+.5)*geo[5]);
            if(use)local.add(east,north,mm);
            if(use&&dem&&std::isfinite((*dem)[x]))heightFit.add(east,north,(*dem)[x],mm);
            if(delay){
                double v=use&&std::isfinite((*delay)[x])?k*phase[x]-(*delay)[x]-biasRef:NAN;
                rows.back()[x]=v;if(std::isfinite(v))corrected.add(v);
            }
            int flags=use?0:255;
            if(use){
                if(x&&los76::cycles(mm-rows[0][x-1],period))flags|=1;
                if(los76::cycles(mm-prev[x],period))flags|=2;
                if(flags)++edges;
            }
            rows[flagIndex][x]=flags;prev[x]=mm;
            rows[0][x]=mm;rows[1][x]=use;rows[2][x]=use?grade[x]:0;
            rows[3][x]=use?5:reason;rows[4][x]=use&&inRef(x,y);
            if(use){disp.add(mm);if(sample.empty()||(qint64(y)*w+x)%stride==0)sample.push_back(mm);}
            if(ap){
                rows[5][x]=NAN;
                double a=(*ap)[x],b=1000*(*ad)[x];
                if(std::isfinite(a)&&std::isfinite(b)){
                    identity.add(b+std::abs(k)*a);sx+=a;sy+=b;sxx+=a*a;sxy+=a*b;
                    if(use){
                        double e=k*(phase[x]-cr)-(b-ar);
                        common.add(east,north,k*(phase[x]-cr));
                        external.add(east,north,b-ar);
                        delta.add(east,north,e);
                        if(los76::cycles(e,period)){rows[flagIndex][x]+=4;++asfCycles;}
                        rows[5][x]=e;diff.add(e);errors.push_back(std::abs(e));
                    }
                }
            }
        }
        for(size_t i=0;i<out.size();++i)
            ensure(out[i]->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,rows[i].data(),w,1,GDT_Float64,0,0)==CE_None,"Write failed");
    }
    // The reference mask contains only ones over a NoData background.
    // Store exact statistics so readers need not sample a tiny ROI.
    auto referenceBand=out.at(4)->GetRasterBand(1);
    ensure(referenceBand->SetStatistics(1,1,1,0)==CE_None,"Cannot save reference statistics");
    referenceBand->SetMetadataItem("STATISTICS_VALID_PERCENT",
        QByteArray::number(100.0*refs.size()/(double(w)*h),'g',14).constData());
    out.clear();
    for(auto v:bands){
        Raster saved(dir.filePath(v.toObject()["file"].toString()),&phase);
        spatial::inheritedGrid(saved.ds.get(),target);
    }
    double limit=o.limit>0?o.limit:std::max({0.01,std::abs(quantile(sample,.02)),std::abs(quantile(sample,.98))});
    QJsonObject qa{{"outputGrid",target},{"verifiedGridCount",bands.size()},{"observation",o.obs},{"polarization",pol},{"width",w},{"height",h},{"unit","mm"},
        {"positive","toward_satellite"},{"timeOrder","earlier_to_later"},{"mmPerRad",k},{"referenceRad",ref},
        {"referencePixels",double(refs.size())},{"component",id},{"minimumGrade",o.grade},
        {"referenceXYWH0",QJsonArray{roi.x(),roi.y(),roi.width(),roi.height()}},
        {"validPixels",disp.n},{"gridCoveragePercent",100*disp.n/(double(w)*h)},{"statistics",disp.json()},
        {"excludedInvalidQualityUnlabelledOther",QJsonArray{hist[1],hist[2],hist[3],hist[4]}},
        {"crsWkt",QString::fromUtf8(phase.ds->GetProjectionRef())},
        {"referenceMethod",roi.size()==QSize(1,1)?"point":"median"},
        {"reasonCounts",QJsonObject{{"invalid",hist[1]},{"lowGrade",hist[2]},{"noComponent",hist[3]},{"otherComponent",hist[4]},{"kept",disp.n}}},
        {"limitMm",limit},{"atmosphereCorrected",false},{"deramped",false}};
    double avg=0,m2=0,count=0;
    for(double& v:refs){
        v=(v-ref)*k;
        double d=v-avg;avg+=d/(++count);m2+=d*(v-avg);v=std::abs(v);
    }
    qa["referenceStdMm"]=std::sqrt(m2/count);
    qa["referenceMadMm"]=quantile(refs,.5);
    qa["referenceValidPercent"]=100.*count/area;
    qa["referenceRegionsXYWH0"]=regions;
    if(o.mode76)qa["referenceMethod"]=o.mode76==1?"dominant_component_median":o.mode76==2?"union_median":"recommended_median";
    if(score>=0)qa["recommendationScore"]=score;
    qa["plane"]=local.report();
    qa["alignment76"]=alignment;
    qa["cycleCandidates"]=QJsonObject{{"periodMm",period},{"toleranceFraction",.08},{"edgePixels",edges},
        {"asfPixels",asfCycles},{"asfAvailable",bool(ap)},{"bits","1 left, 2 above, 4 local-ASF, 255 invalid"}};
    if(dem)qa["heightDiagnostic"]=heightFit.report();
    if(delay)qa["correctedProduct"]=QJsonObject{{"statistics",corrected.json()},{"referenceMm",biasRef},{"model","subtract external differential LOS bias (mm), re-reference median"}};
    if(ap){
        auto n=identity.n;double den=n*sxx-sx*sx;
        ensure(den>0&&diff.n>0,"Insufficient ASF overlap or phase variance");
        double slope=(n*sxy-sx*sy)/den;
        auto cmp=diff.json();
        cmp["localPlane"]=common.report();cmp["asfPlane"]=external.report();cmp["differencePlane"]=delta.report();
        cmp["p95AbsMm"]=quantile(errors,.95);cmp["p99AbsMm"]=quantile(errors,.99);
        cmp["asfSlopeMmPerRad"]=slope;cmp["asfInterceptMm"]=(sy-slope*sx)/n;
        cmp["asfConversion"]=identity.json();cmp["asfPhase"]=o.asfPhase;cmp["asfLosM"]=o.asfLos;
        cmp["asfReferenceMm"]=ar;cmp["localCommonReferenceRad"]=cr;cmp["commonReferencePixels"]=double(asfRefs.size());
        qa["localMinusASF"]=cmp;
    }
    if(sensor=="ALOS1")qa["sensor"]=sensor;
    stage::publish(QDir(dir.path()),"displacement","LOSDisplacement",o.input,false,bands,qa);
    auto path=dir.filePath("displacement.qsar");
    auto manifest=stage::read(path);manifest["observation"]=o.obs;manifest["unit"]="mm";
    manifest["mapGrid"]=true;manifest["positive"]="toward_satellite";manifest["limitMm"]=limit;
    stage::save(path,manifest);dir.setAutoRemove(false);return path;
}
}
