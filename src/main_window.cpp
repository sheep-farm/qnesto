#include "main_window.h"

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
    centerTabs_ = new QTabWidget(hSplit);
    centerTabs_->setObjectName("editorArea");
    centerTabs_->setTabsClosable(true);
    connect(centerTabs_, &QTabWidget::tabCloseRequested, this, [this](int idx){ QWidget* w = centerTabs_->widget(idx); if (auto* btn = centerTabs_->tabBar()->tabButton(idx, QTabBar::LeftSide)) btn->deleteLater(); emit tabClosed(w); centerTabs_->removeTab(idx); });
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
    hSplit->addWidget(centerTabs_);
    hSplit->addWidget(rightTabs_);
    vSplit->addWidget(hSplit);
    vSplit->addWidget(bottomTabs_);

    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(vSplit);
    setCentralWidget(central);
    themeObject_ = new ThemeObject(this);
    statusBar()->showMessage("QNesto ready");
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
    for (QTabWidget* tabs : {centerTabs_, bottomTabs_, rightTabs_}) {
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
        centerTabs_->addTab(widget, title);
        centerTabs_->setCurrentWidget(widget);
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
    } else if (area == "center") centerTabs_->addTab(widget, ext->title());
    else if (area == "bottom") addBottomWidget(widget, ext->title(), ext->caps());
    else if (area == "right") addRightWidget(widget, ext->title(), ext->caps());
}

} // namespace qnesto
