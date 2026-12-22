// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file app_theme.h
 * @brief JSON-defined application themes for QNEsto.
 *
 * Themes are JSON files discovered in the user's config themes directory and
 * in the bundled/install data directories. A theme defines the Fusion palette,
 * optional application stylesheet and the default appearance sections consumed
 * by plugins (canvas, node, text, editor, console).
 */

#include <QJsonObject>
#include <QString>

#include <vector>

struct AppThemeInfo {
    QString id;
    QString name;
    bool dark = true;
    QString path;
};

QString app_themes_dir();
std::vector<AppThemeInfo> app_themes();

// Applies the requested theme id (or the persisted selection when empty).
// Falls back to the bundled "default" theme, then the first valid theme.
bool apply_app_theme(const QString& requestedId = QString());

QString current_app_theme_id();
QString current_app_theme_name();
bool current_app_theme_dark();
QJsonObject current_app_theme_appearance();

// Loads/saves a theme JSON object by id. Saving always writes into the
// writable user themes directory (overriding a bundled theme of the same id).
QJsonObject app_theme_object(const QString& id);
bool save_app_theme_object(const QString& id, const QJsonObject& object,
                           QString* error = nullptr);

// Kept for older callers that just want the default look.
void apply_qtcreator_theme();
