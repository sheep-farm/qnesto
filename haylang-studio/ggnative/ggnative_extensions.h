// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// Adapter between the renderer and the public plot extension SDK. The narrow
// SDK context is implemented here, so geoms never see LayerPaintContext or
// the internal Point type.

#include "ggnative_layers.h"

#include "sdk/qnesto_plot_ext.h"

#include <QJsonObject>
#include <QList>
#include <QString>

namespace ggnative {

class NativePlotGeomContext final : public qnesto::sdk::PlotGeomContext {
public:
    explicit NativePlotGeomContext(LayerPaintContext& context);

    QPainter& painter() override;
    QRectF panel() const override;
    const QList<qnesto::sdk::PlotPoint>& points() const override;
    const QJsonObject& params() const override;

    QColor colorFor(int pointIndex) const override;
    QColor fixedColor() const override;
    QColor fixedFill() const override;
    double alpha() const override;
    bool flip() const override;
    bool polar() const override;
    bool categoricalX() const override;

    double xMin() const override;
    double xMax() const override;
    double yMin() const override;
    double yMax() const override;

    QPointF map(double x, double y) const override;
    QPointF mapPolar(double x, double y) const override;
    double axisStep(bool vertical) const override;
    double lineWidthFor(int pointIndex, double fallback) const override;
    Qt::PenStyle penStyleFor(int pointIndex) const override;
    int groupOf(int pointIndex) const override;
    int groupCount() const override;

private:
    LayerPaintContext& context_;
    QList<qnesto::sdk::PlotPoint> points_;
};

// Plugin extensions are injected by the shell; built-ins live in a static
// registry so the renderer works even when no extension plugin is present.
QList<qnesto::sdk::PlotPoint> toPlotPoints(const QVector<Point>& points);

void setPlotExtensions(qnesto::sdk::PlotExtensionRegistry* registry);
qnesto::sdk::PlotExtensionRegistry* plotExtensions();
qnesto::sdk::PlotExtensionRegistry& builtinExtensions();
qnesto::sdk::GeomExtension* findGeomExtension(const QString& id);
qnesto::sdk::StatExtension* findStatExtension(const QString& id);
qnesto::sdk::PaletteExtension* findPaletteExtension(const QString& id);
qnesto::sdk::ScaleExtension* findScaleExtension(const QString& id);
qnesto::sdk::ThemeExtension* findThemeExtension(const QString& id);
qnesto::sdk::AnnotationExtension* findAnnotationExtension(const QString& id);
const qnesto::sdk::TransformExtension* findTransformExtension(
    const QString& id);
int extensionTransformKind(const QString& id);
const qnesto::sdk::TransformExtension* transformExtensionForKind(int kind);

} // namespace ggnative
