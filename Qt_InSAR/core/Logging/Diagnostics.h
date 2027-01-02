#pragma once
#include "core/Utilities/Version.h"
#include <QtCore>
#include <gdal_priv.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
inline void enableDiagnostics(int argc,char** argv)
{
    bool enabled=qEnvironmentVariableIntValue("INSAR_CONSOLE")==1;
    for(int i=1;i<argc;++i){
        if(!std::strcmp(argv[i],"--console"))enabled=true;
        if(!std::strcmp(argv[i],"--no-console"))enabled=false;
    }
    if(!enabled)return;
    if(!GetConsoleCP()&&!AttachConsole(ATTACH_PARENT_PROCESS)&&!AllocConsole())return;
    FILE* stream=nullptr;

    if(freopen_s(&stream,"CONOUT$","w",stderr))return;
    freopen_s(&stream,"CONOUT$","w",stdout);
    qInstallMessageHandler([](QtMsgType type,const QMessageLogContext& ctx,const QString& text){
        const auto line=qFormatLogMessage(type,ctx,text)+QStringLiteral("\r\n");
        auto chars=reinterpret_cast<LPCWSTR>(line.utf16());
        DWORD n=0;
        WriteConsoleW(GetStdHandle(STD_ERROR_HANDLE),chars,DWORD(line.size()),&n,nullptr);
        if(IsDebuggerPresent())OutputDebugStringW(chars);
    });
    qInfo()<<"Qt_InSAR" << INSAR_VERSION << "Qt runtime" << qVersion()
           << "Qt headers" << QT_VERSION_STR << "GDAL" << GDALVersionInfo("RELEASE_NAME");
    for(auto name:{L"Qt5Core.dll",L"Qt5Widgets.dll",L"qgis_core.dll",L"qgis_gui.dll",L"SARibbonBar.dll"}){
        auto module=GetModuleHandleW(name);
        wchar_t file[32768];
        if(module){
            auto len=GetModuleFileNameW(module,file,32768);
            if(len && len<32768)qInfo().noquote()<<QString::fromWCharArray(file,int(len));
        }
    }
}
#endif

