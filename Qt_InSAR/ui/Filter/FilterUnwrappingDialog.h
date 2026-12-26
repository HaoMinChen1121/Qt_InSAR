#ifndef FILTERUNWRAPPINGDIALOG_H
#define FILTERUNWRAPPINGDIALOG_H

#include <QDialog>
#include "domain/params/FilterParams.h"
#include "domain/params/UnwrappingParams.h"

class QComboBox;
class QDoubleSpinBox;
class QSpinBox;
class QCheckBox;
class QLineEdit;

class FilterUnwrappingDialog : public QDialog
{
    Q_OBJECT
public:
    explicit FilterUnwrappingDialog(QWidget* parent = nullptr);

    void setFilterParams(const FilterParams& p);
    FilterParams filterParams() const;

    void setUnwrappingParams(const UnwrappingParams& p);
    UnwrappingParams unwrappingParams() const;

private:
    QDoubleSpinBox* looks;
    QCheckBox *mcf,*diagnostics;
    FilterParams filter;
    UnwrappingParams params;
    QDoubleSpinBox *coherence,*concentration;
    QSpinBox* minimum;
    QLineEdit *mask,*output;
};
#endif
