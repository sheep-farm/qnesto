#pragma once

#include "qnesto_reflect.h"
#include "qnesto_contract.h"

#include <QString>
#include <QWidget>

namespace qnesto::sdk {

struct TopComponent {
    const char* area;
    const char* title;
    int caps;
    const char* viewId;
    const char* iconId;
    consteval TopComponent(std::string_view a, std::string_view t, int c = 0, std::string_view v = "", std::string_view i = "")
        : area(reflect::static_str(a)), title(reflect::static_str(t)), caps(c), viewId(reflect::static_str(v)), iconId(reflect::static_str(i)) {}
};

template <typename Controller>
void register_top_components(Controller& c, HostContext* host) {
    template for (constexpr auto m : reflect::methods_of<Controller>()) {
        if constexpr (reflect::is_regular_method(m) && reflect::has_annotation<TopComponent>(m)) {
            constexpr auto info = reflect::get_annotation<TopComponent>(m);
            if (host && host->shell()) {
                QWidget* widget = (c.[:m:])();
                host->shell()->addTopComponent(
                    QString::fromUtf8(info.area), widget,
                    QString::fromUtf8(info.title), info.caps,
                    QString::fromUtf8(info.viewId), QString::fromUtf8(info.iconId));
            }
        }
    }
}

} // namespace qnesto::sdk
