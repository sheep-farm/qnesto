// SPDX-License-Identifier: LGPL-3.0-or-later
#include "app_theme.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonValue>
#include <QPalette>
#include <QSettings>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

#include <algorithm>
#include <cstdlib>

namespace {

constexpr char kThemeKey[] = "appearance/themeId";
QString g_currentId;
QString g_currentName;
bool g_currentDark = true;
QJsonObject g_currentAppearance;

QColor colorValue(const QJsonObject& palette, const char* key,
                  const QColor& fallback) {
    const QJsonValue value = palette.value(QString::fromLatin1(key));
    if (!value.isString()) return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

void applyPaletteJson(const QJsonObject& spec) {
    QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"));
    QApplication::setStyle(fusion);
    QPalette palette = QApplication::style()
        ? QApplication::style()->standardPalette() : QPalette();
    const auto role = [&](const char* key, QPalette::ColorRole r) {
        const QColor fallback = palette.color(r);
        palette.setColor(r, colorValue(spec, key, fallback));
    };
    role("window", QPalette::Window);
    role("windowText", QPalette::WindowText);
    role("base", QPalette::Base);
    role("alternateBase", QPalette::AlternateBase);
    role("toolTipBase", QPalette::ToolTipBase);
    role("toolTipText", QPalette::ToolTipText);
    role("text", QPalette::Text);
    role("button", QPalette::Button);
    role("buttonText", QPalette::ButtonText);
    role("brightText", QPalette::BrightText);
    role("link", QPalette::Link);
    role("highlight", QPalette::Highlight);
    role("highlightedText", QPalette::HighlightedText);
    role("placeholderText", QPalette::PlaceholderText);
    const QColor disabledText = colorValue(
        spec, "disabledText", palette.color(QPalette::Disabled, QPalette::Text));
    const QColor disabledWindowText = colorValue(
        spec, "disabledWindowText",
        palette.color(QPalette::Disabled, QPalette::WindowText));
    const QColor disabledButtonText = colorValue(
        spec, "disabledButtonText",
        palette.color(QPalette::Disabled, QPalette::ButtonText));
    palette.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::WindowText,
                     disabledWindowText);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText,
                     disabledButtonText);
    QApplication::setPalette(palette);
}

bool readThemeObject(const QString& path, QJsonObject* object) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) return false;
    if (object) *object = document.object();
    return true;
}

QStringList themeSearchDirs() {
    QStringList dirs;
    const QString user = app_themes_dir();
    if (!user.isEmpty()) dirs << user;
    const QString exe = QCoreApplication::applicationDirPath();
    if (!exe.isEmpty()) {
        dirs << QDir(exe).filePath(QStringLiteral("../themes"));
        dirs << QDir(exe).filePath(QStringLiteral("themes"));
        dirs << QDir(exe).filePath(QStringLiteral("../share/qnesto/themes"));
        dirs << QDir(exe).filePath(QStringLiteral("../lib/qnesto/themes"));
    }
    const QString cwd = QDir::currentPath();
    if (!cwd.isEmpty()) dirs << QDir(cwd).filePath(QStringLiteral("themes"));
    const QByteArray xdgData = qgetenv("XDG_DATA_HOME");
    const QString dataHome = xdgData.isEmpty()
        ? QDir::home().filePath(QStringLiteral(".local/share"))
        : QString::fromLocal8Bit(xdgData);
    if (!dataHome.isEmpty())
        dirs << QDir(dataHome).filePath(QStringLiteral("qnesto/themes"));
    const QByteArray xdgDirs = qgetenv("XDG_DATA_DIRS");
    const QString systemDirs = xdgDirs.isEmpty()
        ? QStringLiteral("/usr/local/share:/usr/share")
        : QString::fromLocal8Bit(xdgDirs);
    for (const QString& base : systemDirs.split(QLatin1Char(':'), Qt::SkipEmptyParts))
        dirs << QDir(base).filePath(QStringLiteral("qnesto/themes"));
    dirs.removeDuplicates();
    return dirs;
}

bool themeDarkFlag(const QJsonObject& object, const QJsonObject& palette) {
    if (object.contains(QStringLiteral("dark")))
        return object.value(QStringLiteral("dark")).toBool();
    const QColor window = colorValue(palette, "window", QColor());
    return !window.isValid() || window.lightness() < 128;
}

bool applyThemeObject(const QJsonObject& object) {
    const QJsonObject palette = object.value(QStringLiteral("palette")).toObject();
    applyPaletteJson(palette);
    const QString stylesheet =
        object.value(QStringLiteral("stylesheet")).toString();
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
        app->setStyleSheet(stylesheet);
    g_currentDark = themeDarkFlag(object, palette);
    g_currentAppearance = object.value(QStringLiteral("appearance")).toObject();
    return true;
}

