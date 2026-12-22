// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_canvas.h"
#include "econograph_hayclient.h"
#include "econograph_runtime.h"
#include "econograph_theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGraphicsSceneMouseEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QWheelEvent>
#include <QPainter>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <QColorDialog>
#include <QCursor>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QDialog>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QScrollBar>
#include <QKeySequence>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimer>
#include <cmath>
#include <set>
#include <vector>

namespace econograph {

namespace {

QColor portTypeColor(const PortType& type) {
    switch (type.kind) {
    case PortTypeKind::Number: return QColor("#60a5fa");
    case PortTypeKind::Bool: return QColor("#c084fc");
    case PortTypeKind::Text: return QColor("#94a3b8");
    case PortTypeKind::List: return QColor("#2dd4bf");
    case PortTypeKind::Matrix: return QColor("#14b8a6");
    case PortTypeKind::DataFrame: return QColor("#4ade80");
    case PortTypeKind::Series: return QColor("#22d3ee");
    case PortTypeKind::Model: return QColor("#fbbf24");
    case PortTypeKind::Json: return QColor("#f472b6");
    case PortTypeKind::Any: return QColor("#8b949e");
    }
    return QColor("#8b949e");
}

QColor styleColor(const QJsonObject& style, const char* key,
                   const QColor& fallback) {
    const QJsonValue value = style.value(QString::fromLatin1(key));
    if (!value.isString()) return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

QColor projectNodeDefaultColor(const Graph* graph, const char* key,
                                const QColor& builtin) {
    QColor project;
    if (graph)
        project = styleColor(graph->style.value(QStringLiteral("node")).toObject(),
                             key, QColor());
    if (project.isValid()) return project;
    return econograph::theme::appearanceColor("node", key, builtin);
}

QColor nodeStyleColor(const Graph* graph, const Node* node, const char* key,
                      const QColor& builtin) {
    if (node) {
        const QColor overrideColor = styleColor(
            node->style.value(QStringLiteral("node")).toObject(), key,
            QColor());
        if (overrideColor.isValid()) return overrideColor;
    }
    return projectNodeDefaultColor(graph, key, builtin);
}

QColor canvasStyleColor(const Graph* graph, const char* key,
                        const QColor& fallback) {
    QColor project;
    if (graph)
        project = styleColor(graph->style.value(QStringLiteral("canvas")).toObject(),
                             key, QColor());
    if (project.isValid()) return project;
    return econograph::theme::appearanceColor("canvas", key, fallback);
}

QColor canvasDefaultColor(bool dark, const char* key) {
    const QString name = QString::fromLatin1(key);
    if (name == QLatin1String("background"))
        return dark ? QColor("#0f172a") : QColor("#ffffff");
    if (name == QLatin1String("gridMinor"))
        return dark ? QColor("#1e293b") : QColor("#e5e7eb");
    return dark ? QColor("#334155") : QColor("#d1d5db");
}

QString colorToStyleValue(const QColor& color) {
    return color.alpha() == 255 ? color.name(QColor::HexRgb)
                                : color.name(QColor::HexArgb);
}

struct NodeColorField {
    const char* key;
    const char* label;
    const char* fallback;
};

const QVector<NodeColorField>& nodeColorFields() {
    static const QVector<NodeColorField> fields = {
        {"background", "Node background", "#1e293b"},
        {"border", "Node border", "#475569"},
        {"title", "Title text", "#e2e8f0"},
        {"subtitle", "Type label", "#94a3b8"},
        {"selectedBackground", "Selected background", "#1e3a5f"},
        {"selectedBorder", "Selected border", "#3b82f6"},
        {"portOutline", "Port outline", "#1e293b"},
        {"portText", "Port labels", "#e2e8f0"},
        {"runningBorder", "Running border", "#f59e0b"},
        {"doneBorder", "Finished border", "#22c55e"},
        {"errorBorder", "Error border", "#f85149"},
        {"breakpoint", "Breakpoint dot", "#ef4444"},
        {"breakpointOutline", "Breakpoint outline", "#7f1d1d"},
    };
    return fields;
}

struct CanvasColorField {
    const char* key;
    const char* label;
};

const QVector<CanvasColorField>& canvasColorFields() {
    static const QVector<CanvasColorField> fields = {
        {"background", "Canvas background"},
        {"gridMinor", "Minor grid lines"},
        {"gridMajor", "Major grid lines"},
    };
    return fields;
}

void paintColorButton(QPushButton* button, const QColor& color) {
    if (!button) return;
    const QString foreground = color.lightness() < 128 ? QStringLiteral("#ffffff")
                                                       : QStringLiteral("#111827");
    QString display = color.name(QColor::HexRgb);
    if (color.alpha() != 255)
        display += QStringLiteral(" (%1%)").arg(qRound(color.alphaF() * 100));
    button->setText(display);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background-color: rgba(%1,%2,%3,%4); "
                       "color: %5; border: 1px solid palette(mid); "
                       "border-radius: 3px; padding: 4px 8px; }")
            .arg(color.red()).arg(color.green()).arg(color.blue())
            .arg(color.alpha()).arg(foreground));
}

struct ColorDialogRow {
    QString key;
    QString label;
    QColor fallback;
    QColor color;
    QPushButton* button = nullptr;
};

void addColorDialogRow(QDialog* dialog, QFormLayout* form,
                       QVector<ColorDialogRow>* rows, const QString& key,
                       const QString& label, const QColor& fallback,
                       const QColor& color) {
    ColorDialogRow row;
    row.key = key;
    row.label = label;
    row.fallback = fallback;
    row.color = color;
    auto* button = new QPushButton(dialog);
    button->setMinimumWidth(150);
    button->setAccessibleName(label + QStringLiteral(" color"));
    button->setToolTip(QStringLiteral("Choose %1 color").arg(label.toLower()));
    row.button = button;
    paintColorButton(button, row.color);
    rows->append(row);
    form->addRow(label + QStringLiteral(":"), button);
    QObject::connect(button, &QPushButton::clicked, dialog,
                     [dialog, rows, button]() {
        for (ColorDialogRow& candidate : *rows) {
            if (candidate.button != button) continue;
            const QColor chosen = QColorDialog::getColor(
                candidate.color, dialog,
                candidate.label + QStringLiteral(" Color"),
                QColorDialog::ShowAlphaChannel);
            if (!chosen.isValid()) return;
            candidate.color = chosen;
            paintColorButton(candidate.button, candidate.color);
            return;
        }
    });
}

// Opens the node appearance editor. Returns true when the style changed.
bool editNodeColors(QWidget* parent, Graph* graph, Node* node) {
    if (!node) return false;
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Node Colors"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    QVector<ColorDialogRow> rows;
    for (const NodeColorField& field : nodeColorFields()) {
        const QColor builtin(field.fallback);
        const QColor fallback = projectNodeDefaultColor(graph, field.key, builtin);
        const QColor color = nodeStyleColor(graph, node, field.key, fallback);
        addColorDialogRow(&dialog, form, &rows, QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QPushButton* reset = buttons->addButton(
        QStringLiteral("Reset to Project Defaults"), QDialogButtonBox::ResetRole);
    QObject::connect(reset, &QPushButton::clicked, &dialog, [&rows]() {
        for (ColorDialogRow& row : rows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return false;

    QJsonObject nodeStyle = node->style.value(QStringLiteral("node")).toObject();
    for (const ColorDialogRow& row : rows) {
        if (row.color == row.fallback)
            nodeStyle.remove(row.key);
        else
            nodeStyle[row.key] = colorToStyleValue(row.color);
    }
    QJsonObject style = node->style;
    if (nodeStyle.isEmpty())
        style.remove(QStringLiteral("node"));
    else
        style[QStringLiteral("node")] = nodeStyle;
    if (style == node->style) return false;
    node->style = style;
    return true;
}

// Opens the project-level canvas, default-node and text-output appearance editor.
bool editCanvasColors(QWidget* parent, Graph* graph, const QPalette& palette) {
    if (!graph) return false;
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    const QString fallbackFamily = fixedFont.family();
    const int fallbackSize = fixedFont.pointSize() > 0 ? fixedFont.pointSize() : 10;

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Canvas Colors"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* tabs = new QTabWidget(&dialog);

    auto* canvasPage = new QWidget(tabs);
    auto* canvasForm = new QFormLayout(canvasPage);
    QVector<ColorDialogRow> canvasRows;
    for (const CanvasColorField& field : canvasColorFields()) {
        const QColor fallback = econograph::theme::appearanceColor(
            "canvas", field.key, canvasDefaultColor(dark, field.key));
        const QColor color = styleColor(
            graph->style.value(QStringLiteral("canvas")).toObject(),
            field.key, fallback);
        addColorDialogRow(&dialog, canvasForm, &canvasRows,
                          QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    tabs->addTab(canvasPage, QStringLiteral("Canvas"));

    auto* nodesPage = new QWidget(tabs);
    auto* nodesForm = new QFormLayout(nodesPage);
    QVector<ColorDialogRow> nodeRows;
    for (const NodeColorField& field : nodeColorFields()) {
        const QColor fallback = econograph::theme::appearanceColor(
            "node", field.key, QColor(field.fallback));
        const QColor color = styleColor(
            graph->style.value(QStringLiteral("node")).toObject(),
            field.key, fallback);
        addColorDialogRow(&dialog, nodesForm, &nodeRows,
                          QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    tabs->addTab(nodesPage, QStringLiteral("Default Node Colors"));

    auto* textPage = new QWidget(tabs);
    auto* textForm = new QFormLayout(textPage);
    QVector<ColorDialogRow> textRows;
    struct TextColorField {
        const char* key;
        const char* label;
        QColor fallback;
    };
    const QVector<TextColorField> textFields = {
        {"background", "Background", econograph::theme::logBackground(palette)},
        {"text", "Text", econograph::theme::logText(palette)},
        {"heading", "Heading", econograph::theme::headerText(palette)},
        {"status", "Status", econograph::theme::mutedText(palette)},
    };
    const QJsonObject textStyle =
        graph->style.value(QStringLiteral("text")).toObject();
    for (const TextColorField& field : textFields) {
        const QColor fallback = econograph::theme::appearanceColor(
            "text", field.key, field.fallback);
        const QColor color = styleColor(textStyle, field.key, fallback);
        addColorDialogRow(&dialog, textForm, &textRows,
                          QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    const QString textThemeFamily = econograph::theme::appearanceString(
        "text", "fontFamily", fallbackFamily);
    const int textThemeSize = econograph::theme::appearanceInt(
        "text", "fontSize", fallbackSize);
    auto* familyBox = new QFontComboBox(textPage);
    familyBox->setAccessibleName(QStringLiteral("Text output font family"));
    const QString currentFamily = textStyle.value(QStringLiteral("fontFamily"))
                                      .toString(textThemeFamily);
    familyBox->setCurrentFont(QFont(currentFamily.isEmpty() ? textThemeFamily
                                                            : currentFamily));
    auto* sizeBox = new QSpinBox(textPage);
    sizeBox->setRange(6, 72);
    sizeBox->setSuffix(QStringLiteral(" pt"));
    sizeBox->setAccessibleName(QStringLiteral("Text output font size"));
    const int currentSize = textStyle.value(QStringLiteral("fontSize"))
                                .toInt(textThemeSize);
    sizeBox->setValue(currentSize > 0 ? currentSize : textThemeSize);
    textForm->addRow(QStringLiteral("Font family:"), familyBox);
    textForm->addRow(QStringLiteral("Font size:"), sizeBox);
    tabs->addTab(textPage, QStringLiteral("Text Output"));

    auto* editorPage = new QWidget(tabs);
    auto* editorForm = new QFormLayout(editorPage);
    QVector<ColorDialogRow> editorRows;
    struct EditorColorField {
        const char* key;
        const char* label;
        QColor fallback;
    };
    const QVector<EditorColorField> editorFields = {
        {"background", "Background", palette.color(QPalette::Base)},
        {"text", "Text", palette.color(QPalette::Text)},
        {"gutterBackground", "Gutter background",
         dark ? QColor("#161b22") : QColor("#eef0f3")},
        {"gutterText", "Gutter text",
         dark ? QColor("#484f58") : QColor("#8a8f98")},
        {"currentLine", "Current line",
         dark ? QColor("#1e293b") : QColor("#eef2ff")},
        {"keyword", "Keywords",
         dark ? QColor("#7aa2f7") : QColor("#1d4ed8")},
        {"directive", "@ Directives",
         dark ? QColor("#bb9af7") : QColor("#7e22ce")},
        {"string", "Strings",
         dark ? QColor("#9ece6a") : QColor("#15803d")},
        {"number", "Numbers",
         dark ? QColor("#e0af68") : QColor("#b45309")},
        {"comment", "Comments",
         dark ? QColor("#6b7280") : QColor("#6e7781")},
    };
    const QJsonObject editorStyle =
        graph->style.value(QStringLiteral("editor")).toObject();
    for (const EditorColorField& field : editorFields) {
        const QColor fallback = econograph::theme::appearanceColor(
            "editor", field.key, field.fallback);
        const QColor color = styleColor(editorStyle, field.key, fallback);
        addColorDialogRow(&dialog, editorForm, &editorRows,
                          QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    const QString editorThemeFamily = econograph::theme::appearanceString(
        "editor", "fontFamily", fallbackFamily);
    const int editorThemeSize = econograph::theme::appearanceInt(
        "editor", "fontSize", fallbackSize);
    auto* editorFamilyBox = new QFontComboBox(editorPage);
    editorFamilyBox->setAccessibleName(QStringLiteral("Code editor font family"));
    const QString currentEditorFamily =
        editorStyle.value(QStringLiteral("fontFamily")).toString(editorThemeFamily);
    editorFamilyBox->setCurrentFont(
        QFont(currentEditorFamily.isEmpty() ? editorThemeFamily
                                            : currentEditorFamily));
    auto* editorSizeBox = new QSpinBox(editorPage);
    editorSizeBox->setRange(6, 72);
    editorSizeBox->setSuffix(QStringLiteral(" pt"));
    editorSizeBox->setAccessibleName(QStringLiteral("Code editor font size"));
    const int currentEditorSize =
        editorStyle.value(QStringLiteral("fontSize")).toInt(editorThemeSize);
    editorSizeBox->setValue(currentEditorSize > 0 ? currentEditorSize
                                                  : editorThemeSize);
    editorForm->addRow(QStringLiteral("Font family:"), editorFamilyBox);
    editorForm->addRow(QStringLiteral("Font size:"), editorSizeBox);
    tabs->addTab(editorPage, QStringLiteral("Code Editor"));

    auto* consolePage = new QWidget(tabs);
    auto* consoleForm = new QFormLayout(consolePage);
    QVector<ColorDialogRow> consoleRows;
    struct ConsoleColorField {
        const char* key;
        const char* label;
        QColor fallback;
    };
    const QVector<ConsoleColorField> consoleFields = {
        {"background", "Background", econograph::theme::logBackground(palette)},
        {"text", "Text", econograph::theme::logText(palette)},
        {"selection", "Selection", palette.color(QPalette::Highlight)},
    };
    const QJsonObject consoleStyle =
        graph->style.value(QStringLiteral("console")).toObject();
    for (const ConsoleColorField& field : consoleFields) {
        const QColor fallback = econograph::theme::appearanceColor(
            "console", field.key, field.fallback);
        const QColor color = styleColor(consoleStyle, field.key, fallback);
        addColorDialogRow(&dialog, consoleForm, &consoleRows,
                          QString::fromLatin1(field.key),
                          QString::fromLatin1(field.label), fallback, color);
    }
    const QString consoleThemeFamily = econograph::theme::appearanceString(
        "console", "fontFamily", fallbackFamily);
    const int consoleThemeSize = econograph::theme::appearanceInt(
        "console", "fontSize", fallbackSize);
    auto* consoleFamilyBox = new QFontComboBox(consolePage);
    consoleFamilyBox->setAccessibleName(QStringLiteral("Console font family"));
    const QString currentConsoleFamily =
        consoleStyle.value(QStringLiteral("fontFamily")).toString(consoleThemeFamily);
    consoleFamilyBox->setCurrentFont(
        QFont(currentConsoleFamily.isEmpty() ? consoleThemeFamily
                                             : currentConsoleFamily));
    auto* consoleSizeBox = new QSpinBox(consolePage);
    consoleSizeBox->setRange(6, 72);
    consoleSizeBox->setSuffix(QStringLiteral(" pt"));
    consoleSizeBox->setAccessibleName(QStringLiteral("Console font size"));
    const int currentConsoleSize =
        consoleStyle.value(QStringLiteral("fontSize")).toInt(consoleThemeSize);
    consoleSizeBox->setValue(currentConsoleSize > 0 ? currentConsoleSize
                                                    : consoleThemeSize);
    consoleForm->addRow(QStringLiteral("Font family:"), consoleFamilyBox);
    consoleForm->addRow(QStringLiteral("Font size:"), consoleSizeBox);
    tabs->addTab(consolePage, QStringLiteral("Console"));
    // All appearance tabs must remain visible at once (the tab bar otherwise
    // collapses the trailing Console tab into scroll arrows on narrow dialogs).
    tabs->tabBar()->setExpanding(true);
    tabs->tabBar()->setElideMode(Qt::ElideNone);
    dialog.setMinimumWidth(
        qMax(620, tabs->tabBar()->sizeHint().width() + 80));
    layout->addWidget(tabs);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QPushButton* reset = buttons->addButton(
        QStringLiteral("Reset Defaults"), QDialogButtonBox::ResetRole);
    QObject::connect(reset, &QPushButton::clicked, &dialog,
                     [&canvasRows, &nodeRows, &textRows, &editorRows,
                      &consoleRows, familyBox, sizeBox, editorFamilyBox,
                      editorSizeBox, consoleFamilyBox, consoleSizeBox,
                      textThemeFamily, textThemeSize, editorThemeFamily,
                      editorThemeSize, consoleThemeFamily, consoleThemeSize]() {
        for (ColorDialogRow& row : canvasRows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
        for (ColorDialogRow& row : nodeRows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
        for (ColorDialogRow& row : textRows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
        for (ColorDialogRow& row : editorRows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
        for (ColorDialogRow& row : consoleRows) {
            row.color = row.fallback;
            paintColorButton(row.button, row.color);
        }
        familyBox->setCurrentFont(QFont(textThemeFamily));
        sizeBox->setValue(textThemeSize);
        editorFamilyBox->setCurrentFont(QFont(editorThemeFamily));
        editorSizeBox->setValue(editorThemeSize);
        consoleFamilyBox->setCurrentFont(QFont(consoleThemeFamily));
        consoleSizeBox->setValue(consoleThemeSize);
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return false;

    QJsonObject style = graph->style;
    QJsonObject canvasStyle = style.value(QStringLiteral("canvas")).toObject();
    for (const ColorDialogRow& row : canvasRows) {
        if (row.color == row.fallback)
            canvasStyle.remove(row.key);
        else
            canvasStyle[row.key] = colorToStyleValue(row.color);
    }
    if (canvasStyle.isEmpty())
        style.remove(QStringLiteral("canvas"));
    else
        style[QStringLiteral("canvas")] = canvasStyle;

    QJsonObject nodeStyle = style.value(QStringLiteral("node")).toObject();
    for (const ColorDialogRow& row : nodeRows) {
        if (row.color == row.fallback)
            nodeStyle.remove(row.key);
        else
            nodeStyle[row.key] = colorToStyleValue(row.color);
    }
    if (nodeStyle.isEmpty())
        style.remove(QStringLiteral("node"));
    else
        style[QStringLiteral("node")] = nodeStyle;

    QJsonObject outTextStyle = style.value(QStringLiteral("text")).toObject();
    for (const ColorDialogRow& row : textRows) {
        if (row.color == row.fallback)
            outTextStyle.remove(row.key);
        else
            outTextStyle[row.key] = colorToStyleValue(row.color);
    }
    const QString chosenFamily = familyBox->currentFont().family();
    if (chosenFamily.isEmpty() || chosenFamily == textThemeFamily)
        outTextStyle.remove(QStringLiteral("fontFamily"));
    else
        outTextStyle[QStringLiteral("fontFamily")] = chosenFamily;
    if (sizeBox->value() == textThemeSize)
        outTextStyle.remove(QStringLiteral("fontSize"));
    else
        outTextStyle[QStringLiteral("fontSize")] = sizeBox->value();
    if (outTextStyle.isEmpty())
        style.remove(QStringLiteral("text"));
    else
        style[QStringLiteral("text")] = outTextStyle;

    QJsonObject outEditorStyle = style.value(QStringLiteral("editor")).toObject();
    for (const ColorDialogRow& row : editorRows) {
        if (row.color == row.fallback)
            outEditorStyle.remove(row.key);
        else
            outEditorStyle[row.key] = colorToStyleValue(row.color);
    }
    const QString chosenEditorFamily = editorFamilyBox->currentFont().family();
    if (chosenEditorFamily.isEmpty() || chosenEditorFamily == editorThemeFamily)
        outEditorStyle.remove(QStringLiteral("fontFamily"));
    else
        outEditorStyle[QStringLiteral("fontFamily")] = chosenEditorFamily;
    if (editorSizeBox->value() == editorThemeSize)
        outEditorStyle.remove(QStringLiteral("fontSize"));
    else
        outEditorStyle[QStringLiteral("fontSize")] = editorSizeBox->value();
    if (outEditorStyle.isEmpty())
        style.remove(QStringLiteral("editor"));
    else
        style[QStringLiteral("editor")] = outEditorStyle;

    QJsonObject outConsoleStyle = style.value(QStringLiteral("console")).toObject();
    for (const ColorDialogRow& row : consoleRows) {
        if (row.color == row.fallback)
            outConsoleStyle.remove(row.key);
        else
            outConsoleStyle[row.key] = colorToStyleValue(row.color);
    }
    const QString chosenConsoleFamily = consoleFamilyBox->currentFont().family();
    if (chosenConsoleFamily.isEmpty() || chosenConsoleFamily == consoleThemeFamily)
        outConsoleStyle.remove(QStringLiteral("fontFamily"));
    else
        outConsoleStyle[QStringLiteral("fontFamily")] = chosenConsoleFamily;
    if (consoleSizeBox->value() == consoleThemeSize)
        outConsoleStyle.remove(QStringLiteral("fontSize"));
    else
        outConsoleStyle[QStringLiteral("fontSize")] = consoleSizeBox->value();
    if (outConsoleStyle.isEmpty())
        style.remove(QStringLiteral("console"));
    else
        style[QStringLiteral("console")] = outConsoleStyle;

    if (style == graph->style) return false;
    graph->style = style;
    return true;
}

#if !defined(Q_OS_WASM)
QString findDaemonExecutable() {
    const QString env = qEnvironmentVariable("QNESTO_DAEMON");
    if (!env.isEmpty()) return env;
    const QString path =
        QStandardPaths::findExecutable(QStringLiteral("qnesto-daemon"));
    if (!path.isEmpty()) return path;
    const QString dir = QCoreApplication::applicationDirPath();
    for (const QString& candidate :
         {dir + QStringLiteral("/qnesto-daemon"),
          dir + QStringLiteral("/../haylang-studio/qnesto-daemon"),
          dir + QStringLiteral("/haylang-studio/qnesto-daemon")}) {
        const QFileInfo info(candidate);
        if (info.isFile() && info.isExecutable()) return info.absoluteFilePath();
    }
    return {};
}
#endif

} // namespace

// ---------- PortItem ----------
PortItem::PortItem(bool isOutput, int index, NodeItem* parent, const QString& label)
    : QGraphicsEllipseItem(-6, -6, 12, 12, parent),
      isOutput_(isOutput), index_(index), nodeItem_(parent), label_(label) {
    setBrush(QBrush(isOutput ? QColor("#4ade80") : QColor("#60a5fa")));
    setPen(QPen(QColor("#1e293b"), 1));
    setZValue(10);
    setAcceptHoverEvents(true);
    setAcceptedMouseButtons(Qt::NoButton);
}

void PortItem::setType(const PortType& type) {
    type_ = type;
    setBrush(QBrush(portTypeColor(type_)));
    QString tooltip = label_.isEmpty() ? QStringLiteral("port %1").arg(index_ + 1) : label_;
    tooltip += QStringLiteral(" \u2014 ") + portTypeName(type_);
    setToolTip(tooltip);
    update();
}

void PortItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    const Node* owner = nodeItem_ ? nodeItem_->node() : nullptr;
    const Graph* ownerGraph = nodeItem_ ? nodeItem_->graph() : nullptr;
    if (dimmed_) {
        painter->setBrush(QBrush(QColor("#475569")));
        painter->setPen(QPen(QColor("#334155"), 1));
    } else if (highlighted_ || hovered_) {
        painter->setBrush(QBrush(isOutput_ ? QColor("#86efac") : QColor("#93c5fd")));
        painter->setPen(QPen(QColor("#ffffff"), 2));
    } else {
        painter->setBrush(brush());
        painter->setPen(QPen(nodeStyleColor(ownerGraph, owner, "portOutline", QColor("#1e293b")), 1));
    }
    painter->drawEllipse(rect());
    // Draw label or cardinal inside the node
    QString display = label_.isEmpty() ? QString::number(index_ + 1) : label_;
    painter->setPen(QPen(dimmed_ ? QColor("#64748b")
                                 : nodeStyleColor(ownerGraph, owner, "portText", QColor("#e2e8f0"))));
    QFont font = painter->font();
    font.setPointSize(8);
    painter->setFont(font);
    // Same distance from port for both IN and OUT labels (12px from port edge)
    QFontMetrics fm(font);
    int textWidth = fm.horizontalAdvance(display);
    if (isOutput_) {
        painter->drawText(QPointF(-textWidth - 12, 4), display);
    } else {
        painter->drawText(QPointF(12, 4), display);
    }
}

void PortItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    QGraphicsEllipseItem::mousePressEvent(event);
}

void PortItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = true;
    update();
    // If wiring, highlight as potential target
    QGraphicsScene* sc = scene();
    if (sc) {
        for (QGraphicsView* v : sc->views()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(v)) {
                if (canvas->connectingFrom() && !isOutput_) {
                    setHighlighted(true);
                }
            }
        }
    }
}

void PortItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = false;
    // Don't unhighlight if this is the source port during wiring
    QGraphicsScene* sc = scene();
    bool isSource = false;
    if (sc) {
        for (QGraphicsView* v : sc->views()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(v)) {
                if (canvas->connectingFrom() == this) isSource = true;
            }
        }
    }
    if (!isSource) highlighted_ = false;
    update();
}

// ---------- NodeItem ----------
NodeItem::NodeItem(int nodeId, Graph* graph, QGraphicsItem* parent)
    : QGraphicsRectItem(0, 0, 120, 80, parent), nodeId_(nodeId), graph_(graph) {
    Node* node = this->node();
    if (node) {
        setRect(0, 0, node->width, node->height);
        setPos(node->x, node->y);
    }
    setBrush(QBrush(nodeStyleColor(graph_, node, "background", QColor("#1e293b"))));
    setPen(QPen(nodeStyleColor(graph_, node, "border", QColor("#475569")), 1.5));
    setFlags(QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemIsSelectable |
             QGraphicsItem::ItemSendsGeometryChanges);
    setZValue(5);
    updatePorts();
}

Node* NodeItem::node() const {
    return graph_ ? graph_->find(nodeId_) : nullptr;
}

void NodeItem::updatePorts() {
    for (auto* p : inputPorts_) { if (scene()) scene()->removeItem(p); delete p; }
    for (auto* p : outputPorts_) { if (scene()) scene()->removeItem(p); delete p; }
    inputPorts_.clear();
    outputPorts_.clear();

    Node* n = node();
    if (!n) return;
    // Port area starts after title (leave ~24px margin at top)
    float portTop = 24.0f;
    float portHeight = n->height - portTop;
    for (int i = 0; i < n->nIn; ++i) {
        QString label;
        if (i < (int)n->inLabels.size()) label = QString::fromStdString(n->inLabels[i]);
        auto* port = new PortItem(false, i, this, label);
        port->setType(i < (int)n->inTypes.size() ? n->inTypes[i] : PortType{});
        float y = portTop + (portHeight / (n->nIn + 1)) * (i + 1);
        port->setPos(0, y);
        inputPorts_.push_back(port);
    }
    for (int i = 0; i < n->nOut; ++i) {
        QString label;
        if (i < (int)n->outLabels.size()) label = QString::fromStdString(n->outLabels[i]);
        auto* port = new PortItem(true, i, this, label);
        port->setType(i < (int)n->outTypes.size() ? n->outTypes[i] : PortType{});
        float y = portTop + (portHeight / (n->nOut + 1)) * (i + 1);
        port->setPos(n->width, y);
        outputPorts_.push_back(port);
    }
}

PortItem* NodeItem::inputPort(int idx) const {
    if (idx >= 0 && idx < (int)inputPorts_.size()) return inputPorts_[idx];
    return nullptr;
}

PortItem* NodeItem::outputPort(int idx) const {
    if (idx >= 0 && idx < (int)outputPorts_.size()) return outputPorts_[idx];
    return nullptr;
}

void NodeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    Node* state = node();
    const QColor background = nodeStyleColor(graph_, state, "background", QColor("#1e293b"));
    const QColor border = nodeStyleColor(graph_, state, "border", QColor("#475569"));
    // Selection highlight
    if (isSelected()) {
        painter->setPen(QPen(nodeStyleColor(graph_, state, "selectedBorder",
                                            QColor("#3b82f6")), 2.5));
        painter->setBrush(QBrush(nodeStyleColor(graph_, state, "selectedBackground",
                                                QColor("#1e3a5f"))));
    } else {
        painter->setBrush(QBrush(background));
        painter->setPen(QPen(border, 1.5));
    }
    painter->drawRoundedRect(rect(), 6, 6);
    QColor executionBorder;
    if (state && !state->scriptError.empty())
        executionBorder = nodeStyleColor(graph_, state, "errorBorder", QColor("#f85149"));
    else if (executing_)
        executionBorder = nodeStyleColor(graph_, state, "runningBorder", QColor("#f59e0b"));
    else if (lastExecuted_)
        executionBorder = nodeStyleColor(graph_, state, "doneBorder", QColor("#22c55e"));
    if (executionBorder.isValid()) {
        painter->setPen(QPen(executionBorder, 2.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(rect(), 6, 6);
    }
    if (state && state->breakpoint) {
        painter->setPen(QPen(nodeStyleColor(graph_, state, "breakpointOutline",
                                            QColor("#7f1d1d")), 1));
        painter->setBrush(nodeStyleColor(graph_, state, "breakpoint", QColor("#ef4444")));
        painter->drawEllipse(QPointF(rect().right() - 10, 10), 5, 5);
    }
    painter->setPen(QPen(nodeStyleColor(graph_, state, "title", QColor("#e2e8f0"))));
    QFont font = painter->font();
    font.setBold(true);
    font.setPointSize(9);
    painter->setFont(font);
    QString title;
    Node* n = node();
    if (n) {
        if (!n->title.empty()) title = QString::fromStdString(n->title);
        else if (n->type == NodeType::Script) title = "script";
        else title = "node";
    } else {
        title = "node";
    }
    painter->drawText(rect().adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft, title);
    font.setBold(false);
    font.setPointSize(8);
    painter->setFont(font);
    painter->setPen(QPen(nodeStyleColor(graph_, state, "subtitle", QColor("#94a3b8"))));
    QString typeLabel = (n && n->type == NodeType::Script) ? "script" :
                        (n && n->type == NodeType::Scope) ? "scope" : "node";
    painter->drawText(rect().adjusted(8, 18, -8, -4), Qt::AlignTop | Qt::AlignLeft, typeLabel);
}

void NodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    // Save position for undo
    dragStartPos_ = pos();
    // Output ports start a forward connection
    for (auto* port : outputPorts_) {
        if (port->contains(port->mapFromScene(event->scenePos()))) {
            if (scene() && !scene()->views().isEmpty()) {
                if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                    canvas->startWiring(port, false);
                }
            }
            event->accept();
            return;
        }
    }
    // Input ports start a reverse connection
    for (auto* port : inputPorts_) {
        if (port->contains(port->mapFromScene(event->scenePos()))) {
            if (scene() && !scene()->views().isEmpty()) {
                if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                    canvas->startWiring(port, true);
                }
            }
            event->accept();
            return;
        }
    }
    QGraphicsRectItem::mousePressEvent(event);
}

void NodeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    // Create move undo command if position changed
    if (pos() != dragStartPos_) {
        if (scene() && !scene()->views().isEmpty()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                QPointF oldPos = dragStartPos_;
                QPointF newPos = pos();
                // Stores the node id, never the item: the scene is rebuilt
                // whenever ports change, so item pointers would dangle.
                class MoveNodeCommand : public QUndoCommand {
                public:
                    MoveNodeCommand(GraphCanvas* canvas, int nodeId,
                                   QPointF oldPos, QPointF newPos)
                        : canvas_(canvas), nodeId_(nodeId),
                          oldPos_(oldPos), newPos_(newPos) {
                        setText("Move Node");
                    }
                    void redo() override { moveTo(newPos_); }
                    void undo() override { moveTo(oldPos_); }
                private:
                    void moveTo(QPointF p) {
                        if (auto* n = canvas_->graph()->find(nodeId_)) {
                            n->x = p.x();
                            n->y = p.y();
                        }
                        for (QGraphicsItem* it : canvas_->scene()->items())
                            if (auto* ni = dynamic_cast<NodeItem*>(it))
                                if (ni->nodeId() == nodeId_) ni->setPos(p);
                        canvas_->notifyGraphChanged();
                    }
                    GraphCanvas* canvas_;
                    int nodeId_;
                    QPointF oldPos_, newPos_;
                };
                canvas->undoStack()->push(
                    new MoveNodeCommand(canvas, nodeId(), oldPos, newPos));
            }
        }
    }
    QGraphicsRectItem::mouseReleaseEvent(event);
}

QVariant NodeItem::itemChange(GraphicsItemChange change, const QVariant& value) {
    if (change == QGraphicsItem::ItemSelectedHasChanged) {
        if (value.toBool()) {
            setZValue(100);  // bring to front
        } else {
            setZValue(5);    // restore
        }
    }
    if (change == QGraphicsItem::ItemPositionHasChanged) {
        if (auto* n = node()) { n->x = pos().x(); }
        if (auto* n = node()) { n->y = pos().y(); }
        if (scene()) {
            for (QGraphicsItem* item : scene()->items()) {
                if (auto* wire = dynamic_cast<WireItem*>(item)) {
                    if ((wire->fromPort() && wire->fromPort()->nodeItem() == this) ||
                        (wire->toPort() && wire->toPort()->nodeItem() == this))
                        wire->updatePath();
                }
            }
        }
    }
    return QGraphicsRectItem::itemChange(change, value);
}

// ---------- WireItem ----------
WireItem::WireItem(PortItem* from, PortItem* to, bool feedback)
    : QGraphicsPathItem(), from_(from), to_(to), feedback_(feedback) {
    QPen wirePen(feedback ? QColor("#f59e0b") : QColor("#64748b"), 2);
    if (feedback) wirePen.setStyle(Qt::DashLine);
    setPen(wirePen);
    setFlag(QGraphicsItem::ItemIsSelectable, true);
    setAcceptHoverEvents(true);
    setCursor(Qt::PointingHandCursor);
    setZValue(1);
    updatePath();
}

void WireItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                     QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    QPen wirePen = pen();
    if (invalid_) {
        wirePen.setColor(QColor("#f85149"));
        wirePen.setStyle(Qt::DashLine);
        wirePen.setWidthF(2.0);
    }
    if (isSelected()) {
        wirePen.setColor(QColor("#3b82f6"));
        wirePen.setWidthF(3.0);
    } else if (hovered_) {
        wirePen.setColor(feedback_ ? QColor("#fbbf24") : QColor("#94a3b8"));
        wirePen.setWidthF(2.5);
    }
    painter->setPen(wirePen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(path());
}

QPainterPath WireItem::shape() const {
    QPainterPathStroker stroker;
    stroker.setWidth(12);
    return stroker.createStroke(path());
}

void WireItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = true;
    update();
}

void WireItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = false;
    update();
}

void WireItem::updatePath() {
    if (!from_ || !to_) return;
    QPointF start = from_->scenePos();
    QPointF end = to_->scenePos();

    QPainterPath path;
    QPointF arrowFrom = start;
    QPointF endEdge = end;

    if (from_->nodeItem() && from_->nodeItem() == to_->nodeItem()) {
        // Self-loop: route around the node so the wire stays visible and
        // selectable outside the node body.
        const QRectF box = from_->nodeItem()->sceneBoundingRect();
        const double side = 26.0;
        const double lift = 26.0;
        const QPointF p1(start.x() + side, start.y());
        const QPointF p2(start.x() + side, box.top() - lift);
        const QPointF p3(end.x() - side, box.top() - lift);
        const QPointF p4(end.x() - side, end.y());
        QPointF dir = end - p4;
        const double len = std::sqrt(dir.x() * dir.x() + dir.y() * dir.y());
        endEdge = len > 0 ? end - (dir / len) * 6.0 : end;
        path.moveTo(start);
        path.lineTo(p1);
        path.lineTo(p2);
        path.lineTo(p3);
        path.lineTo(p4);
        path.lineTo(endEdge);
        arrowFrom = p4;
    } else {
        // Offset the end to the port edge (port radius ~6).
        const double portRadius = 6.0;
        QPointF dir = end - start;
        const double len = std::sqrt(dir.x() * dir.x() + dir.y() * dir.y());
        endEdge = len > 0 ? end - (dir / len) * portRadius : end;
        const double dx = endEdge.x() - start.x();
        const double ctrl = std::abs(dx) * 0.5;
        path.moveTo(start);
        path.cubicTo(start.x() + ctrl, start.y(),
                     endEdge.x() - ctrl, endEdge.y(),
                     endEdge.x(), endEdge.y());
        arrowFrom = path.pointAtPercent(0.95);
    }

    // Arrow head at the destination port edge.
    const double angle = std::atan2(endEdge.y() - arrowFrom.y(),
                                    endEdge.x() - arrowFrom.x());
    const double arrowSize = 8;
    const QPointF arrowP1 = endEdge - QPointF(std::cos(angle - M_PI / 6) * arrowSize,
                                              std::sin(angle - M_PI / 6) * arrowSize);
    const QPointF arrowP2 = endEdge - QPointF(std::cos(angle + M_PI / 6) * arrowSize,
                                              std::sin(angle + M_PI / 6) * arrowSize);
    path.moveTo(arrowP1);
    path.lineTo(endEdge);
    path.lineTo(arrowP2);
    setPath(path);
}

// View command relay
class ViewRelay : public qnesto::sdk::Subscriber {
public:
    explicit ViewRelay(GraphCanvas* canvas) : canvas_(canvas) {}
    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value()) return;
        try {
            std::string text = std::any_cast<std::string>(payload);
            // Parse cmd field
            std::string cmd;
            size_t pos = text.find("cmd=");
            if (pos != std::string::npos) {
                cmd = text.substr(pos + 4);
                size_t end = cmd.find(' ');
                if (end != std::string::npos) cmd = cmd.substr(0, end);
            }
            if (!canvas_) return;
            if (cmd == "zoom_in") {
                canvas_->scale(1.15, 1.15);
            } else if (cmd == "zoom_out") {
                canvas_->scale(1.0 / 1.15, 1.0 / 1.15);
            } else if (cmd == "zoom_reset") {
                canvas_->resetTransform();
            }
        } catch (const std::bad_any_cast&) {}
    }
private:
    GraphCanvas* canvas_;
};

// ---------- GraphCanvas ----------
GraphCanvas::GraphCanvas(Graph* graph, QWidget* parent)
    : QGraphicsView(parent), graph_(graph) {
    scene_ = new QGraphicsScene(this);
    scene_->setSceneRect(0, 0, 10000, 10000);
    setScene(scene_);
    // Default scrollbars visible
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // Start at top-left corner (delayed to ensure range is set)
    QTimer::singleShot(0, this, [this]() {
        horizontalScrollBar()->setValue(0);
        verticalScrollBar()->setValue(0);
    });
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::RubberBandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    applyCanvasStyle();

    savedState_ = graph_ ? graph_->toJson() : QJsonObject{};
    runner_ = new GraphRunner(graph_, this);
    connect(runner_, &GraphRunner::stepped, this, &GraphCanvas::stepped);
    connect(runner_, &GraphRunner::logMessage, this, &GraphCanvas::logMessage);
    connect(runner_, &GraphRunner::runStateChanged, this, &GraphCanvas::runStateChanged);
    connect(runner_, &GraphRunner::stepExecuted, this,
            [this](int nodeId, int iteration, int step, const QString& title) {
                refreshSelectionAfterNode(nodeId);
                emit stepExecuted(nodeId, iteration, step, title);
            });
    connect(runner_, &GraphRunner::debugPaused, this, &GraphCanvas::debugPaused);
    connect(runner_, &GraphRunner::debugPausedAfter, this, &GraphCanvas::debugPausedAfter);
    connect(runner_, &GraphRunner::debugStoppedByMacro, this,
            &GraphCanvas::debugStoppedByMacro);
    connect(runner_, &GraphRunner::iterationStarted, this, &GraphCanvas::iterationStarted);
    connect(runner_, &GraphRunner::dirtyStateChanged, this,
            &GraphCanvas::dirtyStateChanged);
    connect(runner_, &GraphRunner::debugFinished, this, &GraphCanvas::debugFinished);
    connect(runner_, &GraphRunner::debugStopped, this, &GraphCanvas::debugStopped);
    connect(runner_, &GraphRunner::nodeStateChanged, this,
            [this](int nodeId) { updateNodeItem(nodeId); });
    connect(runner_, &GraphRunner::executionStateChanged, this,
            &GraphCanvas::refreshExecutionHighlight);
    connect(runner_, &GraphRunner::graphReset, this, &GraphCanvas::rebuildFromGraph);
    connect(liveRuntime(), &ModelRuntime::published, this,
            [this](quint64) { refreshSelectionOutputs(true); });
}

GraphCanvas::~GraphCanvas() {
    // Scene teardown emits selectionChanged while it clears items; detach it
    // first so controllers do not query shell state during destruction.
    if (scene_) scene_->disconnect();
#if !defined(Q_OS_WASM)
    // Do not run the failure path while the canvas is being destroyed: the
    // client and process signals would emit into a half-destroyed widget.
    if (daemon_) {
        daemon_->disconnect(this);
        daemon_ = nullptr;
    }
    if (daemonProcess_) {
        daemonProcess_->disconnect(this);
        if (daemonProcess_->state() != QProcess::NotRunning) {
            daemonProcess_->kill();
            daemonProcess_->waitForFinished(300);
        }
        daemonProcess_ = nullptr;
    }
#endif
    // The runner stops hay-server and any one-shot process in its destructor.
    delete runner_;
    runner_ = nullptr;
    delete graph_;
    graph_ = nullptr;
}

void GraphCanvas::refreshExecutionHighlight() {
#if !defined(Q_OS_WASM)
    const bool remote = daemon_ || daemonStarting_;
    const int executing = remote ? -1 : executingNode();
    const int lastExecuted = remote ? remoteLast_ : lastExecutedNode();
#else
    const int executing = executingNode();
    const int lastExecuted = lastExecutedNode();
#endif
    for (QGraphicsItem* item : scene_->items())
        if (auto* ni = dynamic_cast<NodeItem*>(item))
            ni->setExecutionState(ni->nodeId() == executing,
                                  ni->nodeId() == lastExecuted);
}

void GraphCanvas::updateNodeItem(int nodeId) {
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    const QString tooltip = node ? QString::fromStdString(node->scriptError)
                                 : QString();
    for (QGraphicsItem* item : scene_->items())
        if (auto* ni = dynamic_cast<NodeItem*>(item))
            if (ni->nodeId() == nodeId) {
                ni->setToolTip(tooltip);
                ni->update();
            }
}

bool GraphCanvas::isRunning() const {
#if !defined(Q_OS_WASM)
    if (daemon_ || daemonStarting_)
        return remoteRunning_ || daemonStarting_;
#endif
    return runner_ && runner_->isRunning();
}

bool GraphCanvas::hasSession() const {
#if !defined(Q_OS_WASM)
    if (daemon_ || daemonStarting_)
        return remoteSession_ || daemonStarting_;
#endif
    return runner_ && runner_->hasSession();
}

void GraphCanvas::dispatchLocal(DaemonOp op) {
    if (!runner_) return;
    runner_->setObservedOutputs(observedOutputKeys(),
                                usesSelectiveMaterialization());
    switch (op) {
    case DaemonOp::Run: runner_->startRun(); break;
    case DaemonOp::Debug: runner_->startDebug(); break;
    case DaemonOp::DirtyRun: runner_->startDirtyRun(); break;
    case DaemonOp::Step: runner_->stepOnce(); break;
    case DaemonOp::Stop: runner_->stopRun(); break;
    case DaemonOp::Reset: runner_->resetRun(); break;
    case DaemonOp::None: break;
    }
}

void GraphCanvas::startDaemonOrLocal(DaemonOp op) {
    if (op == DaemonOp::None) return;
#if !defined(Q_OS_WASM)
    if (daemonUsable()) {
        pendingDaemonOp_ = op;
        daemonAwaitingRun_ = op == DaemonOp::Run || op == DaemonOp::Debug ||
                             op == DaemonOp::DirtyRun || op == DaemonOp::Step;
        remoteRunning_ = op == DaemonOp::Run || op == DaemonOp::Debug ||
                         op == DaemonOp::DirtyRun;
        remoteSession_ = true;
        if (!daemonReady_)
            emit runStateChanged(remoteRunning_);
        if (ensureDaemon()) flushDaemonCommand();
        return;
    }
#endif
    dispatchLocal(op);
}

void GraphCanvas::startRun() { startDaemonOrLocal(DaemonOp::Run); }
void GraphCanvas::startDebug() { startDaemonOrLocal(DaemonOp::Debug); }
void GraphCanvas::startDirtyRun() { startDaemonOrLocal(DaemonOp::DirtyRun); }
void GraphCanvas::stepRun() { startDaemonOrLocal(DaemonOp::Step); }
void GraphCanvas::stepOnce() { startDaemonOrLocal(DaemonOp::Step); }
void GraphCanvas::stopRun() { startDaemonOrLocal(DaemonOp::Stop); }
void GraphCanvas::resetRun() { startDaemonOrLocal(DaemonOp::Reset); }

void GraphCanvas::toggleBreakpoint(int nodeId) {
#if !defined(Q_OS_WASM)
    daemonGraphStale_ = true;
#endif
    if (runner_) runner_->toggleBreakpoint(nodeId);
}

void GraphCanvas::markNodeDirty(int nodeId) {
#if !defined(Q_OS_WASM)
    daemonGraphStale_ = true;
#endif
    if (runner_) runner_->markNodeDirty(nodeId);
}

bool GraphCanvas::isModified() const {
    return graph_ && graph_->toJson() != savedState_;
}

void GraphCanvas::markSaved() {
    if (graph_) savedState_ = graph_->toJson();
}

void GraphCanvas::notifyGraphChanged() {
    emit graphChanged();
}

bool GraphCanvas::usesSelectiveMaterialization() const {
#if defined(Q_OS_WASM)
    return false;
#else
    if (!host_) return false;
    if (graph_) {
        for (const Node& node : graph_->nodes) {
            for (const std::string& label : node.outLabels)
                if (label == "selection") return false;
        }
    }
    return true;
#endif
}

QSet<quint64> GraphCanvas::observedOutputKeys() const {
    QSet<quint64> keys;
    if (!graph_) return keys;
    for (const Node& node : graph_->nodes) {
        for (int port = 0; port < int(node.outGraphs.size()); ++port)
            if (node.outGraphs[port].present)
                keys.insert(outputKey(node.id, port));
        for (const DataFrameViewSpec& spec : node.dataFrameViews)
            if (spec.error.isEmpty() && spec.port >= 0 && spec.port < node.nOut)
                keys.insert(outputKey(node.id, spec.port));
        for (const TextViewSpec& spec : node.textViews)
            if (spec.error.isEmpty() && spec.port >= 0 && spec.port < node.nOut)
                keys.insert(outputKey(node.id, spec.port));
    }
    // Open live panels are observed too (for example a restored view whose
    // directive was removed from the script).
    for (QWidget* page : QApplication::allWidgets()) {
        if (!page) continue;
        if (page->property("econographCanvas").value<QObject*>() != this)
            continue;
        int nodeId = -1;
        int port = -1;
        if (page->property("econographGraphView").toBool()) {
            nodeId = page->property("econographGraphNode").toInt();
            port = page->property("econographGraphPort").toInt();
        } else if (page->property("econographDataFrameView").toBool()) {
            nodeId = page->property("econographDataFrameNode").toInt();
            port = page->property("econographDataFramePort").toInt();
        } else if (page->property("econographTextView").toBool()) {
            nodeId = page->property("econographTextNode").toInt();
            port = page->property("econographTextPort").toInt();
        }
        if (nodeId >= 0 && port >= 0)
            keys.insert(outputKey(nodeId, port));
    }
    return keys;
}

void GraphCanvas::refreshObservedOutputs() {
    if (runner_) runner_->setObservedOutputs(observedOutputKeys(),
                                             usesSelectiveMaterialization());
#if !defined(Q_OS_WASM)
    daemonWatchDirty_ = true;
    pushDaemonWatch();
#endif
}

void GraphCanvas::pushDaemonWatch() {
#if !defined(Q_OS_WASM)
    if (!daemon_ || !daemonReady_ || !daemonWatchDirty_) return;
    daemonWatchDirty_ = false;
    if (!usesSelectiveMaterialization()) {
        daemon_->watch({}, true);
        return;
    }
    QList<QPair<int, int>> outputs;
    const QSet<quint64> keys = observedOutputKeys();
    for (quint64 key : keys) {
        outputs.append({int(key >> 32), int(key & 0xffffffffu)});
    }
    daemon_->watch(outputs, false);
#endif
}

void GraphCanvas::ensureOutputMaterialized(int nodeId, int port) {
    if (!graph_ || nodeId < 0 || port < 0) return;
    Node* node = graph_->find(nodeId);
    if (!node || port >= int(node->outputs.size())) return;
    const PortValue& current = node->outputs[port];
    if (!current.hasValue || current.materialized || current.sessionRef.isEmpty())
        return;
    const quint64 key = outputKey(nodeId, port);
    if (pendingMaterializations_.contains(key)) return;
    const quint64 epoch = materializationEpoch_;
    pendingMaterializations_.insert(key);
    QPointer<GraphCanvas> guard(this);
#if !defined(Q_OS_WASM)
    if (daemonReady_ && daemon_ && daemon_->isConnected()) {
        daemon_->requestOutput(
            nodeId, port + 1,
            [guard, nodeId, port, key, epoch](bool ok,
                                              const QJsonObject& response,
                                              const QString& error) {
                if (!guard) return;
                guard->pendingMaterializations_.remove(key);
                if (epoch != guard->materializationEpoch_) return;
                if (!ok) {
                    emit guard->logMessage(
                        QStringLiteral("cannot fetch output: %1").arg(error));
                    return;
                }
                Node* node = guard->graph_ ? guard->graph_->find(nodeId)
                                           : nullptr;
                if (!node || port < 0 || port >= int(node->outputs.size()))
                    return;
                const QString reference = node->outputs[port].sessionRef;
                PortValue value = portFromEnvelope(
                    response.value(QStringLiteral("value")).toObject());
                value.sessionRef = reference;
                if (value.sessionRef.isEmpty())
                    value.sessionRef = QStringLiteral("__n%1_out_%2")
                                           .arg(nodeId).arg(port + 1);
                value.materialized = true;
                node->outputs[port] = value;
                emit guard->outputMaterialized(nodeId, port);
            });
        return;
    }
#endif
    if (runner_) {
        runner_->materializeOutput(
            nodeId, port,
            [guard, nodeId, port, key, epoch](bool ok, const QString& error) {
                if (!guard) return;
                guard->pendingMaterializations_.remove(key);
                if (epoch != guard->materializationEpoch_) return;
                if (!ok) {
                    emit guard->logMessage(
                        QStringLiteral("cannot fetch output: %1").arg(error));
                    return;
                }
                emit guard->outputMaterialized(nodeId, port);
            });
    }
}

static quint64 selectionHash(int nodeId, int port) {
    return (quint64(quint32(nodeId)) << 32) | quint32(port);
}

int GraphCanvas::selectionPortFor(int nodeId) const {
    if (!graph_) return -1;
    const Node* node = graph_->find(nodeId);
    if (!node) return -1;
    for (int i = 0; i < int(node->outLabels.size()); ++i)
        if (QString::fromStdString(node->outLabels[i]) ==
            QLatin1String("selection"))
            return i;
    return -1;
}

void GraphCanvas::setSelection(int nodeId, int port,
                               const QList<int>& rows) {
    const quint64 key = selectionHash(nodeId, port);
    if (selections_.value(key) == rows) return;
    selections_.insert(key, rows);
    emit selectionChanged(nodeId, port, rows);
    if (selectionPortFor(nodeId) >= 0)
        applySelectionOutput(nodeId, port, rows);
}

QList<int> GraphCanvas::selectionFor(int nodeId, int port) const {
    return selections_.value(selectionHash(nodeId, port));
}

void GraphCanvas::addSelectionOutput(int nodeId) {
    if (!graph_) return;
    Node* node = graph_->find(nodeId);
    if (!node || selectionPortFor(nodeId) >= 0) return;
    node->outLabels.push_back("selection");
    node->outTypes.push_back(PortType{PortTypeKind::DataFrame});
    ++node->nOut;
    node->outputs.resize(node->nOut);
    node->initialOutputs.resize(node->nOut);
    node->outGraphs.resize(node->nOut);
    rebuildFromGraph();
    int sourcePort = -1;
    for (int i = 0; i + 1 < node->nOut; ++i) {
        if (node->outputs[i].hasValue &&
            node->outputs[i].kind == PortKind::DataFrame) {
            sourcePort = i;
            break;
        }
    }
    if (sourcePort >= 0) applySelectionOutput(nodeId, sourcePort, {});
    for (auto it = selections_.constBegin();
         it != selections_.constEnd(); ++it) {
        if (int(it.key() >> 32) != nodeId) continue;
        applySelectionOutput(nodeId, int(it.key()), it.value());
        break;
    }
    notifyGraphChanged();
}

void GraphCanvas::applySelectionOutput(int nodeId, int port,
                                       const QList<int>& rows) {
    if (!graph_) return;
    Node* node = graph_->find(nodeId);
    if (!node) return;
    const int selectionPort = selectionPortFor(nodeId);
    if (selectionPort < 0 || port < 0 || port >= int(node->outputs.size()))
        return;
    const PortValue& source = node->outputs[port];
    if (!source.hasValue || source.kind != PortKind::DataFrame) return;
    QList<int> ordered = rows;
    std::sort(ordered.begin(), ordered.end());
    ordered.erase(std::unique(ordered.begin(), ordered.end()),
                  ordered.end());
    const QJsonArray sourceColumns =
        source.rich.value(QStringLiteral("columns")).toArray();
    QJsonArray columns;
    int count = 0;
    for (const QJsonValue& entry : sourceColumns) {
        const QJsonObject column = entry.toObject();
        const QJsonArray values =
            column.value(QStringLiteral("values")).toArray();
        QJsonArray projected;
        for (int row : ordered) {
            if (row < 0 || row >= values.size()) continue;
            projected.append(values.at(row));
        }
        QJsonObject copy = column;
        copy[QStringLiteral("values")] = projected;
        columns.append(copy);
        count = projected.size();
    }
    PortValue subset;
    subset.kind = PortKind::DataFrame;
    subset.hasValue = true;
    subset.rich = QJsonObject{{QStringLiteral("kind"),
                               QStringLiteral("dataframe")},
                              {QStringLiteral("n"), count},
                              {QStringLiteral("columns"), columns}};
    if (node->outputs[selectionPort].hasValue &&
        node->outputs[selectionPort].kind == PortKind::DataFrame &&
        node->outputs[selectionPort].rich == subset.rich)
        return;
    node->outputs[selectionPort] = subset;
    if (applyingSelection_) return;
    bool downstream = false;
    for (const Edge& edge : graph_->edges) {
        if (edge.from != nodeId || edge.fromPort != selectionPort) continue;
        markNodeDirty(edge.to);
        downstream = true;
    }
    if (downstream) liveRuntime()->refreshNow();
}

void GraphCanvas::refreshSelectionOutputs(bool allowRefresh) {
    if (!graph_) return;
    applyingSelection_ = !allowRefresh;
    for (const Node& node : graph_->nodes) {
        const int selectionPort = selectionPortFor(node.id);
        if (selectionPort < 0) continue;
        int sourcePort = -1;
        for (int i = 0; i < node.nOut; ++i) {
            if (i == selectionPort) continue;
            if (i < int(node.outputs.size()) &&
                node.outputs[i].hasValue &&
                node.outputs[i].kind == PortKind::DataFrame) {
                sourcePort = i;
                break;
            }
        }
        if (sourcePort < 0) {
            Node* mutableNode = graph_->find(node.id);
            if (mutableNode && selectionPort < int(mutableNode->outputs.size()) &&
                !mutableNode->outputs[selectionPort].hasValue) {
                PortValue empty;
                empty.kind = PortKind::DataFrame;
                empty.hasValue = true;
                empty.rich = QJsonObject{
                    {QStringLiteral("kind"), QStringLiteral("dataframe")},
                    {QStringLiteral("n"), 0},
                    {QStringLiteral("columns"), QJsonArray()}};
                mutableNode->outputs[selectionPort] = empty;
            }
            continue;
        }
        QList<int> rows;
        for (auto it = selections_.constBegin();
             it != selections_.constEnd(); ++it)
            if (int(it.key() >> 32) == node.id) {
                rows = it.value();
                break;
            }
        applySelectionOutput(node.id, sourcePort, rows);
    }
    applyingSelection_ = false;
}

void GraphCanvas::refreshSelectionAfterNode(int nodeId) {
    if (applyingSelection_ || !graph_) return;
    const int selectionPort = selectionPortFor(nodeId);
    if (selectionPort < 0) return;
    const Node* node = graph_->find(nodeId);
    if (!node) return;
    int sourcePort = -1;
    for (int i = 0; i < node->nOut; ++i) {
        if (i == selectionPort) continue;
        if (i < int(node->outputs.size()) &&
            node->outputs[i].hasValue &&
            node->outputs[i].kind == PortKind::DataFrame) {
            sourcePort = i;
            break;
        }
    }
    if (sourcePort < 0) return;
    QList<int> rows;
    for (auto it = selections_.constBegin();
         it != selections_.constEnd(); ++it)
        if (int(it.key() >> 32) == nodeId) {
            rows = it.value();
            break;
        }
    applyingSelection_ = true;
    applySelectionOutput(nodeId, sourcePort, rows);
    applyingSelection_ = false;
}

void GraphCanvas::markAllDirty() {
#if !defined(Q_OS_WASM)
    daemonGraphStale_ = true;
#endif
    if (runner_) runner_->markAllDirty();
}

bool GraphCanvas::hasDirtyNodes() const {
    return runner_ && runner_->hasDirtyNodes();
}

bool GraphCanvas::daemonUsable() const {
#if defined(Q_OS_WASM)
    return false;
#else
    // Selection outputs live in the local Graph; the daemon runs a separate
    // copy and cannot see them. Keep selection graphs on the local runner.
    if (graph_) {
        for (const Node& node : graph_->nodes)
            for (const std::string& label : node.outLabels)
                if (label == "selection") return false;
    }
    if (daemonFailed_) return false;
    if (qEnvironmentVariableIsSet("QNESTO_DAEMON_FORCE")) return true;
    if (projectPath_.isEmpty()) return false;
    return !findDaemonExecutable().isEmpty();
#endif
}

bool GraphCanvas::ensureDaemon() {
#if defined(Q_OS_WASM)
    return false;
#else
    if (daemonReady_ && daemon_ && daemon_->isConnected()) return true;
    if (daemonStarting_) return false;
    const QString executable = findDaemonExecutable();
    if (executable.isEmpty()) {
        daemonFailed_ = true;
        return false;
    }
    daemonStarting_ = true;
    daemonStdout_.clear();
    daemonSocket_ = QStringLiteral("qnesto-%1-%2")
                        .arg(QCoreApplication::applicationPid())
                        .arg(quintptr(this), 0, 16);

    if (!daemon_) {
        daemon_ = new DaemonClient(this);
        connect(daemon_, &DaemonClient::log, this, &GraphCanvas::logMessage);
        connect(daemon_, &DaemonClient::runState, this,
                &GraphCanvas::daemonRunState);
        connect(daemon_, &DaemonClient::published, this,
                [this](quint64 version, const QJsonArray& outputs,
                       const QJsonArray& errors) {
                    daemonVersion_ = version;
                    applyPublished(outputs, errors);
                    emit stepped();
                });
        connect(daemon_, &DaemonClient::stepped, this,
                [this](int node, int iteration, int step, const QString& title) {
                    remoteLast_ = node;
                    emit stepExecuted(node, iteration, step, title);
                    refreshExecutionHighlight();
                });
        connect(daemon_, &DaemonClient::paused, this,
                [this](int node, int iteration, int step, const QString& title,
                       bool after) {
                    if (after)
                        emit debugPausedAfter(node, iteration, step, title);
                    else
                        emit debugPaused(node, iteration, step, title);
                });
        connect(daemon_, &DaemonClient::finished, this,
                [this]() { emit debugFinished(); });
        connect(daemon_, &DaemonClient::stopped, this,
                [this]() { emit debugStopped(); });
        connect(daemon_, &DaemonClient::macroStop, this,
                [this](int node, int iteration, int step, const QString& title,
                       const QString& reason, bool assertFailure) {
                    emit debugStoppedByMacro(node, iteration, step, title,
                                             reason, assertFailure);
                });
        connect(daemon_, &DaemonClient::connectionLost, this, [this]() {
            daemonFailed(QStringLiteral("daemon connection lost"));
        });
    }

    daemonProcess_ = new QProcess(this);
    connect(daemonProcess_, &QProcess::readyReadStandardOutput, this, [this]() {
        if (!daemonProcess_) return;
        daemonStdout_ += daemonProcess_->readAllStandardOutput();
        if (!daemonStarting_ || daemonReady_) return;
        if (!daemonStdout_.contains("\"listening\"")) return;
        QString error;
        if (!daemon_->connectTo(daemonSocket_, &error)) {
            daemonFailed(QStringLiteral("cannot connect: %1").arg(error));
            return;
        }
        daemonStarting_ = false;
        daemonReady_ = true;
        daemonWatchDirty_ = true;
        flushDaemonCommand();
    });
    connect(daemonProcess_, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError) {
                if (!daemonReady_)
                    daemonFailed(QStringLiteral("daemon failed to start"));
            });
    connect(daemonProcess_,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                if (!daemonReady_)
                    daemonFailed(
                        QStringLiteral("daemon exited with code %1").arg(code));
                else
                    daemonFailed(QStringLiteral("daemon exited"));
            });
    daemonProcess_->start(executable,
                          {QStringLiteral("serve"),
                           QStringLiteral("--socket"), daemonSocket_});
    QTimer::singleShot(5000, this, [this]() {
        if (daemonStarting_)
            daemonFailed(QStringLiteral("daemon start timed out"));
    });
    return false;
#endif
}

void GraphCanvas::flushDaemonCommand() {
#if defined(Q_OS_WASM)
    return;
#else
    const DaemonOp op = pendingDaemonOp_;
    pendingDaemonOp_ = DaemonOp::None;
    if (op == DaemonOp::None || !daemonReady_ || !daemon_) return;
    pushDaemonWatch();
    auto sendOp = [this, op]() {
        switch (op) {
        case DaemonOp::Run:
        case DaemonOp::DirtyRun: daemon_->run(); break;
        case DaemonOp::Debug: daemon_->debug(); break;
        case DaemonOp::Step: daemon_->step(); break;
        case DaemonOp::Stop: daemon_->stop(); break;
        case DaemonOp::Reset: daemon_->reset(); break;
        case DaemonOp::None: break;
        }
    };
    const bool wantsGraph = op == DaemonOp::Run || op == DaemonOp::Debug ||
                            op == DaemonOp::DirtyRun || op == DaemonOp::Step;
    if (wantsGraph && daemonGraphStale_) {
        QList<int> marks;
        if (graph_) {
            for (const Node& node : graph_->nodes)
                if (node.breakpoint) marks.append(node.id);
        }
        daemon_->setGraph(graph_->toJson(), marks, projectPath_,
                          [this, sendOp](bool ok, const QJsonObject&,
                                         const QString& error) {
                              if (!ok) {
                                  daemonFailed(error);
                                  return;
                              }
                              daemonGraphStale_ = false;
                              sendOp();
                          });
        return;
    }
    sendOp();
#endif
}

void GraphCanvas::daemonFailed(const QString& reason) {
#if defined(Q_OS_WASM)
    Q_UNUSED(reason);
#else
    const bool alreadyFailed = daemonFailed_ && !daemon_ && !daemonProcess_;
    daemonFailed_ = true;
    daemonStarting_ = false;
    daemonReady_ = false;
    daemonAwaitingRun_ = false;
    daemonWatchDirty_ = true;
    remoteRunning_ = false;
    remoteSession_ = false;
    if (daemonProcess_) {
        daemonProcess_->disconnect(this);
        if (daemonProcess_->state() != QProcess::NotRunning)
            daemonProcess_->kill();
        daemonProcess_->deleteLater();
        daemonProcess_ = nullptr;
    }
    if (daemon_) {
        daemon_->disconnect(this);
        daemon_->deleteLater();
        daemon_ = nullptr;
    }
    if (!alreadyFailed)
        emit logMessage(QStringLiteral(
                            "daemon unavailable: %1; using the local runner")
                            .arg(reason));
    const DaemonOp op = pendingDaemonOp_;
    pendingDaemonOp_ = DaemonOp::None;
    if (op != DaemonOp::None)
        dispatchLocal(op);
    else
        emit runStateChanged(false);
#endif
}

void GraphCanvas::daemonRunState(bool running, bool session) {
#if defined(Q_OS_WASM)
    Q_UNUSED(running);
    Q_UNUSED(session);
#else
    // The initial ready/runState(false) from a freshly started daemon must not
    // cancel the run that is still being queued.
    if (!running && !session && daemonAwaitingRun_) return;
    if (running) daemonAwaitingRun_ = false;
    remoteRunning_ = running;
    remoteSession_ = session;
    if (running) daemonGraphStale_ = false;
    emit runStateChanged(running);
#endif
}

void GraphCanvas::applyPublished(const QJsonArray& outputs,
                                 const QJsonArray& errors) {
#if defined(Q_OS_WASM)
    Q_UNUSED(outputs);
    Q_UNUSED(errors);
#else
    Graph* graph = graph_;
    if (!graph) return;
    ++materializationEpoch_;
    pendingMaterializations_.clear();
    for (Node& node : graph->nodes) {
        node.scriptError.clear();
        for (PortValue& value : node.outputs) value = PortValue{};
    }
    for (const QJsonValue& entry : errors) {
        const QJsonObject object = entry.toObject();
        if (Node* node = graph->find(object.value(QStringLiteral("node")).toInt()))
            node->scriptError =
                object.value(QStringLiteral("message")).toString().toStdString();
    }
    for (const QJsonValue& entry : outputs) {
        const QJsonObject object = entry.toObject();
        Node* node = graph->find(object.value(QStringLiteral("node")).toInt());
        const int port = object.value(QStringLiteral("port")).toInt() - 1;
        if (!node || port < 0 || port >= int(node->outputs.size())) continue;
        PortValue value;
        if (object.contains(QStringLiteral("value"))) {
            value = portFromEnvelope(object.value(QStringLiteral("value")).toObject());
            value.materialized = true;
        } else {
            QJsonObject descriptor;
            const QString kind = object.value(QStringLiteral("kind")).toString();
            const QString summary = object.value(QStringLiteral("summary")).toString();
            if (!kind.isEmpty()) descriptor[QStringLiteral("kind")] = kind;
            if (!summary.isEmpty()) descriptor[QStringLiteral("summary")] = summary;
            value = portFromEnvelope(descriptor);
            if (!summary.isEmpty()) value.summary = summary;
            value.rich = QJsonObject{};
            value.materialized = false;
        }
        value.sessionRef = object.value(QStringLiteral("sessionRef")).toString();
        if (value.sessionRef.isEmpty() && value.hasValue)
            value.sessionRef = QStringLiteral("__n%1_out_%2")
                                   .arg(node->id).arg(port + 1);
        node->outputs[port] = value;
        node->executed = true;
    }
    for (Node& node : graph->nodes)
        if (node.scriptError.empty() && node.executed) node.dirty = false;
    emit outputsPublished();
    emit dirtyStateChanged(hasDirtyNodes());
    refreshExecutionHighlight();
#endif
}

void GraphCanvas::updateDaemonStale() {
#if !defined(Q_OS_WASM)
    daemonGraphStale_ = true;
#endif
}

PortItem* GraphCanvas::connectingFrom() const { return connectingFrom_; }

ModelRuntime* GraphCanvas::liveRuntime() {
    auto* runtime = findChild<ModelRuntime*>(QString(), Qt::FindDirectChildrenOnly);
    if (!runtime) runtime = new ModelRuntime(this, this);
    return runtime;
}

void GraphCanvas::setHost(qnesto::sdk::HostContext* host) {
    host_ = host;
    if (!host || !host->shell()) return;
    host->ensure_channel("view.commands");
    auto sub = std::make_shared<ViewRelay>(this);
    viewConn_ = std::make_unique<qnesto::sdk::Connection>(
        std::move(host->bus()->subscribe("view.commands", sub)));
}

void GraphCanvas::applyCanvasStyle() {
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    const QColor background = canvasStyleColor(
        graph_, "background", canvasDefaultColor(dark, "background"));
    setBackgroundBrush(QBrush(background));
    viewport()->update();
}

void GraphCanvas::rebuildFromGraph() {
    if (!scene_ || !graph_) return;
    applyCanvasStyle();
    scene_->clear();
    // Everything was destroyed by clear(): drop stale wiring state.
    pendingWire_ = nullptr;
    clearWiringHighlights(); connectingFrom_ = nullptr;
    reversedWiring_ = false;

    for (const auto& node : graph_->nodes) {
        auto* item = new NodeItem(node.id, graph_, nullptr);
        scene_->addItem(item);
    }
    for (const auto& edge : graph_->edges) {
        NodeItem* src = nullptr;
        NodeItem* dst = nullptr;
        for (QGraphicsItem* item : scene_->items()) {
            if (auto* ni = dynamic_cast<NodeItem*>(item)) {
                if (ni->nodeId() == edge.from) src = ni;
                if (ni->nodeId() == edge.to) dst = ni;
            }
        }
        if (!src || !dst) continue;
        auto* fromPort = src->outputPort(edge.fromPort);
        auto* toPort = dst->inputPort(edge.toPort);
        if (fromPort && toPort) {
            auto* wire = new WireItem(fromPort, toPort, edge.feedback);
            Node* source = src->node();
            Node* target = dst->node();
            QString reason;
            const bool valid = source && target &&
                connectionTypesCompatible(*source, edge.fromPort, *target,
                                          edge.toPort, &reason);
            wire->setInvalid(!valid);
            if (!valid) wire->setToolTip(reason);
            scene_->addItem(wire);
        }
    }
    refreshSelectionOutputs(false);
    refreshExecutionHighlight();
}

void GraphCanvas::refreshAppearance() {
    applyCanvasStyle();
    if (scene_) scene_->update();
    viewport()->update();
}

void GraphCanvas::addNode(NodeType type, float x, float y) {
    int id = graph_->addNode(x, y, type);
    Node* node = graph_->find(id);
    if (node) {
        if (type == NodeType::Script) node->title = "script";
        else if (type == NodeType::Dedicated) node->title = "node";
        else if (type == NodeType::Scope) node->title = "scope";
        auto* item = new NodeItem(node->id, graph_, nullptr);
        // Deselect all others, select new
        if (scene()) {
            for (QGraphicsItem* i : scene()->items()) {
                i->setSelected(false);
            }
        }
        item->setSelected(true);
        scene_->addItem(item);
    }
    updateDaemonStale();
    emit dirtyStateChanged(hasDirtyNodes());
    notifyGraphChanged();
}

bool GraphCanvas::canConnectPorts(PortItem* from, PortItem* to, QString* reason) const {
    if (!from || !to || !graph_) return false;
    if (from == to) return false;
    NodeItem* fromNode = from->nodeItem();
    NodeItem* toNode = to->nodeItem();
    if (!fromNode || !toNode) return false;
    if (fromNode == toNode) {
        if (reason) *reason = QStringLiteral("a node cannot connect to itself");
        return false;
    }
    PortItem* source = nullptr;
    PortItem* target = nullptr;
    if (from->isOutput() && !to->isOutput()) {
        source = from;
        target = to;
    } else if (!from->isOutput() && to->isOutput()) {
        source = to;
        target = from;
    } else {
        return false;
    }
    const Node* src = graph_->find(source->nodeItem()->nodeId());
    const Node* dst = graph_->find(target->nodeItem()->nodeId());
    if (!src || !dst) return false;
    const int sourcePort = source->index();
    const int targetPort = target->index();
    if (sourcePort < 0 || sourcePort >= (int)src->outTypes.size()) return false;
    if (targetPort < 0 || targetPort >= (int)dst->inTypes.size()) return false;

    for (const auto& edge : graph_->edges) {
        if (edge.from == src->id && edge.fromPort == sourcePort &&
            edge.to == dst->id && edge.toPort == targetPort) {
            if (reason) *reason = QStringLiteral("already connected");
            return false;
        }
    }

    return connectionTypesCompatible(*src, sourcePort, *dst, targetPort, reason);
}

bool GraphCanvas::connectionTypesCompatible(const Node& source, int sourcePort,
                                            const Node& target, int targetPort,
                                            QString* reason) const {
    if (sourcePort < 0 || sourcePort >= (int)source.outTypes.size()) return false;
    if (targetPort < 0 || targetPort >= (int)target.inTypes.size()) return false;
    const PortType sourceType = source.outTypes[sourcePort];
    const PortType targetType = target.inTypes[targetPort];
    if (sourceType.kind == PortTypeKind::Any || targetType.kind == PortTypeKind::Any)
        return true;

    // Revalidating an existing wire must not count itself as fan-in.
    int existing = 0;
    for (const auto& edge : graph_->edges)
        if (edge.to == target.id && edge.toPort == targetPort &&
            !(edge.from == source.id && edge.fromPort == sourcePort))
            ++existing;

    const bool listContext = targetType.kind == PortTypeKind::List || existing > 0;
    PortType effective = sourceType;
    if (listContext) {
        if (sourceType.kind != PortTypeKind::List &&
            sourceType.kind != PortTypeKind::Number &&
            sourceType.kind != PortTypeKind::Bool &&
            sourceType.kind != PortTypeKind::Text) {
            if (reason)
                *reason = QStringLiteral(
                    "rich lists require reference lists (List<DataFrame>/List<Model>)");
            return false;
        }
        if (sourceType.kind != PortTypeKind::List) {
            effective = PortType{};
            effective.kind = PortTypeKind::List;
            effective.element = sourceType.kind;
        }
    }
    if (effective.kind == PortTypeKind::List &&
        effective.element == PortTypeKind::Model) {
        if (reason) *reason = QStringLiteral("List<Model> requires reference lists");
        return false;
    }
    if (!portTypesCompatible(effective, targetType)) {
        if (reason) {
            *reason = QStringLiteral("%1 cannot feed %2")
                          .arg(portTypeName(effective), portTypeName(targetType));
        }
        return false;
    }
    return true;
}

void GraphCanvas::clearWiringHighlights() {
    if (!scene_) return;
    for (QGraphicsItem* item : scene_->items())
        if (auto* port = dynamic_cast<PortItem*>(item)) port->setDimmed(false);
}

void GraphCanvas::refreshWiringCompatibility() {
    if (!scene_ || !connectingFrom_) return;
    const bool sourceIsOutput = connectingFrom_->isOutput();
    for (QGraphicsItem* item : scene_->items()) {
        auto* port = dynamic_cast<PortItem*>(item);
        if (!port || port == connectingFrom_) continue;
        bool dim = false;
        if (sourceIsOutput == port->isOutput()) {
            dim = true;   // needs the opposite direction
        } else {
            QString reason;
            dim = !canConnectPorts(connectingFrom_, port, &reason);
        }
        port->setDimmed(dim);
    }
}

void GraphCanvas::startWiring(PortItem* port, bool reversed) {
    if (!port) return;
    connectingFrom_ = port;
    reversedWiring_ = reversed;
    port->setHighlighted(true);
    pendingWire_ = new WireItem(port, port);
    scene_->addItem(pendingWire_); refreshWiringCompatibility();
    refreshWiringCompatibility();
}

void GraphCanvas::wheelEvent(QWheelEvent* event) {
    Q_UNUSED(event);
    // Zoom handled by View menu actions (view.commands channel)
}

void GraphCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        QGraphicsItem* item = itemAt(event->pos());
        auto* nodeItem = dynamic_cast<NodeItem*>(item);
        QMenu menu(this);
        QAction* addScript = menu.addAction("Add Script Node");
        QAction* deleteWire = nullptr;
        if (auto* wireItem = dynamic_cast<WireItem*>(item))
            deleteWire = menu.addAction("Delete Connection");
        QAction* canvasColors = menu.addAction("Canvas Colors...");
        QAction* renameNode = nullptr;
        QAction* colorsNode = nullptr;
        QAction* breakpointNode = nullptr;
        QAction* selectionOutput = nullptr;
        if (nodeItem && nodeItem->node()) {
            menu.addSeparator();
            renameNode = menu.addAction("Rename");
            colorsNode = menu.addAction("Node Colors...");
            if (selectionPortFor(nodeItem->nodeId()) < 0)
                selectionOutput = menu.addAction("Add Selection Output");
            menu.addSeparator();
            breakpointNode = menu.addAction(nodeItem->node()->breakpoint
                                                ? "Remove Breakpoint"
                                                : "Add Breakpoint");
        }
        QAction* chosen = menu.exec(event->globalPos());
        if (chosen == addScript) {
            QPointF scenePos = mapToScene(event->pos());
            int newId = graph_->addNode(scenePos.x(), scenePos.y(), NodeType::Script);
            rebuildFromGraph();
            for (QGraphicsItem* item : scene_->items())
                if (auto* ni = dynamic_cast<NodeItem*>(item))
                    ni->setSelected(ni->nodeId() == newId);
            notifyGraphChanged();
        }
        if (chosen == deleteWire) {
            if (auto* wireItem = dynamic_cast<WireItem*>(item)) {
                if (auto* from = wireItem->fromPort()) {
                    if (auto* to = wireItem->toPort()) {
                        markNodeDirty(to->nodeItem()->nodeId());
                        graph_->removeEdge(from->nodeItem()->nodeId(), from->index(),
                                           to->nodeItem()->nodeId(), to->index());
                        rebuildFromGraph();
                        notifyGraphChanged();
                    }
                }
            }
        }
        if (chosen == canvasColors) {
            if (editCanvasColors(this, graph_, palette())) {
                applyCanvasStyle();
                if (scene_) scene_->update();
                viewport()->update();
                emit appearanceChanged();
                notifyGraphChanged();
            }
        }
        if (chosen == breakpointNode && nodeItem) {
            toggleBreakpoint(nodeItem->nodeId());
        }
        if (chosen == selectionOutput && nodeItem) {
            addSelectionOutput(nodeItem->nodeId());
        }
        if (chosen == renameNode && nodeItem) {
            Node* n = nodeItem->node();
            if (n) {
                bool ok = false;
                QString current = QString::fromStdString(n->title);
                QString newName = QInputDialog::getText(this, "Rename Node",
                    "Node name:", QLineEdit::Normal, current, &ok);
                if (ok && !newName.isEmpty()) {
                    n->title = newName.toStdString();
                    nodeItem->update();
                    emit nodeTitleChanged(n->id, newName);
                    notifyGraphChanged();
                }
            }
        }
        if (chosen == colorsNode && nodeItem) {
            if (editNodeColors(this, graph_, nodeItem->node())) {
                nodeItem->update();
                for (QGraphicsItem* child : nodeItem->childItems())
                    child->update();
                viewport()->update();
                notifyGraphChanged();
            }
        }
        return;
    }

    // Click-to-click wiring
    QGraphicsItem* item = itemAt(event->pos());
    if (auto* port = dynamic_cast<PortItem*>(item)) {
        if (connectingFrom_ && port->isDimmed()) {
            emit logMessage(QStringLiteral("debug: incompatible port types"));
            return;
        }
        if (connectingFrom_) {
            // Already wiring - try to complete connection
            if (port != connectingFrom_ && port->nodeItem() != connectingFrom_->nodeItem()) {
                bool isOutput = port->isOutput();
                PortItem* src = connectingFrom_;
                PortItem* dst = port;
                int fromId, fromPort, toId, toPort;

                if (connectingFrom_->isOutput()) {
                    // Started from output, need input target
                    if (isOutput) {
                        // Clicked another output - change source
                        connectingFrom_->setHighlighted(false);
                        connectingFrom_ = port;
                        port->setHighlighted(true);
                        // Recreate pending wire from new source
                        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; }
                        pendingWire_ = new WireItem(port, port);
                        scene_->addItem(pendingWire_); refreshWiringCompatibility();
                        return;
                    }
                    // Valid: output -> input
                    fromId = src->nodeItem()->nodeId();
                    fromPort = src->index();
                    toId = dst->nodeItem()->nodeId();
                    toPort = dst->index();
                    if (graph_->connect(fromId, fromPort, toId, toPort)) {
                        markNodeDirty(toId);
                        // Rewiring can replace an edge on the target input;
                        // rebuild so the scene matches the model exactly.
                        connectingFrom_->setHighlighted(false);
                        if (pendingWire_) {
                            scene_->removeItem(pendingWire_);
                            delete pendingWire_;
                            pendingWire_ = nullptr;
                        }
                        clearWiringHighlights(); connectingFrom_ = nullptr;
                        rebuildFromGraph();
                        notifyGraphChanged();
                        return;
                    }
                } else {
                    // Started from input, need output target
                    if (!isOutput) {
                        // Clicked another input - change source
                        connectingFrom_->setHighlighted(false);
                        connectingFrom_ = port;
                        port->setHighlighted(true);
                        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; }
                        pendingWire_ = new WireItem(port, port);
                        scene_->addItem(pendingWire_); refreshWiringCompatibility();
                        return;
                    }
                    // Valid: output (clicked) -> input (started)
                    fromId = dst->nodeItem()->nodeId();
                    fromPort = dst->index();
                    toId = src->nodeItem()->nodeId();
                    toPort = src->index();
                    if (graph_->connect(fromId, fromPort, toId, toPort)) {
                        markNodeDirty(toId);
                        connectingFrom_->setHighlighted(false);
                        if (pendingWire_) {
                            scene_->removeItem(pendingWire_);
                            delete pendingWire_;
                            pendingWire_ = nullptr;
                        }
                        clearWiringHighlights(); connectingFrom_ = nullptr;
                        rebuildFromGraph();
                        notifyGraphChanged();
                        return;
                    }
                }
                // Cancel wiring
                connectingFrom_->setHighlighted(false);
                if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
                clearWiringHighlights(); connectingFrom_ = nullptr;
                return;
            } else {
                // Clicking same port - cancel
                connectingFrom_->setHighlighted(false);
                if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
                clearWiringHighlights(); connectingFrom_ = nullptr;
                return;
            }
        } else {
            // Start new wiring
            connectingFrom_ = port;
            port->setHighlighted(true);
            pendingWire_ = new WireItem(port, port);
            scene_->addItem(pendingWire_); refreshWiringCompatibility();
            return;
        }
    }

    // Click on empty space cancels wiring
    if (connectingFrom_) {
        connectingFrom_->setHighlighted(false);
        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
        clearWiringHighlights(); connectingFrom_ = nullptr;
        return;
    }

    QGraphicsView::mousePressEvent(event);
}

void GraphCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (connectingFrom_ && pendingWire_) {
        QPointF scenePos = mapToScene(event->pos());
        QPainterPath path(connectingFrom_->scenePos());
        double dx = scenePos.x() - connectingFrom_->scenePos().x();
        double ctrl = std::abs(dx) * 0.5;
        path.cubicTo(connectingFrom_->scenePos().x() + ctrl, connectingFrom_->scenePos().y(),
                     scenePos.x() - ctrl, scenePos.y(), scenePos.x(), scenePos.y());
        pendingWire_->setPath(path);
        return;
    }
    // Save scroll position before drag
    int hScroll = horizontalScrollBar()->value();
    int vScroll = verticalScrollBar()->value();
    QGraphicsView::mouseMoveEvent(event);
    // Only restore if the dragged item is still fully within visible area
    // (allow auto-scroll when node exceeds or touches visual boundaries)
    bool needsScroll = false;
    for (QGraphicsItem* item : scene()->selectedItems()) {
        QRectF itemRect = item->sceneBoundingRect();
        QRectF viewRect = mapToScene(viewport()->rect()).boundingRect();
        if (!viewRect.contains(itemRect)) {
            needsScroll = true;
            break;
        }
    }
    if (!needsScroll) {
        horizontalScrollBar()->setValue(hScroll);
        verticalScrollBar()->setValue(vScroll);
    }
}

