#ifndef REGISTRATIONSERVICEIMPL_H
#define REGISTRATIONSERVICEIMPL_H

#include "services/IRegistrationService.h"
#include <memory>
#include <atomic>
#include <vector>

class RegistrationServiceImpl : public IRegistrationService
{
    Q_OBJECT
public:
    explicit RegistrationServiceImpl(QObject* parent = nullptr);

    void setParams(const RegistrationParams& params) override;
    RegistrationParams params() const override;
    void execute() override;
    void cancel() override;
    bool isRunning() const override;

private:
    RegistrationParams mParams;
    std::atomic_bool mRunning{false}, mCancelled{false};

};

#endif // REGISTRATIONSERVICEIMPL_H
