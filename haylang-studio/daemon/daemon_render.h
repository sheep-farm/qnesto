// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QSize>
#include <QString>

namespace econograph {

class DaemonProject;

// One plot export request. Only PDF, SVG and PNG are accepted; width and
// height are logical pixels. Zero width/height defer to the graph's optional
// @GRAPH export_size, then to the default 960x640 panel size.
struct GraphRenderOptions {
    QString node;
    int port = 1;
    QString outputPath;
    QString backend;
    int width = 0;
    int height = 0;
    bool dark = false;
};

// Resolves the plot backend from an explicit path, QNESTO_GGNATIVE, or a
// libggnative.so next to the daemon.
QString findBackendPlugin(const QString& requested);

// Exports the selected @GRAPH panel through a loaded plot backend. PDF and SVG
// are truly vector when the backend implements VectorPlotBackendInterface.
bool renderGraph(DaemonProject& project, const GraphRenderOptions& options,
                 QString* error = nullptr, QSize* renderedSize = nullptr);

} // namespace econograph
