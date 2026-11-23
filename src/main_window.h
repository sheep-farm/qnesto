#pragma once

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

class MainApplicationWindow : public QMainWindow, public sdk::ShellInterface {
    Q_OBJECT
public:
    explicit MainApplicationWindow(QWidget* parent = nullptr);
    QMainWindow* window() override { return this; }
    QWidget* center() override { return centerTabs_; }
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
    QTabWidget* centerTabs_ = nullptr;
    QTabWidget* bottomTabs_ = nullptr;
    QTabWidget* rightTabs_ = nullptr;
    QSplitter* horizontalSplit_ = nullptr;
    sdk::MenuRegistry menuRegistry_;
    sdk::DaemonRegistry daemonRegistry_;
    ThemeObject* themeObject_ = nullptr;
};
}
