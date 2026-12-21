// SPDX-License-Identifier: LGPL-3.0-or-later
#include "host/host_api.h"

#include "host/plugin_manager.h"
#include "main_window.h"

#include <QCoreApplication>
#include <QMetaObject>

#include <atomic>
#include <utility>

#include <loomchannel/bus.hpp>
#include <loomchannel/channel.hpp>
#include <loomchannel/message_event.hpp>
#include <loomchannel/subscriber.hpp>

namespace qnesto {

namespace {

// ===========================================================================
// Adapters: the only code in the world that knows both sides. The plugin
// sees sdk:: surfaces; behind them lives loomchannel, untouched.
// ===========================================================================

/// sdk::Channel over a loomchannel channel. Holds the shared_ptr, so the
/// returned object keeps the channel alive even if the bus closes it.
class ChannelAdapter : public sdk::Channel {
public:
    explicit ChannelAdapter(std::shared_ptr<loomchannel::Channel> inner)
        : inner_(std::move(inner)) {}

    const std::string& id() const override { return inner_->id(); }

    sdk::Channel& set_content(std::any content) override {
        inner_->set_content(std::move(content));
        return *this;
    }

    std::any content() const override { return inner_->content(); }
    bool is_open() const override { return inner_->is_open(); }

private:
    std::shared_ptr<loomchannel::Channel> inner_;
};

/// loomchannel::Subscriber over a plugin's sdk::Subscriber. Translates
/// the event enum; the payload (std::any) crosses untouched.
class SubscriberAdapter : public loomchannel::Subscriber {
public:
    explicit SubscriberAdapter(std::shared_ptr<sdk::Subscriber> inner)
        : inner_(std::move(inner)) {}

    void on_message(void* sender,
                    loomchannel::MessageEvent event,
                    const std::any& payload) override {
        if (!inner_)
            return;
        inner_->on_message(sender,
                           event == loomchannel::MessageEvent::Stop ? 1 : 0,
                           payload);
    }

private:
    std::shared_ptr<sdk::Subscriber> inner_;
};

/// sdk::AppBus over loomchannel::Bus::instance(). The application keeps
/// exactly one bus; the plugins talk to it through this contract only.
class BusAdapter : public sdk::AppBus {
public:
    sdk::Connection subscribe(const std::string& id,
                              std::shared_ptr<sdk::Subscriber> subscriber)
        override {
        // The RAII loomchannel::Connection lives in a holder the plugin's
        // sdk::Connection calls into when destroyed (the plugin's one
        // destructible object).
        auto holder = std::make_shared<loomchannel::Connection>(
            loomchannel::Bus::instance().subscribe(
                id, std::make_shared<SubscriberAdapter>(std::move(subscriber))));
        return sdk::Connection([holder] { holder->disconnect(); });
    }

    std::shared_ptr<sdk::Channel> channel(const std::string& id) const override {
        auto inner = loomchannel::Bus::instance().channel(id);
        if (!inner)
            return nullptr;
        // Fresh adapter per call: the returned shared_ptr pins the channel.
        return std::make_shared<ChannelAdapter>(std::move(inner));
    }

    bool has_channel(const std::string& id) const override {
        return loomchannel::Bus::instance().has_channel(id);
    }
};

} // namespace

// ===========================================================================
// HostKernel
// ===========================================================================

HostKernel& HostKernel::instance() {
    static HostKernel kernel;
    return kernel;
}

void HostKernel::boot(std::string project_root) {
    if (bus_)
        return; // idempotent: the adapters are built once
    project_root_ = std::move(project_root);
    bus_ = std::make_unique<BusAdapter>();
}

sdk::AppBus* HostKernel::bus() { return bus_.get(); }

sdk::ShellInterface* HostKernel::shell() {
    return window_;
}

sdk::Channel* HostKernel::ensure_channel(const char* id) {
    const std::string key = id ? id : "";
    if (key.empty())
        return nullptr;

    // The host fabricates the channel (loomchannel stays behind the
    // adapter) and opens it — opening is an act of domain, the kernel's.
    auto& bus = loomchannel::Bus::instance();
    std::shared_ptr<loomchannel::Channel> inner = bus.channel(key);
    if (!inner) {
        inner = std::make_shared<loomchannel::DefaultChannel>(key, nullptr);
        bus.open(key, inner); // opens + migrates orphan subscribers
    } else if (!inner->is_open()) {
        inner->set_open(true);
    }

    // Always the SAME sdk::Channel pointer per channel id.
    HostKernel& kernel = instance();
    std::lock_guard<std::mutex> lock(kernel.channels_mutex_);
    auto it = kernel.channel_adapters_.find(key);
    if (it == kernel.channel_adapters_.end()) {
        it = kernel.channel_adapters_
                 .emplace(key, std::unique_ptr<sdk::Channel>(
                                   new ChannelAdapter(std::move(inner))))
                 .first;
    }
    return it->second.get();
}

void HostKernel::dispatch(std::function<void()> fn) {
    if (QCoreApplication* app = QCoreApplication::instance()) {
        // Queued: runs on the GUI thread, out of plugin/daemon context.
        QMetaObject::invokeMethod(app, [fn = std::move(fn)] { fn(); },
                                  Qt::QueuedConnection);
    } else {
        fn(); // no event loop yet: run inline (boot edge case)
    }
}

void HostKernel::quit(int code) {
    shutdown(code);
}

void HostKernel::shutdown(int code) {
    if (shutting_down_.load())
        return; // already shutting down (idempotent by design)

    // Always through the event loop: never dismantle the world from
    // inside plugin code (a menu handler) or off the GUI thread.
    PluginManager* manager = manager_;
    MainApplicationWindow* window = window_;
    const int exit_code = code;
    dispatch([this, manager, window, exit_code] {
        // Let open widgets veto the exit (for example, an unsaved project).
        if (window && !window->prepareApplicationClose()) return;
        bool expected = false;
        if (!shutting_down_.compare_exchange_strong(expected, true))
            return;
        if (window)
            window->daemonRegistry().stopAll();
        if (manager)
            manager->shutdown();
        QCoreApplication::exit(exit_code);
    });
}

} // namespace qnesto
