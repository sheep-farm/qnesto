// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "qnesto_config.h"
#if QNESTO_HAS_REFLECTION
#include "qnesto_reflect.h"
#endif
#include "qnesto_contract.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#if QNESTO_HAS_REFLECTION
#define QNESTO_DAEMON(...) [[=Daemon{__VA_ARGS__}]]
#define QNESTO_DAEMON_STOP(...) [[=DaemonStop{__VA_ARGS__}]]
#else
#define QNESTO_DAEMON(...)
#define QNESTO_DAEMON_STOP(...)
#endif

namespace qnesto::sdk {

struct Daemon {
    const char* name;
    int priority;
#if QNESTO_HAS_REFLECTION
    consteval Daemon(std::string_view n, int p = 0)
        : name(reflect::static_str(n)), priority(p) {}
#else
    Daemon(const char* n, int p = 0) : name(n), priority(p) {}
#endif
};

struct DaemonStop {
    const char* name;
#if QNESTO_HAS_REFLECTION
    consteval DaemonStop(std::string_view n) : name(reflect::static_str(n)) {}
#else
    DaemonStop(const char* n) : name(n) {}
#endif
};

class DaemonRegistry {
public:
    struct Entry { int priority; std::function<void()> start; std::function<void()> stop; };
    void add(int priority, std::function<void()> start, std::function<void()> stop) {
        entries_.push_back({priority, std::move(start), std::move(stop)});
    }
    void startAll() {
        std::sort(entries_.begin(), entries_.end(), [](const Entry&a, const Entry&b){ return a.priority > b.priority; });
        for (auto& e : entries_) if (e.start) e.start();
    }
    void stopAll() {
        // reverse order of start (entries_ already sorted by priority desc)
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it)
            if (it->stop) it->stop();
    }
private:
    std::vector<Entry> entries_;
};

#if QNESTO_HAS_REFLECTION
template <typename Controller>
void register_daemons(Controller& c, HostContext* host, DaemonRegistry& reg) {
    std::vector<std::function<void()>> starts;
    std::vector<int> priorities;
    std::vector<std::function<void()>> stops;
    template for (constexpr auto m : reflect::methods_of<Controller>()) {
        if constexpr (reflect::is_regular_method(m)) {
            if constexpr (reflect::has_annotation<Daemon>(m)) {
                constexpr auto info = reflect::get_annotation<Daemon>(m);
                int prio = info.priority;
                // capture prio by value in lambda
                starts.push_back([&c](){ (c.[:m:])(); });
                priorities.push_back(prio);
            } else if constexpr (reflect::has_annotation<DaemonStop>(m)) {
                stops.push_back([&c](){ (c.[:m:])(); });
            }
        }
    }
    size_t n = starts.size();
    for (size_t i = 0; i < n; ++i) {
        std::function<void()> stop = (i < stops.size()) ? stops[i] : std::function<void()>{};
        reg.add(priorities[i], starts[i], stop);
    }
}
#endif

} // namespace qnesto::sdk