bool applyThemeId(const QString& id, bool allowFallback) {
    const std::vector<AppThemeInfo> themes = app_themes();
    if (themes.empty()) {
        QJsonObject fallback;
        fallback[QStringLiteral("palette")] = QJsonObject{};
        fallback[QStringLiteral("stylesheet")] = QStringLiteral("");
        fallback[QStringLiteral("appearance")] = QJsonObject{};
        applyThemeObject(fallback);
        g_currentId.clear();
        g_currentName = QStringLiteral("Default");
        return true;
    }
    const AppThemeInfo* selected = nullptr;
    for (const AppThemeInfo& theme : themes)
        if (theme.id == id) { selected = &theme; break; }
    if (!selected && allowFallback) {
        for (const AppThemeInfo& theme : themes)
            if (theme.id == QStringLiteral("default")) { selected = &theme; break; }
    }
    if (!selected && allowFallback) selected = &themes.front();
    if (!selected) return false;
    QJsonObject object;
    if (!readThemeObject(selected->path, &object)) return false;
    applyThemeObject(object);
    g_currentId = selected->id;
    g_currentName = object.value(QStringLiteral("name")).toString(selected->id);
    return true;
}

void saveThemeId(const QString& id) {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    settings.setValue(QString::fromLatin1(kThemeKey), id);
}

} // namespace

QString app_themes_dir() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (base.isEmpty())
        base = QDir::home().filePath(QStringLiteral(".config"));
    return QDir(base).filePath(QStringLiteral("QNEsto/themes"));
}

std::vector<AppThemeInfo> app_themes() {
    std::vector<AppThemeInfo> result;
    QStringList seen;
    for (const QString& dirPath : themeSearchDirs()) {
        const QDir dir(dirPath);
        if (!dir.exists()) continue;
        const QFileInfoList files = dir.entryInfoList(
            {QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QFileInfo& info : files) {
            const QString id = info.completeBaseName();
            if (id.isEmpty() || seen.contains(id)) continue;
            QJsonObject object;
            if (!readThemeObject(info.absoluteFilePath(), &object)) continue;
            AppThemeInfo theme;
            theme.id = id;
            theme.name = object.value(QStringLiteral("name")).toString(id);
            if (theme.name.trimmed().isEmpty()) theme.name = id;
            theme.path = info.absoluteFilePath();
            theme.dark = themeDarkFlag(
                object, object.value(QStringLiteral("palette")).toObject());
            seen.append(id);
            result.push_back(std::move(theme));
        }
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const AppThemeInfo& a, const AppThemeInfo& b) {
                         return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
                     });
    return result;
}

bool apply_app_theme(const QString& requestedId) {
    QString wanted = requestedId;
    if (wanted.isEmpty()) {
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
        wanted = settings.value(QString::fromLatin1(kThemeKey),
                                QStringLiteral("default")).toString();
    }
    bool ok = applyThemeId(wanted, true);
    if (!ok) ok = applyThemeId(QStringLiteral("default"), true);
    if (!ok && !app_themes().empty()) ok = applyThemeId(app_themes().front().id, false);
    if (ok && !g_currentId.isEmpty()) saveThemeId(g_currentId);
    return ok;
}

QString current_app_theme_id() { return g_currentId; }
QString current_app_theme_name() { return g_currentName; }
bool current_app_theme_dark() { return g_currentDark; }
QJsonObject current_app_theme_appearance() { return g_currentAppearance; }

QJsonObject app_theme_object(const QString& id) {
    QString wanted = id;
    if (wanted.isEmpty()) wanted = g_currentId;
    for (const AppThemeInfo& theme : app_themes()) {
        if (theme.id != wanted) continue;
        QJsonObject object;
        if (readThemeObject(theme.path, &object)) return object;
    }
    return QJsonObject{};
}

bool save_app_theme_object(const QString& id, const QJsonObject& object,
                           QString* error) {
    const QString clean = id.trimmed();
    if (clean.isEmpty()) {
        if (error) *error = QStringLiteral("theme id is empty");
        return false;
    }
    static const QRegularExpression validId(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
    if (!validId.match(clean).hasMatch()) {
        if (error)
            *error = QStringLiteral(
                "theme id must use letters, digits, '.', '_' or '-'");
        return false;
    }
    const QDir dir(app_themes_dir());
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) {
        if (error) *error = QStringLiteral("cannot create themes directory");
        return false;
    }
    const QString path = dir.filePath(clean + QStringLiteral(".json"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    file.close();
    return true;
}

void apply_qtcreator_theme() {
    apply_app_theme(QStringLiteral("default"));
}
