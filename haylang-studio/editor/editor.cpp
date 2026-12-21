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

protected:
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void updateGutterWidth();
    void updateGutter(const QRect& rect, int dy);
    void markCurrentLine();

    class GutterArea* gutter_;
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
            painter.setPen(n == current
                               ? (dark ? QColor("#c0caf5") : QColor("#1f2328"))
                               : (dark ? QColor("#4b5263") : QColor("#8a8f98")));
            painter.drawText(0, top, area->width() - 7, fontMetrics().height(),
                             Qt::AlignRight, QString::number(n + 1));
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

void CodeEditor::markCurrentLine() {
    QList<QTextEdit::ExtraSelection> selections;
    QTextEdit::ExtraSelection line;
    line.format.setBackground(palette().color(QPalette::Base).lightness() < 128
                                  ? QColor("#24283b") : QColor("#eef2ff"));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    selections.append(line);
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
        } else if (!initialText.isEmpty()) {
            editor_->setPlainText(initialText);
            publishSource();
        }
    }

    QString documentPath() const { return current_file_; }
    bool saveDocument();
    bool saveDocumentAs(const QString& target = QString());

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
            "All Files (*);;Text Files (*.txt *.md *.cpp *.h *.py *.json)");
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
    void handleTabClosed(QWidget* widget) {
        if (!widget) return;
        // The shell detaches a closed page from its pane so queued listeners
        // still see a live widget; the editor owns and frees its pages.
        if (widget->property("hayEditor").toBool())
            widget->deleteLater();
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
