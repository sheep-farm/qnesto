// SPDX-License-Identifier: LGPL-3.0-or-later
#include "main_window.h"

#include <QApplication>
#include <QColor>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QSplitter>
#include <QStyle>
#include <QSettings>
#include <QToolButton>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>

#include "host/host_api.h"
#include "sdk/qnesto_shell.h"

namespace qnesto {

namespace {

class LayoutIntentSubscriber : public sdk::Subscriber {
public:
    explicit LayoutIntentSubscriber(std::function<void(const std::string&)> handler)
        : handler_(std::move(handler)) {}
    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value() || !handler_) return;
        try {
            const std::string text = std::any_cast<std::string>(payload);
            if (qnesto::shell::is_intent(text)) handler_(text);
        } catch (const std::bad_any_cast&) {}
    }
private:
    std::function<void(const std::string&)> handler_;
};

const QString& centerTabMime() {
    static const QString format = QStringLiteral("application/x-qnesto-center-tab");
    return format;
}

QPixmap paneControlPixmap(bool restore, const QColor& ink) {
    // 18 px logical canvas drawn at 2x for crisp strokes on every screen.
    QPixmap pixmap(36, 36);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(ink, 1.7);
    pen.setJoinStyle(Qt::MiterJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    if (restore) {
        painter.drawRect(QRectF(7.5, 3.0, 7.5, 7.0));
        painter.drawRect(QRectF(3.0, 7.0, 7.5, 7.0));
    } else {
        painter.drawRect(QRectF(3.0, 4.0, 12.0, 9.5));
        painter.drawLine(QPointF(3.0, 6.8), QPointF(15.0, 6.8));
    }
    painter.end();
    return pixmap;
}

QIcon paneControlIcon(bool restore, const QColor& ink) {
    QIcon icon;
    icon.addPixmap(paneControlPixmap(restore, ink), QIcon::Normal);
    icon.addPixmap(paneControlPixmap(restore, QColor(0xff, 0xff, 0xff)),
                   QIcon::Active);
    icon.addPixmap(paneControlPixmap(restore, QColor(0x4b, 0x52, 0x63)),
                   QIcon::Disabled);
    return icon;
}

QPixmap closePixmap(const QColor& ink) {
    QPixmap pixmap(36, 36);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(ink, 2.0);
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);
    painter.drawLine(QPointF(4.5, 4.5), QPointF(13.5, 13.5));
    painter.drawLine(QPointF(13.5, 4.5), QPointF(4.5, 13.5));
    painter.end();
    return pixmap;
}

QIcon closeIcon(const QColor& ink) {
    QIcon icon;
    icon.addPixmap(closePixmap(ink), QIcon::Normal);
    icon.addPixmap(closePixmap(QColor(0xff, 0xff, 0xff)), QIcon::Active);
    icon.addPixmap(closePixmap(QColor(0x4b, 0x52, 0x63)), QIcon::Disabled);
    return icon;
}

// A double-click on the per-tab control must not toggle twice (maximize
// followed by restore). The first click acts; the second release is ignored.
class PaneMaxButton : public QToolButton {
public:
    explicit PaneMaxButton(QWidget* parent) : QToolButton(parent) {}

protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        ignoreRelease_ = true;
        setDown(false);
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (ignoreRelease_) {
            ignoreRelease_ = false;
            setDown(false);
            event->accept();
            return;
        }
        QToolButton::mouseReleaseEvent(event);
    }

private:
    bool ignoreRelease_ = false;
};

bool decodeCenterTabMime(const QMimeData* mime, CenterTabs** source,
                        QWidget** page) {
    if (!mime || !mime->hasFormat(centerTabMime())) return false;
    QByteArray payload = mime->data(centerTabMime());
    QDataStream in(&payload, QIODevice::ReadOnly);
    quint64 sourcePtr = 0, pagePtr = 0;
    in >> sourcePtr >> pagePtr;
    *source = reinterpret_cast<CenterTabs*>(quintptr(sourcePtr));
    *page = reinterpret_cast<QWidget*>(quintptr(pagePtr));
    return *source && *page;
}

} // namespace

CenterTabs::CenterTabs(QWidget* parent) : QTabWidget(parent) {
    setTabBar(new CenterTabBar(this));
    setAcceptDrops(true);
    tabBar()->setAcceptDrops(true);
}

CenterTabBar::CenterTabBar(CenterTabs* pane) : QTabBar(pane), pane_(pane) {
    setMovable(false);   // custom drag handles both reorder and cross-pane moves
    setAcceptDrops(true);
    clickTimer_.start();
    connect(this, &QTabBar::currentChanged, this,
            [this](int) { updateTabControls(); });
}

void CenterTabs::moveTabFrom(CenterTabs* source, QWidget* page, int index) {
    if (!source || !page) return;
    const int from = source->indexOf(page);
    if (from < 0) return;
    if (source == this && (index == from || index == from + 1)) return;

    const QString text = source->tabText(from);
    const QIcon icon = source->tabIcon(from);
    const QString tip = source->tabToolTip(from);
    const QVariant data = source->tabBar()->tabData(from);

    source->removeTab(from);
    if (source == this && index > from) --index;
    const int to = (index < 0 || index > count()) ? count() : index;
    const int inserted = insertTab(to, page, icon, text);
    setTabToolTip(inserted, tip);
    tabBar()->setTabData(inserted, data);
    setCurrentIndex(inserted);
    setFocus(Qt::OtherFocusReason);
}

