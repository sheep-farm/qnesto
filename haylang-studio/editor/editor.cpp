// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QIODevice>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QObject>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <QTableWidget>
#include <QTextEdit>
#include <QTreeWidget>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QSyntaxHighlighter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextStream>
#include <QUrl>
#include <QVector>
#include <QVBoxLayout>
#include <QWidget>
#include <QMap>
#include <memory>
#include <string>
#include <utility>
#include <iostream>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "hay_dap_client.h"
#include "../common/data_chart.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_shell.h"

using qnesto::sdk::Connection;
using qnesto::sdk::HostContext;
using qnesto::sdk::MessageEvent;
using qnesto::sdk::Subscriber;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::MenuAction;

namespace hl {
constexpr char kEditorCommands[] = "editor.commands";
constexpr char kEditorSaved[] = "editor.saved";
constexpr char kEditorSource[] = "editor.source";
constexpr char kDocumentsFocus[] = "documents.focus";
constexpr char kDocumentsEvents[] = "documents.events";
}

// ===========================================================================
// Highlighter
// ===========================================================================

class HayashiHighlighter : public QSyntaxHighlighter {
public:
    explicit HayashiHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
        applyTheme(QApplication::palette());
    }

    void applyTheme(const QPalette& palette) {
        const bool dark = palette.color(QPalette::Base).lightness() < 128;
        const QColor keyword = dark ? QColor("#7aa2f7") : QColor("#1d4ed8");
        const QColor macro = dark ? QColor("#bb9af7") : QColor("#7e22ce");
        const QColor comment = dark ? QColor("#6b7280") : QColor("#6e7781");
        const QColor string = dark ? QColor("#9ece6a") : QColor("#15803d");
        const QColor number = dark ? QColor("#e0af68") : QColor("#b45309");
        rules_.clear();

        Rule rule;
        rule.pattern = QRegularExpression(QStringLiteral(
            "\\b(load|save|sample|keep|drop|reg|ols|ivreg|2sls|gmm|"
            "logit|probit|arma|arima|let|print|plot|summary|test)\\b"));
        rule.format.setForeground(keyword);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral(
            "@(?:[A-Za-z_][A-Za-z0-9_]*|\\[[A-Za-z_][A-Za-z0-9_]*\\])"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(macro);
        rule.format.setFontWeight(QFont::Bold);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("#[^\\n]*"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(comment);
        rule.format.setFontItalic(true);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\"[^\"]*\""));
        rule.format = QTextCharFormat();
        rule.format.setForeground(string);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\\b[0-9]+(\\.[0-9]+)?\\b"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(number);
        rules_.append(rule);
        rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        for (const auto& rule : rules_) {
            auto it = rule.pattern.globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(0), match.capturedLength(0), rule.format);
            }
        }
        // Reserve a small inline gap before a quoted hex color so the
        // painted swatch never covers the preceding character.
        static const QRegularExpression colorString(QStringLiteral(
            "\"#(?:[0-9A-Fa-f]{3}|[0-9A-Fa-f]{4}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})\""));
        auto colors = colorString.globalMatch(text);
        while (colors.hasNext()) {
            const auto match = colors.next();
            const int start = match.capturedStart(0);
            if (start <= 0) continue;
            if (text.at(start - 1).isSpace()) continue;
            QTextCharFormat gap;
            gap.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            gap.setFontLetterSpacing(10);
            setFormat(start - 1, 1, gap);
        }
    }

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    QVector<Rule> rules_;
};

// ===========================================================================
// CodeEditor: QPlainTextEdit + line-number gutter + current-line mark
// ===========================================================================

class CodeEditor : public QPlainTextEdit {
public:
    explicit CodeEditor(QWidget* parent = nullptr);

    int gutterWidth() const;
    void paintGutter(QPaintEvent* event, QWidget* area);

    void toggleBreakpoint(int line);
    QList<int> breakpoints() const { return breakpoints_.values(); }
    void setDebugLine(int line);
    void clearDebugLine();
    QSet<int> breakpointSet() const { return breakpoints_; }
    void setBreakpoints(const QSet<int>& points);
    std::function<void()> onBreakpointsChanged;

protected:
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void updateGutterWidth();
    void updateGutter(const QRect& rect, int dy);
    void markCurrentLine();

    class GutterArea* gutter_;
    QSet<int> breakpoints_;
    int debugLine_ = -1;
};

class GutterArea : public QWidget {
public:
    explicit GutterArea(CodeEditor* editor)
        : QWidget(editor), editor_(editor) {
        setFixedWidth(editor->gutterWidth());
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        editor_->paintGutter(event, this);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (!editor_ || event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        const int line = editor_->cursorForPosition(
            QPoint(0, event->pos().y())).blockNumber() + 1;
        editor_->toggleBreakpoint(line);
    }

private:
    CodeEditor* editor_;
};

CodeEditor::CodeEditor(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setFrameStyle(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);

    gutter_ = new GutterArea(this);

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this] { updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this,
            [this](const QRect& rect, int dy) { updateGutter(rect, dy); });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            [this] { markCurrentLine(); });

    updateGutterWidth();
    markCurrentLine();
}

int CodeEditor::gutterWidth() const {
    int digits = 1;
    for (int max = qMax(1, blockCount()); max >= 10; max /= 10)
        ++digits;
    return 32 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void CodeEditor::paintGutter(QPaintEvent* event, QWidget* area) {
    QPainter painter(area);
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    painter.fillRect(event->rect(), dark ? QColor("#1a1b26") : QColor("#eef0f3"));

    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    const int current = textCursor().blockNumber();
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const int n = block.blockNumber();
            const bool stopped = (n + 1 == debugLine_);
            painter.setPen(stopped ? (dark ? QColor("#3fb950") : QColor("#1a7f37"))
                                   : (n == current ? (dark ? QColor("#c0caf5") : QColor("#1f2328"))
                                                   : (dark ? QColor("#4b5263") : QColor("#8a8f98"))));
            painter.drawText(0, top, area->width() - 7, fontMetrics().height(),
                             Qt::AlignRight, QString::number(n + 1));
            const qreal midY = top + fontMetrics().height() / 2.0;
            if (breakpoints_.contains(n + 1)) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#f85149"));
                painter.drawEllipse(QPointF(7, midY), 4, 4);
            }
            if (stopped) {
                // Green "you are here" arrow, mirroring the editor marker.
                QPolygonF arrow;
                arrow << QPointF(13, midY - 4.5) << QPointF(13, midY + 4.5)
                      << QPointF(21, midY);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#3fb950"));
                painter.drawPolygon(arrow);
            }
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
    }
}

void CodeEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        markCurrentLine();
        if (gutter_) gutter_->update();
        viewport()->update();
    }
}

void CodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect cr = contentsRect();
    gutter_->setGeometry(cr.left(), cr.top(), gutterWidth(), cr.height());
}

