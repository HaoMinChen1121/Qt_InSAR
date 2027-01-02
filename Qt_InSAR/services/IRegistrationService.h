#ifndef IREGISTRATIONSERVICE_H
#define IREGISTRATIONSERVICE_H

#include "services/IProcessingService.h"
#include "domain/params/RegistrationParams.h"

class IRegistrationService : public IProcessingService
{
    Q_OBJECT
public:
    explicit IRegistrationService(QObject* parent = nullptr) : IProcessingService(parent) {}

signals:
    void orbitSelected(QString path,QString summary);
public:
    virtual void setParams(const RegistrationParams& params) = 0;
    virtual RegistrationParams params() const = 0;
};

#endif // IREGISTRATIONSERVICE_H