void CenterTabs::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() &&
        event->mimeData()->hasFormat(centerTabMime()))
        event->acceptProposedAction();
    else
        QTabWidget::dragEnterEvent(event);
}

void CenterTabs::dragMoveEvent(QDragMoveEvent* event) {
    if (event->mimeData() &&
        event->mimeData()->hasFormat(centerTabMime()))
        event->acceptProposedAction();
    else
        QTabWidget::dragMoveEvent(event);
}

void CenterTabs::dropEvent(QDropEvent* event) {
    CenterTabs* source = nullptr;
    QWidget* page = nullptr;
    if (decodeCenterTabMime(event->mimeData(), &source, &page)) {
        moveTabFrom(source, page, count());
        event->acceptProposedAction();
        return;
    }
    QTabWidget::dropEvent(event);
}

QWidget* CenterTabBar::makeTabControls() {
    auto* container = new QWidget(this);
    container->setObjectName(QStringLiteral("centerTabControls"));
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 2, 0);
    layout->setSpacing(2);

    auto* maximize = new PaneMaxButton(container);
    maximize->setObjectName(QStringLiteral("centerTabMaximize"));
    maximize->setAutoRaise(true);
    maximize->setIconSize(QSize(18, 18));
    maximize->setFixedSize(24, 24);
    maximize->setCursor(Qt::PointingHandCursor);
    maximize->setFocusPolicy(Qt::NoFocus);
    connect(maximize, &QToolButton::clicked, this, [this]() {
        if (pane_) pane_->requestMaximizeToggle();
    });

    auto* close = new QToolButton(container);
    close->setObjectName(QStringLiteral("centerTabClose"));
    close->setAutoRaise(true);
    close->setIconSize(QSize(16, 16));
    close->setFixedSize(24, 24);
    close->setCursor(Qt::PointingHandCursor);
    close->setFocusPolicy(Qt::NoFocus);
    close->setToolTip(QStringLiteral("Close"));
    close->setAccessibleName(QStringLiteral("Close"));
    connect(close, &QToolButton::clicked, this, [this, container]() {
        if (!pane_) return;
        for (int i = 0; i < count(); ++i) {
            if (tabButton(i, QTabBar::RightSide) == container) {
                pane_->requestTabClose(i);
                break;
            }
        }
    });

    layout->addWidget(maximize);
    layout->addWidget(close);
    return container;
}

void CenterTabBar::updateTabControls() {
    for (int i = 0; i < count(); ++i) {
        auto* container = tabButton(i, QTabBar::RightSide);
        if (!container) continue;
        auto* maximize = container->findChild<QToolButton*>(
            QStringLiteral("centerTabMaximize"));
        auto* close = container->findChild<QToolButton*>(
            QStringLiteral("centerTabClose"));
        const QColor ink = i == currentIndex()
            ? maximizeInk_
            : (paneActive_ ? QColor(0xc3, 0xcc, 0xd6)
                           : QColor(0x8b, 0x95, 0xa3));
        if (maximize) {
            maximize->setIcon(paneControlIcon(maximized_, ink));
            maximize->setToolTip(maximized_
                ? QStringLiteral("Restore pane (double-click a tab)")
                : QStringLiteral("Maximize pane (double-click a tab)"));
            maximize->setAccessibleName(maximized_
                ? QStringLiteral("Restore pane")
                : QStringLiteral("Maximize pane"));
            maximize->setEnabled(maximizeEnabled_);
        }
        if (close) close->setIcon(closeIcon(ink));
    }
}

void CenterTabBar::setMaximizeState(bool enabled, bool maximized,
                                    bool paneActive, const QColor& ink) {
    maximizeEnabled_ = enabled;
    maximized_ = maximized;
    paneActive_ = paneActive;
    maximizeInk_ = ink;
    updateTabControls();
}

void CenterTabBar::tabInserted(int index) {
    QTabBar::tabInserted(index);
    auto* container = makeTabControls();
    setTabButton(index, QTabBar::RightSide, container);
    updateTabControls();
}

void CenterTabBar::tabRemoved(int index) {
    QTabBar::tabRemoved(index);
    emit pageRemoved();
}

void CenterTabBar::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && pane_) {
        // Release-based double click: the Qt double-click event is not
        // reliable across tab-bar internals, but two releases are.
        const qint64 now = clickTimer_.elapsed();
        const int index = tabAt(event->pos());
        const bool near = (event->pos() - lastClickPos_).manhattanLength() <=
                          QApplication::startDragDistance();
        if (lastClickValid_ && index == lastClickIndex_ && near &&
            now - lastClickMs_ <= QApplication::doubleClickInterval()) {
            if (index >= 0) setCurrentIndex(index);
            pane_->requestMaximizeToggle();
            lastClickValid_ = false;
            QTabBar::mouseReleaseEvent(event);
            return;
        }
        lastClickValid_ = true;
        lastClickPos_ = event->pos();
        lastClickIndex_ = index;
        lastClickMs_ = now;
    }
    QTabBar::mouseReleaseEvent(event);
}

void CenterTabBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        pressPos_ = event->pos();
        pressIndex_ = tabAt(event->pos());
    }
    QTabBar::mousePressEvent(event);
}

void CenterTabBar::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton) || pressIndex_ < 0) {
        QTabBar::mouseMoveEvent(event);
        return;
    }
    if ((event->pos() - pressPos_).manhattanLength() <
        QApplication::startDragDistance()) {
        QTabBar::mouseMoveEvent(event);
        return;
    }
    QWidget* page = pane_ ? pane_->widget(pressIndex_) : nullptr;
    if (!pane_ || !page) {
        pressIndex_ = -1;
        return;
    }
    const int index = pressIndex_;
    pressIndex_ = -1;
    lastClickValid_ = false;

    QDrag drag(this);
    auto* mime = new QMimeData;
    QByteArray payload;
    QDataStream out(&payload, QIODevice::WriteOnly);
    out << quint64(reinterpret_cast<quintptr>(pane_))
        << quint64(reinterpret_cast<quintptr>(page));
    mime->setData(centerTabMime(), payload);
    drag.setMimeData(mime);

    const QRect rect = tabRect(index);
    if (rect.isValid()) {
        drag.setPixmap(grab(rect));
        drag.setHotSpot(pressPos_ - rect.topLeft());
    }
    drag.exec(Qt::MoveAction);
}

void CenterTabBar::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() &&
        event->mimeData()->hasFormat(centerTabMime()))
        event->acceptProposedAction();
    else
        QTabBar::dragEnterEvent(event);
}

void CenterTabBar::dragMoveEvent(QDragMoveEvent* event) {
    if (event->mimeData() &&
        event->mimeData()->hasFormat(centerTabMime()))
        event->acceptProposedAction();
    else
        QTabBar::dragMoveEvent(event);
}

void CenterTabBar::dropEvent(QDropEvent* event) {
    CenterTabs* source = nullptr;
    QWidget* page = nullptr;
    if (pane_ && decodeCenterTabMime(event->mimeData(), &source, &page)) {
        int index = tabAt(event->position().toPoint());
        if (index < 0) index = count();
        pane_->moveTabFrom(source, page, index);
        event->acceptProposedAction();
        return;
    }
    QTabBar::dropEvent(event);
}

