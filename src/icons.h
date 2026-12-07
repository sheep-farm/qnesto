// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file icons.h
 * @brief Flat line icons drawn with QPainter at runtime — no assets, no
 *        icon theme dependency. Same "zero install" principle as the rest
 *        of the project: everything the Studio shows, it builds itself.
 */

class QIcon;

namespace qnesto::icons {

QIcon terminal();      // console
QIcon folder();        // explorer
QIcon graph();         // models
QIcon chart();         // variables
/// Show/hide toggles, split-icon family: the chevron points where the
/// panel goes — toward the edge to hide, away from it to bring back.
QIcon panel_bottom(bool closed = false);
QIcon panel_right(bool closed = false);
QIcon split();         // toggle the center into two groups
QIcon chevron_up();    // maximize panel
QIcon chevron_down();  // restore panel
QIcon close();         // hide panel
QIcon run_green();     // Qt Creator-style green run triangle

} // namespace qnesto::icons
