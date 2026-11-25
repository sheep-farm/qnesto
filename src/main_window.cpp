#include "main_window.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>

namespace qnesto {

MainApplicationWindow::MainApplicationWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("QNesto");
    resize(1200, 800);

    auto* central = new QWidget(this);
    auto* vSplit = new QSplitter(Qt::Vertical, central);
    auto* hSplit = new QSplitter(Qt::Horizontal, vSplit);
    horizontalSplit_ = hSplit;

    auto* left = new QStackedWidget(hSplit);
    left->setMinimumWidth(120);
    left->setObjectName("leftStack");
    centerSplit_ = new QSplitter(Qt::Horizontal, hSplit);
    centerSplit_->setObjectName("centerSplit");
    centerSplit_->setChildrenCollapsible(false);
    centerTabs_ = createCenterPane(centerSplit_);
    centerPanes_ << centerTabs_;
    activeCenterPane_ = centerTabs_;
    rightTabs_ = new QTabWidget(hSplit);
    rightTabs_->setMinimumWidth(120);
    rightTabs_->setTabsClosable(true);
    connect(rightTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){ QWidget* w = rightTabs_->widget(idx); emit tabClosed(w); rightTabs_->removeTab(idx); if (rightTabs_->count()==0) rightTabs_->hide(); });
    bottomTabs_ = new QTabWidget(vSplit);
    bottomTabs_->setMinimumHeight(100);
    bottomTabs_->setTabsClosable(true);
    connect(bottomTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){ QWidget* w = bottomTabs_->widget(idx); emit tabClosed(w); bottomTabs_->removeTab(idx); if (bottomTabs_->count()==0) bottomTabs_->hide(); });
    bottomTabs_->hide();
    rightTabs_->hide();
    left->hide();

    hSplit->addWidget(left);
    hSplit->addWidget(centerSplit_);
    hSplit->addWidget(rightTabs_);
    vSplit->addWidget(hSplit);
    vSplit->addWidget(bottomTabs_);

    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(vSplit);
    setCentralWidget(central);
    themeObject_ = new ThemeObject(this);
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

CenterTabs* MainApplicationWindow::createCenterPane(QWidget* parent) {
    auto* pane = new CenterTabs(parent);
    pane->setObjectName("editorArea");
    pane->setTabsClosable(true);
    pane->setFocusPolicy(Qt::StrongFocus);
    pane->setMinimumWidth(120);
    connect(pane, &QTabWidget::tabCloseRequested, this, [this, pane](int idx) {
        QWidget* widget = pane->widget(idx);
        if (auto* button = pane->tabBar()->tabButton(idx, QTabBar::LeftSide))
            button->deleteLater();
        emit tabClosed(widget);
        pane->removeTab(idx);
    });
    connect(pane, &QTabWidget::currentChanged, this, [this, pane](int) {
        // Synthetic notifications from the hub are only for plugin-level
        // menu updates; they must not move the active pane back to the hub.
        if (forwardingCenterChange_) return;
        activeCenterPane_ = pane;
        // Plugins still listen to the original center tab widget for menu
        // state; forward changes made in other panes through that hub.
        if (pane != centerTabs_) notifyCenterHub();
    });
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
}

void MainApplicationWindow::splitCenter() {
    if (!centerSplit_) return;
    CenterTabs* current = activeCenterPane_ ? activeCenterPane_ : centerTabs_;
    const int index = centerSplit_->indexOf(current);
    auto* pane = createCenterPane(centerSplit_);
    centerSplit_->insertWidget(index < 0 ? centerSplit_->count() : index + 1,
                               pane);
    centerPanes_ << pane;

    const int panes = centerSplit_->count();
    int total = centerSplit_->width();
    if (total <= 0) total = width();
    if (total > 0) {
        QList<int> sizes;
        sizes.reserve(panes);
        for (int i = 0; i < panes; ++i) sizes << total / panes;
        centerSplit_->setSizes(sizes);
    }

    pane->setToolTip(QStringLiteral("Empty pane - open a file here"));
    pane->setFocus(Qt::OtherFocusReason);
    activeCenterPane_ = pane;
    notifyCenterHub();
    statusBar()->showMessage(QStringLiteral("Center split"), 2000);
}

void MainApplicationWindow::closeCenterPane() {
    CenterTabs* pane = activeCenterPane_;
    if (!pane || !centerSplit_ || centerPanes_.size() <= 1) return;
    if (pane == centerTabs_) {
        statusBar()->showMessage(
            QStringLiteral("The original center pane stays open"), 3000);
        return;
    }
    if (pane->count() > 0) {
        statusBar()->showMessage(
            QStringLiteral("Close the tabs in this pane first"), 3000);
        return;
    }

    const int index = centerSplit_->indexOf(pane);
    CenterTabs* neighbor = nullptr;
    if (centerSplit_->count() > 1) {
        const int neighborIndex = index > 0 ? index - 1 : index + 1;
        neighbor = qobject_cast<CenterTabs*>(centerSplit_->widget(neighborIndex));
    }
    centerPanes_.removeAll(pane);
    pane->hide();
    // Reparent now so the splitter drops the handle immediately; deleteLater
    // alone would keep the hidden pane in the layout until the event loop.
    pane->setParent(nullptr);
    pane->deleteLater();
    activeCenterPane_ = neighbor ? neighbor : centerTabs_;
    if (activeCenterPane_)
        activeCenterPane_->setFocus(Qt::OtherFocusReason);
    notifyCenterHub();
    statusBar()->showMessage(QStringLiteral("Center pane closed"), 2000);
}

void MainApplicationWindow::addBottomWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    bottomTabs_->addTab(w, title);
    bottomTabs_->show();
}

void MainApplicationWindow::addRightWidget(QWidget* w, const QString& title, int caps) {
    Q_UNUSED(caps);
    const bool wasHidden = rightTabs_->isHidden();
    rightTabs_->addTab(w, title);
    rightTabs_->show();
    // A side panel is a helper, not an equal half of the window.
    if (wasHidden && horizontalSplit_ && horizontalSplit_->count() == 3) {
        // Wait for the freshly shown panel to be laid out, otherwise the
        // splitter redistributes the requested sizes on its first resize.
        QTimer::singleShot(50, this, [this]() {
            if (!horizontalSplit_ || horizontalSplit_->count() != 3) return;
            int total = horizontalSplit_->width();
            if (total < 500) total = width();
            if (total <= 0) return;
            QList<int> sizes = horizontalSplit_->sizes();
            const int right = qBound(220, total / 4, 320);
            sizes[2] = right;
            sizes[1] = qMax(120, total - sizes[0] - right);
            horizontalSplit_->setSizes(sizes);
        });
    }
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
            if (tabs == bottomTabs_ || tabs == rightTabs_) {
                if (tabs->count() == 0) tabs->hide();
            }
            return;
        }
    }
}

void MainApplicationWindow::addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps, const QString& viewId, const QString& iconId) {
    Q_UNUSED(viewId); Q_UNUSED(iconId);
    if (!widget) return;
    if (area == "left") {
        if (auto* stack = findChild<QStackedWidget*>("leftStack")) {
            stack->addWidget(widget);
            stack->show();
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
        }
    } else if (area == "center") {
        CenterTabs* target = activeCenterPane_ ? activeCenterPane_ : centerTabs_;
        target->addTab(widget, ext->title());
    }
    else if (area == "bottom") addBottomWidget(widget, ext->title(), ext->caps());
    else if (area == "right") addRightWidget(widget, ext->title(), ext->caps());
}

} // namespace qnesto