MainApplicationWindow::MainApplicationWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("QNesto");
    resize(1200, 800);
    plotBackends_.setExtensions(&plotExtensions_);

    auto* central = new QWidget(this);
    auto* vSplit = new QSplitter(Qt::Vertical, central);
    vSplit->setObjectName(QStringLiteral("mainVerticalSplit"));
    auto* hSplit = new QSplitter(Qt::Horizontal, vSplit);
    hSplit->setObjectName(QStringLiteral("mainHorizontalSplit"));
    horizontalSplit_ = hSplit;
    verticalSplit_ = vSplit;

    leftStack_ = new QStackedWidget(hSplit);
    leftStack_->setMinimumWidth(120);
    leftStack_->setObjectName("leftStack");
    QStackedWidget* left = leftStack_;
    centerArea_ = new QWidget(hSplit);
    centerArea_->setObjectName("centerArea");
    auto* centerLayout = new QVBoxLayout(centerArea_);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);
    centerTabs_ = createCenterPane(centerArea_);
    centerLayout->addWidget(centerTabs_);
    centerPanes_ << centerTabs_;
    activeCenterPane_ = centerTabs_;
    rightTabs_ = new QTabWidget(hSplit);
    rightTabs_->setMinimumWidth(120);
    rightTabs_->setTabsClosable(true);
    connect(rightTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){ QWidget* w = rightTabs_->widget(idx); emit tabClosed(w); rightTabs_->removeTab(idx); if (rightTabs_->count()==0) { rememberPanelSizes(); rightTabs_->hide(); } publishLayoutState(); });
    bottomTabs_ = new QTabWidget(vSplit);
    bottomTabs_->setMinimumHeight(100);
    bottomTabs_->setTabsClosable(true);
    connect(bottomTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){ QWidget* w = bottomTabs_->widget(idx); emit tabClosed(w); bottomTabs_->removeTab(idx); if (bottomTabs_->count()==0) { rememberPanelSizes(); bottomTabs_->hide(); } publishLayoutState(); });
    bottomTabs_->hide();
    rightTabs_->hide();
    left->hide();

    hSplit->addWidget(left);
    hSplit->addWidget(centerArea_);
    hSplit->addWidget(rightTabs_);
    vSplit->addWidget(hSplit);
    vSplit->addWidget(bottomTabs_);

    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(vSplit);
    setCentralWidget(central);

    // Panel sizes are user interface state, not project state. Keep the last
    // visible height/width and reapply them when a plugin brings the panel
    // back (the panels start hidden and empty).
    QSettings layoutSettings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    savedBottomHeight_ = layoutSettings.value(
        QStringLiteral("layout/bottomHeight"), 0).toInt();
    savedRightWidth_ = layoutSettings.value(
        QStringLiteral("layout/debugWidth"), 0).toInt();
    savedSidebarWidth_ = layoutSettings.value(
        QStringLiteral("layout/sidebarWidth"), 0).toInt();
    panelSizeSaveTimer_ = new QTimer(this);
    panelSizeSaveTimer_->setSingleShot(true);
    panelSizeSaveTimer_->setInterval(400);
    connect(panelSizeSaveTimer_, &QTimer::timeout, this,
            [this]() { savePanelSizes(); });
    connect(vSplit, &QSplitter::splitterMoved, this, [this]() {
        rememberPanelSizes();
        schedulePanelSizeSave();
    });
    connect(hSplit, &QSplitter::splitterMoved, this, [this]() {
        rememberPanelSizes();
        schedulePanelSizeSave();
    });

    themeObject_ = new ThemeObject(this);
    updatePaneActivity();

    // Layout intents: app.console (bottom panel) and app.view (left sidebar).
    // The shell owns visibility and broadcasts state back on the same channel.
    if (auto* bus = HostKernel::instance().bus()) {
        HostKernel::instance().ensure_channel(qnesto::shell::kConsole);
        HostKernel::instance().ensure_channel(qnesto::shell::kView);
        auto consoleSub = std::make_shared<LayoutIntentSubscriber>(
            [this](const std::string& payload) {
                const std::string cmd = qnesto::shell::field(payload, "cmd");
                if (cmd == "toggle") setConsoleVisible(!consoleVisible());
                else if (cmd == "show") setConsoleVisible(true);
                else if (cmd == "hide") setConsoleVisible(false);
            });
        consoleIntentConn_ =
            bus->subscribe(qnesto::shell::kConsole, consoleSub);
        auto viewSub = std::make_shared<LayoutIntentSubscriber>(
            [this](const std::string& payload) {
                const std::string cmd = qnesto::shell::field(payload, "cmd");
                if (cmd == "toggle") setSidebarVisible(!sidebarVisible());
                else if (cmd == "show") setSidebarVisible(true);
                else if (cmd == "hide") setSidebarVisible(false);
                else if (cmd == "select") {
                    const QString view =
                        QString::fromStdString(qnesto::shell::field(payload, "view"));
                    if (leftStack_ && !view.isEmpty()) {
                        for (int i = 0; i < leftStack_->count(); ++i) {
                            QWidget* page = leftStack_->widget(i);
                            if (page && (page->objectName() == view ||
                                         page->property("viewId").toString() == view)) {
                                leftStack_->setCurrentIndex(i);
                                sidebarView_ = view;
                                break;
                            }
                        }
                    }
                    setSidebarVisible(true);
                }
            });
        viewIntentConn_ = bus->subscribe(qnesto::shell::kView, viewSub);
        publishLayoutState();
    }
    statusBar()->showMessage("QNesto ready");

    // The active pane follows keyboard focus; plugins keep using center()
    // and always get the pane the user is working in.
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* now) {
        if (!now) return;
        for (CenterTabs* pane : centerPanes_) {
            if (pane == now || pane->isAncestorOf(now)) {
                setActiveCenterPane(pane);
                break;
            }
        }
    });
}

bool MainApplicationWindow::consoleVisible() const
{
    return bottomTabs_ && !bottomTabs_->isHidden();
}

bool MainApplicationWindow::sidebarVisible() const
{
    return leftStack_ && !leftStack_->isHidden();
}

void MainApplicationWindow::publishLayoutState()
{
    if (!HostKernel::instance().bus()) return;
    if (auto* channel = HostKernel::instance().ensure_channel(qnesto::shell::kConsole)) {
        const std::string state =
            std::string("visible=") + (consoleVisible() ? "1" : "0") +
            " maximized=0";
        if (!channel->content().has_value() ||
            channel->content().type() != typeid(std::string) ||
            std::any_cast<std::string>(channel->content()) != state)
            channel->set_content(state);
    }
    if (auto* channel = HostKernel::instance().ensure_channel(qnesto::shell::kView)) {
        const std::string view = sidebarView_.toStdString();
        const std::string state =
            std::string("visible=") + (sidebarVisible() ? "1" : "0") +
            " view=" + view;
        if (!channel->content().has_value() ||
            channel->content().type() != typeid(std::string) ||
            std::any_cast<std::string>(channel->content()) != state)
            channel->set_content(state);
    }
}

void MainApplicationWindow::setConsoleVisible(bool visible)
{
    if (!bottomTabs_) return;
    const bool currently = !bottomTabs_->isHidden();
    if (visible) {
        const bool wasHidden = bottomTabs_->isHidden();
        bottomTabs_->show();
        if (wasHidden)
            QTimer::singleShot(50, this, [this]() { applyBottomPanelHeight(); });
    } else {
        if (currently) rememberPanelSizes();
        bottomTabs_->hide();
    }
    publishLayoutState();
}

