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

class DemoGuideScale final : public sdk::ScaleExtension {
public:
    QString id() const override { return QStringLiteral("guide_demo"); }
    QString aesthetic() const override { return QStringLiteral("color"); }
    bool paintsGuide() const override { return true; }
    QSizeF guideSize(const QJsonObject&) const override {
        return QSizeF(132, 58);
    }
    bool paintGuide(QPainter& painter, const QRectF& rect,
                    const QJsonObject& scale, QString*) const override {
        const QColor low(scale.value(QStringLiteral("low"))
                             .toString(QStringLiteral("#132b43")));
        const QColor high(scale.value(QStringLiteral("high"))
                              .toString(QStringLiteral("#56b1f7")));
        const QStringList labels{QStringLiteral("Low"),
                                 QStringLiteral("Mid"),
                                 QStringLiteral("High")};
        const int bands = labels.size();
        const double bandHeight = rect.height() / bands;
        for (int i = 0; i < bands; ++i) {
            const double t = bands > 1 ? double(i) / (bands - 1) : 0.0;
            QColor color = QColor::fromRgbF(
                low.redF() * (1.0 - t) + high.redF() * t,
                low.greenF() * (1.0 - t) + high.greenF() * t,
                low.blueF() * (1.0 - t) + high.blueF() * t);
            painter.fillRect(QRectF(rect.left(), rect.top() + i * bandHeight,
                                   14, std::ceil(bandHeight)),
                             color);
            painter.setPen(QColor("#222222"));
            painter.drawText(
                QRectF(rect.left() + 20, rect.top() + i * bandHeight,
                       rect.width() - 20, bandHeight),
                Qt::AlignLeft | Qt::AlignVCenter, labels.at(i));
        }
        return true;
    }
};

class MonoTheme final : public sdk::ThemeExtension {
public:
    QString id() const override { return QStringLiteral("mono_dark"); }
    QJsonObject elements() const override {
        return QJsonObject{
            {QStringLiteral("panel.background"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("rect")},
                         {QStringLiteral("fill"), QStringLiteral("#1e1e1e")}}},
            {QStringLiteral("plot.background"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("rect")},
                         {QStringLiteral("fill"), QStringLiteral("#111111")}}},
            {QStringLiteral("panel.grid.major"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("line")},
                         {QStringLiteral("color"), QStringLiteral("#3a3a3a")}}},
            {QStringLiteral("axis.text"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                         {QStringLiteral("color"), QStringLiteral("#dddddd")}}},
            {QStringLiteral("plot.title"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                         {QStringLiteral("color"), QStringLiteral("#ffffff")}}}};
    }
};

class StarAnnotation final : public sdk::AnnotationExtension {
public:
    QString id() const override { return QStringLiteral("star"); }
    bool paint(QPainter& painter, const QRectF& panel,
               const QJsonObject& annotation, QString*) const override {
        const double fx = std::clamp(
            annotation.value(QStringLiteral("x")).toDouble(0.5), 0.0, 1.0);
        const double fy = std::clamp(
            annotation.value(QStringLiteral("y")).toDouble(0.5), 0.0, 1.0);
        const double radius = std::clamp(
            annotation.value(QStringLiteral("size")).toDouble(8.0),
            2.0, 60.0);
        QColor color(annotation.value(QStringLiteral("color"))
                         .toString(QStringLiteral("#e9c46a")));
        if (!color.isValid()) color = QColor("#e9c46a");
        const QPointF center(panel.left() + fx * panel.width(),
                             panel.top() + (1.0 - fy) * panel.height());
        QPolygonF star;
        for (int i = 0; i < 10; ++i) {
            const double angle =
                -3.14159265358979 / 2.0 + i * 3.14159265358979 / 5.0;
            const double r = i % 2 == 0 ? radius : radius * 0.45;
            star << QPointF(center.x() + std::cos(angle) * r,
                            center.y() + std::sin(angle) * r);
        }
        painter.setPen(QPen(color.darker(140), 1.2));
        painter.setBrush(color);
        painter.drawPolygon(star);
        return true;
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
    QList<qnesto::sdk::ThemeExtension*> themes() const override {
        QList<qnesto::sdk::ThemeExtension*> result;
        result << const_cast<MonoTheme*>(&mono_);
        return result;
    }
    QList<qnesto::sdk::AnnotationExtension*> annotations() const override {
        QList<qnesto::sdk::AnnotationExtension*> result;
        result << const_cast<StarAnnotation*>(&star_);
        return result;
    }
    QList<qnesto::sdk::ScaleExtension*> scales() const override {
        QList<qnesto::sdk::ScaleExtension*> result;
        result << const_cast<PercentScale*>(&percent_);
        result << const_cast<OceanOrderScale*>(&oceanOrder_);
        result << const_cast<DemoGuideScale*>(&guide_);
        return result;
    }

private:
    RangeGeom range_;
    TrendStat trend_;
    AsinhTransform asinh_;
    OceanPalette ocean_;
    PercentScale percent_;
    OceanOrderScale oceanOrder_;
    DemoGuideScale guide_;
    MonoTheme mono_;
    StarAnnotation star_;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_plot_ext_demo() {
    return new PlotExtDemoPlugin;
}
#endif

#include "plot_ext_demo.moc"
