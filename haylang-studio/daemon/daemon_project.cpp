// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "daemon_project.h"

#include <QFileInfo>

namespace econograph {

DaemonProject::DaemonProject(QObject* parent) : QObject(parent) {}

DaemonProject::~DaemonProject() {
    // Members are destroyed after this body, before QObject children, so the
    // runner must go first: it holds a pointer to the graph.
    delete runner_;
    runner_ = nullptr;
}

bool DaemonProject::load(const QString& path, QString* error) {
    auto graph = std::make_unique<Graph>();
    if (!graph->loadFromFile(path)) {
        if (error) *error = QStringLiteral("cannot load project '%1'").arg(path);
        return false;
    }
    if (graph->nodes.empty()) {
        if (error) *error = QStringLiteral("project '%1' has no nodes").arg(path);
        return false;
    }
    delete runner_;
    graph_ = std::move(graph);
    runner_ = new GraphRunner(graph_.get(), this);
    path_ = path;
    return true;
}

bool DaemonProject::setGraph(const QJsonObject& graphObject,
                             const QString& projectPath, QString* error) {
    auto graph = std::make_unique<Graph>();
    // setGraph receives a serialized graph over the wire; restore the project
    // base directory so relative @LOAD_MACRO paths resolve like a file load.
    if (!projectPath.isEmpty())
        graph->macroBaseDir = QFileInfo(projectPath).absolutePath();
    if (!graph->fromJson(graphObject)) {
        if (error) *error = QStringLiteral("invalid graph object");
        return false;
    }
    if (graph->nodes.empty()) {
        if (error) *error = QStringLiteral("graph has no nodes");
        return false;
    }
    delete runner_;
    graph_ = std::move(graph);
    runner_ = new GraphRunner(graph_.get(), this);
    return true;
}

} // namespace econograph
