# QNEsto Themes

Themes are JSON files loaded by the shell and selected from **View → Theme**.
The bundled `default.json` is the fallback; `everforest.json`,
`retropc.json`, `tokyo-night.json`, `sunset-drive.json`, `guardian.json`,
`josef.json`, `braun.json`, `olivetti.json`, `miasma.json`, `lumon.json`,
`blade-runner-2049.json`, `cool-dawn.json`, `cyberphunk.json`,
`darkroom-night-vision.json`, `sumi.json`, `white-v2.json`,
`vantablack-oled.json` and `dos-moos.json` are full themed examples (based on
those Omarchy palettes, Elwood Radley's Josef/Braun/Olivetti themes,
OldJobobo's Miasma/Lumon themes, and the Blade Runner 2049, Cool Dawn,
CyberPhunk, Darkroom Night Vision, Sumi, White v2, Vantablack OLED and
Dos-Moos themes). Put user themes in:

```text
~/.config/QNEsto/themes/<id>.json
```

The file name without `.json` is the theme id. Use **Theme Editor...** in the
Theme submenu to edit the active theme by dialog (palette, stylesheet and
Canvas/Node/Text/Code Editor/Console appearance) or **Save as New Theme...**
to create another id; **Open Themes Folder...** opens the directory for direct
file editing. The menu reloads the list whenever it opens.

## Schema

```json
{
  "name": "My Theme",
  "dark": true,
  "palette": {
    "window": "#2b2b2b",
    "windowText": "#d4d4d4",
    "base": "#1e1e1e",
    "alternateBase": "#2b2b2b",
    "toolTipBase": "#2b2b2b",
    "toolTipText": "#d4d4d4",
    "text": "#d4d4d4",
    "button": "#2b2b2b",
    "buttonText": "#d4d4d4",
    "brightText": "#ffffff",
    "link": "#2a82da",
    "highlight": "#2a82da",
    "highlightedText": "#ffffff",
    "placeholderText": "#8a8a8a",
    "disabledText": "#8a8a8a",
    "disabledWindowText": "#8a8a8a",
    "disabledButtonText": "#8a8a8a"
  },
  "stylesheet": "QMenuBar { background: palette(window); border: none; }",
  "appearance": {
    "canvas": { "background": "#0f172a", "gridMinor": "#1e293b", "gridMajor": "#334155" },
    "node": { "background": "#1e293b", "border": "#475569" },
    "text": { "background": "#010409", "text": "#c9d1d9", "fontFamily": "Monospace", "fontSize": 11 },
    "editor": { "background": "#1e1e1e", "text": "#d4d4d4", "directive": "#bb9af7", "fontSize": 12 },
    "console": { "background": "#010409", "text": "#c9d1d9", "selection": "#2a82da", "fontSize": 11 }
  }
}
```

Every field is optional; missing palette roles use the Fusion standard
palette, a missing stylesheet leaves Qt's Fusion look, and missing appearance
keys fall back to the active palette/system fixed font. The complete list of
appearance keys is in `default.json`. Global theme appearance sections are
the defaults. The only project-local appearance override is node color:
per-node `style.node` and project-level default node colors (top-level
`style.node`) layer over `appearance.node`. Canvas, Text Output, Code Editor
and Console follow the global theme only.
