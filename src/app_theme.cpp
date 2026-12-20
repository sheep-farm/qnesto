// SPDX-License-Identifier: LGPL-3.0-or-later
#include "app_theme.h"

#include <QApplication>
#include <QPalette>
#include <QSettings>
#include <QStyleFactory>

namespace {
constexpr char kThemeKey[] = "appearance/theme";

const char* darkStyleSheet = R"(
        QMenuBar { background: palette(window); border: none; }
        QToolBar { border: none; background: palette(window); padding: 2px; spacing: 2px; }
        QToolButton { border: none; border-radius: 3px; padding: 4px 12px; background: transparent; }
        QToolButton:hover { background: rgba(255, 255, 255, 26); }
        QToolButton:pressed, QToolButton:checked { background: palette(highlight); color: palette(highlightedText); }
        QTabWidget::pane { border: none; border-top: 1px solid rgba(255, 255, 255, 26); }
        QTabWidget#editorArea::pane { background: #262626; }
        QTabBar::tab { background: transparent; border: none; padding: 5px 14px; }
        QTabBar::tab:selected { border-bottom: 2px solid palette(highlight); }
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
        QWidget#centerTabControls { background: transparent; }
        QToolButton#centerTabMaximize, QToolButton#centerTabClose {
            border: none; border-radius: 3px; background: transparent; padding: 0;
        }
        QToolButton#centerTabMaximize:hover,
        QToolButton#centerTabClose:hover { background: rgba(255, 255, 255, 46); }
        QToolButton#centerTabMaximize:pressed,
        QToolButton#centerTabClose:pressed { background: rgba(255, 255, 255, 66); }
        QListWidget { border: none; background: palette(window); }
        QPlainTextEdit { border: none; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QLineEdit { border: 1px solid rgba(255, 255, 255, 38); border-radius: 3px; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QStatusBar { background: palette(window); }
        ActivityBar { background: #252526; }
        ActivityBar QToolButton {
            border: none; border-left: 2px solid transparent; border-radius: 0;
            background: transparent; padding: 0;
        }
        ActivityBar QToolButton:hover { background: rgba(255, 255, 255, 26); border-left-color: transparent; }
        ActivityBar QToolButton:checked { background: rgba(255, 255, 255, 13); border-left: 2px solid palette(highlight); }
        ActivityBar QToolButton:pressed { background: rgba(255, 255, 255, 26); }
        QToolButton#panelButton { border: none; border-radius: 3px; padding: 3px; }
        QToolButton#panelButton:hover { background: rgba(255, 255, 255, 26); }
        QToolButton#panelButton:checked { background: rgba(255, 255, 255, 13); }
        QLabel#placeholder { color: #5a5a5a; font-style: italic; }
        QLabel#sidebarTitle { color: #a0a0a0; background: #252526; padding: 2px 0; font-size: 11px; font-weight: 600; }
        QStatusBar QLabel#statusTag { color: #8a8a8a; padding: 0 8px; }
        QStatusBar QLabel#statusMessage { color: #c8c8c8; padding: 0 6px; }
)";

const char* lightStyleSheet = R"(
        QMenuBar { background: palette(window); border: none; }
        QToolBar { border: none; background: palette(window); padding: 2px; spacing: 2px; }
        QToolButton { border: none; border-radius: 3px; padding: 4px 12px; background: transparent; }
        QToolButton:hover { background: rgba(0, 0, 0, 20); }
        QToolButton:pressed, QToolButton:checked { background: palette(highlight); color: palette(highlightedText); }
        QTabWidget::pane { border: none; border-top: 1px solid rgba(0, 0, 0, 26); }
        QTabWidget#editorArea::pane { background: #ffffff; }
        QTabBar::tab { background: transparent; border: none; padding: 5px 14px; }
        QTabBar::tab:selected { border-bottom: 2px solid palette(highlight); }
        QTabWidget#editorArea QTabBar::tab:hover { background: rgba(0, 0, 0, 10); }
        QTabWidget#editorArea[paneActive="true"] QTabBar::tab { color: #1f2328; }
        QTabWidget#editorArea[paneActive="true"] QTabBar::tab:selected {
            color: #111827;
            border-bottom: 2px solid palette(highlight);
        }
        QTabWidget#editorArea[paneActive="false"] QTabBar::tab { color: #6b7280; }
        QTabWidget#editorArea[paneActive="false"] QTabBar::tab:selected {
            color: #4b5563;
            border-bottom: 2px solid rgba(0, 0, 0, 40);
        }
        QTabWidget#editorArea[paneActive="true"][paneGrouped="true"]::pane {
            border: 1px solid rgba(42, 111, 219, 120);
        }
        QWidget#centerTabControls { background: transparent; }
        QToolButton#centerTabMaximize, QToolButton#centerTabClose {
            border: none; border-radius: 3px; background: transparent; padding: 0;
        }
        QToolButton#centerTabMaximize:hover,
        QToolButton#centerTabClose:hover { background: rgba(0, 0, 0, 26); }
        QToolButton#centerTabMaximize:pressed,
        QToolButton#centerTabClose:pressed { background: rgba(0, 0, 0, 40); }
        QListWidget { border: none; background: palette(window); }
        QPlainTextEdit { border: none; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QLineEdit { border: 1px solid rgba(0, 0, 0, 45); border-radius: 3px; background: palette(base); selection-background-color: palette(highlight); selection-color: palette(highlightedText); }
        QStatusBar { background: palette(window); }
        ActivityBar { background: #e8eaed; }
        ActivityBar QToolButton {
            border: none; border-left: 2px solid transparent; border-radius: 0;
            background: transparent; padding: 0;
        }
        ActivityBar QToolButton:hover { background: rgba(0, 0, 0, 18); border-left-color: transparent; }
        ActivityBar QToolButton:checked { background: rgba(0, 0, 0, 10); border-left: 2px solid palette(highlight); }
        ActivityBar QToolButton:pressed { background: rgba(0, 0, 0, 22); }
        QToolButton#panelButton { border: none; border-radius: 3px; padding: 3px; }
        QToolButton#panelButton:hover { background: rgba(0, 0, 0, 20); }
        QToolButton#panelButton:checked { background: rgba(0, 0, 0, 10); }
        QLabel#placeholder { color: #8a8f98; font-style: italic; }
        QLabel#sidebarTitle { color: #4b5563; background: #e8eaed; padding: 2px 0; font-size: 11px; font-weight: 600; }
        QStatusBar QLabel#statusTag { color: #6b7280; padding: 0 8px; }
        QStatusBar QLabel#statusMessage { color: #374151; padding: 0 6px; }
)";
} // namespace

