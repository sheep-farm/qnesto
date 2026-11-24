#include <QColor>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QIODevice>
#include <QLabel>
#include <QMainWindow>
#include <QObject>
#include <QPainter>
#include <QPlainTextEdit>
#include <QRegularExpression>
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
        Rule rule;
        rule.pattern = QRegularExpression(QStringLiteral(
            "\\b(load|save|sample|keep|drop|reg|ols|ivreg|2sls|gmm|"
            "logit|probit|arma|arima|let|print|plot|summary|test)\\b"));
        rule.format.setForeground(QColor("#7aa2f7"));
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("#[^\\n]*"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#6b7280"));
        rule.format.setFontItalic(true);
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\"[^\"]*\""));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#9ece6a"));
        rules_.append(rule);

        rule.pattern = QRegularExpression(QStringLiteral("\\b[0-9]+(\\.[0-9]+)?\\b"));
        rule.format = QTextCharFormat();
        rule.format.setForeground(QColor("#e0af68"));
        rules_.append(rule);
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
    void resizeEvent(QResizeEvent* event) override;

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
    return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void CodeEditor::paintGutter(QPaintEvent* event, QWidget* area) {
    QPainter painter(area);
    painter.fillRect(event->rect(), QColor("#1a1b26"));

    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    const int current = textCursor().blockNumber();
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const int n = block.blockNumber();
            painter.setPen(n == current ? QColor("#c0caf5") : QColor("#4b5263"));
            painter.drawText(0, top, area->width() - 7, fontMetrics().height(),
                             Qt::AlignRight, QString::number(n + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
    }
}

void CodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect cr = contentsRect();
    gutter_->setGeometry(cr.left(), cr.top(), gutterWidth(), cr.height());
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
    line.format.setBackground(QColor("#24283b"));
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
    explicit EditorWidget(HostContext* host, const QString& path = {})
        : host_(host), current_file_(path) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        editor_ = new CodeEditor(this);
        layout->addWidget(editor_);

        highlighter_ = new HayashiHighlighter(editor_->document());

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
                    else if (cmd == "save") {
                                    if (current_file_.isEmpty()) {
                            QString path = QFileDialog::getSaveFileName(host_->shell()->window(), "Save As", QString(), "All Files (*)");
                            if (!path.isEmpty()) {
                                QFile file(path);
                                if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                    QTextStream(&file) << editor_->toPlainText();
                                    current_file_ = path;
                                    if (host_ && host_->shell()) {
                                        auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                                        if (t) {
                                            int idx = t->indexOf(this);
                                            if (idx >= 0) t->setTabText(idx, QFileInfo(path).fileName());
                                        }
                                    }
                                }
                            }
                        } else {
                            QFile file(current_file_);
                            if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                QTextStream(&file) << editor_->toPlainText();
                                if (host_ && host_->shell()) {
                                    auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                                    if (t) {
                                        int idx = t->indexOf(this);
                                        if (idx >= 0) {
                                            QString tt = t->tabText(idx);
                                            if (tt.endsWith(" *")) t->setTabText(idx, tt.left(tt.length() - 2));
                                        }
                                    }
                                }
                            }
                        }
                    }
                    else if (cmd == "save_as") {
                        std::string pathStr = qnesto::shell::field(payload.toStdString(), "path");
                        QString path = QString::fromStdString(pathStr);
                        if (path.isEmpty() && host_ && host_->shell()) {
                            path = QFileDialog::getSaveFileName(host_->shell()->window(), "Save As", QString(), "All Files (*)");
                        }
                        if (!path.isEmpty()) {
                            QFile file(path);
                            if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                QTextStream(&file) << editor_->toPlainText();
                                current_file_ = path;
                                if (host_ && host_->shell()) {
                                    auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                                    if (t) {
                                        int idx = t->indexOf(this);
                                        if (idx >= 0) t->setTabText(idx, QFileInfo(path).fileName());
                                    }
                                }
                            }
                        }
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
                                auto* e = new CodeEditor;
                                new HayashiHighlighter(e->document());
                                t->addTab(e, "Untitled");
                                t->setCurrentWidget(e);
                                QObject::connect(e, &QPlainTextEdit::textChanged, [t, e]() {
                                    QString tt = t->tabText(t->indexOf(e));
                                    if (!tt.endsWith(" *")) t->setTabText(t->indexOf(e), tt + " *");
                                });
                            }
                        }
                    }
                }));
        }

        if (!current_file_.isEmpty())
            load(current_file_);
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
        auto* e = new CodeEditor;
        new HayashiHighlighter(e->document());
        tabs->addTab(e, "Untitled");
        tabs->setCurrentWidget(e);
        QObject::connect(e, &QPlainTextEdit::textChanged, [tabs, e]() {
            QString t = tabs->tabText(tabs->indexOf(e));
            if (!t.endsWith(" *")) tabs->setTabText(tabs->indexOf(e), t + " *");
        });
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

    QNESTO_MENU("FILE/SAVE", "&Save", "Ctrl+S", 2, false, false, false)
    void saveFile() {
        if (host) host->ensure_channel("editor.commands")->set_content(std::string("cmd=save"));
    }

    QNESTO_MENU("FILE/SAVE_AS", "Save &As...", "Ctrl+Shift+S", 3, false, false, false)
    void saveAsFile() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (!edit) return;
        QString path = QFileDialog::getSaveFileName(
            host->shell()->window(), "Save As", QString(), "All Files (*)");
        if (!path.isEmpty()) {
            QFile file(path);
            if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                QTextStream(&file) << edit->toPlainText();
                tabs->setTabText(tabs->currentIndex(), QFileInfo(path).fileName());
            }
        }
    }

    QNESTO_MENU("FILE/CLOSE", "Close", "Ctrl+W", 4, false, false, false)
    void closeFile() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        int idx = tabs->currentIndex();
        if (idx >= 0) {
            QWidget* w = tabs->widget(idx);
            tabs->removeTab(idx);
            delete w;
        }
    }

    // Edit menu (owned by this plugin)
    QNESTO_MENU("EDIT/undo", "&Undo", "Ctrl+Z", 0, false, false, false)
    void undo() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (edit) edit->undo();
    }

    QNESTO_MENU("EDIT/redo", "&Redo", "Ctrl+Y", 1, false, false, false)
    void redo() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (edit) edit->redo();
    }

    QNESTO_MENU("EDIT/cut", "Cu&t", "Ctrl+X", 2, true, false, false)
    void cut() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (edit) edit->cut();
    }

    QNESTO_MENU("EDIT/copy", "&Copy", "Ctrl+C", 3, false, false, false)
    void copy() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (edit) edit->copy();
    }

    QNESTO_MENU("EDIT/paste", "&Paste", "Ctrl+V", 4, false, false, false)
    void paste() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* edit = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        if (edit) edit->paste();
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
    void updateMenuState() {
        if (!host_ || !host_->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        // File/Edit commands belong to the focused text document. On a graph
        // canvas the graph plugin enables its own entries instead, so the
        // standard shortcuts never fire on two enabled actions at once.
        bool isEditor = qobject_cast<QPlainTextEdit*>(current) != nullptr;
        // Documents owned by another plugin (graph script tabs) get the text
        // commands, but only their owner may save them as a file or close them.
        bool isOwnDocument = isEditor && current &&
            !current->property("econographCanvas").isValid();
        bool hasTabs = tabs && tabs->count() > 0;
        auto* reg = &host_->shell()->menuRegistry();
        const char* editItems[] = {"FILE/SAVE",
            "EDIT/undo", "EDIT/redo", "EDIT/cut", "EDIT/copy", "EDIT/paste",
            "EDIT/find", "EDIT/replace"};
        for (const char* id : editItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isEditor);
        }
        const char* fileItems[] = {"FILE/SAVE_AS", "FILE/CLOSE"};
        for (const char* id : fileItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isOwnDocument);
        }
        const char* viewItems[] = {"VIEW/ZOOMIN", "VIEW/ZOOMOUT", "VIEW/ZOOMRESET"};
        for (const char* id : viewItems) {
            if (auto* a = reg->action(id)) a->setEnabled(hasTabs);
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
        // Update menu enabled state when tabs close or the active tab changes
        bool connOk = QObject::connect(host->shell()->window(), SIGNAL(tabClosed(QWidget*)), this, SLOT(updateMenuState()), Qt::QueuedConnection);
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
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_editor() {
    return new EditorPlugin;
}
#endif

#include "editor.moc"