void MainApplicationWindow::setSidebarVisible(bool visible)
{
    if (!leftStack_) return;
    const bool currently = !leftStack_->isHidden();
    if (visible) {
        const bool wasHidden = leftStack_->isHidden();
        leftStack_->show();
        if (wasHidden)
            QTimer::singleShot(50, this, [this]() { applySidebarWidth(); });
    } else {
        if (currently) rememberPanelSizes();
        leftStack_->hide();
    }
    publishLayoutState();
}

CenterTabs* MainApplicationWindow::createCenterPane(QWidget* parent) {
    auto* pane = new CenterTabs(parent);
    pane->setObjectName("editorArea");
    pane->setTabsClosable(false);
    pane->setFocusPolicy(Qt::StrongFocus);
    pane->setMinimumWidth(120);
    pane->setMinimumHeight(80);

    pane->setProperty("paneActive", false);
    pane->setProperty("paneGrouped", false);

    connect(pane, &CenterTabs::maximizeToggleRequested, this,
            [this, pane]() { toggleMaximizeCenterPane(pane); });

    connect(pane, &QTabWidget::tabCloseRequested, this, [this, pane](int idx) {
        QWidget* widget = pane->widget(idx);
        emit tabClosed(widget);
        pane->removeTab(idx);
        detachClosedTab(widget);
    });
    connect(pane, &QTabWidget::currentChanged, this, [this, pane](int) {
        // Synthetic notifications from the hub are only for plugin-level
        // menu updates; they must not move the active pane back to the hub.
        if (forwardingCenterChange_) return;
        activeCenterPane_ = pane;
        // Plugins still listen to the original center tab widget for menu
        // state; forward changes made in other panes through that hub.
        if (pane != centerTabs_) notifyCenterHub();
        updatePaneActivity();
    });
    if (auto* bar = qobject_cast<CenterTabBar*>(pane->tabBar())) {
        connect(bar, &CenterTabBar::pageRemoved, this, [this, pane]() {
            // Defer: the removal may be part of a drag that is moving the tab
            // into another pane.
            QTimer::singleShot(0, this,
                               [this, pane]() { collapseCenterPane(pane); });
        });
    }
    return pane;
}

void MainApplicationWindow::notifyCenterHub() {
    if (!centerTabs_) return;
    forwardingCenterChange_ = true;
    centerTabs_->notifyCurrentChanged();
    forwardingCenterChange_ = false;
}

void MainApplicationWindow::setActiveCenterPane(CenterTabs* pane) {
    if (!pane || !centerPanes_.contains(pane) || activeCenterPane_ == pane)
        return;
    activeCenterPane_ = pane;
    notifyCenterHub();
    updatePaneActivity();
}

void MainApplicationWindow::toggleMaximizeCenterPane(CenterTabs* pane) {
    if (!centerArea_ || !pane || !pane->isVisible() ||
        !centerPanes_.contains(pane))
        return;
    if (maximizedPane_ == pane) {
        restoreMaximizedPane();
        statusBar()->showMessage(QStringLiteral("Pane restored"), 2000);
        return;
    }
    if (maximizedPane_) restoreMaximizedPane();

    auto* layout = centerArea_->layout();
    QWidget* root = layout && layout->count() ? layout->itemAt(0)->widget()
                                              : nullptr;
    if (!root || root == pane || centerPanes_.size() <= 1) {
        statusBar()->showMessage(
            QStringLiteral("This pane already fills the center"), 2000);
        return;
    }

    savedSplitters_.clear();
    hiddenPanes_.clear();
    QWidget* child = pane;
    QWidget* parentWidget = pane->parentWidget();
    while (auto* splitter = qobject_cast<QSplitter*>(parentWidget)) {
        SavedSplitter saved;
        saved.splitter = splitter;
        saved.sizes = splitter->sizes();
        savedSplitters_ << saved;
        for (int i = 0; i < splitter->count(); ++i) {
            QWidget* sibling = splitter->widget(i);
            if (sibling == child) continue;
            HiddenPane hidden;
            hidden.widget = sibling;
            hidden.wasVisible = sibling->isVisible();
            hiddenPanes_ << hidden;
            sibling->hide();
        }
        child = splitter;
        parentWidget = splitter->parentWidget();
    }

    maximizedPane_ = pane;
    activeCenterPane_ = pane;
    pane->setFocus(Qt::OtherFocusReason);
    updatePaneActivity();
    notifyCenterHub();
    statusBar()->showMessage(QStringLiteral("Pane maximized"), 2000);
}

void MainApplicationWindow::restoreMaximizedPane() {
    if (!maximizedPane_) return;
    for (const HiddenPane& hidden : hiddenPanes_)
        if (hidden.widget && hidden.wasVisible) hidden.widget->show();
    for (const SavedSplitter& saved : savedSplitters_)
        if (saved.splitter) saved.splitter->setSizes(saved.sizes);
    hiddenPanes_.clear();
    savedSplitters_.clear();
    maximizedPane_ = nullptr;
    updatePaneActivity();
}

