#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Generate the explicit registration catalog for reflection-free builds.

The controllers in QNesto annotate their methods with C++26 annotations
(MenuAction, TopComponent, Daemon, DaemonStop). Native GCC builds read them
through reflection. Clang, and therefore Emscripten, cannot parse annotations,
so the wasm build uses a static catalog generated from the same source.

Usage: gen_static_catalog.py <controller.cpp> <catalog.inc>
"""

import re
import sys
from pathlib import Path

MACRO = re.compile(r"\bQNESTO_(MENU|TOPCOMPONENT|DAEMON_STOP|DAEMON)\s*\(")
METHOD = re.compile(r"\b([A-Za-z_]\w*)\s*\(")


def split_arguments(text: str) -> list[str]:
    args: list[str] = []
    depth = 0
    current: list[str] = []
    in_string: str | None = None
    escaped = False
    for char in text:
        if in_string:
            current.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == in_string:
                in_string = None
            continue
        if char in ('"', "'"):
            in_string = char
            current.append(char)
        elif char in "([{":
            depth += 1
            current.append(char)
        elif char in ")]}":
            depth -= 1
            current.append(char)
        elif char == "," and depth == 0:
            args.append("".join(current).strip())
            current = []
        else:
            current.append(char)
    tail = "".join(current).strip()
    if tail:
        args.append(tail)
    return args


def call_body(source: str, start: int) -> tuple[str, int]:
    """Returns the text inside parentheses and the offset just past ')'."""
    depth = 0
    in_string: str | None = None
    escaped = False
    for index in range(start, len(source)):
        char = source[index]
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == in_string:
                in_string = None
            continue
        if char in ('"', "'"):
            in_string = char
        elif char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if depth == 0:
                return source[start + 1:index], index + 1
    raise ValueError("unterminated registration macro")


def next_method(source: str, offset: int) -> str:
    for line in source[offset:].splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("//"):
            continue
        match = METHOD.search(stripped)
        if match:
            return match.group(1)
    raise ValueError("annotation without a method")


def cpp_string(token: str) -> str:
    return token if token.startswith('"') else f'"{token}"'


def menu_lines(args: list[str], method: str) -> list[str]:
    values = args + [""] * (7 - len(args))
    menu, label, shortcut, cardinal, sep_before, sep_after, enabled = values[:7]
    shortcut = shortcut or '""'
    cardinal = cardinal or "9999"
    sep_before = sep_before or "false"
    sep_after = sep_after or "false"
    enabled = enabled or "true"
    return [
        "    registry.addAction("
        f"{cpp_string(menu)}, {cpp_string(label)}, {shortcut}, {cardinal}, "
        f"{sep_before}, {sep_after}, {enabled}, "
        f"[this]() {{ {method}(); }});"
    ]


def top_component_lines(args: list[str], method: str) -> list[str]:
    values = args + [""] * (5 - len(args))
    area, title, caps, view_id, icon_id = values[:5]
    caps = caps or "0"
    view_id = view_id or '""'
    icon_id = icon_id or '""'
    return [
        "    if (host && host->shell())",
        "        host->shell()->addTopComponent("
        f"{cpp_string(area)}, {method}(), {cpp_string(title)}, {caps}, "
        f"{cpp_string(view_id)}, {cpp_string(icon_id)});",
    ]


def normalize(source: str) -> str:
    """Turns legacy [[=Kind{...}]] annotations into their macro form."""
    names = {
        "MenuAction": "QNESTO_MENU",
        "TopComponent": "QNESTO_TOPCOMPONENT",
        "Daemon": "QNESTO_DAEMON",
        "DaemonStop": "QNESTO_DAEMON_STOP",
    }
    pattern = re.compile(r"\[\[=(\w+)\{(.*?)\}\]\]", re.S)
    return pattern.sub(lambda m: f"{names[m.group(1)]}({m.group(2)})", source)


def generate(source: str) -> str:
    source = normalize(source)
    menus: list[str] = []
    components: list[str] = []
    starts: list[tuple[int, str]] = []
    stops: list[str] = []
    position = 0
    while True:
        match = MACRO.search(source, position)
        if not match:
            break
        kind = match.group(1)
        body, end = call_body(source, match.end() - 1)
        method = next_method(source, end)
        args = split_arguments(body)
        position = end
        if kind == "MENU":
            menus.extend(menu_lines(args, method))
        elif kind == "TOPCOMPONENT":
            components.extend(top_component_lines(args, method))
        elif kind == "DAEMON":
            priority = args[1] if len(args) > 1 else "0"
            starts.append((int(priority), method))
        elif kind == "DAEMON_STOP":
            stops.append(method)

    lines = ["// Generated by tools/gen_static_catalog.py. Do not edit.", ""]
    lines.extend(menus)
    lines.extend(components)
    for index, (priority, start) in enumerate(starts):
        stop = stops[index] if index < len(stops) else None
        callback = f"[this]() {{ {stop}(); }}" if stop else "{}"
        lines.append(
            f"    daemons.add({priority}, [this]() {{ {start}(); }}, {callback});"
        )
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    source_path = Path(sys.argv[1])
    output_path = Path(sys.argv[2])
    generated = generate(source_path.read_text())
    output_path.parent.mkdir(parents=True, exist_ok=True)
    if not output_path.exists() or output_path.read_text() != generated:
        output_path.write_text(generated)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
