// SPDX-License-Identifier: LGPL-3.0-or-later
#include "theme_editor.h"

#include "app_theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QDialog>
#include <QFont>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QInputDialog>
#include <QJsonObject>
#include <QJsonValue>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QVector>

#include <utility>

namespace {

QString styleColorValue(const QColor& color) {
    return color.alpha() == 255 ? color.name(QColor::HexRgb)
                                : color.name(QColor::HexArgb);
}

QColor jsonColor(const QJsonObject& object, const char* key,
                 const QColor& fallback) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    if (!value.isString()) return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

struct ColorRow {
    QString key;
    QString label;
    QColor color;
    QPushButton* button = nullptr;
};

void paintColorButton(QPushButton* button, const QColor& color) {
    if (!button) return;
    const QString foreground = color.lightness() < 128
        ? QStringLiteral("#ffffff") : QStringLiteral("#111827");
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

void addColorRow(QDialog* dialog, QFormLayout* form, QVector<ColorRow>* rows,
                 const QString& key, const QString& label,
                 const QColor& initial) {
    ColorRow row;
    row.key = key;
    row.label = label;
    row.color = initial;
    auto* button = new QPushButton(dialog);
    button->setMinimumWidth(150);
    button->setAccessibleName(label + QStringLiteral(" color"));
    button->setToolTip(QStringLiteral("Choose %1 color").arg(label.toLower()));
    row.button = button;
    paintColorButton(button, initial);
    rows->append(row);
    form->addRow(label + QStringLiteral(":"), button);
    QObject::connect(button, &QPushButton::clicked, dialog,
                     [dialog, rows, button]() {
        for (ColorRow& candidate : *rows) {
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

struct PaletteField {
    const char* key;
    const char* label;
    QPalette::ColorRole role;
    QPalette::ColorGroup group;
};

const QVector<PaletteField>& paletteFields() {
    static const QVector<PaletteField> fields = {
        {"window", "Window", QPalette::Window, QPalette::Active},
        {"windowText", "Window text", QPalette::WindowText, QPalette::Active},
        {"base", "Base", QPalette::Base, QPalette::Active},
        {"alternateBase", "Alternate base", QPalette::AlternateBase, QPalette::Active},
        {"toolTipBase", "Tooltip base", QPalette::ToolTipBase, QPalette::Active},
        {"toolTipText", "Tooltip text", QPalette::ToolTipText, QPalette::Active},
        {"text", "Text", QPalette::Text, QPalette::Active},
        {"button", "Button", QPalette::Button, QPalette::Active},
        {"buttonText", "Button text", QPalette::ButtonText, QPalette::Active},
        {"brightText", "Bright text", QPalette::BrightText, QPalette::Active},
        {"link", "Link", QPalette::Link, QPalette::Active},
        {"highlight", "Highlight", QPalette::Highlight, QPalette::Active},
        {"highlightedText", "Highlighted text", QPalette::HighlightedText, QPalette::Active},
        {"placeholderText", "Placeholder", QPalette::PlaceholderText, QPalette::Active},
        {"disabledText", "Disabled text", QPalette::Text, QPalette::Disabled},
        {"disabledWindowText", "Disabled window text", QPalette::WindowText,
         QPalette::Disabled},
        {"disabledButtonText", "Disabled button text", QPalette::ButtonText,
         QPalette::Disabled},
    };
    return fields;
}

struct NodeColorField { const char* key; const char* label; const char* fallback; };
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

struct AppearanceField { const char* key; const char* label; };
const QVector<AppearanceField>& canvasFields() {
    static const QVector<AppearanceField> fields = {
        {"background", "Background"},
        {"gridMinor", "Minor grid lines"},
        {"gridMajor", "Major grid lines"},
    };
    return fields;
}
const QVector<AppearanceField>& nodeAppearanceFields() {
    static QVector<AppearanceField> fields;
    if (fields.isEmpty()) {
        for (const NodeColorField& field : nodeColorFields())
            fields.append(AppearanceField{field.key, field.label});
    }
    return fields;
}
const QVector<AppearanceField>& textFields() {
    static const QVector<AppearanceField> fields = {
        {"background", "Background"},
        {"text", "Text"},
        {"heading", "Heading"},
        {"status", "Status"},
    };
    return fields;
}
const QVector<AppearanceField>& editorFields() {
    static const QVector<AppearanceField> fields = {
        {"background", "Background"},
        {"text", "Text"},
        {"gutterBackground", "Gutter background"},
        {"gutterText", "Gutter text"},
        {"currentLine", "Current line"},
        {"keyword", "Keywords"},
        {"directive", "@ Directives"},
        {"string", "Strings"},
        {"number", "Numbers"},
        {"comment", "Comments"},
    };
    return fields;
}
const QVector<AppearanceField>& consoleFields() {
    static const QVector<AppearanceField> fields = {
        {"background", "Background"},
        {"text", "Text"},
        {"selection", "Selection"},
    };
    return fields;
}

struct FontControls {
    QFontComboBox* family = nullptr;
    QSpinBox* size = nullptr;
};

} // namespace

bool run_theme_editor(QWidget* parent, QString* savedThemeId) {
    const QString originalId = current_app_theme_id();
    QJsonObject theme = app_theme_object(originalId);
    if (theme.isEmpty()) {
        theme[QStringLiteral("name")] = QStringLiteral("My Theme");
        theme[QStringLiteral("dark")] = true;
    }
    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    const QString fixedFamily = fixedFont.family();
    const int fixedSize = fixedFont.pointSize() > 0 ? fixedFont.pointSize() : 10;

    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("themeEditorDialog"));
    dialog.setWindowTitle(QStringLiteral("Theme Editor"));
    auto* layout = new QVBoxLayout(&dialog);

    auto* identityForm = new QFormLayout;
    auto* nameEdit = new QLineEdit(theme.value(QStringLiteral("name")).toString(
        originalId.isEmpty() ? QStringLiteral("My Theme") : originalId), &dialog);
    nameEdit->setObjectName(QStringLiteral("themeEditorName"));
    auto* idEdit = new QLineEdit(
        originalId.isEmpty() ? QStringLiteral("my-theme") : originalId, &dialog);
    idEdit->setObjectName(QStringLiteral("themeEditorId"));
    auto* darkBox = new QCheckBox(&dialog);
    const QJsonObject originalPalette = theme.value(QStringLiteral("palette")).toObject();
    const QColor initialWindow = jsonColor(
        originalPalette, "window", QApplication::palette().color(QPalette::Window));
    darkBox->setChecked(theme.contains(QStringLiteral("dark"))
                            ? theme.value(QStringLiteral("dark")).toBool()
                            : initialWindow.lightness() < 128);
    identityForm->addRow(QStringLiteral("Display name:"), nameEdit);
    identityForm->addRow(QStringLiteral("Theme id (file name):"), idEdit);
    identityForm->addRow(QStringLiteral("Dark surface:"), darkBox);
    layout->addLayout(identityForm);

    auto* tabs = new QTabWidget(&dialog);

    auto makeScrollPage = [&](QFormLayout** formOut) {
        auto* scroll = new QScrollArea(tabs);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* page = new QWidget(scroll);
        auto* form = new QFormLayout(page);
        form->setContentsMargins(10, 10, 10, 10);
        scroll->setWidget(page);
        *formOut = form;
        return scroll;
    };

    QFormLayout* paletteForm = nullptr;
    QWidget* palettePage = makeScrollPage(&paletteForm);
    QVector<ColorRow> paletteRows;
    const QPalette appPalette = QApplication::palette();
    for (const PaletteField& field : paletteFields()) {
        const QColor fallback = appPalette.color(field.group, field.role);
        addColorRow(&dialog, paletteForm, &paletteRows,
                    QString::fromLatin1(field.key),
                    QString::fromLatin1(field.label),
                    jsonColor(originalPalette, field.key, fallback));
    }
    tabs->addTab(palettePage, QStringLiteral("Palette"));

    auto* stylesheetPage = new QWidget(tabs);
    auto* stylesheetLayout = new QVBoxLayout(stylesheetPage);
    stylesheetLayout->setContentsMargins(8, 8, 8, 8);
    auto* stylesheetEdit = new QPlainTextEdit(stylesheetPage);
    stylesheetEdit->setObjectName(QStringLiteral("themeEditorStylesheet"));
    stylesheetEdit->setFont(fixedFont);
    stylesheetEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
    stylesheetEdit->setPlainText(
        theme.value(QStringLiteral("stylesheet")).toString());
    stylesheetLayout->addWidget(stylesheetEdit);
    tabs->addTab(stylesheetPage, QStringLiteral("Stylesheet"));

    auto paletteColor = [&paletteRows](const QString& key, const QColor& fallback) {
        for (const ColorRow& row : paletteRows)
            if (row.key == key) return row.color;
        return fallback;
    };
    const bool dark = paletteColor(QStringLiteral("window"),
                                   QColor("#2b2b2b")).lightness() < 128;
    const QColor palBase = paletteColor(
        QStringLiteral("base"), appPalette.color(QPalette::Base));
    const QColor palText = paletteColor(
        QStringLiteral("text"), appPalette.color(QPalette::Text));
    const QColor palHighlight = paletteColor(
        QStringLiteral("highlight"), appPalette.color(QPalette::Highlight));

    const QJsonObject originalAppearance =
        theme.value(QStringLiteral("appearance")).toObject();
    auto fallbackColor = [&](const QString& section, const char* key) -> QColor {
        const QString name = QString::fromLatin1(key);
        if (section == QLatin1String("canvas")) {
            if (name == QLatin1String("background"))
                return dark ? QColor("#0f172a") : QColor("#ffffff");
            if (name == QLatin1String("gridMinor"))
                return dark ? QColor("#1e293b") : QColor("#e5e7eb");
            return dark ? QColor("#334155") : QColor("#d1d5db");
        }
        if (section == QLatin1String("node")) {
            for (const NodeColorField& field : nodeColorFields())
                if (name == QLatin1String(field.key)) return QColor(field.fallback);
            return QColor("#1e293b");
        }
        if (section == QLatin1String("text")) {
            if (name == QLatin1String("background"))
                return dark ? QColor("#010409") : palBase;
            if (name == QLatin1String("text"))
                return dark ? QColor("#c9d1d9") : palText;
            if (name == QLatin1String("heading"))
                return dark ? QColor("#c9d1d9") : QColor("#1f2328");
            return dark ? QColor("#8b949e") : QColor("#6b7280");
        }
        if (section == QLatin1String("editor")) {
            if (name == QLatin1String("background")) return palBase;
            if (name == QLatin1String("text")) return palText;
            if (name == QLatin1String("gutterBackground"))
                return dark ? QColor("#161b22") : QColor("#eef0f3");
            if (name == QLatin1String("gutterText"))
                return dark ? QColor("#484f58") : QColor("#8a8f98");
            if (name == QLatin1String("currentLine"))
                return dark ? QColor("#1e293b") : QColor("#eef2ff");
            if (name == QLatin1String("keyword"))
                return dark ? QColor("#7aa2f7") : QColor("#1d4ed8");
            if (name == QLatin1String("directive"))
                return dark ? QColor("#bb9af7") : QColor("#7e22ce");
            if (name == QLatin1String("string"))
                return dark ? QColor("#9ece6a") : QColor("#15803d");
            if (name == QLatin1String("number"))
                return dark ? QColor("#e0af68") : QColor("#b45309");
            return dark ? QColor("#6b7280") : QColor("#6e7781");
        }
        if (name == QLatin1String("background"))
            return dark ? QColor("#010409") : palBase;
        if (name == QLatin1String("text"))
            return dark ? QColor("#c9d1d9") : palText;
        return palHighlight;
    };

    auto makeSection = [&](const char* section,
                           const QVector<AppearanceField>& fields,
                           bool withFont, QVector<ColorRow>* rows,
                           FontControls* fonts) {
        QFormLayout* form = nullptr;
        QWidget* page = makeScrollPage(&form);
        const QJsonObject spec = originalAppearance
            .value(QString::fromLatin1(section)).toObject();
        for (const AppearanceField& field : fields) {
            const QColor fallback =
                fallbackColor(QString::fromLatin1(section), field.key);
            addColorRow(&dialog, form, rows, QString::fromLatin1(field.key),
                        QString::fromLatin1(field.label),
                        jsonColor(spec, field.key, fallback));
        }
        if (withFont) {
            auto* familyBox = new QFontComboBox(page);
            familyBox->setAccessibleName(
                QString::fromLatin1(section) + QStringLiteral(" font family"));
            QString family = spec.value(QStringLiteral("fontFamily"))
                                 .toString(fixedFamily);
            if (family.isEmpty()) family = fixedFamily;
            familyBox->setCurrentFont(QFont(family));
            auto* sizeBox = new QSpinBox(page);
            sizeBox->setRange(6, 72);
            sizeBox->setSuffix(QStringLiteral(" pt"));
            sizeBox->setAccessibleName(
                QString::fromLatin1(section) + QStringLiteral(" font size"));
            int size = spec.value(QStringLiteral("fontSize")).toInt(fixedSize);
            if (size <= 0) size = fixedSize;
            sizeBox->setValue(size);
            form->addRow(QStringLiteral("Font family:"), familyBox);
            form->addRow(QStringLiteral("Font size:"), sizeBox);
            fonts->family = familyBox;
            fonts->size = sizeBox;
        }
        return page;
    };

    QVector<ColorRow> canvasRows, nodeRows, textRows, editorRows, consoleRows;
    FontControls textFonts, editorFonts, consoleFonts;
    tabs->addTab(makeSection("canvas", canvasFields(), false, &canvasRows, nullptr),
                 QStringLiteral("Canvas"));
    tabs->addTab(makeSection("node", nodeAppearanceFields(), false, &nodeRows, nullptr),
                 QStringLiteral("Node"));
    tabs->addTab(makeSection("text", textFields(), true, &textRows, &textFonts),
                 QStringLiteral("Text Output"));
    tabs->addTab(makeSection("editor", editorFields(), true, &editorRows, &editorFonts),
                 QStringLiteral("Code Editor"));
    tabs->addTab(makeSection("console", consoleFields(), true, &consoleRows,
                             &consoleFonts),
                 QStringLiteral("Console"));
    tabs->tabBar()->setExpanding(true);
    tabs->tabBar()->setElideMode(Qt::ElideNone);
    layout->addWidget(tabs, 1);
    dialog.setMinimumWidth(qMax(840, tabs->tabBar()->sizeHint().width() + 80));
    dialog.resize(dialog.minimumWidth(), 720);

    auto* buttons = new QDialogButtonBox(&dialog);
    QPushButton* save = buttons->addButton(QStringLiteral("Save"),
                                           QDialogButtonBox::AcceptRole);
    QPushButton* saveAs = buttons->addButton(
        QStringLiteral("Save as New Theme..."), QDialogButtonBox::ActionRole);
    QPushButton* cancel = buttons->addButton(
        QDialogButtonBox::Cancel);
    layout->addWidget(buttons);

    auto buildObject = [&]() {
        QJsonObject out = theme;
        const QString id = idEdit->text().trimmed();
        QString name = nameEdit->text().trimmed();
        if (name.isEmpty()) name = id;
        out[QStringLiteral("name")] = name;
        out[QStringLiteral("dark")] = darkBox->isChecked();
        QJsonObject palette = originalPalette;
        for (const ColorRow& row : paletteRows)
            palette[row.key] = styleColorValue(row.color);
        out[QStringLiteral("palette")] = palette;
        out[QStringLiteral("stylesheet")] = stylesheetEdit->toPlainText();
        QJsonObject appearance = originalAppearance;
        auto write = [&](const char* section, const QVector<ColorRow>& rows,
                         const FontControls* fonts) {
            QJsonObject spec = appearance
                .value(QString::fromLatin1(section)).toObject();
            for (const ColorRow& row : rows)
                spec[row.key] = styleColorValue(row.color);
            if (fonts && fonts->family && fonts->size) {
                const QString family = fonts->family->currentFont().family();
                if (family.isEmpty() || family == fixedFamily)
                    spec.remove(QStringLiteral("fontFamily"));
                else
                    spec[QStringLiteral("fontFamily")] = family;
                if (fonts->size->value() == fixedSize)
                    spec.remove(QStringLiteral("fontSize"));
                else
                    spec[QStringLiteral("fontSize")] = fonts->size->value();
            }
            appearance[QString::fromLatin1(section)] = spec;
        };
        write("canvas", canvasRows, nullptr);
        write("node", nodeRows, nullptr);
        write("text", textRows, &textFonts);
        write("editor", editorRows, &editorFonts);
        write("console", consoleRows, &consoleFonts);
        out[QStringLiteral("appearance")] = appearance;
        return std::make_pair(id, out);
    };

    auto saveTheme = [&](const QString& requestedId) {
        QString id = requestedId.trimmed();
        if (id.isEmpty()) id = idEdit->text().trimmed();
        if (id.isEmpty()) {
            QMessageBox::warning(&dialog, QStringLiteral("Save Theme"),
                                 QStringLiteral("Enter a theme id."));
            return false;
        }
        const QString previousId = idEdit->text();
        idEdit->setText(id);
        const auto [builtId, object] = buildObject();
        idEdit->setText(previousId);
        QString error;
        if (!save_app_theme_object(builtId, object, &error)) {
            QMessageBox::warning(&dialog, QStringLiteral("Save Theme"),
                                 error.isEmpty()
                                     ? QStringLiteral("Could not save the theme.")
                                     : error);
            return false;
        }
        if (savedThemeId) *savedThemeId = builtId;
        return true;
    };

    QObject::connect(save, &QPushButton::clicked, &dialog, [&]() {
        if (saveTheme(idEdit->text())) dialog.accept();
    });
    QObject::connect(saveAs, &QPushButton::clicked, &dialog, [&]() {
        bool ok = false;
        const QString baseId = idEdit->text().trimmed().isEmpty()
            ? QStringLiteral("theme") : idEdit->text().trimmed();
        const QString id = QInputDialog::getText(
            &dialog, QStringLiteral("Save Theme As"),
            QStringLiteral("New theme id (file name):"),
            QLineEdit::Normal, baseId + QStringLiteral("-copy"), &ok).trimmed();
        if (!ok || id.isEmpty()) return;
        if (saveTheme(id)) {
            idEdit->setText(id);
            dialog.accept();
        }
    });
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) return false;
    return savedThemeId && !savedThemeId->isEmpty();
}
