// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QString>

class QWidget;

// Opens the JSON theme editor for the active theme. Returns true when a theme
// was saved (savedThemeId receives the id written to the user themes dir).
bool run_theme_editor(QWidget* parent, QString* savedThemeId = nullptr);
