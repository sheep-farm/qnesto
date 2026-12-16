// SPDX-License-Identifier: LGPL-3.0-or-later
#include "hayashi_widget.h"

#include "hay_client.h"
#include "load_directive.h"
#include "quote_service.h"

#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QTextStream>
#include <QVBoxLayout>

HayashiWidget::HayashiWidget(QuoteService* service, QWidget* parent)
    : QWidget(parent), service_(service), client_(new HayClient(this))
{
    setObjectName(QStringLiteral("hayashiWidget"));
    setProperty("hayashiPage", true);
    setMinimumSize(760, 440);
    setAccessibleName(QStringLiteral("Hayashi"));

    runButton_ = new QPushButton(QStringLiteral("Run"), this);
    runButton_->setToolTip(QStringLiteral("Run script (Ctrl+Enter or F5)"));
    runButton_->setAccessibleName(QStringLiteral("Run Hayashi script"));
    auto* resetButton = new QPushButton(QStringLiteral("Reset session"), this);
    auto* openButton = new QPushButton(QStringLiteral("Open\u2026"), this);
    auto* saveButton = new QPushButton(QStringLiteral("Save\u2026"), this);
    statusLabel_ = new QLabel(this);
    statusLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    statusLabel_->setText(HayClient::isAvailable()
                              ? QStringLiteral("Ready")
                              : QStringLiteral("hay-server not found in PATH"));

    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(6);
    toolbar->addWidget(runButton_);
    toolbar->addWidget(resetButton);
    toolbar->addWidget(openButton);
    toolbar->addWidget(saveButton);
    toolbar->addSpacing(10);
    toolbar->addWidget(statusLabel_, 1);

    const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    editor_ = new QPlainTextEdit(this);
    editor_->setFont(mono);
    editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
    editor_->setPlaceholderText(QStringLiteral(
        "Hayashi script. Use @LOAD(AAPL) or @LOAD([SPY,SQQQ], wide=true, fields=[adj_close])"));
    editor_->setAccessibleName(QStringLiteral("Hayashi script editor"));
    editor_->setPlainText(QStringLiteral(
        "// @LOAD reads stored daily candles from the quote database (read-only).\n"
        "// df = @LOAD(AAPL)\n"
        "// let df = @LOAD(AAPL, start=2015-01-01, fields=[date, adj_close, volume])\n"
        "// panel = @LOAD([SPY, SQQQ], wide=true, fields=[adj_close])\n"
        "// print(df)\n"));

    output_ = new QPlainTextEdit(this);
    output_->setFont(mono);
    output_->setReadOnly(true);
    output_->setLineWrapMode(QPlainTextEdit::NoWrap);
    output_->setPlaceholderText(QStringLiteral("Output appears here"));
    output_->setAccessibleName(QStringLiteral("Hayashi output"));

    auto* editorPane = new QWidget(this);
    auto* editorLayout = new QVBoxLayout(editorPane);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(2);
    auto* editorTitle = new QLabel(QStringLiteral("Script"), editorPane);
    editorLayout->addWidget(editorTitle);
    editorLayout->addWidget(editor_, 1);

    auto* outputPane = new QWidget(this);
    auto* outputLayout = new QVBoxLayout(outputPane);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    outputLayout->setSpacing(2);
    auto* outputTitle = new QLabel(QStringLiteral("Output"), outputPane);
    outputLayout->addWidget(outputTitle);
    outputLayout->addWidget(output_, 1);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(editorPane);
    splitter->addWidget(outputPane);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({520, 480});
    splitter->setChildrenCollapsible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 6);
    layout->setSpacing(8);
    layout->addLayout(toolbar);
    layout->addWidget(splitter, 1);

    connect(runButton_, &QPushButton::clicked, this, &HayashiWidget::runScript);
    connect(resetButton, &QPushButton::clicked, this, &HayashiWidget::resetSession);
    connect(openButton, &QPushButton::clicked, this, &HayashiWidget::openScript);
    connect(saveButton, &QPushButton::clicked, this, &HayashiWidget::saveScript);

    auto* runShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Return")), this);
    runShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(runShortcut, &QShortcut::activated, this, &HayashiWidget::runScript);
    auto* f5Shortcut = new QShortcut(QKeySequence(Qt::Key_F5), this);
    f5Shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(f5Shortcut, &QShortcut::activated, this, &HayashiWidget::runScript);
}

HayashiWidget::~HayashiWidget()
{
    if (client_) client_->stop();
}

void HayashiWidget::appendOutput(const QString& text)
{
    if (text.isEmpty()) return;
    if (!output_->toPlainText().isEmpty() &&
        !output_->toPlainText().endsWith(QLatin1Char('\n')))
        output_->appendPlainText(QString());
    output_->appendPlainText(text);
    QTextCursor cursor = output_->textCursor();
    cursor.movePosition(QTextCursor::End);
    output_->setTextCursor(cursor);
    output_->ensureCursorVisible();
}