void CodeEditor::paintEvent(QPaintEvent* event) {
    QPlainTextEdit::paintEvent(event);
    static const QRegularExpression quoted(QStringLiteral("\"([^\"]*)\""));
    static const QRegularExpression hex(
        QStringLiteral("^#(?:[0-9A-Fa-f]{3}|[0-9A-Fa-f]{4}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})$"));
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRect viewportRect = viewport()->rect();
    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid() && top <= viewportRect.bottom()) {
        const int bottom = top + qRound(blockBoundingRect(block).height());
        if (block.isVisible() && bottom >= viewportRect.top()) {
            const QString text = block.text();
            auto it = quoted.globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                const QString colorText = match.captured(1);
                if (!hex.match(colorText).hasMatch()) continue;
                const QColor color(colorText);
                if (!color.isValid()) continue;
                QTextCursor cursor(block);
                cursor.setPosition(block.position() + match.capturedStart(0));
                const QRect rect = cursorRect(cursor);
                const int spaceWidth = fontMetrics().horizontalAdvance(QLatin1Char(' '));
                const int side = std::clamp(spaceWidth - 3, 5, 6);
                const int x = rect.left() - side - 2;
                const int y = rect.top() + (rect.height() - side) / 2;
                const QRectF swatch(x, y, side, side);
                if (x < 0 || !viewportRect.contains(swatch.toRect())) continue;
                const bool dark =
                    palette().color(QPalette::Base).lightness() < 128;
                painter.setPen(QPen(dark ? QColor(255, 255, 255, 90)
                                         : QColor(0, 0, 0, 70), 1));
                painter.setBrush(color);
                painter.drawRoundedRect(swatch, 1.5, 1.5);
            }
        }
        block = block.next();
        top = bottom;
    }
}

void CodeEditor::updateGutterWidth() {
    setViewportMargins(gutterWidth(), 0, 0, 0);
    gutter_->setFixedWidth(gutterWidth());
}

void CodeEditor::updateGutter(const QRect& rect, int dy) {
    if (dy)
        gutter_->scroll(0, dy);
    else
        gutter_->update(0, rect.y(), gutter_->width(), rect.height());
    if (rect.contains(viewport()->rect()))
        updateGutterWidth();
}

void CodeEditor::toggleBreakpoint(int line) {
    if (line <= 0) return;
    if (breakpoints_.contains(line)) breakpoints_.remove(line);
    else breakpoints_.insert(line);
    if (gutter_) gutter_->update();
    if (onBreakpointsChanged) onBreakpointsChanged();
}

void CodeEditor::setBreakpoints(const QSet<int>& points) {
    breakpoints_ = points;
    if (gutter_) gutter_->update();
}

void CodeEditor::setDebugLine(int line) {
    debugLine_ = line;
    if (line > 0) {
        QTextCursor cursor(document()->findBlockByNumber(line - 1));
        setTextCursor(cursor);
        centerCursor();
    }
    markCurrentLine();
}

void CodeEditor::clearDebugLine() {
    debugLine_ = -1;
    markCurrentLine();
}

void CodeEditor::markCurrentLine() {
    QList<QTextEdit::ExtraSelection> selections;
    QTextEdit::ExtraSelection line;
    line.format.setBackground(palette().color(QPalette::Base).lightness() < 128
                                  ? QColor("#24283b") : QColor("#eef2ff"));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    selections.append(line);
    if (debugLine_ > 0) {
        QTextEdit::ExtraSelection stopped;
        stopped.format.setBackground(QColor(250, 204, 21, 80));
        stopped.format.setProperty(QTextFormat::FullWidthSelection, true);
        stopped.cursor = QTextCursor(document()->findBlockByNumber(debugLine_ - 1));
        stopped.cursor.clearSelection();
        selections.append(stopped);
    }
    setExtraSelections(selections);
}

// ===========================================================================
// Path relay
// ===========================================================================

class PathRelay : public Subscriber {
public:
    using Fn = std::function<void(const QString&)>;
    explicit PathRelay(Fn fn) : fn_(std::move(fn)) {}

    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value())
            return;
        try {
            fn_(QString::fromStdString(std::any_cast<std::string>(payload)));
        } catch (const std::bad_any_cast&) {
        }
    }

private:
    Fn fn_;
};

// ===========================================================================
// EditorWidget: a pure editor view
// ===========================================================================

class EditorWidget : public QWidget {
public:
    explicit EditorWidget(HostContext* host, const QString& path = {},
                          const QString& initialText = {})
        : host_(host), current_file_(path) {
        setProperty("hayEditor", true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        editor_ = new CodeEditor(this);
        layout->addWidget(editor_);

        highlighter_ = new HayashiHighlighter(editor_->document());
        editor_->onBreakpointsChanged = [this]() {
            const QString key = breakpointKey();
            if (!key.isEmpty()) breakpointStore()[key] = editor_->breakpointSet();
            if (onBreakpointsChanged) onBreakpointsChanged();
        };

        if (host_ && host_->shell()) {
            auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
            if (tabs) {
                QObject::connect(tabs, &QTabWidget::currentChanged, this,
                                 [this, tabs](int) {
                    if (tabs->currentWidget() != this) return;
                    // Another center pane may be the active one; only the
                    // focused pane publishes the current document.
                    if (!host_ || !host_->shell() ||
                        host_->shell()->center() != tabs)
                        return;
                    if (!host_ || !host_->shell()) return;
                    host_->ensure_channel("app.open")
                        ->set_content(current_file_.toStdString());
                });
            }
        }

        // Dirty tracking: append " *" on edit
        QObject::connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
            publishSource();
            if (host_ && host_->shell()) {
                auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
                if (tabs) {
                    int idx = tabs->indexOf(this);
                    if (idx >= 0) {
                        QString t = tabs->tabText(idx);
                        if (!t.endsWith(" *"))
                            tabs->setTabText(idx, t + " *");
                    }
                }
            }
        });

        // Edit intents: execute on this view if active (current tab)
        if (host) {
            command_connection_ = host->bus()->subscribe(
                hl::kEditorCommands,
                std::make_shared<PathRelay>([this](const QString& payload) {
                    if (!host_ || !host_->shell()) return;
                    auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
                    if (!tabs || tabs->currentWidget() != this) return;
                    const std::string cmd = qnesto::shell::field(payload.toStdString(), "cmd");
                    if (cmd == "undo") editor_->undo();
                    else if (cmd == "redo") editor_->redo();
                    else if (cmd == "cut") editor_->cut();
                    else if (cmd == "copy") editor_->copy();
                    else if (cmd == "paste") editor_->paste();
                    else if (cmd == "select_all") editor_->selectAll();
                    else if (cmd == "save") { saveDocument(); }
                    else if (cmd == "save_as") {
                        saveDocumentAs(QString::fromStdString(
                            qnesto::shell::field(payload.toStdString(), "path")));
                    }
                    else if (cmd == "close") {
                        if (host_ && host_->shell()) {
                            auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                            if (t) {
                                int idx = t->indexOf(this);
                                if (idx >= 0) {
                                    t->removeTab(idx);
                                    delete this;
                                }
                            }
                        }
                    }
                    else if (cmd == "new") {
                        // Create new editor tab (handled by active editor)
                        if (host_ && host_->shell()) {
                            auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                            if (t) {
                                auto* e = new EditorWidget(host_);
                                t->addTab(e, "Untitled");
                                t->setCurrentWidget(e);
                            }
                        }
                    }
                }));
        }

