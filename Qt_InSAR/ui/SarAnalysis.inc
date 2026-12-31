    QVector<Mark> marks;
    QVector<QPoint> draft;
    QComboBox *objects=new QComboBox,*focusLine=new QComboBox;
    LinkedPlot *chart=new LinkedPlot(this);
    QWidget *chartBox=new QWidget(this);
    QLabel *legend=new QLabel;
    QString reference;
    int serial=0,epoch=0;
    QJsonObject archive;
    std::function<void()> notify;
    void invalidate(){++epoch;chartBox->hide();chart->traces.clear();draft.clear();drag=-1;}
    void sync(int index){
        invalidate();
        objects->clear();QJsonArray a;
        for(auto &m:marks){
            QPixmap icon(14,14);icon.fill(m.color);
            objects->addItem(QIcon(icon),(m.visible?"":"[隐藏] ")+m.name);a.append(m.json());
        }
        objects->setCurrentIndex(std::min(index,int(marks.size())-1));
        if(!reference.isEmpty()){if(a.isEmpty())archive.remove(reference);else archive[reference]=a;}
        if(notify)notify();
        view->update();
    }
    void clearMarks(){marks.clear();sync(-1);}
public:
    QJsonObject state()const{
        QJsonArray files;for(auto c:box)files.append(c->currentData().toString());
        return {{"files",files},{"mode",layoutMode()},{"objects",archive},{"serial",serial}};
    }
    void restore(QJsonObject o){
        if(o.isEmpty())return;
        archive=o["objects"].toObject();serial=std::clamp(o["serial"].toInt(),0,10000000);
        reference.clear();marks.clear();
        auto files=o["files"].toArray();
        for(auto path:archive.keys())for(auto c:box)if(c->findData(path)<0){
            QSignalBlocker block(c);c->addItem(QFileInfo(path).fileName(),path);
            c->setItemData(c->count()-1,path,Qt::ToolTipRole);
        }
        for(int i=0;i<4&&i<files.size();++i){
            auto c=box[i];QSignalBlocker block(c);
            QString path=files.at(i).toString();
            if(!path.isEmpty()&&c->findData(path)<0){
                c->addItem(rdDisplay::algorithm(rdDisplay::read(path))+" "+QFileInfo(path).fileName(),path);
                c->setItemData(c->count()-1,path,Qt::ToolTipRole);
            }
            c->setCurrentIndex(c->findData(path));
        }
        mode->setCurrentIndex(std::clamp(o["mode"].toInt(),0,6));select();
    }
    void onChange(std::function<void()> cb){notify=cb;notify();}
    QVector<Mark> visibleMarks()const{return sources.isEmpty()?QVector<Mark>{}:marks;}
    QString gridPath()const{return reference;}
    static Trace sampleLine(Mark m,QVector<Source> s,double sx,double sy,bool log){
        Trace t;t.name=m.name;t.data.resize(s.size());double total=0;
        for(int i=1;i<m.points.size();++i){
            auto a=m.points[i-1],b=m.points[i],d=b-a;
            auto f=profile(s,a,b);
            if(!f.error.isEmpty()){t.error=f.error;return t;}
            int n=f.data.first().size()-1;
            double len=std::hypot(d.x()*sx,d.y()*sy);
            for(int j=i==1?0:1;j<=n;++j){
                t.pixels<<a+d*(double(j)/n);t.distances<<total+len*j/n;
                for(int k=0;k<s.size();++k)t.data[k]<<quantity(f.data[k][j],log);
            }
            total+=len;
        }
        return t;
    }
