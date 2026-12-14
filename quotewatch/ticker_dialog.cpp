// SPDX-License-Identifier: LGPL-3.0-or-later
#include "ticker_dialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

TickerDialog::TickerDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Add ticker"));
    setModal(true);
    resize(380, 260);

    symbolEdit_ = new QLineEdit(this);
    symbolEdit_->setPlaceholderText(QStringLiteral("AAPL, PETR4.SA, BTC-USD, ^GSPC"));
    symbolEdit_->setMaxLength(20);
    symbolEdit_->setAccessibleName(QStringLiteral("Ticker symbol"));
    auto* validator = new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("[A-Za-z0-9.^=\\-]{0,20}")), symbolEdit_);
    symbolEdit_->setValidator(validator);

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setPlaceholderText(QStringLiteral("Optional display name"));
    nameEdit_->setMaxLength(120);
    nameEdit_->setAccessibleName(QStringLiteral("Display name"));

    noteEdit_ = new QPlainTextEdit(this);
    noteEdit_->setPlaceholderText(QStringLiteral("Optional note"));
    noteEdit_->setMaximumHeight(80);
    noteEdit_->setAccessibleName(QStringLiteral("Note"));

    enabledCheck_ = new QCheckBox(QStringLiteral("Enabled (collect quotes)"), this);
    enabledCheck_->setChecked(true);

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("&Symbol:"), symbolEdit_);
    form->addRow(QStringLiteral("&Name:"), nameEdit_);
    form->addRow(QStringLiteral("&Note:"), noteEdit_);
    form->addRow(QString(), enabledCheck_);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &TickerDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);
}

void TickerDialog::setTicker(const Ticker& ticker)
{
    symbolEdit_->setText(ticker.symbol);
    nameEdit_->setText(ticker.name);
    noteEdit_->setPlainText(ticker.note);
    enabledCheck_->setChecked(ticker.enabled);
}

void TickerDialog::setEditMode(bool edit)
{
    setWindowTitle(edit ? QStringLiteral("Edit ticker") : QStringLiteral("Add ticker"));
}

QString TickerDialog::symbol() const
{
    return normalizeSymbol(symbolEdit_->text());
}

QString TickerDialog::name() const
{
    return nameEdit_->text().trimmed();
}

QString TickerDialog::note() const
{
    return noteEdit_->toPlainText().trimmed();
}

bool TickerDialog::enabled() const
{
    return enabledCheck_->isChecked();
}

void TickerDialog::accept()
{
    const QString normalized = symbol();
    symbolEdit_->setText(normalized);
    if (!isValidSymbol(normalized)) {
        QMessageBox::warning(
            this, QStringLiteral("Invalid ticker"),
            QStringLiteral("Enter a valid ticker symbol, for example AAPL, PETR4.SA, "
                           "BTC-USD or ^GSPC."));
        symbolEdit_->setFocus();
        return;
    }
    QDialog::accept();
}
