#pragma once

#include "qnesto_reflect.h"

#include <meta>
#include <string_view>

#include <QAction>
#include <QApplication>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QString>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace qnesto::sdk {

struct MenuAction {
    const char* menu;
    const char* label;
    const char* shortcut;
    const char* id;
    int cardinal;
    bool hasSeparatorBefore;
    bool hasSeparatorAfter;
    bool enabled;
    consteval MenuAction(std::string_view m, std::string_view lbl, std::string_view sc = "", int card = 9999, bool sepBefore = false, bool sepAfter = false, bool en = true)
        : menu(reflect::static_str(m)), label(reflect::static_str(lbl)), shortcut(reflect::static_str(sc)), id(reflect::static_str(m)), cardinal(card), hasSeparatorBefore(sepBefore), hasSeparatorAfter(sepAfter), enabled(en) {}
};

struct MenuNode {
    std::string id;
    std::string actionId;
    std::string label;
    std::string shortcut;
    int cardinal = 9999;
    bool hasSeparatorBefore = false;
    bool hasSeparatorAfter = false;
    bool enabled = true;
    std::function<void()> onClick = nullptr;
    std::vector<MenuNode> children;
    MenuNode& child(std::string_view seg) {
        for (auto& c : children) if (c.id == seg) return c;
        children.push_back(MenuNode{.id = std::string(seg), .label = std::string(seg)});
        return children.back();
    }
    void sort() {
        std::sort(children.begin(), children.end(), [](const MenuNode&a,const MenuNode&b){ if(a.cardinal!=b.cardinal) return a.cardinal<b.cardinal; return a.id<b.id; });
        for (auto& c : children) c.sort();
    }
};

class MenuRegistry {
public:
    template <typename Controller>
    void registrar(Controller& c) {
        template for (constexpr auto m : reflect::methods_of<Controller>()) {
            if constexpr (reflect::is_regular_method(m) && reflect::has_annotation<MenuAction>(m)) {
                constexpr auto info = reflect::get_annotation<MenuAction>(m);
                Controller* ptr = &c;
                insert(root_, info, [ptr](){ (ptr->[:m:])(); });
            }
        }
    }
    void construir(QMainWindow* w) {
        actions_.clear();
        MenuNode tree = root_;
        tree.sort();
        QMenuBar* bar = w->menuBar();
        bar->clear();
        for (const auto& top : tree.children) {
            if (!top.children.empty()) {
                QMenu* menu = bar->addMenu(QString::fromStdString(top.label));
                build(menu, top.children);
            } else {
                QAction* a = bar->addAction(QString::fromStdString(top.label));
                setup(a, top);
                actions_[top.actionId.empty()?top.id:top.actionId] = a;
            }
        }
    }
    QAction* action(const std::string& id) const {
        auto it = actions_.find(id);
        return it == actions_.end() ? nullptr : it->second;
    }
private:
    MenuNode root_{.id="ROOT", .label="Root"};
    std::map<std::string, QAction*> actions_;
    static void insert(MenuNode& root, const MenuAction& info, std::function<void()> cb) {
        std::string_view path = info.menu;
        MenuNode* cur = &root;
        while (!path.empty()) {
            size_t pos = path.find('/');
            std::string_view seg = (pos == std::string_view::npos) ? path : path.substr(0, pos);
            cur = &cur->child(seg);
            if (pos == std::string_view::npos) break;
            path.remove_prefix(pos + 1);
        }
        cur->label = info.label;
        cur->shortcut = info.shortcut;
        cur->actionId = info.id;
        cur->cardinal = info.cardinal;
        cur->hasSeparatorBefore = info.hasSeparatorBefore;
        cur->hasSeparatorAfter = info.hasSeparatorAfter;
        cur->enabled = info.enabled;
        cur->onClick = std::move(cb);
    }
    void build(QMenu* parent, const std::vector<MenuNode>& nodes) {
        bool lastSep = true;
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto& n = nodes[i];
            if (n.hasSeparatorBefore && !lastSep) { parent->addSeparator(); lastSep = true; }
            if (!n.children.empty()) {
                QMenu* sub = parent->addMenu(QString::fromStdString(n.label));
                build(sub, n.children);
            } else {
                QAction* a = parent->addAction(QString::fromStdString(n.label));
                setup(a, n);
                actions_[n.actionId.empty()?n.id:n.actionId] = a;
            }
            lastSep = false;
            if (n.hasSeparatorAfter && (i + 1 < nodes.size())) { parent->addSeparator(); lastSep = true; }
        }
    }
    static void setup(QAction* a, const MenuNode& n) {
        a->setEnabled(n.enabled);
        if (!n.shortcut.empty()) a->setShortcut(QKeySequence(QString::fromStdString(n.shortcut)));
        if (n.onClick) QObject::connect(a, &QAction::triggered, [cb = n.onClick](){ cb(); });
    }
};

} // namespace qnesto::sdk
