// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>

class QPlainTextEdit;
class QLabel;
class QPushButton;
class QuoteService;
class HayClient;

class HayashiWidget : public QWidget {
    Q_OBJECT
public:
    explicit HayashiWidget(QuoteService* service, QWidget* parent = nullptr);
    ~HayashiWidget() override;

private slots:
    void runScript();
    void resetSession();
    void openScript();
    void saveScript();

private:
    void finishRun(const QJsonObject& result, const QString& error,
                   const QStringList& info);
    void appendOutput(const QString& text);
    void setStatus(const QString& text, bool error = false);

    QuoteService* service_ = nullptr;
    HayClient* client_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    QPushButton* runButton_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QString scriptPath_;
    bool running_ = false;
};
