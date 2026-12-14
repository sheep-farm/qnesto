// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QDialog>

class QCheckBox;
class QLineEdit;
class QPlainTextEdit;

class TickerDialog : public QDialog {
    Q_OBJECT
public:
    explicit TickerDialog(QWidget* parent = nullptr);

    void setTicker(const Ticker& ticker);
    void setEditMode(bool edit);
    QString symbol() const;
    QString name() const;
    QString note() const;
    bool enabled() const;

protected:
    void accept() override;

private:
    QLineEdit* symbolEdit_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QPlainTextEdit* noteEdit_ = nullptr;
    QCheckBox* enabledCheck_ = nullptr;
};
