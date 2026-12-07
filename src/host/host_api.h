// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"

#include <loomchannel/bus.hpp>
#include <loomchannel/channel.hpp>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace qnesto {

class MainApplicationWindow;
class PluginManager;

class HostKernel : public sdk::HostContext {
public:
    static HostKernel& instance();
    void boot(std::string project_root = {});
    void attach_window(MainApplicationWindow* w) { window_ = w; }
    void attach_manager(PluginManager* m) { manager_ = m; }
    sdk::ShellInterface* shell() override;
    sdk::AppBus* bus() override;
    sdk::Channel* ensure_channel(const char* id) override;
    std::string project_root() const override { return project_root_; }
    void dispatch(std::function<void()> fn) override;
    void quit(int code) override;
    void shutdown(int code);
private:
    std::string project_root_;
    MainApplicationWindow* window_ = nullptr;
    PluginManager* manager_ = nullptr;
    std::atomic<bool> shutting_down_{false};
    std::shared_ptr<sdk::AppBus> bus_;
    std::map<std::string, std::unique_ptr<sdk::Channel>> channel_adapters_;
    std::mutex channels_mutex_;
};

} // namespace qnesto
