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
    Q_PROPERTY(QString id READ id NOTIFY themeChanged)
    Q_PROPERTY(QString name READ name NOTIFY themeChanged)
    Q_PROPERTY(bool dark READ dark NOTIFY darkChanged)
public:
    explicit ThemeObject(QObject* parent = nullptr)
        : QObject(parent), id_(), name_(), dark_(true) {}
    QString id() const { return id_; }
    QString name() const { return name_; }
    bool dark() const { return dark_; }
    void setThemeInfo(const QString& id, const QString& name, bool dark) {
        const bool darkToggled = dark_ != dark;
        id_ = id;
        name_ = name;
        dark_ = dark;
        if (darkToggled) emit darkChanged();
        emit themeChanged();
    }
signals:
    void darkChanged();
    void themeChanged();
private:
    QString id_;
    QString name_;
    bool dark_;
};

class MainApplicationWindow;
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
    void tearOffRequested(QWidget* page, const QPoint& globalPos);
    void pageInserted();

protected:
    void tabInserted(int index) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    friend class CenterTabBar;
};

// Tab bar that starts a cross-pane/cross-window drag on mouse move. QTabBar's
// own movable flag only reorders within one bar.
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

// One top-level workspace window. Each window owns its center split tree,
// bottom Console and menu bar; plugins add widgets through the shell
// controller (MainApplicationWindow).
class WorkspaceWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit WorkspaceWindow(MainApplicationWindow* shell, QWidget* parent = nullptr);
    ~WorkspaceWindow() override;

    MainApplicationWindow* shell() const { return shell_; }
    CenterTabs* currentCenterPane() const {
        return activeCenterPane_ ? activeCenterPane_ : centerTabs_;
    }
    CenterTabs* centerHub() const { return centerTabs_; }

    bool consoleVisible() const;
    bool sidebarVisible() const;
    void setConsoleVisible(bool visible);
    void setSidebarVisible(bool visible);
    void showConsoleExplicitly();
    void hideConsoleExplicitly();
    void toggleConsoleExplicitly();
    void showConsoleAutomatically();
    bool hasProjectTab() const;
    bool hasDocumentTab() const;
    void publishLayoutState();

    void addBottomWidget(QWidget* w, const QString& title, int caps = 0);
    void addRightWidget(QWidget* w, const QString& title, int caps = 0);
    void addTopComponent(const QString& area, QWidget* widget, const QString& title,
                         int caps = 0, const QString& viewId = {}, const QString& iconId = {});
    bool closeTabWidget(QWidget* widget);
    bool closeCenterTab(CenterTabs* pane, int index);
    bool closeBottomTab(int index);
    bool closeRightTab(int index);
    bool closeTabPage(QTabWidget* tabs, QWidget* page);
    void closeTabPages(QTabWidget* tabs, const QList<QPointer<QWidget>>& pages);
    void splitCenterDown();
    void splitCenterRight();
    void splitCenter(Qt::Orientation orientation);
    void acceptTabFrom(CenterTabs* source, QWidget* page, int index = 0);
    void refreshWindowTitle();
    int centerTabCount() const;

    // Per-window workspace snapshot (center tree + panel tabs/visibility).
    QJsonObject captureWindowState() const;
    void restoreWindowState(const QJsonObject& root);
    void emitTabClosed(QWidget* widget) { emit tabClosed(widget); }

signals:
    // Direct connections only: the widget must be inspected before the
    // owning plugin deletes it after the close completes.
    void tabClosed(QWidget* widget);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class MainApplicationWindow;

    CenterTabs* createCenterPane(QWidget* parent);
    void setActiveCenterPane(CenterTabs* pane);
    void notifyCenterHub();
    void collapseCenterPane(CenterTabs* pane);
    CenterTabs* firstCenterLeaf(QWidget* root) const;
    void toggleMaximizeCenterPane(CenterTabs* pane);
    void restoreMaximizedPane();
    void updateMaximizeButtons();
    void updatePaneActivity();
    void detachClosedTab(QWidget* widget);
    void applyBottomPanelHeight();
    void applyRightPanelWidth();
    void updateConsoleAvailability();
    void updateMenubarVisibility();
    void rememberPanelSizes();
    void schedulePanelSizeSave();
    void savePanelSizes();
    QJsonObject captureCenterNode(QWidget* widget) const;
    void restoreTabSlots(QTabWidget* target, QVector<struct TabPlan>& tabs);

    MainApplicationWindow* shell_ = nullptr;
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
    bool keepOpenAfterProjectClose_ = false;
    bool consoleExplicitlyClosed_ = false;
};

// Shell controller + primary workspace window. All ShellInterface calls target
// the active (or menu-context) workspace window; each window carries its own
// full menu bar built from the shared MenuRegistry.
class MainApplicationWindow : public WorkspaceWindow, public sdk::ShellInterface {
    Q_OBJECT
public:
    explicit MainApplicationWindow(QWidget* parent = nullptr);
    ~MainApplicationWindow() override;

