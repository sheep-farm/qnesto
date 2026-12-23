// SPDX-License-Identifier: LGPL-3.0-or-later
#include "main_window.h"

#include <QApplication>
#include <algorithm>
#include <QColor>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QMimeData>
#include <QMouseEvent>
#include <QMenu>
#include <QContextMenuEvent>
#include <QCursor>
#include <QPainter>
#include <QPixmap>
#include <QSplitter>
#include <QStyle>
#include <QSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <memory>
#include <QToolButton>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>

#include "app_theme.h"
#include "execution_coordinator.h"
#include "theme_editor.h"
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

void CenterTabs::tabInserted(int index) {
    QTabWidget::tabInserted(index);
    emit pageInserted();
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
    const Qt::DropAction action = drag.exec(Qt::MoveAction);
    if (action == Qt::IgnoreAction && pane_ && page &&
        pane_->indexOf(page) >= 0) {
        const QPoint globalPos = QCursor::pos();
        const QPoint local = pane_->tabBar()->mapFromGlobal(globalPos);
        if (!pane_->tabBar()->rect().contains(local))
            emit pane_->tearOffRequested(page, globalPos);
    }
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

WorkspaceWindow::WorkspaceWindow(MainApplicationWindow* shell, QWidget* parent)
    : QMainWindow(parent), shell_(shell) {
    setWindowTitle(QStringLiteral("QNEsto"));
    resize(1200, 800);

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
    rightTabs_->tabBar()->installEventFilter(this);
    connect(rightTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){
        closeRightTab(idx);
    });
    bottomTabs_ = new QTabWidget(vSplit);
    bottomTabs_->setMinimumHeight(100);
    bottomTabs_->setTabsClosable(true);
    bottomTabs_->tabBar()->installEventFilter(this);
    connect(bottomTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){
        closeBottomTab(idx);
    });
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

    updatePaneActivity();
    statusBar()->showMessage(QStringLiteral("QNEsto ready"));

    // The active pane follows keyboard focus; plugins keep using center()
    // and always get the pane the user is working in.
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* now) {
        if (!now) return;
        for (CenterTabs* pane : centerPanes_) {
            if (pane == now || pane->isAncestorOf(now)) {
                setActiveCenterPane(pane);
                if (shell_) shell_->onWorkspaceFocusChanged(this);
                break;
            }
        }
    });
}

bool WorkspaceWindow::consoleVisible() const
{
    return bottomTabs_ && !bottomTabs_->isHidden() && hasDocumentTab();
}

bool WorkspaceWindow::sidebarVisible() const
{
    return rightTabs_ && !rightTabs_->isHidden();
}

bool WorkspaceWindow::hasProjectTab() const
{
    for (CenterTabs* pane : centerPanes_) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            QWidget* page = pane->widget(i);
            if (page && page->property("projectTab").toBool()) return true;
        }
    }
    return false;
}

bool WorkspaceWindow::hasDocumentTab() const
{
    for (CenterTabs* pane : centerPanes_) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            QWidget* page = pane->widget(i);
            if (!page) continue;
            if (page->property("projectTab").toBool() ||
                page->property("hayEditor").toBool() ||
                page->property("econographCanvas").isValid() ||
                page->property("hayDataFrameView").toBool())
                return true;
            if (shell_ && !shell_->workspaceStateFor(page)
                              .value(QStringLiteral("type")).toString().isEmpty())
                return true;
        }
    }
    return false;
}

QJsonObject WorkspaceWindow::captureWindowState() const
{
    if (!centerArea_) return {};
    QJsonObject root;
    QHash<CenterTabs*, int> paneIds;
    int nextPaneId = 1;

    std::function<QJsonObject(QWidget*)> captureCenter =
        [&](QWidget* widget) -> QJsonObject {
        if (auto* pane = qobject_cast<CenterTabs*>(widget)) {
            QJsonArray tabs;
            int savedCurrent = 0;
            const int currentIndex = pane->currentIndex();
            for (int i = 0; i < pane->count(); ++i) {
                QWidget* page = pane->widget(i);
                const QJsonObject state = shell_->workspaceStateFor(page);
                if (state.value(QStringLiteral("type")).toString().isEmpty())
                    continue;
                if (i == currentIndex) savedCurrent = tabs.size();
                QJsonObject tab;
                tab[QStringLiteral("title")] = pane->tabText(i);
                const QString tooltip = pane->tabToolTip(i);
                if (!tooltip.isEmpty()) tab[QStringLiteral("tooltip")] = tooltip;
                tab[QStringLiteral("state")] = state;
                tabs.append(tab);
            }
            if (tabs.isEmpty()) return {};
            const int id = nextPaneId++;
            paneIds.insert(pane, id);
            QJsonObject leaf;
            leaf[QStringLiteral("kind")] = QStringLiteral("leaf");
            leaf[QStringLiteral("id")] = id;
            leaf[QStringLiteral("current")] = savedCurrent;
            leaf[QStringLiteral("tabs")] = tabs;
            return leaf;
        }
        if (auto* splitter = qobject_cast<QSplitter*>(widget)) {
            QJsonArray children;
            QJsonArray sizes;
            const QList<int> splitSizes = splitter->sizes();
            for (int i = 0; i < splitter->count(); ++i) {
                const QJsonObject child = captureCenter(splitter->widget(i));
                if (child.isEmpty()) continue;
                children.append(child);
                sizes.append(splitSizes.value(i));
            }
            if (children.isEmpty()) return {};
            if (children.size() == 1) return children.at(0).toObject();
            QJsonObject node;
            node[QStringLiteral("kind")] = QStringLiteral("split");
            node[QStringLiteral("orientation")] =
                splitter->orientation() == Qt::Horizontal
                    ? QStringLiteral("horizontal") : QStringLiteral("vertical");
            node[QStringLiteral("sizes")] = sizes;
            node[QStringLiteral("children")] = children;
            return node;
        }
        return {};
    };

    QWidget* rootWidget = nullptr;
    if (QLayout* layout = centerArea_->layout(); layout && layout->count())
        rootWidget = layout->itemAt(0)->widget();
    const QJsonObject center = captureCenter(rootWidget);
    if (!center.isEmpty()) {
        root[QStringLiteral("center")] = center;
        if (paneIds.contains(activeCenterPane_))
            root[QStringLiteral("activePane")] = paneIds.value(activeCenterPane_);
    }

    auto capturePanelTabs = [&](QTabWidget* tabs) -> QJsonObject {
        if (!tabs) return {};
        QJsonArray array;
        int savedCurrent = 0;
        const int currentIndex = tabs->currentIndex();
        for (int i = 0; i < tabs->count(); ++i) {
            QWidget* page = tabs->widget(i);
            const QJsonObject state = shell_->workspaceStateFor(page);
            if (state.value(QStringLiteral("type")).toString().isEmpty())
                continue;
            if (i == currentIndex) savedCurrent = array.size();
            QJsonObject tab;
            tab[QStringLiteral("title")] = tabs->tabText(i);
            const QString tooltip = tabs->tabToolTip(i);
            if (!tooltip.isEmpty()) tab[QStringLiteral("tooltip")] = tooltip;
            tab[QStringLiteral("state")] = state;
            array.append(tab);
        }
        if (array.isEmpty()) return {};
        QJsonObject result;
        result[QStringLiteral("current")] = savedCurrent;
        result[QStringLiteral("tabs")] = array;
        return result;
    };
    const QJsonObject console = capturePanelTabs(bottomTabs_);
    if (!console.isEmpty()) root[QStringLiteral("consoleTabs")] = console;
    const QJsonObject sidebar = capturePanelTabs(rightTabs_);
    if (!sidebar.isEmpty()) root[QStringLiteral("sidebarTabs")] = sidebar;
    root[QStringLiteral("consoleVisible")] = consoleVisible();
    root[QStringLiteral("consoleExplicitlyClosed")] = consoleExplicitlyClosed_;
    root[QStringLiteral("sidebarVisible")] = sidebarVisible();

    return root;
}

