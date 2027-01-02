#pragma once
// ALOS/PALSAR L1.1. CEOS binary record lengths and I/Q components are
// big-endian. Offsets below are zero-based (JAXA Image File Descriptor).
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtEndian>
#include <atomic>
#include <cpl_vsi.h>
#include <cstring>
#include <functional>
#include <gdal_priv.h>
#include <memory>
#include <stdexcept>
#include <vector>

namespace alos {
struct Scene {
  QString id, level, mode, direction, leader;
  int width = 0, height = 0;
  QMap<QString, QString> images;
};

namespace ceos {
inline void require(bool ok, const QString &message) {
  if (!ok)
    throw std::runtime_error(message.toUtf8().constData());
}
struct File {
  std::unique_ptr<VSILFILE, decltype(&VSIFCloseL)> handle;
  explicit File(const QString &name)
      : handle(VSIFOpenL(name.toUtf8().constData(), "rb"), VSIFCloseL) {
    require(bool(handle), "无法打开 CEOS 成员 " + name);
  }
  QByteArray read(int bytes) {
    QByteArray buf(bytes, Qt::Uninitialized);
    require(VSIFReadL(buf.data(), 1, bytes, handle.get()) == size_t(bytes),
            "CEOS 记录不完整，请核对 ZIP 字节数及校验值");
    return buf;
  }
};
inline int number(const QByteArray &buf, int start, int count,
                  bool optional = false) {
  auto part = buf.mid(start, count).trimmed();
  if (optional && part.isEmpty())
    return 0;
  bool ok = false;
  int value = part.toInt(&ok);
  require(ok && value >= 0,
          QString("CEOS 描述记录第 %1 字节数值无效").arg(start + 1));
  return value;
}
struct Layout {
  int width, height, stride, prefix;
};
inline Layout layout(File &f) {
  const QByteArray buf = f.read(720);
  require(qFromBigEndian<quint32>(buf.constData() + 8) == 720,
          "初代 PALSAR IMG 描述记录长度应为 720 字节");
  require(number(buf, 216, 4) == 32 && number(buf, 220, 4) == 2 &&
              number(buf, 224, 4) == 8,
          "仅支持 ALOS-1 L1.1 大端 Float32 I/Q 数据，不支持原始回波或检测影像");
  const int lines = number(buf, 236, 8), stride = number(buf, 186, 6);
  const int data = number(buf, 280, 8), tail = number(buf, 288, 4, true);
  const int prefix = stride - tail - data;
  const int declared = number(buf, 276, 4, true);
  // Some CEOS descriptors exclude the 12-byte common record header.
  require(prefix == 412 &&
              (!declared || declared == prefix || declared + 12 == prefix) &&
              data > 0 && data % 8 == 0 && lines > 0 && lines <= 1000000 &&
              number(buf, 272, 2, true) <= 1,
          "IMG 行前缀、记录长度或采样数与初代 PALSAR L1.1 不符");
  const int records = number(buf, 180, 6, true);
  require(!records || records == lines, "IMG 行数与记录总数不一致");
  return {data / 8, lines, stride, prefix};
}
inline void checkLine(const char *src, const Layout &l, int y) {
  require(qFromBigEndian<quint32>(src + 8) == quint32(l.stride),
          QString("IMG 第 %1 行记录长度错误").arg(y + 1));
}
inline void cancelled(const std::atomic_bool *stop) {
  if (stop && stop->load())
    throw std::runtime_error("已取消 ALOS-1 导入");
}
} // namespace ceos

inline Scene inspect(const QString &zip) {
  const QFileInfo file(zip);
  ceos::require(file.isFile() &&
                    file.suffix().compare("zip", Qt::CaseInsensitive) == 0,
                "请选择初代 ALOS PALSAR L1.1 ZIP");
  const QString root =
      "/vsizip/{" + QDir::fromNativeSeparators(file.absoluteFilePath()) + "}";
  std::unique_ptr<VSIDIR, decltype(&VSICloseDir)> dir(
      VSIOpenDir(root.toUtf8().constData(), -1, nullptr), VSICloseDir);
  ceos::require(bool(dir), "无法读取 ZIP 目录，请检查文件是否完整");
  Scene scene;
  const QRegularExpression rx(
      "^(LED|IMG-([HV]{2}))-(ALPSRP[0-9]{9})-H1[.]1__([AD])(?:[.]DAT)?$",
      QRegularExpression::CaseInsensitiveOption);
  QString group;
  int count = 0;
  while (auto e = VSIGetNextDirEntry(dir.get())) {
    ceos::require(++count <= 4096, "ZIP 成员过多，请每景单独导入");
    QString path = QString::fromUtf8(e->pszName);
    if (path.startsWith("__MACOSX/") || path.endsWith('/'))
      continue;
    ceos::require(!path.startsWith('/') && !path.contains('\\') &&
                      !path.split('/').contains(".."),
                  "ZIP 内部路径无效");
    QString name = path.section('/', -1);
    auto m = rx.match(name);
    if (!m.hasMatch()) {
      ceos::require(!name.startsWith("IMG-", Qt::CaseInsensitive),
                    "只支持初代 ALOS-1 PALSAR 精细模式 L1.1，无法识别 " + name);
      continue;
    }
    QString base = path.left(path.size() - name.size()) +
                   name.mid(m.capturedStart(3)).toUpper();
    ceos::require(group.isEmpty() || group == base,
                  "请勿混合不同目录、景或产品版本");
    group = base;
    scene.id = m.captured(3).toUpper();
    scene.level = "1.1";
    scene.direction =
        m.captured(4).toUpper() == "A" ? "ASCENDING" : "DESCENDING";
    auto pol = m.captured(2).toUpper();
    const QString full = root + "/" + path;
    if (pol.isEmpty()) {
      ceos::require(scene.leader.isEmpty(), "重复的 LED 文件");
      scene.leader = full;
    } else {
      ceos::require(!scene.images.contains(pol), "重复的 IMG 极化 " + pol);
      scene.images.insert(pol, full);
    }
  }
  ceos::require(
      !scene.leader.isEmpty() && !scene.images.isEmpty(),
      "缺少配套 LED 和 IMG，请下载初代 ALPSRP…-H1.1__A 或 D 原始 ZIP");
  ceos::require(scene.images.contains("HH") &&
                    (scene.images.size() == 1 ||
                     (scene.images.size() == 2 && scene.images.contains("HV"))),
                "当前支持 HH 或 HH+HV");
  scene.mode = scene.images.size() == 2 ? "FBD" : "FBS";
  ceos::File leader(scene.leader);
  const auto h = leader.read(12);
  ceos::require(qFromBigEndian<quint32>(h.constData() + 8) == 720,
                "LED 描述记录长度无效");
  for (const auto &path : scene.images) {
    ceos::File f(path);
    const auto layout = ceos::layout(f);
    VSIStatBufL st;
    ceos::require(VSIStatL(path.toUtf8().constData(), &st) == 0 &&
                      qint64(st.st_size) ==
                          720 + qint64(layout.height) * layout.stride,
                  "IMG 长度与描述记录不符 " + path);
    ceos::checkLine(f.read(12).constData(), layout, 0);
    ceos::require(!scene.width || (scene.width == layout.width &&
                                   scene.height == layout.height),
                  "不同极化的 IMG 行列数不一致");
    scene.width = layout.width;
    scene.height = layout.height;
  }
  return scene;
}

// Decode in sequential stripes to avoid backward seeks through DEFLATE.
// No synthetic affine transform: native columns = range, rows = azimuth.
inline QMap<QString, QString> cache(const Scene &s, const QString &outputDir,
                                    std::function<void(int)> progress = {},
                                    std::atomic_bool *stop = nullptr) {
  ceos::cancelled(stop);
  QDir out(outputDir);
  ceos::require(!outputDir.isEmpty() && out.mkpath(".") && !s.images.isEmpty(),
                "请指定可写的 ALOS 缓存目录");
  QTemporaryDir stage(out.absoluteFilePath("ceos_XXXXXX"));
  ceos::require(stage.isValid(), "无法创建 ALOS 临时目录");
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  ceos::require(driver != nullptr, "缺少 GDAL GTiff 驱动");
  QMap<QString, QString> result;
  int done = 0, last = -1;
  for (auto it = s.images.cbegin(); it != s.images.cend(); ++it) {
    const QString name = "ALOS1_" + s.id + "_" + it.key() + "_slc.tif";
    QString temp = stage.filePath(name), final = out.absoluteFilePath(name);
    ceos::require(!QFileInfo::exists(final),
                  "文件已存在，请使用新的输出目录 " + final);
    ceos::File input(it.value());
    const auto l = ceos::layout(input);
    ceos::require(l.width == s.width && l.height == s.height, "源 IMG 已更改");
    char tile[] = "TILED=YES", big[] = "BIGTIFF=IF_SAFER",
         bx[] = "BLOCKXSIZE=256", by[] = "BLOCKYSIZE=128";
    char *opts[] = {tile, big, bx, by, nullptr};
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
        driver->Create(temp.toUtf8().constData(), l.width, l.height, 1,
                       GDT_CFloat32, opts),
        GDALClose);
    ceos::require(bool(ds), "无法创建复数 TIFF");
    ds->SetMetadataItem("SENSOR", "ALOS-1 PALSAR");
    ds->SetMetadataItem("SCENE_ID", s.id.toLatin1().constData());
    ds->SetMetadataItem("POLARIZATION", it.key().toLatin1().constData());
    ds->SetMetadataItem("COORDINATE_DOMAIN", "radar");
    auto band = ds->GetRasterBand(1);
    const int batch = qMin(128, 8388608 / l.stride);
    std::vector<float> iq(size_t(batch) * l.width * 2);
    for (int y = 0; y < l.height; y += batch) {
      ceos::cancelled(stop);
      const int n = qMin(batch, l.height - y);
      const QByteArray raw = input.read(n * l.stride);
      for (int r = 0; r < n; ++r) {
        const char *line = raw.constData() + r * l.stride;
        ceos::checkLine(line, l, y + r);
        float *dst = iq.data() + 2 * l.width * r;
        std::memcpy(dst, line + l.prefix, l.width * 8);
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        GDALSwapWords(dst, 4, 2 * l.width, 4);
#endif
      }
      ceos::require(band->RasterIO(GF_Write, 0, y, l.width, n, iq.data(),
                                   l.width, n, GDT_CFloat32, 0, 0,
                                   nullptr) == CE_None,
                    "写入复数影像失败，请检查磁盘空间");
      int pct = 99 * (done * l.height + y + n) / (s.images.size() * l.height);
      if (progress && pct != last)
        progress(last = pct);
    }
    CPLErrorReset();
    ds->FlushCache();
    ds.reset();
    ceos::require(CPLGetLastErrorType() < CE_Failure, "保存 ALOS 缓存失败");
    result[it.key()] = final;
    ++done;
  }
  ceos::cancelled(stop);
  QStringList moved;
  for (const auto &dst : result) {
    if (!QFile::rename(stage.filePath(QFileInfo(dst).fileName()), dst)) {
      for (const auto &file : moved)
        QFile::remove(file);
      throw std::runtime_error("无法发布 ALOS 影像缓存");
    }
    moved << dst;
  }
  if (progress)
    progress(100);
  return result;
}
} // namespace alos
