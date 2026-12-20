// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// Plot backend extension point.
//
// The econograph owns the @GRAPH grammar and the native renderer. A separate
// plugin can provide an alternative renderer (for example a ggplot2-style
// engine) by registering a PlotBackendInterface here and selecting it with
// @GRAPH(output, backend = "id"). The request is deliberately data-driven:
// spec is GraphSpec::toJson() and data is portValueEnvelope(); the backend
// returns a raster image, while the shell keeps ownership of the panel.

#include "qnesto_plot_ext.h"

#include <QByteArray>
#include <QDataStream>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSize>
#include <QString>

class QPainter;

namespace qnesto::sdk {

// Compact columnar snapshot of a DataFrame envelope, used by the optional
// data-file transport. Backends that return true from prefersDataFile()
// receive a path to this file instead of an inline JSON envelope, so the
// render request does not duplicate large column arrays in memory.
//
// Layout (QDataStream, Qt_6_0):
//   "QNSTDF1" | quint32 columnCount
//   per column: QString name, QString type, quint32 rowCount,
//                quint8 numeric, then rowCount values
// Values are float64 when numeric and QString otherwise.
inline bool writeDataFile(const QJsonObject& data, const QString& path,
                          QString* error = nullptr) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    QDataStream stream(&file);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.writeRawData("QNSTDF1", 7);
    const QJsonArray columns = data.value(QStringLiteral("columns")).toArray();
    stream << quint32(columns.size());
    for (const QJsonValue& entry : columns) {
        const QJsonObject column = entry.toObject();
        const QString type = column.value(QStringLiteral("type")).toString();
        const bool numeric = type == QLatin1String("float") ||
                             type == QLatin1String("double") ||
                             type == QLatin1String("int") ||
                             type == QLatin1String("integer") ||
                             type == QLatin1String("bool") ||
                             type == QLatin1String("number");
        const QJsonArray values = column.value(QStringLiteral("values")).toArray();
        stream << column.value(QStringLiteral("name")).toString()
               << type << quint32(values.size()) << quint8(numeric ? 1 : 0);
        for (const QJsonValue& value : values) {
            if (numeric) stream << value.toDouble();
            else stream << value.toVariant().toString();
        }
    }
    file.flush();
    if (stream.status() != QDataStream::Ok || file.error() != QFile::NoError) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

inline QJsonObject readDataFile(const QString& path, QString* error = nullptr) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return {};
    }
    char magic[7] = {};
    if (file.read(magic, 7) != 7 ||
        QByteArray(magic, 7) != QByteArray("QNSTDF1", 7)) {
        if (error) *error = QStringLiteral("not a QNesto data file");
        return {};
    }
    QDataStream stream(&file);
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 columnCount = 0;
    stream >> columnCount;
    if (stream.status() != QDataStream::Ok || columnCount > 4096) {
        if (error) *error = QStringLiteral("corrupt QNesto data file");
        return {};
    }
    QJsonArray columns;
    int rows = 0;
    for (quint32 c = 0; c < columnCount; ++c) {
        QString name, type;
        quint32 count = 0;
        quint8 numeric = 0;
        stream >> name >> type >> count >> numeric;
        if (stream.status() != QDataStream::Ok || count > 100000000u) {
            if (error) *error = QStringLiteral("corrupt QNesto data file");
            return {};
        }
        QJsonArray values;
        for (quint32 i = 0; i < count; ++i) {
            if (numeric) {
                double value = 0.0;
                stream >> value;
                values.append(value);
            } else {
                QString value;
                stream >> value;
                values.append(value);
            }
        }
        if (stream.status() != QDataStream::Ok) {
            if (error) *error = QStringLiteral("truncated QNesto data file");
            return {};
        }
        columns.append(QJsonObject{{QStringLiteral("name"), name},
                                   {QStringLiteral("type"), type},
                                   {QStringLiteral("values"), values}});
        rows = qMax(rows, int(count));
    }
    return QJsonObject{{QStringLiteral("kind"), QStringLiteral("dataframe")},
                       {QStringLiteral("n"), rows},
                       {QStringLiteral("columns"), columns}};
}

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

    // Render at a device pixel ratio. `size` stays in logical pixels; the
    // returned image may have physical dimensions size * dpr and its
    // devicePixelRatio set accordingly so the widget can draw it 1:1 on
    // fractional/HiDPI displays. Backends that do not override this keep the
    // 1x behavior and the caller scales smoothly.
    virtual QImage renderAtDpr(const QJsonObject& spec,
                               const QJsonObject& data, const QSize& size,
                               bool dark, double dpr, QString* error) {
        Q_UNUSED(dpr);
        return render(spec, data, size, dark, error);
    }

    // Opt into the data-file transport. When true the shell writes the
    // DataFrame once per frame version and calls renderFile(), which avoids
    // serializing a large envelope on every paint.
    virtual bool prefersDataFile() const { return false; }

    // Default implementation reads the columnar file back into an envelope.
    // Backends can override it to stream columns without materializing JSON.
    virtual QImage renderFile(const QJsonObject& spec, const QString& dataPath,
                              const QSize& size, bool dark, QString* error) {
        const QJsonObject data = readDataFile(dataPath, error);
        if (data.isEmpty()) return QImage();
        return render(spec, data, size, dark, error);
    }

    // Device-pixel-ratio aware variant of renderFile().
    virtual QImage renderFileAtDpr(const QJsonObject& spec,
                                   const QString& dataPath, const QSize& size,
                                   bool dark, double dpr, QString* error) {
        Q_UNUSED(dpr);
        return renderFile(spec, dataPath, size, dark, error);
    }
};

