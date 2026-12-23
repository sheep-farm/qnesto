// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "sdk/qnesto_contract.h"

#include <functional>
#include <vector>

namespace qnesto {

// Shell-owned implementation of the unified execution/debug state machine.
// Targets are plugin-owned objects; the coordinator only calls them for the
// active center tab and forwards state notifications to the menu layer.
class ExecutionCoordinatorImpl : public sdk::RunDebugCoordinator {
public:
    explicit ExecutionCoordinatorImpl(std::function<QWidget*()> activeTab);

    void registerTarget(sdk::RunDebugTarget* target) override;
    void unregisterTarget(sdk::RunDebugTarget* target) override;
    sdk::RunDebugState state() const override;
    bool run() override;
    bool debug() override;
    bool stop() override;
    bool stepOver() override;
    bool stepInto() override;
    bool stepOut() override;
    bool toggleBreakpoint() override;
    void notifyStateChanged() override;
    void addStateListener(std::function<void()> listener) override;

private:
    sdk::RunDebugTarget* targetForActive() const;
    QWidget* activeTab() const;

    std::function<QWidget*()> activeTab_;
    std::vector<sdk::RunDebugTarget*> targets_;
    std::vector<std::function<void()>> listeners_;
};

} // namespace qnesto
