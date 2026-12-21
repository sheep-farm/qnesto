# Editor

Text editor for QNesto. File tabs are `EditorWidget`s that publish
`app.open` on the bus; the FILE and EDIT menus act on the focused document
only.

## Files

| File | Role |
| --- | --- |
| `editor.cpp` | `EditorWidget` (tab), `CodeEditor` (gutter + current-line mark), controller, menus |
| `editor.pro` | Plugin build (Qt Widgets) |

## Menus

FILE has New/Open/Save/Save As/Close. EDIT has Undo/Redo/Cut/Copy/Paste/
Select All. Commands arrive from the menu bar as `editor.commands` payloads
with a `cmd` field; `EditorWidget` handles them only while it is the current
tab.

Save writes the buffer and clears the dirty marker in the tab title.
Untitled documents open the Save As dialog.

## WebAssembly

`QProcess` does not exist on Qt for WebAssembly. Running scripts is handled by
the separate runner/graph plugins; the editor itself is a plain text editor.
