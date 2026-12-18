// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QColor>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QDropEvent>
#include <QList>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPoint>
#include <QPointer>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QTabWidget>
#include <QTimer>
#include <QWidget>
#include <loomchannel/connection.hpp>
#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_daemon.h"

namespace qnesto {

class ThemeObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)
public:
    explicit ThemeObject(QObject* parent = nullptr) : QObject(parent), dark_(true) {}
    bool dark() const { return dark_; }
    void setDark(bool v) { if (dark_ != v) { dark_ = v; emit darkChanged(); } }
signals:
    void darkChanged();
private:
    bool dark_;
};

class CenterTabBar;

// QTabWidget leaf of the center split. notifyCurrentChanged() lets the shell
// forward a synthetic currentChanged for plugin-level menu updates bound to
// the original center widget.
class CenterTabs : public QTabWidget {
    Q_OBJECT
public:
    explicit CenterTabs(QWidget* parent = nullptr);
    void notifyCurrentChanged() { emit currentChanged(currentIndex()); }
    // Moves a page from another center pane (or reorders it locally).
    void moveTabFrom(CenterTabs* source, QWidget* page, int index);
    void requestMaximizeToggle() { emit maximizeToggleRequested(); }
    void requestTabClose(int index) { emit tabCloseRequested(index); }

signals:
    void maximizeToggleRequested();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    friend class CenterTabBar;
};

// Tab bar that starts a cross-pane drag on mouse move. QTabBar's own movable
// flag only reorders within one bar.
class CenterTabBar : public QTabBar {
    Q_OBJECT
public:
    explicit CenterTabBar(CenterTabs* pane);
    // Each tab carries custom flat controls on its right: maximize/restore
    // and close. Maximize is disabled when the pane cannot be maximized.
    void setMaximizeState(bool enabled, bool maximized, bool paneActive,
                          const QColor& ink);

signals:
    void pageRemoved();

protected:
    void tabInserted(int index) override;
    void tabRemoved(int index) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    QWidget* makeTabControls();
    void updateTabControls();

    CenterTabs* pane_ = nullptr;
    QPoint pressPos_;
    int pressIndex_ = -1;
    bool maximizeEnabled_ = false;
    bool maximized_ = false;
    bool paneActive_ = false;
    QColor maximizeInk_;
    QElapsedTimer clickTimer_;
    QPoint lastClickPos_;
    qint64 lastClickMs_ = 0;
    int lastClickIndex_ = -1;
    bool lastClickValid_ = false;
};

class MainApplicationWindow : public QMainWindow, public sdk::ShellInterface {
    Q_OBJECT
public:
    explicit MainApplicationWindow(QWidget* parent = nullptr);
    ~MainApplicationWindow() override;
    QMainWindow* window() override { return this; }
    QWidget* center() override {
        return activeCenterPane_ ? activeCenterPane_ : centerTabs_;
    }
    void splitCenterDown() override;
    void splitCenterRight() override;
    bool consoleVisible() const;
    bool sidebarVisible() const;
    void setConsoleVisible(bool visible);
    void setSidebarVisible(bool visible);
    void publishLayoutState();
    // Persists and restores the workspace: center split tree, restorable tabs,
    // bottom/right panel tabs and their visibility. Plugins register factories
    // and attach state descriptors to their widgets.
    void saveWorkspaceState();
    void restoreWorkspaceState();
    void registerWorkspaceFactory(const QString& type,
                                  sdk::WorkspaceFactory factory) override;
    void setWorkspaceState(QWidget* widget, const QJsonObject& state) override;
    void setWorkspaceStateCapture(QWidget* widget,
                                  sdk::WorkspaceCapture capture) override;
    void addBottomWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addRightWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps = 0, const QString& viewId = {}, const QString& iconId = {}) override;
    void closeTab(QWidget* widget) override;
    void add_plugin_top_component(sdk::TopComponentInterface* ext, QWidget* widget);
    sdk::MenuRegistry& menuRegistry() override { return menuRegistry_; }
    sdk::PlotBackendRegistry& plotBackends() override { return plotBackends_; }
    sdk::PlotExtensionRegistry& plotExtensions() override { return plotExtensions_; }
    sdk::DaemonRegistry& daemonRegistry() override { return daemonRegistry_; }
    QObject* themeObject() override { return themeObject_; }
    void setTheme(bool dark) override { if (themeObject_) themeObject_->setDark(dark); }
signals:
    // Direct connections only: the widget must be inspected before the
    // owning plugin deletes it after the close completes.
    void tabClosed(QWidget* widget);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void trackWorkspaceWidget(QWidget* widget);
    QJsonObject workspaceStateFor(QWidget* widget) const;
    CenterTabs* createCenterPane(QWidget* parent);
    void setActiveCenterPane(CenterTabs* pane);
    void notifyCenterHub();
    void splitCenter(Qt::Orientation orientation);
    void collapseCenterPane(CenterTabs* pane);
    CenterTabs* firstCenterLeaf(QWidget* root) const;
    void toggleMaximizeCenterPane(CenterTabs* pane);
    void restoreMaximizedPane();
    void updateMaximizeButtons();
    void updatePaneActivity();
    void detachClosedTab(QWidget* widget);
    void applyBottomPanelHeight();
    void applyRightPanelWidth();
    void rememberPanelSizes();
    void schedulePanelSizeSave();
    void savePanelSizes();

    QWidget* centerArea_ = nullptr;
    QList<CenterTabs*> centerPanes_;
    CenterTabs* centerTabs_ = nullptr;      // original pane, signal hub
    CenterTabs* activeCenterPane_ = nullptr;
    CenterTabs* maximizedPane_ = nullptr;
    struct SavedSplitter {
        QPointer<QSplitter> splitter;
        QList<int> sizes;
    };
    struct HiddenPane {
        QPointer<QWidget> widget;
        bool wasVisible = false;
    };
    QList<SavedSplitter> savedSplitters_;
    QList<HiddenPane> hiddenPanes_;
    bool forwardingCenterChange_ = false;
    QStackedWidget* leftStack_ = nullptr;
    QTabWidget* bottomTabs_ = nullptr;
    QTabWidget* rightTabs_ = nullptr;
    QSplitter* horizontalSplit_ = nullptr;
    QSplitter* verticalSplit_ = nullptr;
    QTimer* panelSizeSaveTimer_ = nullptr;
    int savedBottomHeight_ = 0;
    int savedRightWidth_ = 0;
    QString sidebarView_;
    QHash<QString, sdk::WorkspaceFactory> workspaceFactories_;
    QHash<QWidget*, QJsonObject> workspaceStates_;
    QHash<QWidget*, sdk::WorkspaceCapture> workspaceCaptures_;
    QHash<QWidget*, QMetaObject::Connection> workspaceConnections_;
    QSet<QWidget*> workspaceTracked_;
    bool restoringWorkspace_ = false;
    sdk::Connection consoleIntentConn_;
    sdk::Connection variablesIntentConn_;
    sdk::MenuRegistry menuRegistry_;
    sdk::DaemonRegistry daemonRegistry_;
    sdk::PlotBackendRegistry plotBackends_;
    sdk::PlotExtensionRegistry plotExtensions_;
    ThemeObject* themeObject_ = nullptr;
};
}
