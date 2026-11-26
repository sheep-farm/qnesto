// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Plot backend extension point.
//
// The econograph owns the @GRAPH grammar and the native renderer. A separate
// plugin can provide an alternative renderer (for example a ggplot2-style
// engine) by registering a PlotBackendInterface here and selecting it with
// @GRAPH(output, backend = "id"). The request is deliberately data-driven:
// spec is GraphSpec::toJson() and data is portValueEnvelope(); the backend
// returns a raster image, while the shell keeps ownership of the panel.

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QSize>
#include <QString>

namespace qnesto::sdk {

class PlotBackendInterface {
public:
    virtual ~PlotBackendInterface() = default;

    // Stable identifier used by @GRAPH(..., backend = "id").
    virtual QString id() const = 0;
    virtual QString title() const = 0;

    // Render one view. `dark` reflects the active application theme. The
    // backend may set *error and return a null image; the caller then falls
    // back to the native renderer.
    virtual QImage render(const QJsonObject& spec, const QJsonObject& data,
                          const QSize& size, bool dark, QString* error) = 0;
};

class PlotBackendRegistry {
public:
    // Replacing an existing id is intentional: a reloaded development plugin
    // should win over the stale instance without leaking a second entry.
    bool add(PlotBackendInterface* backend) {
        if (!backend || backend->id().isEmpty()) return false;
        for (PlotBackendInterface*& existing : backends_) {
            if (existing->id() == backend->id()) {
                existing = backend;
                return true;
            }
        }
        backends_.append(backend);
        return true;
    }

    PlotBackendInterface* find(const QString& id) const {
        for (PlotBackendInterface* backend : backends_)
            if (backend->id() == id) return backend;
        return nullptr;
    }

    QList<PlotBackendInterface*> backends() const { return backends_; }

private:
    QList<PlotBackendInterface*> backends_;
};

} // namespace qnesto::sdk

Q_DECLARE_INTERFACE(qnesto::sdk::PlotBackendInterface,
                    "dev.qnesto.QNesto.PlotBackend/1.0")
