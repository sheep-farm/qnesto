// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "qnesto_config.h"
#if QNESTO_HAS_REFLECTION
#include "qnesto_reflect.h"
#endif
#include "qnesto_contract.h"

#include <QString>
#include <QWidget>

#if QNESTO_HAS_REFLECTION
#define QNESTO_TOPCOMPONENT(...) [[=TopComponent{__VA_ARGS__}]]
#else
#define QNESTO_TOPCOMPONENT(...)
#endif

namespace qnesto::sdk {

struct TopComponent {
    const char* area;
    const char* title;
    int caps;
    const char* viewId;
    const char* iconId;
#if QNESTO_HAS_REFLECTION
    consteval TopComponent(std::string_view a, std::string_view t, int c = 0, std::string_view v = "", std::string_view i = "")
        : area(reflect::static_str(a)), title(reflect::static_str(t)), caps(c), viewId(reflect::static_str(v)), iconId(reflect::static_str(i)) {}
#else
    TopComponent(const char* a, const char* t, int c = 0, const char* v = "", const char* i = "")
        : area(a), title(t), caps(c), viewId(v), iconId(i) {}
#endif
};

#if QNESTO_HAS_REFLECTION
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
#endif

} // namespace qnesto::sdk