        if (host_ && host_->shell()) {
            host_->shell()->setWorkspaceState(
                this, QJsonObject{{QStringLiteral("type"), QStringLiteral("editor.file")},
                                  {QStringLiteral("path"), current_file_}});
            host_->shell()->setWorkspaceStateCapture(this, [this]() {
                QJsonObject state{{QStringLiteral("type"), QStringLiteral("editor.file")},
                                  {QStringLiteral("path"), current_file_}};
                if (current_file_.isEmpty())
                    state[QStringLiteral("text")] = editor_->toPlainText();
                return state;
            });
        }

        if (!current_file_.isEmpty()) {
            load(current_file_);
            const QString key = breakpointKey();
            if (!key.isEmpty())
                editor_->setBreakpoints(breakpointStore().value(key));
        } else if (!initialText.isEmpty()) {
            editor_->setPlainText(initialText);
            publishSource();
        }
    }

    QString documentPath() const { return current_file_; }
    QString breakpointKey() const {
        return current_file_.isEmpty()
                   ? QString()
                   : QFileInfo(current_file_).absoluteFilePath();
    }
    static QHash<QString, QSet<int>>& breakpointStore() {
        static QHash<QString, QSet<int>> store;
        return store;
    }
    QList<int> breakpoints() const { return editor_->breakpoints(); }
    int currentLine() const { return editor_->textCursor().blockNumber() + 1; }
    void toggleBreakpoint(int line) { editor_->toggleBreakpoint(line); }
    void setDebugLine(int line) { editor_->setDebugLine(line); }
    void clearDebugLine() { editor_->clearDebugLine(); }
    bool saveDocument();
    bool saveDocumentAs(const QString& target = QString());
    std::function<void()> onBreakpointsChanged;

protected:
    void changeEvent(QEvent* event) override {
        QWidget::changeEvent(event);
        if (event && event->type() == QEvent::PaletteChange) {
            if (highlighter_) highlighter_->applyTheme(editor_->palette());
            if (editor_) editor_->update();
        }
    }

private:
    void load(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (host_ && host_->shell())
                host_->shell()->window()->statusBar()->showMessage(
                    QObject::tr("could not open %1").arg(path));
            return;
        }
        QTextStream in(&file);
        const QString content = in.readAll();
        const QSignalBlocker blocker(editor_);
        current_file_ = path;
        editor_->setPlainText(content);
        publishSource();
        if (host_ && host_->shell())
            host_->shell()->window()->statusBar()->showMessage(
                QObject::tr("%1 · %2 lines").arg(path).arg(
                    editor_->document()->blockCount()));
    }

    void publishSource() {
        if (!host_)
            return;
        const QByteArray encoded = QUrl::toPercentEncoding(editor_->toPlainText().toUtf8());
        host_->ensure_channel(hl::kEditorSource)
            ->set_content(std::string("file=") + url_of(current_file_) +
                          " text=" + encoded.constData());
    }

    static std::string url_of(const QString& path) {
        if (path.isEmpty())
            return "none";
        return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded).toStdString();
    }

    HostContext* host_;
    QString current_file_;
    CodeEditor* editor_;
    HayashiHighlighter* highlighter_;
    Connection command_connection_;
};

bool EditorWidget::saveDocument() {
    if (current_file_.isEmpty()) return saveDocumentAs();
    QFile file(current_file_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream(&file) << editor_->toPlainText();
    if (host_) host_->ensure_channel("app.open")->set_content(current_file_.toStdString());
    if (host_ && host_->shell()) {
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        if (tabs) {
            const int idx = tabs->indexOf(this);
            if (idx >= 0) {
                QString text = tabs->tabText(idx);
                if (text.endsWith(" *")) tabs->setTabText(idx, text.left(text.length() - 2));
            }
        }
    }
    return true;
}

bool EditorWidget::saveDocumentAs(const QString& target) {
    QString path = target;
    if (path.isEmpty() && host_ && host_->shell()) {
        path = QFileDialog::getSaveFileName(host_->shell()->window(), "Save As",
                                            current_file_, "All Files (*)");
    }
    if (path.isEmpty()) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream(&file) << editor_->toPlainText();
    current_file_ = path;
    const QString key = breakpointKey();
    if (!key.isEmpty()) breakpointStore()[key] = editor_->breakpointSet();
    if (host_) host_->ensure_channel("app.open")->set_content(current_file_.toStdString());
    if (host_ && host_->shell()) {
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        if (tabs) {
            const int idx = tabs->indexOf(this);
            if (idx >= 0) tabs->setTabText(idx, QFileInfo(path).fileName());
        }
    }
    return true;
}

// ===========================================================================
// The plugin
// ===========================================================================

#ifndef Q_MOC_RUN
namespace {

// Desktop icon lookup with an explicit fallback theme. The active theme on
// Omarchy (Yaru) has no debug artwork, while Breeze ships the canonical
// freedesktop debug-step-* names.
QIcon desktopIcon(const QString& name) {
    const QIcon themeIcon = QIcon::fromTheme(name);
    if (!themeIcon.isNull()) return themeIcon;
    static const QStringList themes = {
        QStringLiteral("breeze-dark"), QStringLiteral("breeze"),
        QStringLiteral("Papirus-Dark"), QStringLiteral("Papirus")};
    static const QStringList sizes = {
        QStringLiteral("16"), QStringLiteral("22"),
        QStringLiteral("24"), QStringLiteral("32")};
    for (const QString& root : QIcon::themeSearchPaths()) {
        for (const QString& theme : themes) {
            for (const QString& size : sizes) {
                const QString base = root + QLatin1Char('/') + theme +
                                     QStringLiteral("/actions/") + size +
                                     QLatin1Char('/') + name;
                if (QFileInfo::exists(base + QStringLiteral(".svg")))
                    return QIcon(base + QStringLiteral(".svg"));
                if (QFileInfo::exists(base + QStringLiteral(".png")))
                    return QIcon(base + QStringLiteral(".png"));
            }
        }
    }
    return {};
}

struct EditorFileController {
    HostContext* host = nullptr;

    QNESTO_MENU("FILE/NEW", "&New", "Ctrl+N", 0)
    void newFile() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* e = new EditorWidget(host);
        tabs->addTab(e, "Untitled");
        tabs->setCurrentWidget(e);
    }

    QNESTO_MENU("FILE/OPEN", "&Open...", "Ctrl+O", 1)
    void openFile() {
        if (!host || !host->shell()) return;
        QString path = QFileDialog::getOpenFileName(
            host->shell()->window(), "Open File", QString(),
            "Hayashi scripts (*.hay *.mhay);;All Files (*);;Text Files (*.txt *.md *.cpp *.h *.py *.json)");
        if (path.isEmpty()) return;
        host->ensure_channel("app.open")->set_content(path.toStdString());
    }

    QPlainTextEdit* activeEditor() {
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (auto* edit = qobject_cast<QPlainTextEdit*>(current)) return edit;
        if (current) return current->findChild<QPlainTextEdit*>();
        return nullptr;
    }

    QNESTO_MENU("FILE/SAVE", "&Save", "Ctrl+S", 2, false, false, false)
    void saveFile() {
        if (host) host->ensure_channel("editor.commands")->set_content(std::string("cmd=save"));
    }

    QNESTO_MENU("FILE/SAVE_AS", "Save &As...", "Ctrl+Shift+S", 3, false, false, false)
    void saveAsFile() {
        if (host) host->ensure_channel("editor.commands")->set_content(std::string("cmd=save_as"));
    }

    // Edit menu (owned by this plugin)
    QNESTO_MENU("EDIT/undo", "&Undo", "Ctrl+Z", 0, false, false, false)
    void undo() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->undo();
    }

    QNESTO_MENU("EDIT/redo", "&Redo", "Ctrl+Y", 1, false, false, false)
    void redo() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->redo();
    }

    QNESTO_MENU("EDIT/cut", "Cu&t", "Ctrl+X", 2, true, false, false)
    void cut() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->cut();
    }

    QNESTO_MENU("EDIT/copy", "&Copy", "Ctrl+C", 3, false, false, false)
    void copy() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->copy();
    }

    QNESTO_MENU("EDIT/paste", "&Paste", "Ctrl+V", 4, false, false, false)
    void paste() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->paste();
    }

    QNESTO_MENU("EDIT/find", "&Find...", "Ctrl+F", 5, true, false, false)
    void find() { /* placeholder */ }

    QNESTO_MENU("EDIT/replace", "&Replace...", "Ctrl+H", 6, false, false, false)
    void replace() { /* placeholder */ }

    QNESTO_MENU("EDIT/preferences", "Prefere&nces", "", 7, true)
    void preferences() { /* placeholder */ }

