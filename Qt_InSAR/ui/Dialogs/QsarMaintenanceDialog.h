#pragma once
#include "products/QsarMaintenance.h"
#include <QInputDialog>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QPushButton>
#include <QSaveFile>

namespace qsarCatalog {
inline bool showMaintenance(QWidget* parent,QStringList files,bool migrate){
    if(files.isEmpty()){QMessageBox::information(parent,"成果库","请先选择一项或多项成果");return false;}
    QString from,to;
    if(migrate){
        from=QInputDialog::getText(parent,"迁移引用","原目录绝对路径（允许原磁盘已离线）").trimmed();
        if(from.isEmpty())return false;
        if(!QDir::isAbsolutePath(from)){
            QMessageBox::warning(parent,"路径修复","请输入原目录的完整绝对路径");return false;
        }
        to=QFileDialog::getExistingDirectory(parent,"选择迁移后对应的根目录");
        if(to.isEmpty())return false;
    }
    auto token=std::make_shared<std::atomic_bool>(false);
    QProgressDialog progress("正在核对清单与文件…","取消",0,0,parent);
    progress.setWindowTitle(migrate?"生成迁移预览":"完整性检查");
    progress.setAutoClose(false);progress.setMinimumDuration(0);
    QFutureWatcher<QVector<Repair>> watcher;
    QObject::connect(&watcher,&QFutureWatcher<QVector<Repair>>::finished,&progress,&QDialog::accept);
    QObject::connect(&progress,&QProgressDialog::canceled,&progress,[token]{token->store(true);});
    watcher.setFuture(QtConcurrent::run([files,from,to,token,migrate]{
        QVector<Repair> results;
        qint64 retained=0;
        for(const auto& path:files){
            if(token->load())break;
            auto item=analyze(path,from,to,token);
            if(migrate&&!item.changes.isEmpty()&&item.issues.isEmpty()){
                retained+=item.original.size();
                if(retained>64*1024*1024)item.issues<<"超过本批清单缓存上限，请减少选择数量";
            }
            if(!migrate||item.changes.isEmpty()||!item.issues.isEmpty()){
                item.original.clear();item.updated=QJsonObject();
            }
            results.append(item);
        }
        return results;
    }));
    if(progress.exec()!=QDialog::Accepted||token->load()){token->store(true);return false;}
    auto results=watcher.result();
    QStringList lines;
    int eligible=0,issues=0;
    for(const auto& item:results){
        lines<<""<<item.path;
        if(!item.issues.isEmpty()){++issues;lines<<(migrate?"跳过此清单":"需核查");}
        else if(migrate&&!item.changes.isEmpty()){++eligible;lines<<"待更新";}
        else lines<<(migrate?"未匹配原目录":"本轮检查未发现异常");
        lines+=item.issues;lines+=item.changes;
    }
    lines.prepend(QString("选择 %1 项，需核查 %2 项").arg(results.size()).arg(issues));
    if(migrate)lines.prepend(QString("拟更新 %1 份清单。每份单独备份并写入，原始数据不移动。").arg(eligible));
    else lines.prepend("检查首波段九点可读性、声明尺寸、GRD 类型、来源和报告。仅对带摘要的地形主文件进行全文件 SHA-256 校验。");
    QDialog dlg(parent);dlg.resize(850,520);dlg.setWindowTitle(migrate?"路径修复预览":"成果完整性报告");
    auto layout=new QVBoxLayout(&dlg);
    auto text=new QPlainTextEdit; text->setReadOnly(true);text->setPlainText(lines.join("\n"));layout->addWidget(text);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Close);layout->addWidget(buttons);
    auto save=buttons->addButton("导出报告",QDialogButtonBox::ActionRole);
    QObject::connect(save,&QPushButton::clicked,&dlg,[&]{
        auto file=QFileDialog::getSaveFileName(&dlg,"导出报告","qsar_check.txt","文本 (*.txt)");
        if(file.isEmpty())return;
        if(!file.endsWith(".txt",Qt::CaseInsensitive))file+=".txt";
        QSaveFile out(file);auto bytes=text->toPlainText().toUtf8();
        if(!out.open(QIODevice::WriteOnly)||out.write(bytes)!=bytes.size()||!out.commit())
            QMessageBox::warning(&dlg,"报告","保存失败");
    });
    bool refresh=false;
    if(eligible){
        auto apply=buttons->addButton("备份并应用",QDialogButtonBox::ActionRole);
        QObject::connect(apply,&QPushButton::clicked,&dlg,[&,apply]{
            if(QMessageBox::question(&dlg,"确认修改",QString("将更新 %1 份 QSAR，备份保存在各自原目录。继续吗？").arg(eligible),
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            apply->setEnabled(false);refresh=true;
            for(const auto& item:results)if(!item.changes.isEmpty()&&item.issues.isEmpty())
                text->appendPlainText(item.path+"  "+commitRepair(item));
        });
    }
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    dlg.exec();return refresh;
}
}
