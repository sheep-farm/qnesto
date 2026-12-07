// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_runtime.h"

#include "econograph_canvas.h"
#include "econograph_engine.h"

#include <QTimer>

namespace econograph {

ModelRuntime::ModelRuntime(GraphCanvas* canvas, QObject* parent)
    : QObject(parent), canvas_(canvas) {
    if (!canvas_) return;
    connect(canvas_, &GraphCanvas::debugFinished, this, [this]() {
        awaitingPublish_ = false;
        publish();
    });
    // @STOP ends a run without going through finishSession; its outputs are
    // still the result the user asked for, so publish them as a version.
    connect(canvas_, &GraphCanvas::debugStoppedByMacro, this, [this]() {
        awaitingPublish_ = false;
        publish();
    });
    connect(canvas_, &GraphCanvas::runStateChanged, this,
            [this](bool running) { noteRunState(running); });
    connect(canvas_, &QObject::destroyed, this, [this]() {
        canvas_ = nullptr;
        lastError_ = QStringLiteral("Source project closed");
        emit stateChanged();
    });
}

GraphCanvas* ModelRuntime::canvas() const {
    return canvas_;
}

bool ModelRuntime::isRunning() const {
    return canvas_ && canvas_->isRunning();
}

void ModelRuntime::refreshNow() {
    if (!canvas_) {
        lastError_ = QStringLiteral("Source project closed");
        emit stateChanged();
        return;
    }
    // A running or paused session owns the graph. Coalesce every refresh
    // request made in the meantime into one follow-up run.
    if (canvas_->isRunning() || canvas_->hasSession()) {
        pending_ = true;
        emit stateChanged();
        return;
    }
    Graph* graph = canvas_->graph();
    if (!graph || graph->nodes.empty()) {
        pending_ = false;
        lastError_ = QStringLiteral("The project has no nodes");
        emit stateChanged();
        return;
    }

    lastError_.clear();
    awaitingPublish_ = true;
    // Live panels start from a full refresh. A later trigger layer can mark
    // only the source nodes dirty; the runtime already accepts the narrower
    // contract because it consumes whatever the engine publishes.
    canvas_->markAllDirty();
    canvas_->startDirtyRun();

    if (awaitingPublish_ && !canvas_->isRunning() && !canvas_->hasSession()) {
        // startDirtyRun refused synchronously (empty order, algebraic loop,
        // missing runtime). Do not leave the panel waiting forever.
        awaitingPublish_ = false;
        pending_ = false;
        lastError_ = collectErrors();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("The run did not start");
        emit stateChanged();
    }
}

void ModelRuntime::publish() {
    lastError_ = collectErrors();
    if (lastError_.isEmpty()) {
        ++version_;
        updatedAt_ = QDateTime::currentDateTime();
        emit published(version_);
    }
    // A failed run never replaces the last good version. Panels keep showing
    // the last complete snapshot and switch their status to Error.
    emit stateChanged();
    finishPending();
}

void ModelRuntime::noteRunState(bool running) {
    emit stateChanged();
    if (running || !awaitingPublish_ || stopWatchQueued_) return;

    // finishSession emits debugFinished before runStateChanged(false), so a
    // normal run has already cleared awaitingPublish_ when this is reached.
    // This path catches stopRun()/failType() and reports a stale panel
    // instead of silently leaving it waiting.
    stopWatchQueued_ = true;
    QTimer::singleShot(0, this, [this]() {
        stopWatchQueued_ = false;
        if (!awaitingPublish_) return;
        if (canvas_ && (canvas_->isRunning() || canvas_->hasSession())) return;
        awaitingPublish_ = false;
        lastError_ = collectErrors();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("The run stopped before publishing");
        emit stateChanged();
        finishPending();
    });
}

void ModelRuntime::finishPending() {
    if (!pending_) return;
    pending_ = false;
    QTimer::singleShot(0, this, [this]() { refreshNow(); });
}

QString ModelRuntime::collectErrors() const {
    if (!canvas_) return QStringLiteral("Source project closed");
    const Graph* graph = canvas_->graph();
    if (!graph) return QStringLiteral("No project graph");
    QStringList errors;
    for (const Node& node : graph->nodes) {
        if (!node.scriptError.empty()) {
            const QString title = node.title.empty()
                ? QStringLiteral("node")
                : QString::fromStdString(node.title);
            errors << title + QStringLiteral(": ") +
                          QString::fromStdString(node.scriptError);
        } else if (!node.typeError.empty()) {
            const QString title = node.title.empty()
                ? QStringLiteral("node")
                : QString::fromStdString(node.title);
            errors << title + QStringLiteral(": ") +
                          QString::fromStdString(node.typeError);
        }
        if (errors.size() >= 3) break;
    }
    return errors.join(QStringLiteral("; "));
}

} // namespace econograph
