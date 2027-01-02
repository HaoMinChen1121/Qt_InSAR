#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QStringList>
#include <QVector>
#include <stdexcept>

namespace parameters {
inline QJsonArray box(QRect r) {
    return {r.x(), r.y(), r.width(), r.height()};
}
inline QRect region(QJsonValue value) {
    const auto a = value.toArray();
    if (a.size() != 4) return {};
    for (int i = 0; i < 4; ++i) {
        auto n = a.at(i).toInt(-1);
        if (n < (i < 2 ? 0 : 1) || n >= 100000000) return {};
    }
    return QRect(a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt());
}
inline QString referenceText(const QJsonObject &v) {
    if (v.contains("reference")) return v["reference"].toString().trimmed();
    auto r = region(v["roi"]);
    if (!r.isValid()) return {};
    return QString("%1 %2 %3 %4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}
struct NisarReference {
  QString mode = "input";
  int label = 0;
  QVector<QRect> boxes;
  explicit NisarReference(QString text) {
    auto require = [](bool ok, const QString &message) {
      if (!ok) throw std::runtime_error(("HDF5: " + message).toStdString());
    };
    text = text.simplified().toLower();
    if (text.isEmpty())
      return;
    if (text == "auto" || text == "all") {
      mode = text;
      return;
    }
    auto number = [&](QString s) {
      bool ok = false;
      int n = s.toInt(&ok);
      require(ok && n >= 0 && n < 100000000, "参考区参数须为非负整数");
      return n;
    };
    if (text.startsWith("cc ")) {
      mode = "cc";
      label = number(text.mid(3));
      require(label > 0 && label < 65535,
                      "连通域编号须在 1–65534 之间");
      return;
    }
    for (auto box : text.split(';')) {
      auto parts = box.simplified().split(' ');
      require(
          (parts.size() == 2 || parts.size() == 4) && boxes.size() < 64,
          "参考区请输入列 行 [宽 高]，多个区域用英文分号分隔，最多64区");
      QRect b(number(parts[0]), number(parts[1]),
              parts.size() == 4 ? number(parts[2]) : 1,
              parts.size() == 4 ? number(parts[3]) : 1);
      require(b.isValid(), "参考区宽高须大于零");
      boxes << b;
    }
    mode = boxes.size() > 1                 ? "union"
           : boxes[0].size() == QSize(1, 1) ? "point"
                                            : "rectangle";
  }
};
} // namespace parameters
