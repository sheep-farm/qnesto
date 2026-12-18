// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>

#include <memory>

#include "econograph_engine.h"
#include "econograph_runner.h"

namespace econograph {

// A project loaded for headless execution. The daemon and the CLI share this
// object; it owns the graph and the GraphRunner (which owns the Hay session).
class DaemonProject : public QObject {
    Q_OBJECT
public:
    explicit DaemonProject(QObject* parent = nullptr);
    ~DaemonProject() override;

    bool load(const QString& path, QString* error = nullptr);
    bool setGraph(const QJsonObject& graph, const QString& projectPath = {},
                  QString* error = nullptr);

    Graph* graph() const { return graph_.get(); }
    GraphRunner* runner() const { return runner_; }
    QString path() const { return path_; }

private:
    std::unique_ptr<Graph> graph_;
    GraphRunner* runner_ = nullptr;
    QString path_;
};

} // namespace econograph