void GraphCanvas::mouseReleaseEvent(QMouseEvent* event) {
    QGraphicsView::mouseReleaseEvent(event);
}

void GraphCanvas::keyPressEvent(QKeyEvent* event) {
    // Ctrl+S is routed to the project that owns this canvas. The text editor
    // keeps the same shortcut when one of its own documents has focus.
    if (event->matches(QKeySequence::Save)) {
        emit saveRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && connectingFrom_ && pendingWire_) {
        if (connectingFrom_) connectingFrom_->setHighlighted(false);
        reversedWiring_ = false;
        scene_->removeItem(pendingWire_);
        delete pendingWire_;
        pendingWire_ = nullptr;
        clearWiringHighlights(); connectingFrom_ = nullptr;
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void GraphCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    QGraphicsItem* item = itemAt(event->pos());
    // Ports sit on top of their node, so resolve them to the parent node.
    if (auto* port = dynamic_cast<PortItem*>(item)) item = port->nodeItem();
    if (auto* nodeItem = dynamic_cast<NodeItem*>(item)) {
        Node* n = nodeItem->node();
        if (n && n->type == NodeType::Script) {
            emit scriptEditRequested(nodeItem->nodeId());
            return;
        }
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void GraphCanvas::changeEvent(QEvent* event) {
    QGraphicsView::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        applyCanvasStyle();
        viewport()->update();
    }
}

void GraphCanvas::drawBackground(QPainter* painter, const QRectF& rect) {
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    const QColor background = canvasStyleColor(
        graph_, "background", canvasDefaultColor(dark, "background"));
    painter->fillRect(rect, background);
    // Minor grid (thin lines, small squares)
    const QColor minorColor = canvasStyleColor(
        graph_, "gridMinor", canvasDefaultColor(dark, "gridMinor"));
    QPen minorPen(minorColor, 0.5);
    painter->setPen(minorPen);
    int minorGrid = 20;
    qreal left = std::floor(rect.left() / minorGrid) * minorGrid;
    qreal top = std::floor(rect.top() / minorGrid) * minorGrid;
    for (qreal x = left; x < rect.right(); x += minorGrid)
        painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (qreal y = top; y < rect.bottom(); y += minorGrid)
        painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
    // Major grid (thick lines, large squares)
    const QColor majorColor = canvasStyleColor(
        graph_, "gridMajor", canvasDefaultColor(dark, "gridMajor"));
    QPen majorPen(majorColor, 1.5);
    painter->setPen(majorPen);
    int majorGrid = 100;
    qreal mLeft = std::floor(rect.left() / majorGrid) * majorGrid;
    qreal mTop = std::floor(rect.top() / majorGrid) * majorGrid;
    for (qreal x = mLeft; x < rect.right(); x += majorGrid)
        painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (qreal y = mTop; y < rect.bottom(); y += majorGrid)
        painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
}

} // namespace econograph