void MainApplicationWindow::updateMaximizeButtons() {
    auto* layout = centerArea_ ? centerArea_->layout() : nullptr;
    QWidget* root = layout && layout->count() ? layout->itemAt(0)->widget()
                                              : nullptr;
    const bool grouped = centerPanes_.size() > 1;
    for (CenterTabs* pane : centerPanes_) {
        auto* bar = qobject_cast<CenterTabBar*>(pane->tabBar());
        if (!bar) continue;
        const bool maximized = pane == maximizedPane_;
        const bool active = pane == activeCenterPane_;
        const bool can = maximized || (grouped && root && root != pane);
        QColor ink = active ? QColor(0xf2, 0xf7, 0xfc)
                            : QColor(0xb3, 0xbd, 0xc9);
        if (maximized) ink = QColor(0xff, 0xff, 0xff);
        bar->setMaximizeState(can, maximized, active, ink);
    }
}

void MainApplicationWindow::updatePaneActivity() {
    const bool grouped = centerPanes_.size() > 1;
    for (CenterTabs* pane : centerPanes_) {
        const bool active = pane == activeCenterPane_;
        const bool wasActive = pane->property("paneActive").toBool();
        const bool wasGrouped = pane->property("paneGrouped").toBool();
        if (wasActive == active && wasGrouped == grouped) continue;
        pane->setProperty("paneActive", active);
        pane->setProperty("paneGrouped", grouped);
        QList<QWidget*> widgets{static_cast<QWidget*>(pane),
                                static_cast<QWidget*>(pane->tabBar())};
        if (auto* button = pane->findChild<QToolButton*>(
                QStringLiteral("centerMaximize")))
            widgets << button;
        for (QWidget* widget : widgets) {
            widget->style()->unpolish(widget);
            widget->style()->polish(widget);
            widget->update();
        }
    }
    updateMaximizeButtons();
}

void MainApplicationWindow::splitCenterDown() {
    splitCenter(Qt::Vertical);
}

void MainApplicationWindow::splitCenterRight() {
    splitCenter(Qt::Horizontal);
}

void MainApplicationWindow::splitCenter(Qt::Orientation orientation) {
    if (!centerArea_) return;
    CenterTabs* source = activeCenterPane_;
    if (!source || source->count() < 2) {
        statusBar()->showMessage(
            QStringLiteral("Open another tab in this pane first"), 3000);
        return;
    }
    if (maximizedPane_) restoreMaximizedPane();
    const int sourceIndex = source->currentIndex();
    if (sourceIndex < 0) return;
    QWidget* page = source->widget(sourceIndex);
    if (!page) return;

    const QString text = source->tabText(sourceIndex);
    const QIcon icon = source->tabIcon(sourceIndex);
    const QString tooltip = source->tabToolTip(sourceIndex);
    const QVariant data = source->tabBar()->tabData(sourceIndex);
    const int extent = orientation == Qt::Horizontal
        ? source->width() : source->height();

    auto* pane = createCenterPane(centerArea_);
    centerPanes_ << pane;

    auto* splitter = new QSplitter(orientation, centerArea_);
    splitter->setObjectName("centerSplit");
    splitter->setChildrenCollapsible(false);

    QWidget* parentWidget = source->parentWidget();
    if (auto* parentSplitter = qobject_cast<QSplitter*>(parentWidget)) {
        const int index = parentSplitter->indexOf(source);
        QWidget* removed = parentSplitter->replaceWidget(index, splitter);
        splitter->addWidget(removed ? removed : source);
    } else {
        if (QLayout* layout = centerArea_->layout()) layout->removeWidget(source);
        splitter->addWidget(source);
        if (QLayout* layout = centerArea_->layout()) layout->addWidget(splitter);
    }
    splitter->addWidget(pane);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    if (extent > 0)
        splitter->setSizes({extent / 2, extent / 2});
    else
        splitter->setSizes({1, 1});
    source->show();
    pane->show();

    source->removeTab(sourceIndex);
    const int inserted = pane->addTab(page, icon, text);
    pane->setTabToolTip(inserted, tooltip);
    pane->tabBar()->setTabData(inserted, data);
    pane->setCurrentIndex(inserted);
    pane->setFocus(Qt::OtherFocusReason);
    activeCenterPane_ = pane;
    notifyCenterHub();
    updatePaneActivity();
    statusBar()->showMessage(
        orientation == Qt::Vertical ? QStringLiteral("Split below")
                                    : QStringLiteral("Split right"),
        2000);
}

CenterTabs* MainApplicationWindow::firstCenterLeaf(QWidget* root) const {
    if (auto* leaf = qobject_cast<CenterTabs*>(root)) return leaf;
    if (auto* splitter = qobject_cast<QSplitter*>(root)) {
        for (int i = 0; i < splitter->count(); ++i)
            if (CenterTabs* leaf = firstCenterLeaf(splitter->widget(i)))
                return leaf;
    }
    return nullptr;
}

