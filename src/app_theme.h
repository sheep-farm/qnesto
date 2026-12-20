// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file app_theme.h
 * @brief Flat Fusion themes for QNEsto: dark (default) and light/white.
 */

void apply_app_theme(bool dark);
bool load_app_theme_dark();
void save_app_theme_dark(bool dark);

// Kept for callers that just want the default dark look.
void apply_qtcreator_theme();
