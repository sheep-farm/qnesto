// SPDX-License-Identifier: LGPL-3.0-or-later
#include "execution_coordinator.h"

#include <QWidget>

#include <algorithm>

namespace qnesto {

ExecutionCoordinatorImpl::ExecutionCoordinatorImpl(
    std::function<QWidget*()> activeTab)
    : activeTab_(std::move(activeTab)) {}

void ExecutionCoordinatorImpl::registerTarget(sdk::RunDebugTarget* target) {
    if (!target) return;
    if (std::find(targets_.begin(), targets_.end(), target) == targets_.end())
        targets_.push_back(target);
    notifyStateChanged();
}

void ExecutionCoordinatorImpl::unregisterTarget(sdk::RunDebugTarget* target) {
    targets_.erase(std::remove(targets_.begin(), targets_.end(), target),
                   targets_.end());
    notifyStateChanged();
}

QWidget* ExecutionCoordinatorImpl::activeTab() const {
    return activeTab_ ? activeTab_() : nullptr;
}

sdk::RunDebugTarget* ExecutionCoordinatorImpl::targetForActive() const {
    QWidget* tab = activeTab();
    if (!tab) return nullptr;
    for (sdk::RunDebugTarget* target : targets_)
        if (target && target->owns(tab)) return target;
    return nullptr;
}

sdk::RunDebugState ExecutionCoordinatorImpl::state() const {
    QWidget* tab = activeTab();
    if (!tab) return {};
    for (sdk::RunDebugTarget* target : targets_)
        if (target && target->owns(tab)) return target->state(tab);
    return {};
}

bool ExecutionCoordinatorImpl::run() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->run(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::debug() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->debug(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::stop() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->stop(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::stepOver() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->stepOver(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::stepInto() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->stepInto(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::stepOut() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->stepOut(tab);
    notifyStateChanged();
    return true;
}

bool ExecutionCoordinatorImpl::toggleBreakpoint() {
    QWidget* tab = activeTab();
    sdk::RunDebugTarget* target = targetForActive();
    if (!target || !tab) return false;
    target->toggleBreakpoint(tab);
    notifyStateChanged();
    return true;
}

void ExecutionCoordinatorImpl::notifyStateChanged() {
    for (const auto& listener : listeners_)
        if (listener) listener();
}

void ExecutionCoordinatorImpl::addStateListener(std::function<void()> listener) {
    if (listener) listeners_.push_back(std::move(listener));
}

} // namespace qnesto
