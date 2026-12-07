// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// ModelRuntime — the thin host around a GraphCanvas session.
//
// The graph engine already knows how to execute an affected subgraph and to
// converge feedback loops. This class owns the other half of a live panel:
// it serializes refresh requests, runs the graph when it is idle, and
// publishes a monotonic version after every finished run. Views consume the
// version and read the current outputs; the runtime never pushes a full
// DataFrame by itself.

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QString>

namespace econograph {

class GraphCanvas;

class ModelRuntime : public QObject {
    Q_OBJECT
public:
    explicit ModelRuntime(GraphCanvas* canvas, QObject* parent = nullptr);

    GraphCanvas* canvas() const;
    quint64 version() const { return version_; }
    QDateTime updatedAt() const { return updatedAt_; }
    bool hasPublished() const { return version_ > 0; }
    bool isRunning() const;
    bool hasPendingRefresh() const { return pending_; }
    QString lastError() const { return lastError_; }

    // Requests a run of the whole project. If the canvas is already busy the
    // request is coalesced into one pending refresh, which starts as soon as
    // the current run publishes.
    void refreshNow();

signals:
    void published(quint64 version);
    void stateChanged();

private:
    void publish();
    void noteRunState(bool running);
    void finishPending();
    QString collectErrors() const;

    QPointer<GraphCanvas> canvas_;
    quint64 version_ = 0;
    QDateTime updatedAt_;
    QString lastError_;
    bool awaitingPublish_ = false;
    bool pending_ = false;
    bool stopWatchQueued_ = false;
};

} // namespace econograph
