#pragma once
#include "io/Archive/ZipTiffExtractor.h"
#include <cpl_vsi.h>
#include <QDir>
#include <QDebug>
#include <memory>
#include <map>

// Sentinel-1 GRD measurement TIFF: XML describes geometry, never byte layout.
namespace grd {
inline bool indexStrips(const QString &archive, const QString &entry, uint64_t length, TiffHeaderInfo &info) {
    const QString path = "/vsizip/{" + QDir::fromNativeSeparators(archive) + "}/" + entry;
    std::unique_ptr<VSILFILE, decltype(&VSIFCloseL)> f(VSIFOpenL(path.toUtf8(), "rb"), VSIFCloseL);
    if (!f || length < 8)
        return false;
    auto read = [&](uint64_t off, unsigned char *p, size_t n) {
        return off <= length && n <= length - off && VSIFSeekL(f.get(), off, SEEK_SET) == 0 &&
               VSIFReadL(p, 1, n, f.get()) == n;
    };
    unsigned char head[8];
    if (!read(0, head, 8) || head[0] != head[1] || (head[0] != 'I' && head[0] != 'M'))
        return false;
    const bool le = head[0] == 'I';
    auto get = [le](const unsigned char *p, int size = 4) {
        uint32_t v = 0;
        for (int i = 0; i < size; ++i)
            v = (v << 8) | p[le ? size - 1 - i : i];
        return v;
    };
    if (get(head + 2, 2) != 42)
        return false;
    uint64_t pos = get(head + 4);
    unsigned char count[2];
    if (pos < 8 || !read(pos, count, 2))
        return false;
    int n = int(get(count, 2));
    QVector<unsigned char> table(n * 12);
    if (!n || !read(pos + 2, table.data(), table.size()))
        return false;
    std::map<int, uint32_t> values;
    struct Field {
        int key, size;
        uint32_t count, off;
    };
    QVector<Field> arrays;
    for (int i = 0; i < n; i++) {
        const auto *p = table.constData() + 12 * i;
        int k = int(get(p, 2)), type = int(get(p + 2, 2));
        if (k != 256 && k != 257 && k != 258 && k != 259 && k != 266 && k != 273 && k != 277 && k != 278 &&
            k != 279 && k != 317 && k != 339)
            continue;
        if ((type != 3 && type != 4) || values.count(k))
            return false;
        int bytes = type == 3 ? 2 : 4;
        uint32_t num = get(p + 4);
        if (!num || num > 1000000)
            return false;
        values[k] = get(p + 8, bytes);
        if (k == 273 || k == 279) {
            arrays.append(Field{k, bytes, num, get(p + 8)});
        } else if (num != 1)
            return false;
    }
    if (values[256] != uint32_t(info.width) || values[257] != uint32_t(info.height) || info.width <= 0 ||
        info.width > 1000000 || info.height <= 0 || info.height > 1000000 || values[258] != 16 ||
        arrays.size() != 2)
        return false;
    for (int k : {259, 266, 277, 317, 339})
        if (values.count(k) && values[k] != 1)
            return false;
    const uint32_t rows = values.count(278) ? values[278] : uint32_t(info.height);
    if (!rows)
        return false;
    info.rowsPerStrip = int(qMin(rows, uint32_t(info.height)));
    info.bytesPerRow = uint32_t(info.width) * 2;
    info.bitsPerSample = 16;
    info.sampleFormat = 1;
    info.samplesPerPixel = 1;
    info.littleEndian = le;
    const int strips = 1 + (info.height - 1) / info.rowsPerStrip;
    std::sort(arrays.begin(), arrays.end(), [](Field a, Field b) { return a.off < b.off; });
    for (auto field : arrays) {
        if (field.count != uint32_t(strips))
            return false;
        auto &v = field.key == 273 ? info.stripOffsets : info.stripByteCounts;
        v.resize(strips);
        int size = field.size;
        if (strips * size <= 4) {
            for (int i = 0; i < strips; i++)
                v[i] = (field.off >> (le ? i * size * 8 : (4 - (i + 1) * size) * 8)) &
                       (size == 2 ? 0xffffu : 0xffffffffu);
        } else {
            QVector<unsigned char> bytes(strips * size);
            if (!read(field.off, bytes.data(), bytes.size()))
                return false;
            for (int i = 0; i < strips; i++)
                v[i] = get(bytes.constData() + i * size, size);
        }
    }
    uint64_t end = 8;
    for (int i = 0; i < strips; i++) {
        auto off = info.stripOffsets[i], size = info.stripByteCounts[i];
        int lines = qMin(info.rowsPerStrip, info.height - i * info.rowsPerStrip);
        if (off < end || off > length || size > length - off || size != uint64_t(lines) * info.bytesPerRow)
            return false;
        end = off + size;
    }
    info.firstStripOffset = uint32_t(info.stripOffsets.first());
    qInfo() << "[GRD]" << entry << info.width << info.height << "firstStripOffset" << info.firstStripOffset
            << "rowsPerStrip" << info.rowsPerStrip << "strips" << strips << (le ? "LE" : "BE");
    return true;
}
} // namespace grd