bool load_app_theme_dark() {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    return settings.value(QString::fromLatin1(kThemeKey), QStringLiteral("dark"))
               .toString() != QLatin1String("white");
}

void save_app_theme_dark(bool dark) {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    settings.setValue(QString::fromLatin1(kThemeKey),
                      dark ? QStringLiteral("dark") : QStringLiteral("white"));
}

void apply_app_theme(bool dark) {
    QApplication::setStyle(QStyleFactory::create("Fusion"));

    QPalette palette;
    if (dark) {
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
        palette.setColor(QPalette::PlaceholderText, dim);
        palette.setColor(QPalette::Disabled, QPalette::Text, dim);
        palette.setColor(QPalette::Disabled, QPalette::WindowText, dim);
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, dim);
    } else {
        const QColor window(0xf3, 0xf4, 0xf6);
        const QColor base(0xff, 0xff, 0xff);
        const QColor alternate(0xf0, 0xf2, 0xf5);
        const QColor text(0x1f, 0x23, 0x28);
        const QColor dim(0x8a, 0x90, 0x9a);
        const QColor highlight(0x2a, 0x6f, 0xdb);
        palette.setColor(QPalette::Window, window);
        palette.setColor(QPalette::WindowText, text);
        palette.setColor(QPalette::Base, base);
        palette.setColor(QPalette::AlternateBase, alternate);
        palette.setColor(QPalette::ToolTipBase, base);
        palette.setColor(QPalette::ToolTipText, text);
        palette.setColor(QPalette::Text, text);
        palette.setColor(QPalette::Button, base);
        palette.setColor(QPalette::ButtonText, text);
        palette.setColor(QPalette::BrightText, Qt::red);
        palette.setColor(QPalette::Link, highlight);
        palette.setColor(QPalette::Highlight, highlight);
        palette.setColor(QPalette::HighlightedText, Qt::white);
        palette.setColor(QPalette::PlaceholderText, dim);
        palette.setColor(QPalette::Disabled, QPalette::Text, dim);
        palette.setColor(QPalette::Disabled, QPalette::WindowText, dim);
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, dim);
    }
    QApplication::setPalette(palette);
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
        app->setStyleSheet(dark ? QString::fromUtf8(darkStyleSheet)
                                : QString::fromUtf8(lightStyleSheet));
}

void apply_qtcreator_theme() {
    apply_app_theme(true);
}