private:
    void plotUpdate(){
        if(chart->traces.isEmpty())return;
        chart->refresh();QStringList names;
        for(auto &t:chart->traces)for(auto n:chart->difference?QStringList{"B−A"}:chart->bands)
            names<<QString("<span style='color:%1'>■ %2</span>").arg(lineColor(names.size()).name(),(t.name+" "+n).toHtmlEscaped());
        legend->setText(names.join("　"));
    }
    void analyzeSet(QVector<Mark> items){
        if(items.isEmpty()||sources.isEmpty()){hint->setText("请先选择有效成果和分析对象");return;}
        qint64 count=0;
        if(!items.first().area)for(auto &m:items)for(int i=1;i<m.points.size();++i){
            auto d=m.points[i]-m.points[i-1];count+=std::max(std::abs(d.x()),std::abs(d.y()))+1;
        }
        if(count>1000000){hint->setText("叠加超过 100 万采样点，请隐藏部分剖面");return;}
        int token=++epoch;hint->setText("读取原始像元…");
        bool log=db();auto names=labels();
        if(!items.first().area){
            auto w=new QFutureWatcher<QVector<Trace>>(this);
            connect(w,&QFutureWatcher<QVector<Trace>>::finished,this,[=]{
                w->deleteLater();if(token!=epoch)return;
                auto result=w->result();
                for(auto &t:result)if(!t.error.isEmpty()){hint->setText(t.error);return;}
                chart->traces=result;chart->bands=names;chart->db=log;chart->difference=false;
                focusLine->clear();for(auto &t:result)focusLine->addItem(t.name);
                plotUpdate();chartBox->show();hint->setText("移动曲线光标定位影像，移动影像光标定位当前剖面的最近采样点");
            });
            w->setFuture(QtConcurrent::run([items,s=sources,x=dx,y=dy,log]{
                QVector<Trace> out;for(auto &m:items)out<<sampleLine(m,s,x,y,log);return out;
            }));
            return;
        }
        auto w=new QFutureWatcher<Frame>(this);
        connect(w,&QFutureWatcher<Frame>::finished,this,[=]{
            w->deleteLater();if(token!=epoch)return;
            auto f=w->result();hint->clear();
            if(!f.error.isEmpty()){hint->setText(f.error);return;}
            QStringList rows;for(auto &m:items)for(auto n:names)rows<<m.name+" · "+n;
            if(items.size()==1){display(f,log,false,0,rows);return;}
            QDialog dialog(this);dialog.setWindowTitle("多 ROI 统计 · 各区独立计算共同有效样本");
            auto layout=new QVBoxLayout(&dialog);
            QStringList headers={"区域及波段","总数","有效","有效 %","均值","标准差","共同有效","共同均值","相对 A 均值差","RMSE"};
            auto table=new QTableWidget(rows.size(),headers.size());table->setHorizontalHeaderLabels(headers);
            table->setEditTriggers(QAbstractItemView::NoEditTriggers);
            layout->addWidget(new QLabel(log?"单位 dB":"单位 线性功率"));layout->addWidget(table);
            for(int i=0;i<rows.size();++i){
                table->setItem(i,0,new QTableWidgetItem(rows[i]));
                for(int j=0;j<f.data[i].size();++j)table->setItem(i,j+1,new QTableWidgetItem(numeric(f.data[i][j])));
            }
            table->resizeColumnsToContents();
            present(dialog,layout,{},[&](QTextStream& out){
                out<<"unit,"<<headers.join(',')<<'\n';
                for(int i=0;i<rows.size();++i){out<<(log?"dB":"linear")<<','<<quoted(rows[i]);for(auto x:f.data[i])out<<','<<numeric(x);out<<'\n';}
            });
        });
        w->setFuture(QtConcurrent::run([items,s=sources,log]{
            Frame result;
            for(auto &m:items){
                auto r=m.bounds();auto f=loadFrame(s,r,r.size());
                if(!f.error.isEmpty()||items.size()==1)return f;
                int n=f.data.first().size();
                QVector<Moments> all(s.size()),common(s.size());QVector<double> sq(s.size());
                for(int j=0;j<n;++j){
                    bool valid=true;
                    for(int i=0;i<s.size();++i){
                        double &x=f.data[i][j];x=quantity(x,log);
                        if(std::isfinite(x))all[i].add(x);else valid=false;
                    }
                    if(valid)for(int i=0;i<s.size();++i){
                        double v=f.data[i][j],d=v-f.data[0][j];common[i].add(v);sq[i]+=d*d;
                    }
                }
                for(int i=0;i<s.size();++i){
                    auto a=all[i],c=common[i];
                    result.data<<QVector<double>{double(n),double(a.count),100.*a.count/n,a.count?a.mean:NAN,a.count?std::sqrt(a.m2/a.count):NAN,
                        double(c.count),c.count?c.mean:NAN,c.count?c.mean-common.first().mean:NAN,c.count?std::sqrt(sq[i]/c.count):NAN};
                }
            }
            return result;
        }));
    }
    void submit(QVector<QPoint> pts,bool area){
        int id=serial+1;
        Mark m{QString(area?"ROI %1":"剖面 %1").arg(id),id==1?QColor("#ffd400"):id==2?QColor("#00ffb3"):lineColor(id),area,true,pts};
        if(!m.error().isEmpty()){hint->setText(m.error());return;}
        ++serial;marks<<m;sync(marks.size()-1);analyzeSet({m});
    }
