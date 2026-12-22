// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Shared light/dark colours for Econograph's own panels. The shell owns the
// Fusion palette and switches it on View > Theme; widgets derive their
// colours from the active palette so the White theme reaches the debug tree,
// value inspector, graph log and live-view labels as well as the main chrome.

#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QJsonObject>
#include <QJsonValue>
#include <QPalette>
#include <QString>

namespace econograph::theme {

inline bool dark(const QPalette& palette) {
    return palette.color(QPalette::Window).lightness() < 128;
}

inline QColor panelBackground(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#0b1220"))
                         : palette.color(QPalette::Base);
}

inline QColor panelHeader(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#111827"))
                         : QColor(QStringLiteral("#e8eaed"));
}

inline QColor panelBorder(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#1f2937"))
                         : QColor(QStringLiteral("#d0d7de"));
}

inline QColor panelText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#e2e8f0"))
                         : palette.color(QPalette::Text);
}

inline QColor headerText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#c9d1d9"))
                         : QColor(QStringLiteral("#1f2328"));
}

inline QColor mutedText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#8b949e"))
                         : QColor(QStringLiteral("#6b7280"));
}

inline QColor dimText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#6b7280"))
                         : QColor(QStringLiteral("#8a8f98"));
}

inline QColor accentText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#5eead4"))
                         : QColor(QStringLiteral("#0f766e"));
}

inline QColor linkText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#58a6ff"))
                         : QColor(QStringLiteral("#0969da"));
}

inline QColor warningText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#f0a35e"))
                         : QColor(QStringLiteral("#b45309"));
}

inline QColor logBackground(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#010409"))
                         : palette.color(QPalette::Base);
}

inline QColor logText(const QPalette& palette) {
    return dark(palette) ? QColor(QStringLiteral("#c9d1d9"))
                         : palette.color(QPalette::Text);
}

inline QString debugHeaderStyle(const QPalette& palette) {
    return QStringLiteral(
               "QLabel { background: %1; color: %2; font-weight: bold; }")
        .arg(panelHeader(palette).name(), headerText(palette).name());
}

inline QString inspectorTitleStyle(const QPalette& palette) {
    return QStringLiteral(
               "QLabel { background: %1; color: %2; font-weight: bold; "
               "padding: 6px; }")
        .arg(panelHeader(palette).name(), headerText(palette).name());
}

inline QString treeStyle(const QPalette& palette) {
    return QStringLiteral(
               "QTreeWidget { background: %1; color: %2; border: none; }")
        .arg(panelBackground(palette).name(), panelText(palette).name());
}

inline QString valueInspectorStyle(const QPalette& palette) {
    return QStringLiteral(
               "QTreeWidget { background: %1; color: %2; border: none; }"
               "QHeaderView::section { background: %3; color: %4; "
               "border: none; border-bottom: 1px solid %5; padding: 4px; }")
        .arg(panelBackground(palette).name(), panelText(palette).name(),
             panelHeader(palette).name(), headerText(palette).name(),
             panelBorder(palette).name());
}

inline QString emptyInspectorStyle(const QPalette& palette) {
    return QStringLiteral("QLabel { color: %1; background: %2; }")
        .arg(mutedText(palette).name(), panelBackground(palette).name());
}

inline QString graphLogStyle(const QPalette& palette) {
    return QStringLiteral(
               "QPlainTextEdit { background: %1; color: %2; border: none; }")
        .arg(logBackground(palette).name(), logText(palette).name());
}

inline QString statusLabelStyle(const QPalette& palette, bool error = false) {
    return QStringLiteral("QLabel { color: %1; }")
        .arg((error ? warningText(palette) : mutedText(palette)).name());
}

inline QString cssColor(const QColor& color) {
    if (color.alpha() == 255) return color.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

inline QColor styleColor(const QJsonObject& style, const char* key,
                         const QColor& fallback) {
    const QJsonValue value = style.value(QString::fromLatin1(key));
    if (!value.isString()) return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

// Global JSON theme appearance (style.canvas/node/text/editor/console).
// The shell owns the theme file; Econograph receives its appearance section
// through ShellInterface::themeAppearance() and layers project overrides on top.
inline QJsonObject& globalAppearance() {
    static QJsonObject appearance;
    return appearance;
}

inline void setGlobalAppearance(const QJsonObject& appearance) {
    globalAppearance() = appearance;
}

inline QJsonObject appearanceSection(const char* section) {
    return globalAppearance().value(QString::fromLatin1(section)).toObject();
}

inline QJsonObject mergedAppearance(const char* section,
                                    const QJsonObject& projectStyle) {
    QJsonObject merged = appearanceSection(section);
    for (auto it = projectStyle.constBegin(); it != projectStyle.constEnd(); ++it)
        merged[it.key()] = it.value();
    return merged;
}

inline QColor appearanceColor(const char* section, const char* key,
                              const QColor& fallback) {
    return styleColor(appearanceSection(section), key, fallback);
}

inline QString appearanceString(const char* section, const char* key,
                                const QString& fallback) {
    const QJsonValue value =
        appearanceSection(section).value(QString::fromLatin1(key));
    return value.isString() && !value.toString().isEmpty()
        ? value.toString() : fallback;
}

inline int appearanceInt(const char* section, const char* key, int fallback) {
    const QJsonValue value =
        appearanceSection(section).value(QString::fromLatin1(key));
    const int result = value.toInt(0);
    return result > 0 ? result : fallback;
}

inline QColor consoleBackground(const QPalette& palette,
                                const QJsonObject& style) {
    return styleColor(style, "background", logBackground(palette));
}

inline QColor consoleText(const QPalette& palette, const QJsonObject& style) {
    return styleColor(style, "text", logText(palette));
}

inline QColor consoleSelection(const QPalette& palette,
                               const QJsonObject& style) {
    return styleColor(style, "selection", palette.color(QPalette::Highlight));
}

inline QString consoleStyleSheet(const QPalette& palette,
                                 const QJsonObject& style) {
    return QStringLiteral(
               "QPlainTextEdit { background: %1; color: %2; border: none; "
               "selection-background-color: %3; }")
        .arg(cssColor(consoleBackground(palette, style)),
             cssColor(consoleText(palette, style)),
             cssColor(consoleSelection(palette, style)));
}

inline QFont consoleFont(const QJsonObject& style) {
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QString family = style.value(QStringLiteral("fontFamily"))
                         .toString(fixed.family());
    if (family.isEmpty()) family = fixed.family();
    int size = style.value(QStringLiteral("fontSize")).toInt(0);
    if (size <= 0) size = fixed.pointSize() > 0 ? fixed.pointSize() : 10;
    QFont font(family);
    font.setStyleHint(QFont::Monospace);
    font.setPointSize(size);
    return font;
}

} // namespace econograph::theme