void WorkspaceWindow::restoreWindowState(const QJsonObject& root)
{
    if (!centerArea_ || root.isEmpty()) return;
    struct TabPlan {
        QString title;
        QString tooltip;
        QJsonObject state;
        QWidget* widget = nullptr;
    };
    struct LeafPlan {
        int id = 0;
        int current = 0;
        CenterTabs* pane = nullptr;
        QVector<TabPlan> tabs;
        int restoredCount() const {
            int count = 0;
            for (const TabPlan& tab : tabs)
                if (tab.widget) ++count;
            return count;
        }
    };
    struct PlanNode {
        bool leaf = false;
        int leafId = 0;
        Qt::Orientation orientation = Qt::Horizontal;
        QVector<int> sizes;
        QVector<std::shared_ptr<PlanNode>> children;
    };
    using PlanPtr = std::shared_ptr<PlanNode>;
    QHash<int, LeafPlan> leaves;

    std::function<PlanPtr(const QJsonObject&)> parseNode =
        [&](const QJsonObject& object) -> PlanPtr {
        const QString kind = object.value(QStringLiteral("kind")).toString();
        if (kind == QLatin1String("leaf")) {
            LeafPlan leaf;
            leaf.id = object.value(QStringLiteral("id")).toInt();
            leaf.current = object.value(QStringLiteral("current")).toInt(0);
            for (const QJsonValue& value : object.value(QStringLiteral("tabs")).toArray()) {
                const QJsonObject tabObject = value.toObject();
                const QJsonObject state = tabObject.value(QStringLiteral("state")).toObject();
                if (state.value(QStringLiteral("type")).toString().isEmpty()) continue;
                TabPlan tab;
                tab.title = tabObject.value(QStringLiteral("title")).toString();
                tab.tooltip = tabObject.value(QStringLiteral("tooltip")).toString();
                tab.state = state;
                leaf.tabs.append(tab);
            }
            if (leaf.tabs.isEmpty()) return nullptr;
            auto node = std::make_shared<PlanNode>();
            node->leaf = true;
            node->leafId = leaf.id;
            leaves.insert(leaf.id, leaf);
            return node;
        }
        if (kind == QLatin1String("split")) {
            auto node = std::make_shared<PlanNode>();
            node->leaf = false;
            node->orientation = object.value(QStringLiteral("orientation")).toString() ==
                    QLatin1String("vertical") ? Qt::Vertical : Qt::Horizontal;
            const QJsonArray children = object.value(QStringLiteral("children")).toArray();
            const QJsonArray sizes = object.value(QStringLiteral("sizes")).toArray();
            for (int i = 0; i < children.size(); ++i) {
                PlanPtr child = parseNode(children.at(i).toObject());
                if (!child) continue;
                node->children.append(child);
                node->sizes.append(sizes.at(i).toInt(0));
            }
            if (node->children.isEmpty()) return nullptr;
            if (node->children.size() == 1) return node->children.first();
            return node;
        }
        return nullptr;
    };

    auto restoreTabSlots = [&](QTabWidget* target, QVector<TabPlan>& tabs) {
        if (!target) return;
        for (int pass = 0; pass < 4; ++pass) {
            bool progress = false;
            for (int i = 0; i < tabs.size(); ++i) {
                TabPlan& tab = tabs[i];
                if (tab.widget) continue;
                const QString type = tab.state.value(QStringLiteral("type")).toString();
                const auto factory = shell_->workspaceFactories_.constFind(type);
                if (factory == shell_->workspaceFactories_.constEnd()) continue;
                QWidget* widget = factory.value()(tab.state);
                if (!widget) continue;
                int insertAt = 0;
                for (int j = 0; j < i; ++j)
                    if (tabs.at(j).widget) ++insertAt;
                QString title = tab.title;
                // File-backed editors reload from disk on restore, so a dirty
                // marker saved at exit no longer applies.
                if (type == QLatin1String("editor.file") &&
                    !tab.state.value(QStringLiteral("path")).toString().isEmpty() &&
                    title.endsWith(QLatin1String(" *")))
                    title.chop(2);
                const int index = target->insertTab(insertAt, widget, title);
                if (!tab.tooltip.isEmpty()) target->setTabToolTip(index, tab.tooltip);
                shell_->setWorkspaceState(widget, tab.state);
                tab.widget = widget;
                progress = true;
            }
            if (!progress) break;
        }
    };
    auto restoreCurrentTab = [](QTabWidget* tabs, const QVector<TabPlan>& plans, int savedCurrent) {
        if (!tabs || plans.isEmpty()) return;
        int chosen = -1;
        const int wanted = qBound(0, savedCurrent, plans.size() - 1);
        for (int i = wanted; i < plans.size(); ++i)
            if (plans.at(i).widget) { chosen = i; break; }
        if (chosen < 0) {
            for (int i = wanted - 1; i >= 0; --i)
                if (plans.at(i).widget) { chosen = i; break; }
        }
        if (chosen < 0) return;
        int index = 0;
        for (int i = 0; i < chosen; ++i)
            if (plans.at(i).widget) ++index;
        tabs->setCurrentIndex(index);
    };

    // Restore the center split tree.
    if (root.contains(QStringLiteral("center")) && centerTabs_->count() == 0) {
        PlanPtr plan = parseNode(root.value(QStringLiteral("center")).toObject());
        if (plan) {
            QVector<int> leafOrder;
            std::function<void(const PlanPtr&)> collectLeaves =
                [&](const PlanPtr& node) {
                if (node->leaf) { leafOrder.append(node->leafId); return; }
                for (const PlanPtr& child : node->children) collectLeaves(child);
            };
            collectLeaves(plan);
            bool hubUsed = false;
            QVector<CenterTabs*> newPanes;
            for (int id : leafOrder) {
                auto it = leaves.find(id);
                if (it == leaves.end()) continue;
                if (!hubUsed) {
                    it->pane = centerTabs_;
                    hubUsed = true;
                } else {
                    CenterTabs* pane = createCenterPane(centerArea_);
                    centerPanes_ << pane;
                    newPanes << pane;
                    it->pane = pane;
                }
                restoreTabSlots(it->pane, it->tabs);
            }
            // If no saved tab could be recreated, keep one empty pane? Drop
            // empty leaves; the tree builder returns null when nothing remains.
            QSet<int> usedLeaves;
            std::function<QWidget*(const PlanPtr&)> buildTree =
                [&](const PlanPtr& node) -> QWidget* {
                if (node->leaf) {
                    auto it = leaves.find(node->leafId);
                    if (it == leaves.end() || it->restoredCount() == 0) return nullptr;
                    usedLeaves.insert(node->leafId);
                    return it->pane;
                }
                QVector<QWidget*> children;
                QVector<int> sizes;
                for (int i = 0; i < node->children.size(); ++i) {
                    QWidget* widget = buildTree(node->children.at(i));
                    if (!widget) continue;
                    children << widget;
                    sizes << node->sizes.value(i);
                }
                if (children.isEmpty()) return nullptr;
                if (children.size() == 1) return children.first();
                auto* splitter = new QSplitter(node->orientation, centerArea_);
                splitter->setObjectName(QStringLiteral("centerSplit"));
                splitter->setChildrenCollapsible(false);
                for (int i = 0; i < children.size(); ++i) {
                    splitter->addWidget(children.at(i));
                    splitter->setStretchFactor(i, 1);
                }
                if (sizes.size() == children.size()) splitter->setSizes(sizes);
                return splitter;
            };

            QLayout* layout = centerArea_->layout();
            if (layout) layout->removeWidget(centerTabs_);
            QWidget* newRoot = buildTree(plan);
            if (newRoot) {
                layout->addWidget(newRoot);
                newRoot->show();
                bool hubInTree = false;
                for (int id : usedLeaves) {
                    auto it = leaves.find(id);
                    if (it == leaves.end() || !it->pane) continue;
                    restoreCurrentTab(it->pane, it->tabs, it->current);
                    if (it->pane == centerTabs_) hubInTree = true;
                }
                if (!hubInTree) {
                    centerTabs_->hide();
                    centerTabs_->setParent(this);
                }
                for (CenterTabs* pane : newPanes) {
                    bool used = false;
                    for (int id : usedLeaves) {
                        auto it = leaves.find(id);
                        if (it != leaves.end() && it->pane == pane) { used = true; break; }
                    }
                    if (!used) {
                        centerPanes_.removeAll(pane);
                        pane->hide();
                        pane->deleteLater();
                    }
                }
                CenterTabs* active = nullptr;
                const int savedActive = root.value(QStringLiteral("activePane")).toInt(-1);
                if (savedActive >= 0 && usedLeaves.contains(savedActive)) {
                    auto it = leaves.find(savedActive);
                    if (it != leaves.end() && it->pane && it->restoredCount() > 0)
                        active = it->pane;
                }
                if (!active) {
                    for (int id : leafOrder) {
                        if (!usedLeaves.contains(id)) continue;
                        auto it = leaves.find(id);
                        if (it != leaves.end() && it->pane && it->restoredCount() > 0) {
                            active = it->pane;
                            break;
                        }
                    }
                }
                if (active) {
                    activeCenterPane_ = active;
                    QPointer<CenterTabs> activeGuard(active);
                    QTimer::singleShot(0, this, [this, activeGuard]() {
                        if (!activeGuard || !centerPanes_.contains(activeGuard)) return;
                        setActiveCenterPane(activeGuard);
                        QWidget* page = activeGuard->currentWidget();
                        if (page) page->setFocus(Qt::OtherFocusReason);
                        else activeGuard->setFocus(Qt::OtherFocusReason);
                    });
                }
                notifyCenterHub();
                updatePaneActivity();
            } else {
                if (layout) layout->addWidget(centerTabs_);
                centerTabs_->show();
                for (CenterTabs* pane : newPanes) {
                    centerPanes_.removeAll(pane);
                    pane->hide();
                    pane->deleteLater();
                }
                activeCenterPane_ = centerTabs_;
                notifyCenterHub();
                updatePaneActivity();
            }
        }
    }

    // Restore bottom/right panel tabs and their visibility.
    auto restorePanel = [&](QTabWidget* tabs, const QJsonObject& saved) {
        if (!tabs || saved.isEmpty()) return;
        QVector<TabPlan> plans;
        for (const QJsonValue& value : saved.value(QStringLiteral("tabs")).toArray()) {
            const QJsonObject tabObject = value.toObject();
            const QJsonObject state = tabObject.value(QStringLiteral("state")).toObject();
            if (state.value(QStringLiteral("type")).toString().isEmpty()) continue;
            TabPlan tab;
            tab.title = tabObject.value(QStringLiteral("title")).toString();
            tab.tooltip = tabObject.value(QStringLiteral("tooltip")).toString();
            tab.state = state;
            plans.append(tab);
        }
        restoreTabSlots(tabs, plans);
        restoreCurrentTab(tabs, plans, saved.value(QStringLiteral("current")).toInt(0));
    };
    restorePanel(bottomTabs_, root.value(QStringLiteral("consoleTabs")).toObject());
    restorePanel(rightTabs_, root.value(QStringLiteral("sidebarTabs")).toObject());
    consoleExplicitlyClosed_ =
        root.value(QStringLiteral("consoleExplicitlyClosed")).toBool();
    setConsoleVisible(root.value(QStringLiteral("consoleVisible")).toBool());
    setSidebarVisible(root.value(QStringLiteral("sidebarVisible")).toBool());
    refreshWindowTitle();
}