void MainApplicationWindow::collapseCenterPane(CenterTabs* pane) {
    if (!pane || !centerPanes_.contains(pane)) return;
    if (pane->count() > 0 || centerPanes_.size() <= 1) return;
    if (maximizedPane_) restoreMaximizedPane();

    auto* parent = qobject_cast<QSplitter*>(pane->parentWidget());
    if (!parent) return;
    QWidget* sibling = nullptr;
    for (int i = 0; i < parent->count(); ++i) {
        if (parent->widget(i) != pane) {
            sibling = parent->widget(i);
            break;
        }
    }
    if (!sibling) return;

    const bool wasActive = activeCenterPane_ == pane;
    centerPanes_.removeAll(pane);
    if (pane == centerTabs_) {
        // Keep the original pane as the signal hub, out of the layout.
        pane->hide();
        pane->setParent(this);
    } else {
        pane->hide();
        pane->setParent(nullptr);
        pane->deleteLater();
    }

    // Promote the sibling into the parent splitter's slot, then drop the
    // now-empty splitter. The split disappears when one side is empty.
    sibling->hide();
    sibling->setParent(nullptr);
    if (auto* grand = qobject_cast<QSplitter*>(parent->parentWidget())) {
        const int index = grand->indexOf(parent);
        if (index >= 0)
            grand->replaceWidget(index, sibling);
        else
            grand->addWidget(sibling);
    } else if (centerArea_ && centerArea_->layout()) {
        centerArea_->layout()->removeWidget(parent);
        centerArea_->layout()->addWidget(sibling);
    }
    sibling->show();
    parent->hide();
    parent->setParent(nullptr);
    parent->deleteLater();

    CenterTabs* fallback = firstCenterLeaf(sibling);
    if (wasActive || !activeCenterPane_ ||
        !centerPanes_.contains(activeCenterPane_)) {
        activeCenterPane_ = fallback ? fallback : centerPanes_.value(0);
        if (activeCenterPane_)
            activeCenterPane_->setFocus(Qt::OtherFocusReason);
    }
    notifyCenterHub();
    updateMaximizeButtons();
}

MainApplicationWindow::~MainApplicationWindow() {
    rememberPanelSizes();
    savePanelSizes();
}

void MainApplicationWindow::applyBottomPanelHeight() {
    if (!verticalSplit_ || !bottomTabs_ || bottomTabs_->isHidden() ||
        verticalSplit_->count() != 2)
        return;
    int total = verticalSplit_->height();
    if (total <= 0) total = height();
    if (total <= 0) return;
    const int minimum = qMax(100, bottomTabs_->minimumHeight());
    const int maximum = qMax(minimum, total - 200);
    int bottom = savedBottomHeight_ > 0
        ? savedBottomHeight_ : qBound(160, total / 4, 280);
    bottom = qBound(minimum, bottom, maximum);
    QList<int> sizes = verticalSplit_->sizes();
    sizes[1] = bottom;
    sizes[0] = qMax(120, total - bottom);
    verticalSplit_->setSizes(sizes);
}

void MainApplicationWindow::applyRightPanelWidth() {
    if (!horizontalSplit_ || !rightTabs_ || !centerArea_ ||
        rightTabs_->isHidden() || horizontalSplit_->count() != 3)
        return;
    int total = horizontalSplit_->width();
    if (total <= 0) total = width();
    if (total <= 0) return;
    QList<int> sizes = horizontalSplit_->sizes();
    if (sizes.size() < 3) return;
    const int minimum = qMax(120, rightTabs_->minimumWidth());
    const int centerMinimum = qMax(120, centerArea_->minimumWidth());
    const int maximum = qMax(minimum, total - sizes[0] - centerMinimum);
    int right = savedRightWidth_ > 0
        ? savedRightWidth_ : qBound(220, total / 4, 320);
    right = qBound(minimum, right, maximum);
    sizes[2] = right;
    sizes[1] = qMax(centerMinimum, total - sizes[0] - right);
    horizontalSplit_->setSizes(sizes);
}

void MainApplicationWindow::applySidebarWidth() {
    if (!horizontalSplit_ || !leftStack_ || leftStack_->isHidden() ||
        horizontalSplit_->count() != 3)
        return;
    int total = horizontalSplit_->width();
    if (total <= 0) total = width();
    if (total <= 0) return;
    QList<int> sizes = horizontalSplit_->sizes();
    if (sizes.size() < 3) return;
    const int minimum = qMax(120, leftStack_->minimumWidth());
    const int centerMinimum = centerArea_ ? qMax(120, centerArea_->minimumWidth()) : 120;
    const int rightWidth = (rightTabs_ && !rightTabs_->isHidden()) ? sizes.value(2, 0) : 0;
    const int maximum = qMax(minimum, total - centerMinimum - rightWidth);
    int left = savedSidebarWidth_ > 0
        ? savedSidebarWidth_ : qBound(180, total / 5, 260);
    left = qBound(minimum, left, maximum);
    sizes[0] = left;
    sizes[1] = qMax(centerMinimum, total - left - rightWidth);
    sizes[2] = rightWidth;
    horizontalSplit_->setSizes(sizes);
}