#if !QNESTO_HAS_REFLECTION
    void registerStatic(HostContext* host) {
        auto& registry = host->shell()->menuRegistry();
        auto& daemons = host->shell()->daemonRegistry();
        (void)daemons;
#include "editor.catalog.inc"
    }
#endif
    // ----------------------------------------------------------- debugger
    QPointer<HayDapClient> dap_;
    QPointer<EditorWidget> debugEditor_;
    QPointer<QWidget> debugPage_;
    QPointer<QLabel> debugStatus_;
    QPointer<QTreeWidget> debugVariables_;
    QPointer<QLineEdit> debugExpression_;
    QPointer<QPushButton> debugEvaluate_;
    QPointer<QLabel> debugResult_;
    QPointer<QPushButton> debugContinue_;
    QPointer<QPushButton> debugNext_;
    QPointer<QPushButton> debugStepIn_;
    QPointer<QPushButton> debugStepOut_;
    QPointer<QPushButton> debugStop_;
    QHash<int, QTreeWidgetItem*> debugVariableItems_;
    struct DataFrameView {
        QPointer<QWidget> page;
        QPointer<QTableWidget> table;
        QPointer<DataChartView> chart;
        QPointer<QLabel> status;
        QString displayTitle;
    };
    QHash<int, DataFrameView> dataViews_;
    QMetaObject::Connection debugEditorDestroyed_;
    QMetaObject::Connection debugPageDestroyed_;
    int debugFrame_ = -1;
    bool debugPaused_ = false;

    void shutdown() {
        if (debugPageDestroyed_) {
            QObject::disconnect(debugPageDestroyed_);
            debugPageDestroyed_ = {};
        }
        stopDebugSession();
        onStateChanged = nullptr;
    }

    EditorWidget* activeEditorWidget() {
        if (!host || !host->shell()) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (!current || !current->property("hayEditor").toBool()) return nullptr;
        return dynamic_cast<EditorWidget*>(current);
    }

    bool debugPanelAttached() const {
        if (!debugPage_ || !host || !host->shell()) return false;
        for (QTabWidget* tabs : host->shell()->window()->findChildren<QTabWidget*>())
            if (tabs->indexOf(debugPage_) >= 0) return true;
        return false;
    }

    void setDebugControls(bool paused) {
        if (debugContinue_) debugContinue_->setEnabled(paused && dap_);
        if (debugNext_) debugNext_->setEnabled(paused && dap_);
        if (debugStepIn_) debugStepIn_->setEnabled(paused && dap_);
        if (debugStepOut_) debugStepOut_->setEnabled(paused && dap_);
        if (debugStop_) debugStop_->setEnabled(dap_ != nullptr);
        if (debugExpression_) debugExpression_->setEnabled(paused);
        if (debugEvaluate_) debugEvaluate_->setEnabled(paused);
    }

    void setDebugStatus(const QString& text) {
        if (debugStatus_) debugStatus_->setText(text);
        if (onStateChanged) onStateChanged();
    }

    std::function<void()> onStateChanged;

    void ensureDebugPanel() {
        if (!host || !host->shell()) return;
        if (debugPage_) {
            // Closing the panel tab only detaches it; re-show the same page
            // so the widgets, output and variable item map stay valid.
            if (!debugPanelAttached())
                host->shell()->addRightWidget(debugPage_, "Debug", 1 | 2);
            return;
        }

        auto* page = new QWidget;
        page->setObjectName(QStringLiteral("hayDebugPage"));
        page->setProperty("qnestDebug", true);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        // The panel lives on the right side, so the controls use compact
        // labels split over two rows instead of one long toolbar.
        auto* header = new QVBoxLayout;
        header->setContentsMargins(6, 4, 6, 4);
        header->setSpacing(2);
        auto* status = new QLabel(QStringLiteral("Debug ready"), page);
        status->setObjectName(QStringLiteral("hayDebugStatus"));
        QFont statusFont = status->font();
        statusFont.setBold(true);
        status->setFont(statusFont);
        header->addWidget(status);

        auto* toolbar = new QHBoxLayout;
        toolbar->setSpacing(2);
        header->addLayout(toolbar);

        // Standard glyphs are drawn with the button text color so they stay
        // visible on the dark editor palette.
        auto colorizedIcon = [page](QStyle::StandardPixmap standard) {
            QPixmap pixmap = page->style()->standardIcon(standard)
                                 .pixmap(QSize(16, 16));
            QPainter painter(&pixmap);
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(pixmap.rect(),
                             page->palette().color(QPalette::ButtonText));
            painter.end();
            return QIcon(pixmap);
        };

        auto addIconButton = [&](const QString& iconName,
                                 QStyle::StandardPixmap fallback,
                                 const QString& name, const QString& tooltip,
                                 std::function<void()> action) {
            auto* button = new QPushButton(page);
            button->setFlat(true);
            QIcon icon = desktopIcon(iconName);
            if (icon.isNull()) icon = colorizedIcon(fallback);
            button->setIcon(icon);
            button->setIconSize(QSize(16, 16));
            button->setFixedSize(28, 24);
            button->setToolTip(tooltip);
            button->setAccessibleName(name);
            QObject::connect(button, &QPushButton::clicked, page,
                             [action]() { action(); });
            toolbar->addWidget(button);
            return button;
        };
        debugContinue_ = addIconButton(QStringLiteral("media-playback-start"),
                                       QStyle::SP_MediaPlay,
                                       QStringLiteral("Continue"),
                                       QStringLiteral("Continue (F5)"),
                                       [this]() { continueDebug(); });
        debugStop_ = addIconButton(QStringLiteral("media-playback-stop"),
                                   QStyle::SP_MediaStop,
                                   QStringLiteral("Stop"),
                                   QStringLiteral("Stop (Shift+F5)"),
                                   [this]() { stopDebugSession(); });
        toolbar->addSpacing(8);
        debugNext_ = addIconButton(QStringLiteral("debug-step-over"),
                                   QStyle::SP_ArrowRight,
                                   QStringLiteral("Step Over"),
                                   QStringLiteral("Step Over (F10)"),
                                   [this]() { stepDebug(&HayDapClient::next); });
        debugStepIn_ = addIconButton(QStringLiteral("debug-step-into"),
                                     QStyle::SP_ArrowDown,
                                     QStringLiteral("Step Into"),
                                     QStringLiteral("Step Into (Ctrl+F11)"),
                                     [this]() { stepDebug(&HayDapClient::stepIn); });
        debugStepOut_ = addIconButton(QStringLiteral("debug-step-out"),
                                      QStyle::SP_ArrowUp,
                                      QStringLiteral("Step Out"),
                                      QStringLiteral("Step Out (Shift+F11)"),
                                      [this]() { stepDebug(&HayDapClient::stepOut); });
        toolbar->addStretch();
        layout->addLayout(header);

        debugVariables_ = new QTreeWidget(page);
        debugVariables_->setObjectName(QStringLiteral("hayDebugVariables"));
        debugVariables_->setColumnCount(2);
        debugVariables_->setHeaderLabels({QStringLiteral("Variable"), QStringLiteral("Value")});
        debugVariables_->setRootIsDecorated(true);
        debugVariables_->setUniformRowHeights(true);
        debugVariables_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        debugVariables_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        debugVariables_->setContextMenuPolicy(Qt::CustomContextMenu);
        layout->addWidget(debugVariables_, 1);

        QObject::connect(debugVariables_, &QTreeWidget::customContextMenuRequested,
                         page, [this, page](const QPoint& pos) {
            QTreeWidgetItem* item = debugVariables_->itemAt(pos);
            if (!isDataFrameItem(item) || !dap_) return;
            const int reference = item->data(0, Qt::UserRole).toInt();
            const QString name = item->text(0);
            const QString summary = item->text(1);
            auto* menu = new QMenu(debugVariables_);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            QAction* tableAction =
                menu->addAction(QStringLiteral("View DataFrame..."));
            QAction* chartAction =
                menu->addAction(QStringLiteral("View Graph..."));
            QObject::connect(tableAction, &QAction::triggered, page,
                             [this, page, reference, name, summary]() {
                openDataFrameView(reference, name, summary, false);
            });
            QObject::connect(chartAction, &QAction::triggered, page,
                             [this, page, reference, name, summary]() {
                openDataFrameView(reference, name, summary, true);
            });
            menu->popup(debugVariables_->viewport()->mapToGlobal(pos));
        });
        QObject::connect(debugVariables_, &QTreeWidget::itemDoubleClicked, page,
                         [this](QTreeWidgetItem* item, int) {
            if (isDataFrameItem(item) && dap_) openDataFrameView(item);
        });

        auto* evaluateRow = new QHBoxLayout;
        evaluateRow->setContentsMargins(6, 4, 6, 4);
        debugExpression_ = new QLineEdit(page);
        debugExpression_->setObjectName(QStringLiteral("hayDebugExpression"));
        debugExpression_->setPlaceholderText(QStringLiteral("Evaluate expression"));
        auto* evaluateButton = new QPushButton(QStringLiteral("Evaluate"), page);
        evaluateButton->setObjectName(QStringLiteral("hayDebugEvaluate"));
        debugEvaluate_ = evaluateButton;
        evaluateRow->addWidget(debugExpression_, 1);
        evaluateRow->addWidget(evaluateButton);
        layout->addLayout(evaluateRow);
        debugResult_ = new QLabel(page);
        debugResult_->setObjectName(QStringLiteral("hayDebugResult"));
        debugResult_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        debugResult_->setWordWrap(true);
        debugResult_->setContentsMargins(6, 0, 6, 4);
        layout->addWidget(debugResult_);

        QObject::connect(debugVariables_, &QTreeWidget::itemExpanded, page,
                         [this](QTreeWidgetItem* item) {
            if (!item || !dap_) return;
            const int reference = item->data(0, Qt::UserRole).toInt();
            if (reference > 0 && !item->data(0, Qt::UserRole + 2).toBool())
                dap_->requestVariables(reference);
        });
        QObject::connect(evaluateButton, &QPushButton::clicked, page,
                         [this]() { evaluateDebugExpression(); });
        QObject::connect(debugExpression_, &QLineEdit::returnPressed, page,
                         [this]() { evaluateDebugExpression(); });
        debugPageDestroyed_ =
            QObject::connect(page, &QObject::destroyed, page, [this]() {
                // Window teardown: the menu registry (and its actions) may be
                // gone already, so never refresh menu state from here.
                debugPageDestroyed_ = {};
                onStateChanged = nullptr;
                debugPage_ = nullptr;
                debugStatus_ = nullptr;
                debugVariables_ = nullptr;
                debugExpression_ = nullptr;
                debugEvaluate_ = nullptr;
                debugResult_ = nullptr;
                debugContinue_ = nullptr;
                debugNext_ = nullptr;
                debugStepIn_ = nullptr;
                debugStepOut_ = nullptr;
                debugStop_ = nullptr;
                stopDebugSession();
            });

        debugPage_ = page;
        debugStatus_ = status;
        host->shell()->addRightWidget(page, "Debug", 1 | 2);
        setDebugControls(false);
    }

    void syncBreakpoints() {
        if (!dap_ || !debugEditor_) return;
        dap_->setBreakpoints(debugEditor_->documentPath(),
                             debugEditor_->breakpoints());
    }

    void editorDebugStart() {
        auto* editor = activeEditorWidget();
        if (!editor) return;
        if (dap_ && dap_->isRunning()) {
            if (debugEditor_ == editor) {
                if (!debugPaused_) return; // already running this document
                requestContinue();
                return;
            }
            stopDebugSession(); // a different document: restart the session
        }
        if (!editor->saveDocument()) return;
        stopDebugSession();
        ensureDebugPanel();
        if (!debugPage_) return;

        debugEditor_ = editor;
        debugFrame_ = -1;
        debugPaused_ = false;
        if (debugVariables_) debugVariables_->clear();
        if (debugResult_) debugResult_->clear();
        debugVariableItems_.clear();
        setDebugControls(false);
        setDebugStatus(QStringLiteral("Starting\u2026"));

        dap_ = new HayDapClient(debugPage_);
        editor->onBreakpointsChanged = [this]() { syncBreakpoints(); };

        // FILE/Close deletes the view without going through the tab-close
        // signal. Forget the session then, without touching the dying widget.
        debugEditorDestroyed_ = QObject::connect(
            editor, &QObject::destroyed, debugPage_, [this]() {
                debugEditor_ = nullptr;
                if (dap_) {
                    HayDapClient* client = dap_;
                    dap_ = nullptr;
                    client->deleteLater();
                }
                debugPaused_ = false;
                QTimer::singleShot(0, debugPage_, [this]() {
                    debugVariableItems_.clear();
                    if (debugVariables_) debugVariables_->clear();
                    setDebugControls(false);
                    setDebugStatus(QStringLiteral("Stopped"));
                });
            });

        QObject::connect(dap_, &HayDapClient::initialized, debugPage_, [this]() {
            setDebugStatus(QStringLiteral("Running\u2026"));
        });
        QObject::connect(dap_, &HayDapClient::stopped, debugPage_,
                         [this](const QJsonObject& body) {
            debugPaused_ = true;
            const QString reason = body.value(QStringLiteral("reason")).toString();
            setDebugStatus(QStringLiteral("Paused (%1)").arg(reason));
            setDebugControls(true);
            if (dap_) dap_->requestStackTrace();
        });
        QObject::connect(dap_, &HayDapClient::stackTraceReceived, debugPage_,
                         [this](const QJsonArray& frames) { handleStackTrace(frames); });
        QObject::connect(dap_, &HayDapClient::scopesReceived, debugPage_,
                         [this](const QJsonArray& scopes) { populateScopes(scopes); });
        QObject::connect(dap_, &HayDapClient::variablesReceived, debugPage_,
                         [this](int reference, const QJsonArray& variables) {
            fillVariables(reference, variables);
        });
        QObject::connect(dap_, &HayDapClient::dataFrameReady, debugPage_,
                         [this](int token, const QString& name,
                                const QStringList& columns,
                                const QVector<QStringList>& rows) {
            applyDataFrame(token, name, columns, rows);
        });
        QObject::connect(dap_, &HayDapClient::dataFrameFailed, debugPage_,
                         [this](int token, const QString& message) {
            dataFrameFailed(token, message);
        });
        QObject::connect(dap_, &HayDapClient::evaluateReceived, debugPage_,
                         [this](const QString& expression, const QJsonObject& body) {
            if (!debugResult_) return;
            const QString result = body.value(QStringLiteral("result")).toString();
            const QString type = body.value(QStringLiteral("type")).toString();
            debugResult_->setText(type.isEmpty()
                                      ? QStringLiteral("%1 = %2").arg(expression, result)
                                      : QStringLiteral("%1 = %2 (%3)")
                                            .arg(expression, result, type));
        });
        QObject::connect(dap_, &HayDapClient::terminated, debugPage_,
                         [this]() { finishDebugSession(); });
        QObject::connect(dap_, &HayDapClient::failed, debugPage_,
                         [this](const QString& message) {
            setDebugStatus(QStringLiteral("Debug error: %1").arg(message));
        });

        const bool started = dap_ && dap_->start(editor->documentPath(),
                                                 editor->breakpoints());
        if (!started && dap_) {
            // start() already reported the reason; drop the dead client but
            // keep that message on screen.
            HayDapClient* client = dap_;
            dap_ = nullptr;
            client->deleteLater();
            setDebugControls(false);
        }
    }

    void requestContinue() {
        if (!dap_ || !debugPaused_) return;
        syncBreakpoints();
        debugPaused_ = false;
        if (debugEditor_) debugEditor_->clearDebugLine();
        setDebugControls(false);
        setDebugStatus(QStringLiteral("Running\u2026"));
        dap_->continueExecution();
    }

    void continueDebug() { requestContinue(); }

    void stepDebug(void (HayDapClient::*command)()) {
        if (!dap_ || !debugPaused_) return;
        syncBreakpoints();
        debugPaused_ = false;
        if (debugEditor_) debugEditor_->clearDebugLine();
        setDebugControls(false);
        setDebugStatus(QStringLiteral("Running\u2026"));
        (dap_->*command)();
    }

    void stopDebugSession() {
        if (debugEditorDestroyed_) {
            QObject::disconnect(debugEditorDestroyed_);
            debugEditorDestroyed_ = {};
        }
        if (dap_) {
            HayDapClient* client = dap_;
            dap_ = nullptr; // stop() can synchronously deliver terminated()
            client->stop();
            client->deleteLater();
        }
        if (debugEditor_) {
            debugEditor_->clearDebugLine();
            debugEditor_->onBreakpointsChanged = nullptr;
        }
        debugEditor_ = nullptr;
        debugFrame_ = -1;
        debugPaused_ = false;
        debugVariableItems_.clear();
        if (debugVariables_) debugVariables_->clear();
        setDebugControls(false);
        setDebugStatus(QStringLiteral("Stopped"));
    }

    void finishDebugSession() {
        if (debugEditorDestroyed_) {
            QObject::disconnect(debugEditorDestroyed_);
            debugEditorDestroyed_ = {};
        }
        if (debugEditor_) {
            debugEditor_->clearDebugLine();
            debugEditor_->onBreakpointsChanged = nullptr;
        }
        debugEditor_ = nullptr;
        debugFrame_ = -1;
        debugPaused_ = false;
        debugVariableItems_.clear();
        if (debugVariables_) debugVariables_->clear();
        for (auto it = dataViews_.begin(); it != dataViews_.end(); ) {
            if (it->status)
                it->status->setText(QStringLiteral("Debug session ended"));
            it = dataViews_.erase(it);
        }
        if (dap_) {
            HayDapClient* client = dap_;
            dap_ = nullptr;
            client->deleteLater();
        }
        setDebugControls(false);
        setDebugStatus(QStringLiteral("Finished"));
    }

    void handleStackTrace(const QJsonArray& frames) {
        // Minimal panel: the innermost frame is implicit, so no stack list.
        if (frames.isEmpty()) {
            debugFrame_ = -1;
            debugVariableItems_.clear();
            if (debugVariables_) debugVariables_->clear();
            return;
        }
        const QJsonObject frame = frames.first().toObject();
        debugFrame_ = (int)frame.value(QStringLiteral("id")).toDouble();
        const int line = frame.value(QStringLiteral("line")).toInt();
        if (debugEditor_ && line > 0) debugEditor_->setDebugLine(line);
        debugVariableItems_.clear();
        if (debugVariables_) debugVariables_->clear();
        if (dap_ && debugFrame_ >= 0) dap_->requestScopes(debugFrame_);
    }

    void populateScopes(const QJsonArray& scopes) {
        if (!debugVariables_) return;
        debugVariables_->clear();
        debugVariableItems_.clear();
        for (const auto& entry : scopes) {
            const QJsonObject scope = entry.toObject();
            const int reference = (int)scope.value(QStringLiteral("variablesReference")).toDouble();
            if (reference <= 0) continue;
            auto* item = new QTreeWidgetItem(debugVariables_);
            item->setText(0, scope.value(QStringLiteral("name")).toString());
            item->setData(0, Qt::UserRole, reference);
            item->setData(0, Qt::UserRole + 2, false);
            new QTreeWidgetItem(item);
            debugVariableItems_.insert(reference, item);
            if (scope.value(QStringLiteral("name")).toString() == QLatin1String("Locals"))
                debugVariables_->expandItem(item);
        }
    }

    void fillVariables(int reference, const QJsonArray& variables) {
        QTreeWidgetItem* parent = debugVariableItems_.value(reference, nullptr);
        if (!parent) return;
        for (QTreeWidgetItem* child : parent->takeChildren()) delete child;
        for (const auto& entry : variables) {
            const QJsonObject variable = entry.toObject();
            auto* item = new QTreeWidgetItem(parent);
            item->setText(0, variable.value(QStringLiteral("name")).toString());
            item->setText(1, variable.value(QStringLiteral("value")).toString());
            item->setData(0, Qt::UserRole + 3,
                          variable.value(QStringLiteral("type")).toString());
            item->setData(0, Qt::UserRole + 4,
                          variable.value(QStringLiteral("value")).toString());
            if (isDataFrameItem(item))
                item->setToolTip(0, QStringLiteral(
                    "Double-click for the table; right-click for table or graph"));
            const int childRef = (int)variable.value(QStringLiteral("variablesReference")).toDouble();
            if (childRef > 0) {
                item->setData(0, Qt::UserRole, childRef);
                item->setData(0, Qt::UserRole + 2, false);
                new QTreeWidgetItem(item);
                debugVariableItems_.insert(childRef, item);
            }
        }
        parent->setData(0, Qt::UserRole + 2, true);
    }

    void evaluateDebugExpression() {
        if (!dap_ || !debugPaused_ || !debugExpression_) return;
        const QString expression = debugExpression_->text().trimmed();
        if (expression.isEmpty()) return;
        dap_->evaluate(expression, debugFrame_);
    }

    void toggleBreakpointAtCursor() {
        auto* editor = activeEditorWidget();
        if (!editor) return;
        editor->toggleBreakpoint(editor->currentLine());
    }

    bool isDataFrameItem(QTreeWidgetItem* item) const {
        if (!item) return false;
        return item->data(0, Qt::UserRole + 3).toString() ==
                   QLatin1String("DataFrame") ||
               item->text(1).startsWith(QLatin1String("DataFrame("));
    }

    void openDataFrameView(QTreeWidgetItem* item) {
        if (!item) return;
        openDataFrameView(item->data(0, Qt::UserRole).toInt(),
                          item->text(0), item->text(1), false);
    }

    void openDataFrameView(int reference, const QString& name,
                           const QString& summary, bool graph) {
        if (!dap_ || !host || !host->shell() || reference <= 0) return;

        auto* page = new QWidget;
        page->setProperty("hayDataFrameView", true);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(6, 6, 6, 6);
        auto* status = new QLabel(QStringLiteral("Loading…"), page);
        status->setObjectName(QStringLiteral("hayDataFrameStatus"));
        const QString displayTitle =
            QStringLiteral("%1  ·  %2").arg(name, summary);

        DataChartView* chart = nullptr;
        QTableWidget* table = nullptr;
        if (graph) {
            chart = new DataChartView(page);
            auto* styleRow = new QHBoxLayout;
            styleRow->addWidget(new QLabel(QStringLiteral("Style:"), page));
            auto* style = new QComboBox(page);
            style->addItems({QStringLiteral("Auto"), QStringLiteral("Lines"),
                             QStringLiteral("Points")});
            styleRow->addWidget(style);
            styleRow->addStretch();
            layout->addLayout(styleRow);
            layout->addWidget(chart, 1);
            layout->addWidget(status);
            QObject::connect(style, QOverload<int>::of(&QComboBox::currentIndexChanged),
                             chart, [chart](int index) {
                chart->setSeriesMode(index == 1 ? DataChartView::SeriesMode::Lines
                                     : index == 2 ? DataChartView::SeriesMode::Points
                                                  : DataChartView::SeriesMode::Auto);
            });
        } else {
            auto* title = new QLabel(displayTitle, page);
            QFont titleFont = title->font();
            titleFont.setBold(true);
            title->setFont(titleFont);
            table = new QTableWidget(page);
            table->setObjectName(QStringLiteral("hayDataFrameTable"));
            table->setEditTriggers(QAbstractItemView::NoEditTriggers);
            table->setAlternatingRowColors(true);
            table->setSelectionBehavior(QAbstractItemView::SelectItems);
            table->setSelectionMode(QAbstractItemView::ExtendedSelection);
            table->verticalHeader()->setVisible(false);
            layout->addWidget(title);
            layout->addWidget(status);
            layout->addWidget(table, 1);
        }

        QString tabTitle = name.isEmpty() ? QStringLiteral("DataFrame") : name;
        if (graph) tabTitle += QStringLiteral(" (graph)");
        host->shell()->addTopComponent("center", page, tabTitle,
                                       qnesto::sdk::caps::Closeable);

        const int token = dap_->fetchDataFrame(reference, name);
        DataFrameView view;
        view.page = page;
        view.table = table;
        view.chart = chart;
        view.status = status;
        view.displayTitle = displayTitle;
        dataViews_.insert(token, view);
    }

    void applyDataFrame(int token, const QString&,
                        const QStringList& columns,
                        const QVector<QStringList>& rows) {
        auto it = dataViews_.find(token);
        if (it == dataViews_.end()) return;
        QLabel* status = it->status.data();
        QString note = QStringLiteral("%1 rows × %2 columns — snapshot while paused")
                           .arg(rows.size()).arg(columns.size());
        if (rows.size() >= 100)
            note += QStringLiteral(" (adapter cap: 100 rows per column)");

        if (DataChartView* chart = it->chart.data()) {
            chart->setData(it->displayTitle, columns, rows);
            if (status) status->setText(note);
            dataViews_.remove(token);
            return;
        }

        QTableWidget* table = it->table.data();
        if (!table || !status) return;
        table->setColumnCount(columns.size());
        table->setHorizontalHeaderLabels(columns);
        table->setRowCount(rows.size());
        for (int row = 0; row < rows.size(); ++row) {
            for (int column = 0; column < columns.size(); ++column) {
                const QString text = column < rows[row].size()
                    ? rows[row][column] : QString();
                auto* cell = new QTableWidgetItem(text);
                bool numeric = false;
                if (!text.isEmpty()) text.toDouble(&numeric);
                cell->setTextAlignment(numeric
                    ? (Qt::AlignRight | Qt::AlignVCenter)
                    : (Qt::AlignLeft | Qt::AlignVCenter));
                table->setItem(row, column, cell);
            }
        }
        table->resizeColumnsToContents();
        for (int column = 0; column < columns.size(); ++column)
            table->setColumnWidth(column,
                                  qMin(table->columnWidth(column), 320));
        status->setText(note);
        dataViews_.remove(token); // the tab now owns its data
    }

    void dataFrameFailed(int token, const QString& message) {
        auto it = dataViews_.find(token);
        if (it == dataViews_.end()) return;
        if (it->status)
            it->status->setText(
                QStringLiteral("Could not read the table: %1").arg(message));
        dataViews_.remove(token);
    }

    void handleTabClosed(QWidget* widget) {
        if (!widget) return;
        if (widget->property("hayDataFrameView").toBool()) {
            for (auto it = dataViews_.begin(); it != dataViews_.end(); ) {
                if (it->page == widget) it = dataViews_.erase(it);
                else ++it;
            }
            widget->deleteLater();
            return;
        }
        if ((debugPage_ && widget == (QWidget*)debugPage_) ||
            (debugEditor_ && widget == (QWidget*)debugEditor_))
            stopDebugSession();
        // The shell detaches a closed page from its pane so queued listeners
        // still see a live widget; the editor owns and frees its pages.
        if (widget->property("hayEditor").toBool())
            widget->deleteLater();
    }

    QNESTO_MENU("DEBUG", "&Debug", "", 4)
    void debugMenu() {}

    QNESTO_MENU("DEBUG/START", "Start/&Continue Debugging", "F5", 0, false, false, true)
    void debugStart() { editorDebugStart(); }

    QNESTO_MENU("DEBUG/STOP", "&Stop Debugging", "Shift+F5", 1, false, false, false)
    void debugStop() { stopDebugSession(); }

    QNESTO_MENU("DEBUG/NEXT", "Step &Over", "F10", 2, false, false, false)
    void debugNext() { stepDebug(&HayDapClient::next); }

    QNESTO_MENU("DEBUG/STEP_IN", "Step &Into", "Ctrl+F11", 3, false, false, false)
    void debugStepIn() { stepDebug(&HayDapClient::stepIn); }

    QNESTO_MENU("DEBUG/STEP_OUT", "Step O&ut", "Shift+F11", 4, false, false, false)
    void debugStepOut() { stepDebug(&HayDapClient::stepOut); }

    QNESTO_MENU("DEBUG/BREAKPOINT", "Toggle &Breakpoint", "F9", 5, false, false, true)
    void debugToggleBreakpoint() { toggleBreakpointAtCursor(); }

    void updateDebugMenuState(QWidget* current, bool isOwnDocument) {
        if (!host || !host->shell()) return;
        auto* reg = &host->shell()->menuRegistry();
        const bool onDebugEditor = debugEditor_ &&
            (QWidget*)debugEditor_ == current;
        const bool debugActive = dap_ != nullptr;
        const bool debugRunning = debugActive && !debugPaused_;
        const bool pausedHere = onDebugEditor && debugActive && debugPaused_;
        auto* editor = activeEditorWidget();
        // Untitled scripts may be debugged too: Start saves them first.
        const QString path = editor ? editor->documentPath() : QString();
        const bool hayDocument = isOwnDocument && editor &&
            (path.isEmpty() ||
             path.endsWith(QStringLiteral(".hay"), Qt::CaseInsensitive));
        // While the script is running only Stop remains usable: Start is a
        // no-op, steps need a paused process, and breakpoints are edited when
        // the run is not in flight.
        if (auto* a = reg->action("DEBUG/START"))
            a->setEnabled(hayDocument && !debugRunning);
        if (auto* a = reg->action("DEBUG/STOP"))
            a->setEnabled(onDebugEditor && debugActive);
        if (auto* a = reg->action("DEBUG/NEXT")) a->setEnabled(pausedHere);
        if (auto* a = reg->action("DEBUG/STEP_IN")) a->setEnabled(pausedHere);
        if (auto* a = reg->action("DEBUG/STEP_OUT")) a->setEnabled(pausedHere);
        if (auto* a = reg->action("DEBUG/BREAKPOINT"))
            a->setEnabled(hayDocument && !debugRunning);
    }
};
}

