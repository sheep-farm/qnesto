// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Per-module editor appearance supplied by the active shell JSON theme.
// Header-only state is intentionally local to each plugin module: the shell
// broadcasts theme changes, and each module updates its own copy.

#include <QJsonObject>

namespace qnesto::code_editor {

inline QJsonObject& editorAppearanceStorage() {
    static QJsonObject style;
    return style;
}

inline void setEditorAppearance(const QJsonObject& editorStyle) {
    editorAppearanceStorage() = editorStyle;
}

inline QJsonObject editorAppearance() {
    return editorAppearanceStorage();
}

} // namespace qnesto::code_editor