bool WorkspaceWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ContextMenu) {
        auto* bar = qobject_cast<QTabBar*>(watched);
        auto* tabs = bar ? qobject_cast<QTabWidget*>(bar->parentWidget()) : nullptr;
        if (bar && tabs) {
            auto* context = static_cast<QContextMenuEvent*>(event);
            const int clicked = bar->tabAt(bar->mapFromGlobal(context->globalPos()));
            if (clicked >= 0) {
                QMenu menu(bar);
                QPointer<QTabWidget> tabsGuard(tabs);
                QPointer<QWidget> clickedPage = tabs->widget(clicked);
                bool any = false;
                for (int i = 0; i < tabs->count(); ++i) {
                    if (i == clicked) continue;
                    any = true;
                    QAction* action = menu.addAction(tabs->tabIcon(i), tabs->tabText(i));
                    QPointer<QTabWidget> guard(tabs);
                    connect(action, &QAction::triggered, this, [this, guard, i]() {
                        if (!guard || i < 0 || i >= guard->count()) return;
                        guard->setCurrentIndex(i);
                        if (auto* pane = qobject_cast<CenterTabs*>(guard.data())) {
                            setActiveCenterPane(pane);
                            pane->setFocus(Qt::OtherFocusReason);
                            if (QWidget* page = pane->currentWidget())
                                page->setFocus(Qt::OtherFocusReason);
                        }
                    });
                }
                if (!any) {
                    QAction* none = menu.addAction(QStringLiteral("No other tabs"));
                    none->setEnabled(false);
                }
                CenterTabs* pane = qobject_cast<CenterTabs*>(tabs);
                QPointer<CenterTabs> paneGuard(pane);
                QAction* splitBelow = nullptr;
                QAction* splitRight = nullptr;
                QAction* moveAction = nullptr;
                QAction* closeAction = nullptr;
                QAction* closeRightAction = nullptr;
                QAction* closeOthersAction = nullptr;
                if (pane && tabs->count() > 1) {
                    menu.addSeparator();
                    splitBelow = menu.addAction(QStringLiteral("Split Below"));
                    splitBelow->setShortcut(QKeySequence(QStringLiteral("Ctrl+\\")));
                    splitRight = menu.addAction(QStringLiteral("Split Right"));
                    splitRight->setShortcut(
                        QKeySequence(QStringLiteral("Ctrl+Shift+\\")));
                }
                if (pane) {
                    menu.addSeparator();
                    moveAction =
                        menu.addAction(QStringLiteral("Move Tab to New Window"));
                }
                menu.addSeparator();
                closeAction = menu.addAction(QStringLiteral("Close Tab"));
                if (clicked < tabs->count() - 1)
                    closeRightAction =
                        menu.addAction(QStringLiteral("Close Tabs to the Right"));
                if (tabs->count() > 1)
                    closeOthersAction =
                        menu.addAction(QStringLiteral("Close Other Tabs"));
                QAction* chosen = menu.exec(context->globalPos());
                if (!tabsGuard || !clickedPage) return true;
                const int pageIndex = tabsGuard->indexOf(clickedPage);
                if (chosen == splitBelow || chosen == splitRight) {
                    if (paneGuard && pageIndex >= 0 && paneGuard->count() > 1) {
                        paneGuard->setCurrentIndex(pageIndex);
                        setActiveCenterPane(paneGuard);
                        paneGuard->setFocus(Qt::OtherFocusReason);
                        if (chosen == splitBelow) splitCenterDown();
                        else splitCenterRight();
                    }
                } else if (chosen == moveAction && shell_) {
                    shell_->moveTabToNewWindow(clickedPage);
                } else if (chosen == closeAction && pageIndex >= 0) {
                    closeTabPage(tabsGuard, clickedPage);
                } else if (chosen == closeRightAction && pageIndex >= 0) {
                    QList<QPointer<QWidget>> pages;
                    for (int i = pageIndex + 1; i < tabsGuard->count(); ++i)
                        pages.append(tabsGuard->widget(i));
                    closeTabPages(tabsGuard, pages);
                } else if (chosen == closeOthersAction && pageIndex >= 0) {
                    QList<QPointer<QWidget>> pages;
                    for (int i = 0; i < tabsGuard->count(); ++i)
                        if (i != pageIndex) pages.append(tabsGuard->widget(i));
                    closeTabPages(tabsGuard, pages);
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void WorkspaceWindow::closeEvent(QCloseEvent* event)
{
    if (shell_ && !property("closeConfirmed").toBool()) {
        if (!shell_->onWindowClosing(this)) {
            event->ignore();
            return;
        }
        setProperty("closeConfirmed", true);
    }
    QMainWindow::closeEvent(event);
}

void WorkspaceWindow::publishLayoutState()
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
    if (auto* channel = HostKernel::instance().ensure_channel(qnesto::shell::kVariables)) {
        const std::string state =
            std::string("visible=") + (sidebarVisible() ? "1" : "0") +
            " view=" + sidebarView_.toStdString();
        if (!channel->content().has_value() ||
            channel->content().type() != typeid(std::string) ||
            std::any_cast<std::string>(channel->content()) != state)
            channel->set_content(state);
    }
}

void WorkspaceWindow::setSidebarVisible(bool visible)
{
    if (!rightTabs_) return;
    if (visible && rightTabs_->count() == 0) {
        publishLayoutState();
        return;
    }
    const bool currently = !rightTabs_->isHidden();
    if (visible) {
        const bool wasHidden = rightTabs_->isHidden();
        rightTabs_->show();
        if (wasHidden)
            QTimer::singleShot(50, this, [this]() { applyRightPanelWidth(); });
    } else {
        if (currently) rememberPanelSizes();
        rightTabs_->hide();
    }
    publishLayoutState();
}

void WorkspaceWindow::setConsoleVisible(bool visible)
{
    if (!bottomTabs_) return;
    if (visible && !hasDocumentTab()) {
        updateConsoleAvailability();
        return;
    }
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

void WorkspaceWindow::showConsoleExplicitly()
{
    consoleExplicitlyClosed_ = false;
    // Let plugins reattach explicitly closed Console tabs before showing the
    // panel so it never opens empty for a frame.
    if (shell_) shell_->notifyConsoleShownExplicitly();
    setConsoleVisible(true);
}

void WorkspaceWindow::hideConsoleExplicitly()
{
    consoleExplicitlyClosed_ = true;
    setConsoleVisible(false);
}

void WorkspaceWindow::toggleConsoleExplicitly()
{
    if (consoleVisible()) hideConsoleExplicitly();
    else showConsoleExplicitly();
}

void WorkspaceWindow::showConsoleAutomatically()
{
    // Automatic log output may open the Console only while the user has not
    // explicitly closed it.
    if (consoleExplicitlyClosed_) return;
    setConsoleVisible(true);
}

void WorkspaceWindow::updateConsoleAvailability()
{
    if (!bottomTabs_ || hasDocumentTab()) return;
    if (!bottomTabs_->isHidden()) {
        rememberPanelSizes();
        bottomTabs_->hide();
        publishLayoutState();
    }
}

void WorkspaceWindow::updateMenubarVisibility()
{
    if (!menuBar()) return;
    // Project windows, pure Hayashi editor tabs and empty workspace windows
    // keep the menu bar available; plugins then hide menus that do not apply
    // to the focused tab (for example Graph on a .hay document).
    const bool show = centerTabCount() == 0 || hasDocumentTab();
    if (menuBar()->isVisible() != show)
        menuBar()->setVisible(show);
}

CenterTabs* WorkspaceWindow::createCenterPane(QWidget* parent) {
    auto* pane = new CenterTabs(parent);
    pane->setObjectName("editorArea");
    pane->setTabsClosable(false);
    pane->setFocusPolicy(Qt::StrongFocus);
    pane->setMinimumWidth(120);
    pane->setMinimumHeight(80);

    pane->setProperty("paneActive", false);
    pane->setProperty("paneGrouped", false);
    if (auto* bar = pane->tabBar()) bar->installEventFilter(this);

    connect(pane, &CenterTabs::maximizeToggleRequested, this,
            [this, pane]() { toggleMaximizeCenterPane(pane); });

    connect(pane, &CenterTabs::pageInserted, this, [this]() {
        keepOpenAfterProjectClose_ = false;
        updateConsoleAvailability();
        updateMenubarVisibility();
    });
    connect(pane, &QTabWidget::tabCloseRequested, this, [this, pane](int idx) {
        closeCenterTab(pane, idx);
    });
    connect(pane, &QTabWidget::currentChanged, this, [this, pane](int) {
        // Synthetic notifications from the hub are only for plugin-level
        // menu updates; they must not move the active pane back to the hub.
        if (forwardingCenterChange_) return;
        activeCenterPane_ = pane;
        // Plugins still listen to the primary center tab widget for menu
        // state; forward changes made in any pane/window through the shell.
        updatePaneActivity();
        refreshWindowTitle();
        if (shell_) shell_->onWorkspaceFocusChanged(this);
        else if (pane != centerTabs_) notifyCenterHub();
    });
    connect(pane, &CenterTabs::tearOffRequested, this,
            [this](QWidget* page, const QPoint& globalPos) {
        if (shell_) shell_->tearOffTab(page, globalPos);
    });
    if (auto* bar = qobject_cast<CenterTabBar*>(pane->tabBar())) {
        connect(bar, &CenterTabBar::pageRemoved, this, [this, pane]() {
            // Defer: the removal may be part of a drag that is moving the tab
            // into another pane or window over the next event-loop turn.
            QTimer::singleShot(0, this, [this, pane]() {
                collapseCenterPane(pane);
                updateConsoleAvailability();
                updateMenubarVisibility();
                if (centerTabCount() > 0) {
                    keepOpenAfterProjectClose_ = false;
                    return;
                }
                if (keepOpenAfterProjectClose_ || !shell_) return;
                shell_->handleEmptyWindow(this);
            });
        });
    }
    return pane;
}

void WorkspaceWindow::notifyCenterHub() {
    if (!centerTabs_) return;
    forwardingCenterChange_ = true;
    centerTabs_->notifyCurrentChanged();
    forwardingCenterChange_ = false;
    if (shell_) shell_->notifyExecutionStateChanged();
}

void WorkspaceWindow::setActiveCenterPane(CenterTabs* pane) {
    if (!pane || !centerPanes_.contains(pane) || activeCenterPane_ == pane)
        return;
    activeCenterPane_ = pane;
    notifyCenterHub();
    updatePaneActivity();
}

void WorkspaceWindow::toggleMaximizeCenterPane(CenterTabs* pane) {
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

void WorkspaceWindow::restoreMaximizedPane() {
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

void WorkspaceWindow::updateMaximizeButtons() {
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

void WorkspaceWindow::updatePaneActivity() {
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

void WorkspaceWindow::splitCenterDown() {
    splitCenter(Qt::Vertical);
}

void WorkspaceWindow::splitCenterRight() {
    splitCenter(Qt::Horizontal);
}

void WorkspaceWindow::splitCenter(Qt::Orientation orientation) {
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

CenterTabs* WorkspaceWindow::firstCenterLeaf(QWidget* root) const {
    if (auto* leaf = qobject_cast<CenterTabs*>(root)) return leaf;
    if (auto* splitter = qobject_cast<QSplitter*>(root)) {
        for (int i = 0; i < splitter->count(); ++i)
            if (CenterTabs* leaf = firstCenterLeaf(splitter->widget(i)))
                return leaf;
    }
    return nullptr;
}

void WorkspaceWindow::collapseCenterPane(CenterTabs* pane) {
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

WorkspaceWindow::~WorkspaceWindow() {
    rememberPanelSizes();
    savePanelSizes();
}

void WorkspaceWindow::applyBottomPanelHeight() {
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

void WorkspaceWindow::applyRightPanelWidth() {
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

void WorkspaceWindow::rememberPanelSizes() {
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
}

void WorkspaceWindow::schedulePanelSizeSave() {
    if (panelSizeSaveTimer_) panelSizeSaveTimer_->start();
}

void WorkspaceWindow::savePanelSizes() {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    if (savedBottomHeight_ > 0)
        settings.setValue(QStringLiteral("layout/bottomHeight"),
                          savedBottomHeight_);
    if (savedRightWidth_ > 0)
        settings.setValue(QStringLiteral("layout/debugWidth"),
                          savedRightWidth_);
}

void WorkspaceWindow::addBottomWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    bottomTabs_->addTab(w, title);
    // The console starts hidden and is opened by the user via View > Toggle
    // Console; adding a plugin widget must not force it visible.
    publishLayoutState();
}

void WorkspaceWindow::addRightWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    rightTabs_->addTab(w, title);
    // The right Debug sidebar starts hidden and is opened on user demand via
    // View > Toggle Sidebar; adding content must not force it visible.
    publishLayoutState();
}

bool WorkspaceWindow::closeCenterTab(CenterTabs* pane, int index)
{
    if (!pane || index < 0 || index >= pane->count()) return false;
    QWidget* widget = pane->widget(index);
    if (!widget) return false;
    if (shell_ && !shell_->canCloseWidget(widget)) return false;
    if (widget->property("keepWindowOpenOnClose").toBool())
        keepOpenAfterProjectClose_ = true;
    emit tabClosed(widget);
    pane->removeTab(index);
    detachClosedTab(widget);
    return true;
}

bool WorkspaceWindow::closeBottomTab(int index)
{
    if (!bottomTabs_ || index < 0 || index >= bottomTabs_->count())
        return false;
    QWidget* widget = bottomTabs_->widget(index);
    if (!widget) return false;
    if (shell_ && !shell_->canCloseWidget(widget)) return false;
    emit tabClosed(widget);
    bottomTabs_->removeTab(index);
    detachClosedTab(widget);
    if (bottomTabs_->count() == 0) {
        // An explicit tab close hides the Console and disables automatic
        // reopening until the user asks for it again.
        consoleExplicitlyClosed_ = true;
        rememberPanelSizes();
        bottomTabs_->hide();
    }
    publishLayoutState();
    return true;
}

bool WorkspaceWindow::closeRightTab(int index)
{
    if (!rightTabs_ || index < 0 || index >= rightTabs_->count())
        return false;
    QWidget* widget = rightTabs_->widget(index);
    if (!widget) return false;
    if (shell_ && !shell_->canCloseWidget(widget)) return false;
    emit tabClosed(widget);
    rightTabs_->removeTab(index);
    detachClosedTab(widget);
    if (rightTabs_->count() == 0) {
        rememberPanelSizes();
        rightTabs_->hide();
    }
    publishLayoutState();
    return true;
}

bool WorkspaceWindow::closeTabPage(QTabWidget* tabs, QWidget* page)
{
    if (!tabs || !page) return false;
    const int index = tabs->indexOf(page);
    if (index < 0) return false;
    if (auto* pane = qobject_cast<CenterTabs*>(tabs))
        return closeCenterTab(pane, index);
    if (tabs == bottomTabs_) return closeBottomTab(index);
    if (tabs == rightTabs_) return closeRightTab(index);
    return false;
}

void WorkspaceWindow::closeTabPages(QTabWidget* tabs,
                                    const QList<QPointer<QWidget>>& pages)
{
    if (!tabs) return;
    for (auto it = pages.crbegin(); it != pages.crend(); ++it) {
        if (!*it) continue;
        if (tabs->indexOf(it->data()) < 0) continue;
        if (!closeTabPage(tabs, it->data())) break;
    }
}

bool WorkspaceWindow::closeTabWidget(QWidget* widget) {
    if (!widget) return false;
    if (shell_ && !shell_->canCloseWidget(widget)) return false;
    QList<QTabWidget*> panes;
    for (CenterTabs* pane : centerPanes_) panes << pane;
    panes << bottomTabs_ << rightTabs_;
    for (QTabWidget* tabs : panes) {
        int idx = tabs->indexOf(widget);
        if (idx >= 0) {
            if (tabs != bottomTabs_ && widget->property("keepWindowOpenOnClose").toBool())
                keepOpenAfterProjectClose_ = true;
            // Clean up any QLabel tab button (used for bold/normal font)
            if (auto* btn = tabs->tabBar()->tabButton(idx, QTabBar::LeftSide))
                btn->deleteLater();
            emit tabClosed(widget);
            tabs->removeTab(idx);
            detachClosedTab(widget);
            if (tabs == bottomTabs_) {
                if (tabs->count() == 0) {
                    rememberPanelSizes();
                    tabs->hide();
                }
            }
            publishLayoutState();
            return true;
        }
    }
    return false;
}

void WorkspaceWindow::detachClosedTab(QWidget* widget) {
    if (!widget) return;
    // Closing the last tab of a split collapses and destroys that pane. The
    // page would die with it before queued tabClosed listeners run, leaving
    // them a dangling pointer; detach it first and let its plugin delete it.
    widget->hide();
    widget->setParent(this);
}

void WorkspaceWindow::addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps, const QString& viewId, const QString& iconId) {
    Q_UNUSED(viewId); Q_UNUSED(iconId);
    if (!widget) return;
    if (area == "left") {
        if (auto* stack = findChild<QStackedWidget*>("leftStack")) {
            stack->addWidget(widget);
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



void WorkspaceWindow::refreshWindowTitle()
{
    CenterTabs* pane = currentCenterPane();
    const QString tab = pane && pane->currentIndex() >= 0
        ? pane->tabText(pane->currentIndex()) : QString();
    setWindowTitle(tab.isEmpty() ? QStringLiteral("QNEsto")
                                 : QStringLiteral("%1 — QNEsto").arg(tab));
}

int WorkspaceWindow::centerTabCount() const
{
    int count = 0;
    for (CenterTabs* pane : centerPanes_)
        if (pane) count += pane->count();
    return count;
}


// ===========================================================================
// MainApplicationWindow: shell controller + primary workspace window
// ===========================================================================

namespace {
constexpr char kWorkspaceStateSetting[] = "workspace/state";

void storeGeometry(QJsonObject* obj, QWidget* window) {
    if (!obj || !window) return;
    (*obj)[QStringLiteral("geometry")] =
        QString::fromLatin1(window->saveGeometry().toBase64());
}

void restoreGeometryFrom(const QJsonObject& obj, QWidget* window) {
    if (!window) return;
    const QString encoded = obj.value(QStringLiteral("geometry")).toString();
    if (encoded.isEmpty()) return;
    const QByteArray bytes = QByteArray::fromBase64(encoded.toLatin1());
    if (!bytes.isEmpty()) window->restoreGeometry(bytes);
}
} // namespace

MainApplicationWindow::MainApplicationWindow(QWidget* parent)
    : WorkspaceWindow(nullptr, parent) {
    shell_ = this;
    plotBackends_.setExtensions(&plotExtensions_);
    themeObject_ = new ThemeObject(this);
    themeObject_->setThemeInfo(current_app_theme_id(), current_app_theme_name(),
                               current_app_theme_dark());
    windows_.append(this);
    activeWindow_ = this;
    execution_ = std::make_unique<ExecutionCoordinatorImpl>([this]() -> QWidget* {
        auto* tabs = qobject_cast<QTabWidget*>(center());
        return tabs ? tabs->currentWidget() : nullptr;
    });
    menuRegistry_.setContextHandler([this](QMainWindow* window) {
        if (auto* workspace = qobject_cast<WorkspaceWindow*>(window))
            activateWorkspaceWindow(workspace, true);
    });

    // Layout intents act on the active window and broadcast its state back.
    if (auto* bus = HostKernel::instance().bus()) {
        HostKernel::instance().ensure_channel(qnesto::shell::kConsole);
        auto consoleSub = std::make_shared<LayoutIntentSubscriber>(
            [this](const std::string& payload) {
                const std::string cmd = qnesto::shell::field(payload, "cmd");
                WorkspaceWindow* window = targetWindow();
                if (!window) return;
                if (cmd == "toggle") window->toggleConsoleExplicitly();
                else if (cmd == "show") window->showConsoleExplicitly();
                else if (cmd == "hide") window->hideConsoleExplicitly();
            });
        consoleIntentConn_ =
            bus->subscribe(qnesto::shell::kConsole, consoleSub);
        HostKernel::instance().ensure_channel(qnesto::shell::kVariables);
        auto viewSub = std::make_shared<LayoutIntentSubscriber>(
            [this](const std::string& payload) {
                const std::string cmd = qnesto::shell::field(payload, "cmd");
                WorkspaceWindow* window = targetWindow();
                if (!window) return;
                if (cmd == "toggle")
                    window->setSidebarVisible(!window->sidebarVisible());
                else if (cmd == "show") window->setSidebarVisible(true);
                else if (cmd == "hide") window->setSidebarVisible(false);
                else if (cmd == "select") {
                    const QString view = QString::fromStdString(
                        qnesto::shell::field(payload, "view"));
                    QTabWidget* right = window->rightTabs_;
                    if (right && !view.isEmpty()) {
                        for (int i = 0; i < right->count(); ++i) {
                            QWidget* page = right->widget(i);
                            if (page &&
                                (page->objectName() == view ||
                                 page->property("viewId").toString() == view)) {
                                right->setCurrentIndex(i);
                                window->sidebarView_ = view;
                                break;
                            }
                        }
                    }
                    window->setSidebarVisible(true);
                }
            });
        variablesIntentConn_ =
            bus->subscribe(qnesto::shell::kVariables, viewSub);
        publishLayoutState();
    }

    // Keep the active workspace window in sync with keyboard focus, even
    // when focus moves into the bottom Console rather than the center.
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* now) {
        if (!now || restoringWorkspace_ || shuttingDown_) return;
        auto* window = qobject_cast<WorkspaceWindow*>(now->window());
        if (window && windows_.contains(window) && activeWindow_ != window)
            activateWorkspaceWindow(window, true);
    });
}

MainApplicationWindow::~MainApplicationWindow() {
    if (!shuttingDown_) saveWorkspaceState();
    for (const QMetaObject::Connection& connection : closeGuardConnections_)
        QObject::disconnect(connection);
    closeGuardConnections_.clear();
    closeGuards_.clear();
    for (const QMetaObject::Connection& connection : workspaceConnections_)
        QObject::disconnect(connection);
    workspaceConnections_.clear();
    const QList<WorkspaceWindow*> others = liveWindows();
    for (WorkspaceWindow* window : others) {
        if (window && window != this) {
            window->hide();
            delete window;
        }
    }
    windows_.clear();
}

QList<WorkspaceWindow*> MainApplicationWindow::liveWindows() const {
    QList<WorkspaceWindow*> out;
    for (const QPointer<WorkspaceWindow>& window : windows_) {
        if (window) out.append(window.data());
    }
    return out;
}

WorkspaceWindow* MainApplicationWindow::targetWindow() const {
    if (contextWindow_) return contextWindow_;
    if (activeWindow_) return activeWindow_;
    return const_cast<MainApplicationWindow*>(this);
}

QMainWindow* MainApplicationWindow::window() {
    return targetWindow();
}

QWidget* MainApplicationWindow::center() {
    WorkspaceWindow* window = targetWindow();
    return window ? window->currentCenterPane() : nullptr;
}

void MainApplicationWindow::splitCenterDown() {
    if (WorkspaceWindow* window = targetWindow()) window->splitCenterDown();
}

void MainApplicationWindow::splitCenterRight() {
    if (WorkspaceWindow* window = targetWindow()) window->splitCenterRight();
}

void MainApplicationWindow::addBottomWidget(QWidget* w, const QString& title, int caps) {
    if (WorkspaceWindow* window = targetWindow()) window->addBottomWidget(w, title, caps);
}

void MainApplicationWindow::addRightWidget(QWidget* w, const QString& title, int caps) {
    if (WorkspaceWindow* window = targetWindow()) window->addRightWidget(w, title, caps);
}

WorkspaceWindow* MainApplicationWindow::windowForAnchor(QWidget* anchor) const {
    if (anchor) {
        if (auto* window = qobject_cast<WorkspaceWindow*>(anchor->window())) {
            if (windows_.contains(window)) return window;
        }
        for (WorkspaceWindow* window : liveWindows()) {
            if (window && (window == anchor || window->isAncestorOf(anchor)))
                return window;
        }
    }
    return targetWindow();
}

void MainApplicationWindow::addBottomWidgetFor(QWidget* anchor, QWidget* w,
                                               const QString& title, int caps) {
    if (WorkspaceWindow* window = windowForAnchor(anchor))
        window->addBottomWidget(w, title, caps);
}

void MainApplicationWindow::showConsoleFor(QWidget* anchor) {
    if (WorkspaceWindow* window = windowForAnchor(anchor))
        window->showConsoleAutomatically();
}

void MainApplicationWindow::addConsoleRevealHandler(std::function<void()> handler) {
    if (handler) consoleRevealHandlers_.append(std::move(handler));
}

void MainApplicationWindow::notifyConsoleShownExplicitly() {
    for (const auto& handler : consoleRevealHandlers_) {
        if (handler) handler();
    }
}

void MainApplicationWindow::addTopComponent(const QString& area, QWidget* widget,
                                            const QString& title, int caps,
                                            const QString& viewId, const QString& iconId) {
    if (WorkspaceWindow* window = targetWindow())
        window->addTopComponent(area, widget, title, caps, viewId, iconId);
}

void MainApplicationWindow::closeTab(QWidget* widget) {
    if (!widget) return;
    for (WorkspaceWindow* window : liveWindows()) {
        if (window && window->closeTabWidget(widget)) return;
    }
}

void MainApplicationWindow::setCloseGuard(QWidget* widget,
                                          std::function<bool()> guard) {
    if (!widget) return;
    if (auto old = closeGuardConnections_.take(widget))
        QObject::disconnect(old);
    if (!guard) {
        closeGuards_.remove(widget);
        return;
    }
    closeGuards_.insert(widget, std::move(guard));
    closeGuardConnections_.insert(
        widget,
        QObject::connect(widget, &QObject::destroyed, this,
                         [this, widget]() {
                             closeGuards_.remove(widget);
                             closeGuardConnections_.remove(widget);
                         }));
}

bool MainApplicationWindow::canCloseWidget(QWidget* widget) {
    if (!widget) return true;
    const auto it = closeGuards_.constFind(widget);
    if (it == closeGuards_.constEnd() || !it.value()) return true;
    return it.value()();
}

bool MainApplicationWindow::canCloseWindow(WorkspaceWindow* window) {
    if (!window) return true;
    if (!canCloseWidget(window)) return false;
    const QList<QWidget*> children = window->findChildren<QWidget*>();
    for (QWidget* child : children)
        if (child && closeGuards_.contains(child) && !canCloseWidget(child))
            return false;
    return true;
}

bool MainApplicationWindow::canCloseAllWindows() {
    const QList<WorkspaceWindow*> windows = liveWindows();
    for (WorkspaceWindow* window : windows)
        if (window && !canCloseWindow(window)) return false;
    return true;
}

bool MainApplicationWindow::prepareApplicationClose() {
    if (shuttingDown_) return true;
    if (!canCloseAllWindows()) return false;
    shuttingDown_ = true;
    saveWorkspaceState();
    return true;
}

void MainApplicationWindow::add_plugin_top_component(sdk::TopComponentInterface* ext, QWidget* widget) {
    if (!ext || !widget) return;
    if (WorkspaceWindow* window = targetWindow())
        window->addTopComponent(ext->area(), widget,
                                ext->title(), ext->caps());
}

void MainApplicationWindow::registerWorkspaceFactory(const QString& type,
                                                     sdk::WorkspaceFactory factory) {
    if (type.isEmpty() || !factory) return;
    workspaceFactories_.insert(type, std::move(factory));
}

void MainApplicationWindow::trackWorkspaceWidget(QWidget* widget) {
    if (!widget || workspaceTracked_.contains(widget)) return;
    workspaceTracked_.insert(widget);
    workspaceConnections_.insert(
        widget,
        connect(widget, &QObject::destroyed, this, [this, widget]() {
            workspaceTracked_.remove(widget);
            workspaceStates_.remove(widget);
            workspaceCaptures_.remove(widget);
            workspaceConnections_.remove(widget);
        }));
}

void MainApplicationWindow::setWorkspaceState(QWidget* widget,
                                              const QJsonObject& state) {
    if (!widget) return;
    if (state.isEmpty() || state.value(QStringLiteral("type")).toString().isEmpty()) {
        workspaceStates_.remove(widget);
        return;
    }
    trackWorkspaceWidget(widget);
    workspaceStates_.insert(widget, state);
}

void MainApplicationWindow::setWorkspaceStateCapture(QWidget* widget,
                                                     sdk::WorkspaceCapture capture) {
    if (!widget) return;
    if (!capture) {
        workspaceCaptures_.remove(widget);
        return;
    }
    trackWorkspaceWidget(widget);
    workspaceCaptures_.insert(widget, std::move(capture));
}

QJsonObject MainApplicationWindow::workspaceStateFor(QWidget* widget) const {
    if (!widget) return {};
    const auto capture = workspaceCaptures_.constFind(widget);
    if (capture != workspaceCaptures_.constEnd() && capture.value()) {
        QJsonObject state = capture.value()();
        if (!state.isEmpty() &&
            !state.value(QStringLiteral("type")).toString().isEmpty())
            return state;
    }
    return workspaceStates_.value(widget);
}

void MainApplicationWindow::forwardTabClosed(QWidget* widget) {
    emit tabClosed(widget);
}

void MainApplicationWindow::buildMenus() {
    menusBuilt_ = true;
    for (WorkspaceWindow* window : liveWindows()) {
        if (!window) continue;
        menuRegistry_.construir(window);
        window->updateMenubarVisibility();
    }
    menuRegistry_.setActiveWindow(activeWindow_ ? activeWindow_ : this);
}

void MainApplicationWindow::showWindows() {
    for (WorkspaceWindow* window : liveWindows())
        if (window) window->show();
    activateWorkspaceWindow(activeWindow_ ? activeWindow_ : this, true);
}

WorkspaceWindow* MainApplicationWindow::createWorkspaceWindow(const QPoint& pos, bool show) {
    auto* window = new WorkspaceWindow(this);
    window->setAttribute(Qt::WA_DeleteOnClose, true);
    windows_.append(window);
    connect(window, &WorkspaceWindow::tabClosed, this,
            [this, window](QWidget* page) {
        if (window != this) forwardTabClosed(page);
    });
    connect(window, &QObject::destroyed, this, [this, window]() {
        windows_.removeAll(window);
        menuRegistry_.removeWindow(window);
        if (activeWindow_ == window) {
            activeWindow_ = nullptr;
            QList<WorkspaceWindow*> remaining = liveWindows();
            WorkspaceWindow* next = nullptr;
            for (WorkspaceWindow* candidate : remaining) {
                if (candidate && candidate->isVisible()) { next = candidate; break; }
            }
            if (!next && !remaining.isEmpty()) next = remaining.first();
            if (next) activateWorkspaceWindow(next, true);
        }
    });
    if (menusBuilt_) {
        menuRegistry_.construir(window);
        window->updateMenubarVisibility();
        menuRegistry_.setActiveWindow(activeWindow_ ? activeWindow_ : this);
    }
    if (pos.x() != 0 || pos.y() != 0) window->move(pos);
    if (show) {
        window->show();
        activateWorkspaceWindow(window, true);
    }
    return window;
}

void MainApplicationWindow::activateWorkspaceWindow(WorkspaceWindow* window, bool notify) {
    if (!window || !windows_.contains(window)) return;
    activeWindow_ = window;
    menuRegistry_.setActiveWindow(window);
    if (notify && !restoringWorkspace_) notifyCenterHub();
}

void MainApplicationWindow::onWorkspaceFocusChanged(WorkspaceWindow* window) {
    if (!window || !windows_.contains(window)) return;
    activeWindow_ = window;
    menuRegistry_.setActiveWindow(window);
    if (!restoringWorkspace_) notifyCenterHub();
}

void MainApplicationWindow::openNewWindow() {
    WorkspaceWindow* current = activeWorkspaceWindow() ? activeWorkspaceWindow() : this;
    const QPoint origin = current ? current->pos() + QPoint(40, 40) : QPoint(80, 80);
    WorkspaceWindow* window = createWorkspaceWindow(origin, true);
    if (window) window->resize(1000, 700);
}

void WorkspaceWindow::acceptTabFrom(CenterTabs* source, QWidget* page, int index) {
    if (!source || !page) return;
    CenterTabs* target = currentCenterPane();
    if (target) target->moveTabFrom(source, page, index);
}

void MainApplicationWindow::moveTabToNewWindow(QWidget* page, const QPoint& pos) {
    if (!page) return;
    CenterTabs* source = nullptr;
    WorkspaceWindow* sourceWindow = nullptr;
    for (WorkspaceWindow* window : liveWindows()) {
        if (!window) continue;
        for (CenterTabs* pane : window->findChildren<CenterTabs*>()) {
            if (pane && pane->indexOf(page) >= 0) {
                source = pane;
                sourceWindow = window;
                break;
            }
        }
        if (source) break;
    }
    if (!source || !sourceWindow) return;
    QPoint placement = pos;
    if (placement.x() == 0 && placement.y() == 0)
        placement = sourceWindow->pos() + QPoint(60, 60);
    WorkspaceWindow* target = createWorkspaceWindow(placement, false);
    if (!target) return;
    target->resize(1000, 700);
    target->show();
    if (CenterTabs* targetPane = target->currentCenterPane())
        targetPane->moveTabFrom(source, page, 0);
    activateWorkspaceWindow(target, true);
}

void MainApplicationWindow::tearOffTab(QWidget* page, const QPoint& globalPos) {
    if (!page) return;
    moveTabToNewWindow(page, globalPos - QPoint(120, 30));
}

void MainApplicationWindow::handleEmptyWindow(WorkspaceWindow* window) {
    if (!window || restoringWorkspace_ || shuttingDown_) return;
    if (window->centerTabCount() > 0) return;
    if (window == this) {
        // The primary window is also the shell controller, so it cannot be
        // destroyed without ending the application. If another visible
        // workspace exists, retire it as a hidden controller and hand focus
        // to that window; otherwise closing it is a normal application exit.
        WorkspaceWindow* next = nullptr;
        for (WorkspaceWindow* other : liveWindows()) {
            if (other && other != window && other->isVisible()) {
                next = other;
                break;
            }
        }
        if (next) {
            hide();
            activateWorkspaceWindow(next, true);
        } else {
            window->close();
        }
        return;
    }
    // Secondary windows own their Qt::WA_DeleteOnClose lifecycle; closing an
    // empty one removes it from the workspace registry through destroyed().
    window->close();
}

bool MainApplicationWindow::onWindowClosing(WorkspaceWindow* window) {
    if (!window || shuttingDown_) return true;
    if (window == this) {
        if (!canCloseAllWindows()) return false;
        shuttingDown_ = true;
        saveWorkspaceState();
        const QList<WorkspaceWindow*> others = liveWindows();
        for (WorkspaceWindow* other : others) {
            if (other && other != this) {
                other->setProperty("closeConfirmed", true);
                other->close();
            }
        }
        return true;
    }
    bool hasOtherVisible = false;
    for (WorkspaceWindow* other : liveWindows()) {
        if (other && other != window && other->isVisible()) {
            hasOtherVisible = true;
            break;
        }
    }
    if (!hasOtherVisible) {
        // The last visible workspace is closing (the primary may already be
        // empty and hidden); save the session and let the app exit.
        if (!canCloseAllWindows()) return false;
        shuttingDown_ = true;
        saveWorkspaceState();
        const QList<WorkspaceWindow*> others = liveWindows();
        for (WorkspaceWindow* other : others) {
            if (other && other != window) {
                other->setProperty("closeConfirmed", true);
                other->close();
            }
        }
    } else if (!canCloseWindow(window)) {
        return false;
    }
    // The window has Qt::WA_DeleteOnClose; its destroyed handler removes it
    // from the workspace registry. Keeping it registered until destruction
    // also preserves the snapshot when the application closes all windows.
    return true;
}

sdk::RunDebugCoordinator* MainApplicationWindow::execution()
{
    return execution_.get();
}

void MainApplicationWindow::notifyExecutionStateChanged()
{
    if (execution_) execution_->notifyStateChanged();
}

QJsonObject MainApplicationWindow::themeAppearance() const
{
    return current_app_theme_appearance();
}

QString MainApplicationWindow::currentThemeId() const
{
    return current_app_theme_id();
}

std::vector<sdk::ThemeInfo> MainApplicationWindow::themeList() const
{
    std::vector<sdk::ThemeInfo> result;
    for (const AppThemeInfo& theme : app_themes()) {
        sdk::ThemeInfo info;
        info.id = theme.id;
        info.name = theme.name;
        info.dark = theme.dark;
        result.push_back(std::move(info));
    }
    return result;
}

bool MainApplicationWindow::applyTheme(const QString& id)
{
    if (!apply_app_theme(id)) return false;
    if (themeObject_)
        themeObject_->setThemeInfo(current_app_theme_id(),
                                   current_app_theme_name(),
                                   current_app_theme_dark());
    return true;
}

QString MainApplicationWindow::themesDirectory() const
{
    return app_themes_dir();
}

void MainApplicationWindow::editTheme()
{
    QString savedId;
    if (run_theme_editor(this, &savedId) && !savedId.isEmpty())
        applyTheme(savedId);
}

void MainApplicationWindow::closeEvent(QCloseEvent* event) {
    WorkspaceWindow::closeEvent(event);
}

void MainApplicationWindow::saveWorkspaceState() {
    if (restoringWorkspace_ || !centerArea_) return;
    QJsonArray array;
    int activeIndex = 0;
    for (WorkspaceWindow* window : liveWindows()) {
        if (!window || window->centerTabCount() == 0) continue;
        QJsonObject snapshot = window->captureWindowState();
        storeGeometry(&snapshot, window);
        if (window == activeWindow_) activeIndex = array.size();
        array.append(snapshot);
    }
    QJsonObject root;
    root[QStringLiteral("windows")] = array;
    root[QStringLiteral("activeWindow")] = activeIndex;
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    settings.setValue(QString::fromLatin1(kWorkspaceStateSetting),
                      QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
    settings.sync();
}

void MainApplicationWindow::restoreWorkspaceState() {
    if (restoringWorkspace_ || !centerArea_) return;
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("QNesto"));
    const QString savedJson =
        settings.value(QString::fromLatin1(kWorkspaceStateSetting)).toString();
    if (savedJson.isEmpty()) return;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(savedJson.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return;
    const QJsonObject root = document.object();
    if (root.isEmpty()) return;

    restoringWorkspace_ = true;
    if (root.contains(QStringLiteral("windows"))) {
        const QJsonArray array = root.value(QStringLiteral("windows")).toArray();
        const int savedActive = root.value(QStringLiteral("activeWindow")).toInt(0);
        int activePosition = -1;
        QList<WorkspaceWindow*> restored;
        QList<QJsonObject> snapshots;
        // Create every window first so cross-window tab references (for
        // example a graph view in one window whose project canvas lives in
        // another) can resolve regardless of window order. Empty window
        // snapshots (left over from older multi-window sessions) are dropped.
        for (int i = 0; i < array.size(); ++i) {
            const QJsonObject snapshot = array.at(i).toObject();
            if (snapshot.value(QStringLiteral("center")).toObject().isEmpty())
                continue;
            WorkspaceWindow* window = nullptr;
            if (restored.isEmpty()) {
                window = this;
            } else {
                window = createWorkspaceWindow(QPoint(), false);
            }
            if (!window) continue;
            restoreGeometryFrom(snapshot, window);
            if (i == savedActive) activePosition = restored.size();
            restored.append(window);
            snapshots.append(snapshot);
        }
        std::function<bool(const QJsonValue&, const QString&)> containsTabType =
            [&](const QJsonValue& value, const QString& type) -> bool {
            if (value.isObject()) {
                const QJsonObject object = value.toObject();
                const QJsonObject state = object.value(QStringLiteral("state")).toObject();
                if (state.value(QStringLiteral("type")).toString() == type) return true;
                for (auto it = object.constBegin(); it != object.constEnd(); ++it)
                    if (containsTabType(it.value(), type)) return true;
            } else if (value.isArray()) {
                for (const QJsonValue& item : value.toArray())
                    if (containsTabType(item, type)) return true;
            }
            return false;
        };
        // Restore windows that own Econograph project canvases before windows
        // that may contain their script/graph/DataFrame view tabs.
        QList<int> restoreOrder;
        for (int i = 0; i < restored.size(); ++i) restoreOrder.append(i);
        std::stable_sort(restoreOrder.begin(), restoreOrder.end(),
                         [&](int a, int b) {
            const bool aProject = containsTabType(
                snapshots.at(a), QStringLiteral("econograph.project"));
            const bool bProject = containsTabType(
                snapshots.at(b), QStringLiteral("econograph.project"));
            return aProject && !bProject;
        });
        for (int index : restoreOrder) {
            contextWindow_ = restored.at(index);
            restored.at(index)->restoreWindowState(snapshots.at(index));
        }
        contextWindow_ = nullptr;
        const int activeIndex = restored.isEmpty() ? 0
            : qBound(0, activePosition >= 0 ? activePosition : 0,
                     restored.size() - 1);
        activeWindow_ = restored.isEmpty() ? static_cast<WorkspaceWindow*>(this)
                                           : restored.at(activeIndex);
        menuRegistry_.setActiveWindow(activeWindow_);
    } else {
        // Backward-compatible single-window workspace snapshot.
        restoreWindowState(root);
        activeWindow_ = this;
        menuRegistry_.setActiveWindow(this);
    }
    restoringWorkspace_ = false;
    if (activeWindow_) {
        activateWorkspaceWindow(activeWindow_, true);
    }
}

} // namespace qnesto