#endif

// ===========================================================================
// The plugin
// ===========================================================================

class EditorPlugin : public QObject, public PluginInterface {
    Q_OBJECT
#if !defined(QNESTO_STATIC_PLUGINS)
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "editor.json")
#endif
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    QList<QObject*> extensions() override { return {}; }

    void shutdown() override {
#ifndef Q_MOC_RUN
        if (controller_) controller_->shutdown();
        delete controller_;
        controller_ = nullptr;
#endif
    }

public slots:
    void handleTabClosed(QWidget* widget) {
#ifndef Q_MOC_RUN
        if (controller_) controller_->handleTabClosed(widget);
#endif
        updateMenuState();
    }

    void updateMenuState() {
        if (!host_ || !host_->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        // File/Edit commands belong to the focused text document. On a graph
        // canvas the graph plugin enables its own entries instead, so the
        // standard shortcuts never fire on two enabled actions at once.
        bool isEditor = qobject_cast<QPlainTextEdit*>(current) != nullptr ||
                        (current && current->property("hayEditor").toBool());
        // Documents owned by another plugin (graph script tabs) get the text
        // commands, but only their owner may save them as a file or close them.
        bool isOwnDocument = isEditor && current &&
            !current->property("econographCanvas").isValid();
        bool hasTabs = tabs && tabs->count() > 0;
        auto* reg = &host_->shell()->menuRegistry();
        const char* editItems[] = {
            "EDIT/undo", "EDIT/redo", "EDIT/cut", "EDIT/copy", "EDIT/paste",
            "EDIT/find", "EDIT/replace"};
        for (const char* id : editItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isEditor);
        }
        const char* fileItems[] = {"FILE/SAVE", "FILE/SAVE_AS"};
        for (const char* id : fileItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isOwnDocument);
        }
        if (controller_) controller_->updateDebugMenuState(current, isOwnDocument);
        const char* viewItems[] = {"VIEW/ZOOMIN", "VIEW/ZOOMOUT", "VIEW/ZOOMRESET"};
        for (const char* id : viewItems) {
            if (auto* a = reg->action(id)) a->setEnabled(hasTabs);
        }
        // Keep app.open on the document of the focused pane, including after
        // a tab is dragged between center panes (the tab's own connection is
        // bound to the pane where it was created).
        if (isOwnDocument && current) {
            if (auto* editor = dynamic_cast<EditorWidget*>(current)) {
                const QString path = editor->documentPath();
                if (!path.isEmpty() && path != lastPublished_) {
                    lastPublished_ = path;
                    host_->ensure_channel("app.open")
                        ->set_content(path.toStdString());
                }
            }
        }
    }

