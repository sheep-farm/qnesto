// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QString>

namespace econograph {

class DaemonProject;

// One plot export request. Only PDF, SVG and PNG are accepted; width and
// height are logical pixels.
struct GraphRenderOptions {
    QString node;
    int port = 1;
    QString outputPath;
    QString backend;
    int width = 960;
    int height = 640;
    bool dark = false;
};

// Resolves the plot backend from an explicit path, QNESTO_GGNATIVE, or a
// libggnative.so next to the daemon.
QString findBackendPlugin(const QString& requested);

// Exports the selected @GRAPH panel through a loaded plot backend. PDF and SVG
// are truly vector when the backend implements VectorPlotBackendInterface.
bool renderGraph(DaemonProject& project, const GraphRenderOptions& options,
                 QString* error = nullptr);

} // namespace econograph