// Optional companion interface for true vector export. A backend implements
// this in addition to PlotBackendInterface when it can paint directly into an
// arbitrary QPainter (for example a QPdfWriter or QSvgGenerator). The shell
// falls back to the raster render() when the cast fails.
class VectorPlotBackendInterface {
public:
    virtual ~VectorPlotBackendInterface() = default;

    virtual bool renderTo(QPainter* painter, const QJsonObject& spec,
                          const QJsonObject& data, const QSize& size,
                          bool dark, QString* error) = 0;
};

// Optional view geometry for interactive zoom/pan. The backend reports the
// current data bounds (raw units, ready for coord_cartesian limits) and the
// panel rectangle in widget pixels.
class PlotViewInterface {
public:
    virtual ~PlotViewInterface() = default;
    virtual QJsonObject viewRanges(const QJsonObject& spec,
                                   const QJsonObject& data,
                                   const QSize& size) = 0;
};

// Optional nearest-point lookup for hover tooltips and future brushing.
// Coordinates are widget pixels; the reply carries the data values and the
// source row index.
class PlotHitTestInterface {
public:
    virtual ~PlotHitTestInterface() = default;
    virtual QJsonObject hitTest(const QJsonObject& spec,
                                const QJsonObject& data, const QSize& size,
                                const QPointF& position) = 0;
    // Points whose screen position falls inside the rectangle. Each entry
    // carries row/x/y/screenX/screenY.
    virtual QJsonArray hitTestRect(const QJsonObject& /*spec*/,
                                   const QJsonObject& /*data*/,
                                   const QSize& /*size*/,
                                   const QRectF& /*rect*/) {
        return {};
    }
    // Screen positions for explicit source rows (used when a table drives the
    // plot selection).
    virtual QJsonArray screenForRows(const QJsonObject& /*spec*/,
                                     const QJsonObject& /*data*/,
                                     const QSize& /*size*/,
                                     const QList<int>& /*rows*/) {
        return {};
    }
};

class PlotBackendRegistry {
public:
    // The shell owns the registry and installs it here; backends that accept
    // extensions receive the same pointer. Plugins are never called directly.
    void setExtensions(PlotExtensionRegistry* extensions) {
        extensions_ = extensions;
        for (PlotBackendInterface* backend : backends_) inject(backend);
    }

    // Replacing an existing id is intentional: a reloaded development plugin
    // should win over the stale instance without leaking a second entry.
    bool add(PlotBackendInterface* backend) {
        if (!backend || backend->id().isEmpty()) return false;
        for (PlotBackendInterface*& existing : backends_) {
            if (existing->id() == backend->id()) {
                existing = backend;
                inject(existing);
                return true;
            }
        }
        backends_.append(backend);
        inject(backend);
        return true;
    }

    PlotBackendInterface* find(const QString& id) const {
        for (PlotBackendInterface* backend : backends_)
            if (backend->id() == id) return backend;
        return nullptr;
    }

    QList<PlotBackendInterface*> backends() const { return backends_; }

private:
    void inject(PlotBackendInterface* backend) {
        if (!extensions_ || !backend) return;
        if (auto* aware = dynamic_cast<PlotExtensionAware*>(backend))
            aware->setPlotExtensions(extensions_);
    }

    QList<PlotBackendInterface*> backends_;
    PlotExtensionRegistry* extensions_ = nullptr;
};

} // namespace qnesto::sdk

Q_DECLARE_INTERFACE(qnesto::sdk::PlotBackendInterface,
                    "dev.qnesto.QNesto.PlotBackend/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::VectorPlotBackendInterface,
                    "dev.qnesto.QNEsto.VectorPlotBackend/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::PlotViewInterface,
                    "dev.qnesto.QNesto.PlotView/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::PlotHitTestInterface,
                    "dev.qnesto.QNesto.PlotHitTest/1.0")
