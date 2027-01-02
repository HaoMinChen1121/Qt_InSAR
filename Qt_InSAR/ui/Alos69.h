#pragma once
#include <QString>
class QWidget;
class QTreeWidget;
namespace alosui {
QString open(QWidget *, bool);
bool metadata(QTreeWidget *, QString);
} // namespace alosui