void MainApplicationWindow::rememberPanelSizes() {
    if (verticalSplit_ && bottomTabs_ && bottomTabs_->isVisible() &&
        bottomTabs_->count() > 0 && verticalSplit_->count() == 2) {
        const int height = verticalSplit_->sizes().value(1, 0);
        if (height > 0) savedBottomHeight_ = height;
    }
    if (horizontalSplit_ && rightTabs_ && rightTabs_->isVisible() &&
        rightTabs_->count() > 0 && horizontalSplit_->count() == 3) {
        const int width = horizontalSplit_->sizes().value(2, 0);
        if (width > 0) savedRightWidth_ = width;
    }
    if (horizontalSplit_ && leftStack_ && leftStack_->isVisible() &&
        horizontalSplit_->count() == 3) {
        const int width = horizontalSplit_->sizes().value(0, 0);
        if (width > 0) savedSidebarWidth_ = width;
    }
}

void MainApplicationWindow::schedulePanelSizeSave() {
    if (panelSizeSaveTimer_) panelSizeSaveTimer_->start();
}

void MainApplicationWindow::savePanelSizes() {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    if (savedBottomHeight_ > 0)
        settings.setValue(QStringLiteral("layout/bottomHeight"),
                          savedBottomHeight_);
    if (savedRightWidth_ > 0)
        settings.setValue(QStringLiteral("layout/debugWidth"),
                          savedRightWidth_);
    if (savedSidebarWidth_ > 0)
        settings.setValue(QStringLiteral("layout/sidebarWidth"),
                          savedSidebarWidth_);
}

void MainApplicationWindow::addBottomWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    const bool wasHidden = bottomTabs_->isHidden();
    bottomTabs_->addTab(w, title);
    bottomTabs_->show();
    if (wasHidden) {
        // The splitter has its final geometry only after the first layout.
        QTimer::singleShot(50, this, [this]() { applyBottomPanelHeight(); });
    }
    publishLayoutState();
}

void MainApplicationWindow::addRightWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    const bool wasHidden = rightTabs_->isHidden();
    rightTabs_->addTab(w, title);
    rightTabs_->show();
    // A side panel is a helper, not an equal half of the window. Apply the
    // saved width once the freshly shown panel has been laid out.
    if (wasHidden)
        QTimer::singleShot(50, this, [this]() { applyRightPanelWidth(); });
}

void MainApplicationWindow::closeTab(QWidget* widget) {
    if (!widget) return;
    QList<QTabWidget*> panes;
    for (CenterTabs* pane : centerPanes_) panes << pane;
    panes << bottomTabs_ << rightTabs_;
    for (QTabWidget* tabs : panes) {
        int idx = tabs->indexOf(widget);
        if (idx >= 0) {
            // Clean up any QLabel tab button (used for bold/normal font)
            if (auto* btn = tabs->tabBar()->tabButton(idx, QTabBar::LeftSide))
                btn->deleteLater();
            emit tabClosed(widget);
            tabs->removeTab(idx);
            detachClosedTab(widget);
            if (tabs == bottomTabs_ || tabs == rightTabs_) {
                if (tabs->count() == 0) {
                    rememberPanelSizes();
                    tabs->hide();
                }
            }
            publishLayoutState();
            return;
        }
    }
}

void MainApplicationWindow::detachClosedTab(QWidget* widget) {
    if (!widget) return;
    // Closing the last tab of a split collapses and destroys that pane. The
    // page would die with it before queued tabClosed listeners run, leaving
    // them a dangling pointer; detach it first and let its plugin delete it.
    widget->hide();
    widget->setParent(this);
}

void MainApplicationWindow::addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps, const QString& viewId, const QString& iconId) {
    Q_UNUSED(viewId); Q_UNUSED(iconId);
    if (!widget) return;
    if (area == "left") {
        if (auto* stack = findChild<QStackedWidget*>("leftStack")) {
            stack->addWidget(widget);
            stack->show();
            publishLayoutState();
        }
    } else if (area == "center") {
        CenterTabs* target = activeCenterPane_ ? activeCenterPane_ : centerTabs_;
        target->addTab(widget, title);
        target->setCurrentWidget(widget);
    } else if (area == "bottom") {
        addBottomWidget(widget, title, caps);
    } else if (area == "right") {
        addRightWidget(widget, title, caps);
    }
}

void MainApplicationWindow::add_plugin_top_component(sdk::TopComponentInterface* ext, QWidget* widget) {
    if (!ext || !widget) return;
    QString area = ext->area();
    if (area == "left") {
        if (auto* stack = findChild<QStackedWidget*>("leftStack")) {
            stack->addWidget(widget);
            stack->show();
            publishLayoutState();
        }
    } else if (area == "center") {
        CenterTabs* target = activeCenterPane_ ? activeCenterPane_ : centerTabs_;
        target->addTab(widget, ext->title());
    }
    else if (area == "bottom") addBottomWidget(widget, ext->title(), ext->caps());
    else if (area == "right") addRightWidget(widget, ext->title(), ext->caps());
}

} // namespace qnesto
