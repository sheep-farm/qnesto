#include "app_theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

void apply_qtcreator_theme() {
    QApplication::setStyle(QStyleFactory::create("Fusion"));

    // Dark palette, Fusion recipe: almost everything follows from these.
    QPalette palette;
    const QColor window(0x2b, 0x2b, 0x2b);
    const QColor base(0x1e, 0x1e, 0x1e);
    const QColor text(0xd4, 0xd4, 0xd4);
    const QColor dim(0x8a, 0x8a, 0x8a);
    const QColor highlight(0x2a, 0x82, 0xda);

    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, window);
    palette.setColor(QPalette::ToolTipBase, window);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::Button, window);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::BrightText, Qt::white);
    palette.setColor(QPalette::Link, highlight);
    palette.setColor(QPalette::Highlight, highlight);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::Disabled, QPalette::Text, dim);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, dim);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, dim);
    QApplication::setPalette(palette);

    // Flat chrome on top: no borders on bars and panes, hairline
    // separators, flat tabs with an accent underline, subtle hovers.
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    app->setStyleSheet(R"(
        QMenuBar { background: palette(window); border: none; }
        QToolBar { border: none; background: palette(window); padding: 2px; spacing: 2px; }
        QToolButton { border: none; border-radius: 3px; padding: 4px 12px; background: transparent; }
        QToolButton:hover { background: rgba(255, 255, 255, 26); }
        QToolButton:pressed, QToolButton:checked { background: palette(highlight); color: palette(highlightedText); }
        QTabWidget::pane { border: none; border-top: 1px solid rgba(255, 255, 255, 26); }
        QTabWidget#editorArea::pane { background: #262626; }
        QTabBar::tab { background: transparent; border: none; padding: 5px 14px; }
        QTabBar::tab:selected { border-bottom: 2px solid palette(highlight); }
        /* Center panes: the focused group is bright, the others recede.
           Flat: no gradients or boxes, only an accent underline and a hairline
           border around the focused split group. */
        QTabWidget#editorArea QTabBar::tab:hover { background: rgba(255, 255, 255, 12); }
        QTabWidget#editorArea[paneActive="true"] QTabBar::tab { color: #c9d1d9; }
        QTabWidget#editorArea[paneActive="true"] QTabBar::tab:selected {
            color: #e6edf3;
            border-bottom: 2px solid palette(highlight);
        }
        QTabWidget#editorArea[paneActive="false"] QTabBar::tab { color: #6b7280; }
        QTabWidget#editorArea[paneActive="false"] QTabBar::tab:selected {
            color: #9aa4b2;
            border-bottom: 2px solid rgba(255, 255, 255, 36);
        }
        QTabWidget#editorArea[paneActive="true"][paneGrouped="true"]::pane {
            border: 1px solid rgba(42, 130, 218, 120);
        }
        QToolButton#centerMaximize {
            border: none; border-radius: 3px; background: transparent;
            padding: 1px 6px; color: #6b7280; font-size: 9pt;
        }
        QTabWidget#editorArea[paneActive="true"] QToolButton#centerMaximize {
            color: #c9d1d9;
        }
        QToolButton#centerMaximize[restore="true"] { color: palette(highlight); }
        QToolButton#centerMaximize:hover {
            background: rgba(255, 255, 255, 26); color: #e6edf3;
        }
        QToolButton#centerMaximize:pressed { background: rgba(255, 255, 255, 40); }
        /* Area separators are TwoToneWidget/TwoToneHandle widgets painted
           in code: a stylesheet gradient here gets dithered by the raster
           engine (measured: 55 = mix of 60 and 50), so the two 1px lines
           are fillRect calls, not CSS. */
        QListWidget { border: none; background: palette(window); }
        QPlainTextEdit { border: none; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QLineEdit { border: 1px solid rgba(255, 255, 255, 38); border-radius: 3px; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QStatusBar { background: palette(window); }

        /* Activity bar: VSCode-style vertical strip, one shade darker,
           accent edge on the checked item (Qt stylesheet selectors match
           the custom widget's class name). The separator to its right is
           the app-wide two-tone QFrame. */
        ActivityBar {
            background: #252526;
        }
        ActivityBar QToolButton {
            border: none;
            border-left: 2px solid transparent;
            border-radius: 0;
            background: transparent;
            padding: 0;
        }
        ActivityBar QToolButton:hover {
            background: rgba(255, 255, 255, 26);
            border-left-color: transparent;
        }
        ActivityBar QToolButton:checked {
            background: rgba(255, 255, 255, 13);
            border-left: 2px solid palette(highlight);
        }
        ActivityBar QToolButton:pressed {
            background: rgba(255, 255, 255, 26);
        }

        /* Panel corner buttons (maximize / hide): small, flat,
           no menu-button padding. */
        QToolButton#panelButton {
            border: none;
            border-radius: 3px;
            padding: 3px;
        }
        QToolButton#panelButton:hover {
            background: rgba(255, 255, 255, 26);
        }
        /* Checked (pushed) state of the show/hide toggles: subtle, same
           tone as the activity bar — the blue accent stays reserved for
           the selected tab underline. */
        QToolButton#panelButton:checked {
            background: rgba(255, 255, 255, 13);
        }

        /* Coming-soon placeholders: quiet, italic, clearly not content. */
        QLabel#placeholder { color: #5a5a5a; font-style: italic; }
        QLabel#sidebarTitle {
            color: #a0a0a0;
            background: #252526;
            padding: 2px 0;
            font-size: 11px;
            font-weight: 600;
        }
        QStatusBar QLabel#statusTag {
            color: #8a8a8a;
            padding: 0 8px;
        }
        QStatusBar QLabel#statusMessage {
            color: #c8c8c8;
            padding: 0 6px;
        }
    )");

}
