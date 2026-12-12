// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

// Demonstration plugin for the optional plot extension SDK.
//
// It contributes:
//   geom_range  - a dumbbell/range geom using x/y and xend/yend
//   stat_trend  - a per-group least-squares trend line

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_plot.h"
#include "sdk/qnesto_plot_ext.h"

#include <QColor>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace {

namespace sdk = qnesto::sdk;

class RangeGeom final : public sdk::GeomExtension {
public:
    QString id() const override { return QStringLiteral("range"); }
    QStringList requiredAes() const override {
        return {QStringLiteral("x"), QStringLiteral("y"),
                QStringLiteral("xend"), QStringLiteral("yend")};
    }

    bool paint(sdk::PlotGeomContext& context, QString* error) override {
        Q_UNUSED(error);
        QPainter& painter = context.painter();
        const QJsonObject& params = context.params();
        const QList<sdk::PlotPoint>& points = context.points();
        const double size = std::clamp(
            params.value(QStringLiteral("size")).toDouble(4.0), 1.0, 20.0);
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.6),
            0.5, 8.0);
        const QColor fixed = context.fixedColor().isValid()
            ? context.fixedColor() : context.fixedFill();
        for (int i = 0; i < points.size(); ++i) {
            const sdk::PlotPoint& point = points.at(i);
            if (!point.hasEnd) continue;
            QColor color = fixed.isValid() ? fixed : context.colorFor(i);
            color.setAlphaF(std::clamp(context.alpha(), 0.05, 1.0));
            painter.setPen(QPen(color,
                                context.lineWidthFor(i, lineWidth),
                                context.penStyleFor(i), Qt::RoundCap));
            painter.drawLine(context.map(point.x, point.y),
                             context.map(point.xend, point.yend));
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            const double radius = size / 2.0;
            painter.drawEllipse(context.map(point.x, point.y),
                                radius, radius);
            painter.drawEllipse(context.map(point.xend, point.yend),
                                radius, radius);
        }
        return true;
    }
};

class TrendStat final : public sdk::StatExtension {
public:
    QString id() const override { return QStringLiteral("trend"); }
    QStringList requiredAes() const override {
        return {QStringLiteral("x"), QStringLiteral("y")};
    }

    QStringList columns() const override {
        return {QStringLiteral("trend")};
    }

    QList<double> column(const QString& name,
                         const QList<sdk::PlotPoint>& points,
                         const QJsonObject&) const override {
        QList<double> result;
        if (name != QLatin1String("trend")) return result;
        QMap<int, QVector<int>> groups;
        for (int i = 0; i < points.size(); ++i)
            groups[points.at(i).group] << i;
        result.resize(points.size());
        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
            const QVector<int>& indices = it.value();
            double meanX = 0.0, meanY = 0.0;
            for (int index : indices) {
                meanX += points.at(index).x;
                meanY += points.at(index).y;
            }
            meanX /= std::max(1, int(indices.size()));
            meanY /= std::max(1, int(indices.size()));
            double sxx = 0.0, sxy = 0.0;
            for (int index : indices) {
                const double dx = points.at(index).x - meanX;
                sxx += dx * dx;
                sxy += dx * (points.at(index).y - meanY);
            }
            const double slope = sxx > 0.0 ? sxy / sxx : 0.0;
            const double intercept = meanY - slope * meanX;
            for (int index : indices)
                result[index] = intercept + slope * points.at(index).x;
        }
        return result;
    }

    bool paint(sdk::PlotGeomContext& context, QString* error) override {
        Q_UNUSED(error);
        QPainter& painter = context.painter();
        const QJsonObject& params = context.params();
        const QList<sdk::PlotPoint>& points = context.points();
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.6),
            0.5, 8.0);
        const QColor fixed = context.fixedColor().isValid()
            ? context.fixedColor() : context.fixedFill();

        QMap<int, QVector<int>> groups;
        for (int i = 0; i < points.size(); ++i)
            groups[context.groupOf(i)] << i;

        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
            const QVector<int>& indices = it.value();
            if (indices.size() < 2) continue;
            double meanX = 0.0, meanY = 0.0;
            for (int index : indices) {
                meanX += points.at(index).x;
                meanY += points.at(index).y;
            }
            meanX /= indices.size();
            meanY /= indices.size();
            double sxx = 0.0, sxy = 0.0;
            for (int index : indices) {
                const double dx = points.at(index).x - meanX;
                sxx += dx * dx;
                sxy += dx * (points.at(index).y - meanY);
            }
            const double slope = sxx > 0.0 ? sxy / sxx : 0.0;
            const double intercept = meanY - slope * meanX;
            double lowX = points.at(indices.first()).x;
            double highX = lowX;
            for (int index : indices) {
                lowX = std::min(lowX, points.at(index).x);
                highX = std::max(highX, points.at(index).x);
            }
            QColor color = fixed.isValid()
                ? fixed : context.colorFor(indices.first());
            color.setAlphaF(std::clamp(context.alpha(), 0.05, 1.0));
            painter.setPen(QPen(color,
                                context.lineWidthFor(indices.first(),
                                                     lineWidth),
                                context.penStyleFor(indices.first()),
                                Qt::RoundCap));
            painter.setBrush(Qt::NoBrush);
            const double lowY = intercept + slope * lowX;
            const double highY = intercept + slope * highX;
            if (context.polar()) {
                QPainterPath path;
                path.moveTo(context.mapPolar(lowX, lowY));
                const int samples = 48;
                for (int sample = 1; sample <= samples; ++sample) {
                    const double x = lowX +
                        (highX - lowX) * double(sample) / samples;
                    path.lineTo(context.mapPolar(x, intercept + slope * x));
                }
                painter.drawPath(path);
            } else {
                painter.drawLine(context.map(lowX, lowY),
                                 context.map(highX, highY));
            }
        }
        return true;
    }
};

