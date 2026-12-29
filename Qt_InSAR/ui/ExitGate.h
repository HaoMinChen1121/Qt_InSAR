#pragma once
#include <QVariant>
#include <QWidget>
#include <QTimer>
#include <QCloseEvent>
#include <functional>
namespace insar {
inline bool canClose(QWidget* w,QCloseEvent* event,std::function<void()> start,std::function<bool()> pending){
    if(!w->property("exitStarted").toBool()){
        w->setProperty("exitStarted",true);
        w->setWindowTitle(QStringLiteral("正在退出，等待后台任务结束…"));
        w->setEnabled(false);
        start();
    }
    if(!pending())return true;
    event->ignore();
    if(!w->property("exitPolling").toBool()){
        w->setProperty("exitPolling",true);
        auto timer=new QTimer(w);
        QObject::connect(timer,&QTimer::timeout,w,[w,pending,timer]{
            if(pending())return;
            timer->stop();
            w->close();
        });
        timer->start(80);
    }
    return false;
}
}