    QMainWindow* window() override;
    QWidget* center() override;
    void splitCenterDown() override;
    void splitCenterRight() override;
    void addBottomWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addRightWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addBottomWidgetFor(QWidget* anchor, QWidget* w, const QString& title,
                            int caps = 0) override;
    void showConsoleFor(QWidget* anchor) override;
    void addConsoleRevealHandler(std::function<void()> handler) override;
    void notifyConsoleShownExplicitly();
    void addTopComponent(const QString& area, QWidget* widget, const QString& title,
                         int caps = 0, const QString& viewId = {}, const QString& iconId = {}) override;
    void closeTab(QWidget* widget) override;
    void setCloseGuard(QWidget* widget, std::function<bool()> guard) override;
    bool canCloseWidget(QWidget* widget);
    bool canCloseWindow(WorkspaceWindow* window);
    bool canCloseAllWindows();
    bool prepareApplicationClose();
    void openNewWindow() override;
    void registerWorkspaceFactory(const QString& type,
                                  sdk::WorkspaceFactory factory) override;
    void setWorkspaceState(QWidget* widget, const QJsonObject& state) override;
    void setWorkspaceStateCapture(QWidget* widget,
                                  sdk::WorkspaceCapture capture) override;

    sdk::MenuRegistry& menuRegistry() override { return menuRegistry_; }
    sdk::PlotBackendRegistry& plotBackends() override { return plotBackends_; }
    sdk::PlotExtensionRegistry& plotExtensions() override { return plotExtensions_; }
    sdk::DaemonRegistry& daemonRegistry() override { return daemonRegistry_; }
    QObject* themeObject() override { return themeObject_; }
    sdk::RunDebugCoordinator* execution() override;
    QJsonObject themeAppearance() const override;
    QString currentThemeId() const override;
    std::vector<sdk::ThemeInfo> themeList() const override;
    bool applyTheme(const QString& id) override;
    QString themesDirectory() const override;
    void editTheme() override;

    void add_plugin_top_component(sdk::TopComponentInterface* ext, QWidget* widget);
    void buildMenus();
    void showWindows();
    void notifyExecutionStateChanged();
    void saveWorkspaceState();
    void restoreWorkspaceState();

    WorkspaceWindow* targetWindow() const;
    WorkspaceWindow* activeWorkspaceWindow() const { return activeWindow_; }
    void activateWorkspaceWindow(WorkspaceWindow* window, bool notify = true);
    void onWorkspaceFocusChanged(WorkspaceWindow* window);
    WorkspaceWindow* createWorkspaceWindow(const QPoint& pos = QPoint(), bool show = true);
    void moveTabToNewWindow(QWidget* page, const QPoint& pos = QPoint());
    void tearOffTab(QWidget* page, const QPoint& globalPos);
    bool onWindowClosing(WorkspaceWindow* window);
    void handleEmptyWindow(WorkspaceWindow* window);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    friend class WorkspaceWindow;
    void trackWorkspaceWidget(QWidget* widget);
    QJsonObject workspaceStateFor(QWidget* widget) const;
    void forwardTabClosed(QWidget* widget);
    WorkspaceWindow* windowForAnchor(QWidget* anchor) const;
    QList<WorkspaceWindow*> liveWindows() const;

    QList<QPointer<WorkspaceWindow>> windows_;
    WorkspaceWindow* activeWindow_ = nullptr;
    WorkspaceWindow* contextWindow_ = nullptr;
    QHash<QString, sdk::WorkspaceFactory> workspaceFactories_;
    QHash<QWidget*, QJsonObject> workspaceStates_;
    QHash<QWidget*, sdk::WorkspaceCapture> workspaceCaptures_;
    QHash<QWidget*, std::function<bool()>> closeGuards_;
    QHash<QWidget*, QMetaObject::Connection> closeGuardConnections_;
    QHash<QWidget*, QMetaObject::Connection> workspaceConnections_;
    QSet<QWidget*> workspaceTracked_;
    bool restoringWorkspace_ = false;
    bool shuttingDown_ = false;
    bool menusBuilt_ = false;
    sdk::Connection consoleIntentConn_;
    sdk::Connection variablesIntentConn_;
    QVector<std::function<void()>> consoleRevealHandlers_;
    sdk::MenuRegistry menuRegistry_;
    std::unique_ptr<sdk::RunDebugCoordinator> execution_;
    sdk::DaemonRegistry daemonRegistry_;
    sdk::PlotBackendRegistry plotBackends_;
    sdk::PlotExtensionRegistry plotExtensions_;
    ThemeObject* themeObject_ = nullptr;
};
}