class AsinhTransform final : public sdk::TransformExtension {
public:
    QString id() const override { return QStringLiteral("asinh"); }
    double transform(double value) const override { return std::asinh(value); }
    double untransform(double value) const override { return std::sinh(value); }
};

class PercentScale final : public sdk::ScaleExtension {
public:
    QString id() const override { return QStringLiteral("percent"); }
    QString aesthetic() const override { return QStringLiteral("y"); }
    QList<double> breaks(double low, double high) const override {
        QList<double> result;
        for (int i = 0; i <= 4; ++i) {
            const double value = i * 0.25;
            if (value >= low && value <= high) result << value;
        }
        if (result.size() < 2) {
            result = {low, high};
        }
        return result;
    }
    QStringList labels(const QList<double>& values) const override {
        QStringList result;
        for (double value : values)
            result << QString::number(value * 100.0, 'f', 0) + QLatin1Char('%');
        return result;
    }
};

class OceanOrderScale final : public sdk::ScaleExtension {
public:
    QString id() const override { return QStringLiteral("ocean_order"); }
    QString aesthetic() const override { return QStringLiteral("color"); }
    bool discrete() const override { return true; }
    QJsonArray limits() const override {
        return QJsonArray{2, 1, 3};
    }
    QStringList discreteLabels() const override {
        return {QStringLiteral("Beta"), QStringLiteral("Alpha"),
                QStringLiteral("Gamma")};
    }
};

class OceanPalette final : public sdk::PaletteExtension {
public:
    QString id() const override { return QStringLiteral("ocean"); }
    QList<QColor> colors() const override {
        return {QColor("#0b3c5d"), QColor("#2a9d8f"), QColor("#8ecae6"),
                QColor("#e9c46a"), QColor("#f4a261"), QColor("#e76f51")};
    }
};

} // namespace

class PlotExtDemoPlugin : public QObject,
                          public qnesto::sdk::PluginInterface,
                          public qnesto::sdk::PlotExtensionInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0"
                      FILE "plot_ext_demo.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface
                     qnesto::sdk::PlotExtensionInterface)

public:
    void initialize(qnesto::sdk::HostContext*) override {}
    QList<QObject*> extensions() override { return {}; }

    QList<qnesto::sdk::GeomExtension*> geoms() const override {
        QList<qnesto::sdk::GeomExtension*> result;
        result << const_cast<RangeGeom*>(&range_);
        return result;
    }
    QList<qnesto::sdk::StatExtension*> stats() const override {
        QList<qnesto::sdk::StatExtension*> result;
        result << const_cast<TrendStat*>(&trend_);
        return result;
    }
    QList<qnesto::sdk::TransformExtension*> transforms() const override {
        QList<qnesto::sdk::TransformExtension*> result;
        result << const_cast<AsinhTransform*>(&asinh_);
        return result;
    }
    QList<qnesto::sdk::PaletteExtension*> palettes() const override {
        QList<qnesto::sdk::PaletteExtension*> result;
        result << const_cast<OceanPalette*>(&ocean_);
        return result;
    }
    QList<qnesto::sdk::ScaleExtension*> scales() const override {
        QList<qnesto::sdk::ScaleExtension*> result;
        result << const_cast<PercentScale*>(&percent_);
        result << const_cast<OceanOrderScale*>(&oceanOrder_);
        return result;
    }

private:
    RangeGeom range_;
    TrendStat trend_;
    AsinhTransform asinh_;
    OceanPalette ocean_;
    PercentScale percent_;
    OceanOrderScale oceanOrder_;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_plot_ext_demo() {
    return new PlotExtDemoPlugin;
}
#endif

#include "plot_ext_demo.moc"
