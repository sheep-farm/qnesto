// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QDialog>

class QuoteService;
class ComparisonChart;
class QComboBox;
class QCheckBox;
class QLabel;
class QListWidget;

class ComparisonDialog : public QDialog {
    Q_OBJECT
public:
    explicit ComparisonDialog(QuoteService* service, QWidget* parent = nullptr);

private slots:
    void refreshChart();

private:
    QuoteService* service_ = nullptr;
    QListWidget* tickerList_ = nullptr;
    QComboBox* rangeBox_ = nullptr;
    QCheckBox* adjustedCheck_ = nullptr;
    QCheckBox* logCheck_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    ComparisonChart* chart_ = nullptr;
};