public:
    void initialize(HostContext* host) override {
        if (!host)
            return;
        host_ = host;
#ifndef Q_MOC_RUN
        controller_ = new EditorFileController;
        controller_->host = host;
        controller_->onStateChanged = [this]() { updateMenuState(); };
#if QNESTO_HAS_REFLECTION
        if (host->shell()) host->shell()->menuRegistry().registrar(*controller_);
#else
        if (host->shell()) controller_->registerStatic(host);
#endif
#endif
        host->ensure_channel("app.open");
        if (host->shell()) {
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("editor.file"),
                [host](const QJsonObject& state) -> QWidget* {
                    const QString path = state.value(QStringLiteral("path")).toString();
                    if (!path.isEmpty()) {
                        if (!QFileInfo::exists(path)) return nullptr;
                        return new EditorWidget(host, path);
                    }
                    return new EditorWidget(host, QString(),
                                            state.value(QStringLiteral("text")).toString());
                });
        }
        // Update menu enabled state when tabs close or the active tab changes
        // Direct: the slot inspects the closing widget. A queued delivery can
        // arrive after the owning plugin has deleted it (for example when a
        // graph project closes while a graph panel is open).
        bool connOk = QObject::connect(host->shell()->window(),
                                       SIGNAL(tabClosed(QWidget*)),
                                       this, SLOT(handleTabClosed(QWidget*)),
                                       Qt::DirectConnection);
        (void)connOk;
        if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
            QObject::connect(tabs, &QTabWidget::currentChanged, this,
                             [this](int) { updateMenuState(); });
        }
        open_connection_ = host->bus()->subscribe(
            "app.open",
            std::make_shared<PathRelay>([this, host](const QString& payload) {
                const QString path = payload;
                if (path.isEmpty())
                    return;
                auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
                if (tabs) {
                    for (int i = 0; i < tabs->count(); ++i) {
                        if (tabs->tabText(i).remove(" *") == QFileInfo(path).fileName()) {
                            tabs->setCurrentIndex(i);
                            return;
                        }
                    }
                }
                host->shell()->addTopComponent("center", new EditorWidget(host, path),
                                                QFileInfo(path).fileName(),
                                                qnesto::sdk::caps::Closeable);
                updateMenuState();
            }));

        // Delayed menu state update (menu is built after plugins init)
        QTimer::singleShot(100, this, [this]() { updateMenuState(); });
    }

private:
    HostContext* host_ = nullptr;
#ifndef Q_MOC_RUN
    EditorFileController* controller_ = nullptr;
#endif
    Connection open_connection_;
    QString lastPublished_;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_editor() {
    return new EditorPlugin;
}
#endif

#include "editor.moc"
