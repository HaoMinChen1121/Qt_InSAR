#ifndef INTERFEROGRAMSERVICEIMPL_H
#define INTERFEROGRAMSERVICEIMPL_H

#include "services/IInterferogramService.h"
#include <atomic>

namespace ifg { struct MergeContext; }

class InterferogramServiceImpl : public IInterferogramService
{
    Q_OBJECT
public:
    explicit InterferogramServiceImpl(QObject* parent = nullptr);
    void setParams(const InterferogramParams& params) override;
    InterferogramParams params() const override;
    void execute() override;
    void cancel() override;
    bool isRunning() const override;

private:
    void mergeLegacy(const ifg::MergeContext &);
    InterferogramParams mParams;
    std::atomic_bool mRunning{false};
    std::atomic_bool mCancelled{false};
};

#endif // INTERFEROGRAMSERVICEIMPL_H
