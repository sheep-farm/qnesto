// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file qnesto_shell.h
 * @brief The shell's channel contracts — the second header a plugin may
 *        include (besides qnesto_contract.h).
 *
 * The shell is the STATE OWNER of the window layout: it applies the
 * intents published on these channels, broadcasts the resulting state
 * back as plain payloads, and ignores its own echoes (state payloads
 * carry no `cmd=`). A plugin that wants to move the window publishes an
 * intent and consciously knows the state format it will receive back —
 * the host traces no limits on these data-plane contracts, it only
 * hosts the slots.
 *
 * Payload convention (v1): `name=value` fields separated by spaces.
 * Intents are prefixed with `cmd=`; plain state broadcasts are not.
 * Values never contain spaces.
 *
 *   intent:  "cmd=select view=explorador"
 *   state:   "view=explorador visible=1"
 */

#include <string>

namespace qnesto::shell {

// ---------------------------------------------------------------------------
// Channels
// ---------------------------------------------------------------------------

/// Left sidebar views (reserved; the visible sidebar is the right Debug
/// surface): which view is showing, is the sidebar visible.
constexpr char kView[] = "app.view";
/// Bottom panel: visible / maximized. Intents: `cmd=toggle|show|hide`.
constexpr char kConsole[] = "app.console";
/// Right Debug sidebar: visible. Intents: `cmd=toggle|show|hide` and
/// `cmd=select view=<name>`.
constexpr char kVariables[] = "app.variables";
/// One-shot layout commands (reset). No persistent state.
constexpr char kLayout[] = "app.layout";
/// Component lifecycle events: `cmd=closed id=<encoded>` is
/// published by the shell when a Closeable component's view is closed,
/// and `cmd=selected id=<encoded>` when a center component becomes active.
constexpr char kComponent[] = "app.component";
/// Center area split: intents `cmd=split|unsplit|move|focus group=left|right`,
/// and `cmd=select id=<encoded>` to raise a component by id,
/// `cmd=close id=<encoded>` to close one; state
/// `split=1 active=left`. Two groups, each with its own selector.
constexpr char kCenter[] = "app.center";
/// Open a file: payload is the raw path (no cmd=, no fields).
constexpr char kOpen[] = "app.open";

// ---------------------------------------------------------------------------
// Payload convention
// ---------------------------------------------------------------------------

/// Intent marker: payloads starting with this are commands, not state.
constexpr const char* kIntentPrefix = "cmd=";

/// True when the payload is an intent (`cmd=…`), not a state broadcast.
inline bool is_intent(const std::string& payload) {
    return payload.rfind(kIntentPrefix, 0) == 0;
}

/// The value of `name` in a `name=value name=value` payload, or "" when
/// the field is absent. Values carry no spaces (v1 convention).
inline std::string field(const std::string& payload,
                         const std::string& name) {
    const std::string prefix = name + "=";
    size_t pos = 0;
    while (pos <= payload.size()) {
        const size_t end = payload.find(' ', pos);
        const std::string token =
            payload.substr(pos, end == std::string::npos
                                    ? std::string::npos
                                    : end - pos);
        if (token.rfind(prefix, 0) == 0)
            return token.substr(prefix.size());
        if (end == std::string::npos)
            break;
        pos = end + 1;
    }
    return std::string();
}

} // namespace qnesto::shell
