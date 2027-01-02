#ifndef REGISTRATIONDIALOG_H
#define REGISTRATIONDIALOG_H

#include <QDialog>
#include "domain/params/RegistrationParams.h"

class QLineEdit;
class QLabel;

class RegistrationDialog : public QDialog
{
    Q_OBJECT
public:
    explicit RegistrationDialog(QWidget* parent = nullptr);

    void setParams(const RegistrationParams& p);
    RegistrationParams params() const;

private:
    bool refreshProduct(bool master);
    RegistrationParams mMetaHolder;
    QLineEdit *mMasterPath, *mSlavePath, *mDemPath, *mOutputDir, *mOutputPrefix;
    QLabel *mMasterMeta, *mSlaveMeta;
};

#endif
