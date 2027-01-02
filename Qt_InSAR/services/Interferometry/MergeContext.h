#pragma once
#include "domain/QsarProduct.h"
#include "products/ProductDirectory.h"
#include <QVector>
class ISarProduct;

namespace ifg {
struct BandPair { QsarBand master, slave; };
// Borrowed for the synchronous merge only. The caller owns the output transaction.
struct MergeContext {
    QsarProduct &product;
    const ProductMetadata &slave;
    ISarProduct *master;
    const QVector<BandPair> &pairs;
    productdir::Run &transaction;
    int succeeded;
};
}
