V6.5.2.8 独立资源候选包。VS2022 工程使用 QtRcc 引入 insar.qrc 一次，已有动作仅调用 setIcon，图标无效时保留原图。未修改应用。
打开 preview.html 选图。mapping.csv 为已生成映射，missing.txt 列出缺失项。
qmake 工程在 .pro 中 include(相对路径/insar.pri)，重新运行 qmake。
CMake 工程启用 AUTORCC，将 insar.qrc 加入目标并链接 Qt5::Svg 与 Qt5::Widgets。
在 QApplication 创建后于 GUI 线程使用，保留已有 QAction 的连接。
#include "InsarIcon.h"
profileAction->setIcon(insarIcon(QStringLiteral(":/insar/los/chart-line.svg")));
queryAction->setIcon(insarIcon(QStringLiteral(":/insar/los/map-pin.svg")));
部署时附带 licenses 与 mapping.csv。检查 Windows 100%、125%、150%、200% 缩放和禁用状态。
