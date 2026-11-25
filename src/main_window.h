#pragma once

#include <QList>
#include <QMainWindow>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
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

// QTabWidget leaf of the center split. notifyCurrentChanged() lets the shell
// forward a synthetic currentChanged for plugin-level menu updates bound to
// the original center widget.
class CenterTabs : public QTabWidget {
    Q_OBJECT
public:
    explicit CenterTabs(QWidget* parent = nullptr) : QTabWidget(parent) {}
    void notifyCurrentChanged() { emit currentChanged(currentIndex()); }
};

class MainApplicationWindow : public QMainWindow, public sdk::ShellInterface {
    Q_OBJECT
public:
    explicit MainApplicationWindow(QWidget* parent = nullptr);
    QMainWindow* window() override { return this; }
    QWidget* center() override {
        return activeCenterPane_ ? activeCenterPane_ : centerTabs_;
    }
    void splitCenter() override;
    void closeCenterPane() override;
    void addBottomWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addRightWidget(QWidget* w, const QString& title, int caps = 0) override;
    void addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps = 0, const QString& viewId = {}, const QString& iconId = {}) override;
    void closeTab(QWidget* widget) override;
    void add_plugin_top_component(sdk::TopComponentInterface* ext, QWidget* widget);
    sdk::MenuRegistry& menuRegistry() override { return menuRegistry_; }
    sdk::DaemonRegistry& daemonRegistry() override { return daemonRegistry_; }
    QObject* themeObject() override { return themeObject_; }
    void setTheme(bool dark) override { if (themeObject_) themeObject_->setDark(dark); }
signals:
    void tabClosed(QWidget* widget);

private:
    CenterTabs* createCenterPane(QWidget* parent);
    void setActiveCenterPane(CenterTabs* pane);
    void notifyCenterHub();

    QSplitter* centerSplit_ = nullptr;
    QList<CenterTabs*> centerPanes_;
    CenterTabs* centerTabs_ = nullptr;      // original pane, signal hub
    CenterTabs* activeCenterPane_ = nullptr;
    bool forwardingCenterChange_ = false;
    QTabWidget* bottomTabs_ = nullptr;
    QTabWidget* rightTabs_ = nullptr;
    QSplitter* horizontalSplit_ = nullptr;
    sdk::MenuRegistry menuRegistry_;
    sdk::DaemonRegistry daemonRegistry_;
    ThemeObject* themeObject_ = nullptr;
};
}