void HayashiWidget::setStatus(const QString& text, bool error)
{
    statusLabel_->setStyleSheet(error ? QStringLiteral("color: #e05252;")
                                      : QStringLiteral("color: palette(mid);"));
    statusLabel_->setText(text);
}

void HayashiWidget::runScript()
{
    if (running_ || !service_) return;
    const HayashiLoadResult processed =
        preprocessHayashiLoads(editor_->toPlainText(), service_);
    if (!processed.ok) {
        appendOutput(QStringLiteral("Error: %1").arg(processed.error));
        setStatus(processed.error, true);
        return;
    }
    if (!client_->isReady() && !client_->start()) {
        const QString error = client_->startError().isEmpty()
                                  ? QStringLiteral("hay-server could not be started")
                                  : client_->startError();
        appendOutput(QStringLiteral("Error: %1").arg(error));
        setStatus(error, true);
        return;
    }
    running_ = true;
    runButton_->setEnabled(false);
    setStatus(QStringLiteral("Running\u2026"));
    const QStringList info = processed.info;
    const QVector<HayashiAppendSpec> appends = processed.appends;
    client_->execute(processed.script, processed.inputs, processed.outputs,
                     [this, info, appends](const QJsonObject& result,
                                           const QString& error) {
                         finishRun(result, error, info, appends);
                     });
}

void HayashiWidget::finishRun(const QJsonObject& result, const QString& error,
                              const QStringList& info,
                              const QVector<HayashiAppendSpec>& appends)
{
    running_ = false;
    runButton_->setEnabled(true);
    if (!error.isEmpty()) {
        appendOutput(QStringLiteral("Error: %1").arg(error));
        setStatus(error, true);
        return;
    }
    QStringList blocks;
    for (const QString& line : info)
        blocks << QStringLiteral("[quotewatch] %1").arg(line);
    const QString output = result.value(QStringLiteral("output")).toString();
    if (!output.isEmpty()) blocks << output;
    const QString stderrText = result.value(QStringLiteral("stderr")).toString();
    if (!stderrText.isEmpty()) blocks << stderrText;
    const QString scriptError = result.value(QStringLiteral("error")).toString();
    if (!scriptError.isEmpty())
        blocks << QStringLiteral("Error: %1").arg(scriptError);
    bool appendFailed = false;
    if (scriptError.isEmpty() && !appends.isEmpty() && service_) {
        const QJsonObject produced = result.value(QStringLiteral("outputs")).toObject();
        for (const HayashiAppendSpec& spec : appends) {
            if (!produced.contains(spec.variable)) {
                blocks << QStringLiteral(
                    "[store] @APPEND %1: output variable was not produced")
                              .arg(spec.ticker);
                appendFailed = true;
                continue;
            }
            const QJsonObject envelope =
                produced.value(spec.variable).toObject();
            int inserted = 0;
            int skippedRows = 0;
            QString appendError;
            if (!service_->appendScriptDataFrame(envelope, spec.ticker,
                                                 spec.interval, spec.source,
                                                 &inserted, &skippedRows,
                                                 &appendError)) {
                blocks << QStringLiteral("[store] @APPEND %1 %2 failed: %3")
                              .arg(spec.ticker, spec.interval, appendError);
                appendFailed = true;
            } else {
                blocks << QStringLiteral("[store] @APPEND %1 %2: %3 inserted, %4 skipped")
                              .arg(spec.ticker, spec.interval)
                              .arg(inserted)
                              .arg(skippedRows);
            }
        }
    }
    if (blocks.isEmpty())
        blocks << QStringLiteral("(script finished with no output)");
    appendOutput(blocks.join(QLatin1Char('\n')));
    if (!scriptError.isEmpty() || appendFailed) {
        setStatus(QStringLiteral("Error"), true);
    } else {
        setStatus(QStringLiteral("OK \u00b7 %1")
                      .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
    }
}

void HayashiWidget::resetSession()
{
    if (client_->isReady()) {
        client_->resetSession();
        appendOutput(QStringLiteral("[session reset]"));
        setStatus(QStringLiteral("Session reset"));
    } else {
        setStatus(QStringLiteral("No active Hayashi session"));
    }
}

void HayashiWidget::openScript()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open Hayashi script"), QFileInfo(scriptPath_).absolutePath(),
        QStringLiteral("Hayashi scripts (*.hay);;All files (*)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("Open script"), file.errorString());
        return;
    }
    editor_->setPlainText(QString::fromUtf8(file.readAll()));
    scriptPath_ = path;
    setStatus(QStringLiteral("Opened %1").arg(QFileInfo(path).fileName()));
}

void HayashiWidget::saveScript()
{
    QString path = scriptPath_;
    if (path.isEmpty()) {
        path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Save Hayashi script"), QString(),
            QStringLiteral("Hayashi scripts (*.hay);;All files (*)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QLatin1String(".hay"))) path += QStringLiteral(".hay");
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("Save script"), file.errorString());
        return;
    }
    file.write(editor_->toPlainText().toUtf8());
    file.close();
    scriptPath_ = path;
    setStatus(QStringLiteral("Saved %1").arg(QFileInfo(path).fileName()));
}
