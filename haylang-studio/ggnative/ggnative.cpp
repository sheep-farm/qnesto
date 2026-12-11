// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

// ggnative — the grammar-of-graphics renderer.
//
// The economic graph spec is declarative. This plugin consumes that JSON and
// paints it without linking R or copying ggplot2 code. It is the only
// renderer: unsupported specs are reported as errors instead of falling back
// to another implementation.

#include <QColor>
#include <QDate>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QStringList>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <QSet>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plot.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::VectorPlotBackendInterface;

namespace {

const QColor kPalette[] = {
    QColor("#4e79a7"), QColor("#f28e2b"), QColor("#e15759"),
    QColor("#76b7b2"), QColor("#59a14f"), QColor("#edc948"),
    QColor("#b07aa1"), QColor("#ff9da7")};
constexpr int kPaletteCount = int(sizeof(kPalette) / sizeof(kPalette[0]));

QVector<QColor> namedPalette(const QString& name) {
    if (name == QLatin1String("Dark2")) {
        return {QColor("#1b9e77"), QColor("#d95f02"), QColor("#7570b3"),
                QColor("#e7298a"), QColor("#66a61e"), QColor("#e6ab02"),
                QColor("#a6761d"), QColor("#666666")};
    }
    if (name == QLatin1String("Set1")) {
        return {QColor("#e41a1c"), QColor("#377eb8"), QColor("#4daf4a"),
                QColor("#984ea3"), QColor("#ff7f00"), QColor("#ffff33"),
                QColor("#a65628"), QColor("#f781bf"), QColor("#999999")};
    }
    if (name == QLatin1String("Set2")) {
        return {QColor("#66c2a5"), QColor("#fc8d62"), QColor("#8da0cb"),
                QColor("#e78ac3"), QColor("#a6d854"), QColor("#ffd92f"),
                QColor("#e5c494"), QColor("#b3b3b3")};
    }
    if (name == QLatin1String("Paired")) {
        return {QColor("#a6cee3"), QColor("#1f78b4"), QColor("#b2df8a"),
                QColor("#33a02c"), QColor("#fb9a99"), QColor("#e31a1c"),
                QColor("#fdbf6f"), QColor("#ff7f00"), QColor("#cab2d6"),
                QColor("#6a3d9a"), QColor("#ffff99"), QColor("#b15928")};
    }
    return {std::begin(kPalette), std::end(kPalette)};
}

bool number(const QJsonValue& value, double* out) {
    if (!value.isDouble()) return false;
    *out = value.toDouble();
    return std::isfinite(*out);
}

QString columnName(const QJsonObject& aes, const char* key) {
    return aes.value(QString::fromLatin1(key)).toString();
}

QColor gradientColor(double value, double minimum, double maximum,
                     const QJsonObject& scale) {
    const QJsonArray stops = scale.value(QStringLiteral("colors")).toArray();
    if (stops.size() >= 2) {
        QVector<QPair<double, QColor>> colors;
        const QJsonArray positions =
            scale.value(QStringLiteral("values")).toArray();
        for (int i = 0; i < stops.size(); ++i) {
            const QColor color(stops.at(i).toString());
            if (!color.isValid()) continue;
            const double position = positions.size() == stops.size()
                ? positions.at(i).toDouble()
                : double(i) / (stops.size() - 1);
            colors << qMakePair(std::clamp(position, 0.0, 1.0), color);
        }
        if (colors.size() >= 2) {
            std::sort(colors.begin(), colors.end(),
                      [](const QPair<double, QColor>& a,
                         const QPair<double, QColor>& b) {
                          return a.first < b.first;
                      });
            double t = maximum > minimum
                ? std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0)
                : 0.0;
            if (t <= colors.first().first) return colors.first().second;
            for (int i = 1; i < colors.size(); ++i) {
                if (t > colors[i].first) continue;
                const double span = colors[i].first - colors[i - 1].first;
                const double u = span > 0.0
                    ? (t - colors[i - 1].first) / span : 0.0;
                const QColor& a = colors[i - 1].second;
                const QColor& b = colors[i].second;
                return QColor::fromRgbF(a.redF() * (1 - u) + b.redF() * u,
                                        a.greenF() * (1 - u) + b.greenF() * u,
                                        a.blueF() * (1 - u) + b.blueF() * u);
            }
            return colors.last().second;
        }
    }
    const QColor low(scale.value(QStringLiteral("low")).toString());
    const QColor high(scale.value(QStringLiteral("high")).toString());
    const QColor mid(scale.value(QStringLiteral("mid")).toString());
    const QColor lowColor = low.isValid() ? low : QColor("#132b43");
    const QColor highColor = high.isValid() ? high : QColor("#56b1f7");
    if (maximum <= minimum) return lowColor;
    double t = std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0);
    if (mid.isValid() && scale.contains(QStringLiteral("midpoint"))) {
        const double midpoint =
            scale.value(QStringLiteral("midpoint")).toDouble();
        if (midpoint > minimum && midpoint < maximum) {
            t = value <= midpoint
                ? 0.5 * (value - minimum) / (midpoint - minimum)
                : 0.5 + 0.5 * (value - midpoint) / (maximum - midpoint);
            t = std::clamp(t, 0.0, 1.0);
        }
    }
    if (scale.contains(QStringLiteral("bins"))) {
        const int bins = std::clamp(
            scale.value(QStringLiteral("bins")).toInt(5), 1, 20);
        t = bins <= 1 ? 0.0
                      : std::floor(t * bins) / double(bins - 1);
        t = std::clamp(t, 0.0, 1.0);
    }
    if (mid.isValid()) {
        if (t <= 0.5) {
            const double u = t * 2.0;
            return QColor::fromRgbF(lowColor.redF() * (1 - u) + mid.redF() * u,
                                    lowColor.greenF() * (1 - u) + mid.greenF() * u,
                                    lowColor.blueF() * (1 - u) + mid.blueF() * u);
        }
        const double u = (t - 0.5) * 2.0;
        return QColor::fromRgbF(mid.redF() * (1 - u) + highColor.redF() * u,
                                mid.greenF() * (1 - u) + highColor.greenF() * u,
                                mid.blueF() * (1 - u) + highColor.blueF() * u);
    }
    return QColor::fromRgbF(lowColor.redF() * (1 - t) + highColor.redF() * t,
                            lowColor.greenF() * (1 - t) + highColor.greenF() * t,
                            lowColor.blueF() * (1 - t) + highColor.blueF() * t);
}

QString format(double value, double span) {
    if (std::abs(value) < 1e-10) return QStringLiteral("0");
    const int digits = span < 1.0 ? 3 : span < 10.0 ? 2 : span < 100.0 ? 1 : 0;
    return QString::number(value, 'f', digits);
}

int transKind(const QJsonObject& scale) {
    const QString trans = scale.value(QStringLiteral("trans")).toString().toLower();
    return (trans == QLatin1String("log") || trans == QLatin1String("log10")) ? 1 : 0;
}

double transform(double value, int kind) {
    return kind == 1 ? std::log10(value) : value;
}

double untransform(double value, int kind) {
    return kind == 1 ? std::pow(10.0, value) : value;
}

bool dateDays(const QJsonValue& value, double* days) {
    if (value.isDouble()) {
        const double numberValue = value.toDouble();
        if (numberValue > 1000.0 && numberValue < 3000.0) {
            const int year = int(std::floor(numberValue));
            const double fraction = numberValue - year;
            const QDate start(year, 1, 1);
            const QDate next(year + 1, 1, 1);
            if (start.isValid() && next.isValid()) {
                *days = start.toJulianDay() +
                        fraction * (next.toJulianDay() - start.toJulianDay());
                return std::isfinite(*days);
            }
        }
        *days = numberValue;
        return std::isfinite(*days);
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) return false;
    QDate date = QDate::fromString(text, Qt::ISODate);
    if (!date.isValid()) date = QDate::fromString(text.left(10), Qt::ISODate);
    if (!date.isValid()) {
        for (const char* pattern : {"yyyy/MM/dd", "MM/dd/yyyy", "dd/MM/yyyy",
                                    "yyyy-MM", "yyyy"}) {
            date = QDate::fromString(text, QString::fromLatin1(pattern));
            if (date.isValid()) break;
        }
    }
    if (!date.isValid()) return false;
    *days = double(date.toJulianDay());
    return true;
}

QString dateLabel(double days, double span) {
    const QDate date = QDate::fromJulianDay(qRound64(days));
    if (!date.isValid()) return QString::number(days, 'f', 0);
    if (span > 365.0 * 3.0) return date.toString(QStringLiteral("yyyy"));
    if (span > 120.0) return date.toString(QStringLiteral("yyyy-MM"));
    return date.toString(QStringLiteral("yyyy-MM-dd"));
}

QVector<double> dateTicks(const QJsonObject& scale, double lo, double hi) {
    QVector<double> ticks;
    const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
    if (breaks.size() >= 2) {
        for (const QJsonValue& entry : breaks) {
            double day = 0.0;
            if (!dateDays(entry, &day)) continue;
            if (day >= lo && day <= hi) ticks << day;
        }
        if (ticks.size() >= 2) return ticks;
        ticks.clear();
    }
    const QDate start = QDate::fromJulianDay(qRound64(lo));
    const QDate end = QDate::fromJulianDay(qRound64(hi));
    if (!start.isValid() || !end.isValid() || start > end) return ticks;
    const int span = start.daysTo(end);
    if (span > 365 * 3) {
        for (int year = start.year(); year <= end.year(); ++year) {
            const double day = QDate(year, 1, 1).toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
        }
    } else if (span > 120) {
        QDate date(start.year(), start.month(), 1);
        while (date <= end) {
            const double day = date.toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
            date = date.addMonths(1);
        }
    } else {
        const int stepDays = qMax(1, span / 6);
        for (QDate date = start; date <= end; date = date.addDays(stepDays)) {
            const double day = date.toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
        }
    }
    if (ticks.size() < 2) ticks = {lo, hi};
    return ticks;
}

QString axisText(double value, int kind, double span) {
    if (kind == 1) return QString::number(untransform(value, kind), 'g', 4);
    return format(value, span);
}

QVector<double> ticksFor(const QJsonObject& scale, int kind, double lo, double hi) {
    QVector<double> ticks;
    const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
    if (breaks.size() >= 2) {
        for (const QJsonValue& entry : breaks) {
            double value = entry.toDouble();
            if (kind == 1 && value <= 0.0) continue;
            value = transform(value, kind);
            if (value >= lo && value <= hi) ticks << value;
        }
        if (ticks.size() >= 2) return ticks;
    }
    if (kind == 1) {
        const int first = int(std::ceil(lo));
        const int last = int(std::floor(hi));
        for (int i = first; i <= last; ++i) ticks << i;
        if (ticks.size() >= 2) return ticks;
    }
    ticks.clear();
    for (int i = 0; i <= 5; ++i)
        ticks << lo + (hi - lo) * i / 5;
    return ticks;
}

bool dateLimitsFor(const QJsonObject& scale, double* lo, double* hi) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return false;
    double low = 0.0, high = 0.0;
    if (!dateDays(limits.at(0), &low) || !dateDays(limits.at(1), &high))
        return false;
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return false;
    *lo = std::min(low, high);
    *hi = std::max(low, high);
    return true;
}

bool limitsFor(const QJsonObject& scale, int kind, double* lo, double* hi) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return false;
    double low = limits.at(0).toDouble();
    double high = limits.at(1).toDouble();
    if (kind == 1 && (low <= 0.0 || high <= 0.0)) return false;
    low = transform(low, kind);
    high = transform(high, kind);
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return false;
    *lo = std::min(low, high);
    *hi = std::max(low, high);
    return true;
}

struct Point {
    double x = 0.0;
    double y = 0.0;
    double lo = 0.0;
    double hi = 0.0;
    bool hasLo = false;
    bool hasHi = false;
    double xlo = 0.0;
    double xhi = 0.0;
    bool hasXRange = false;
    double xend = 0.0;
    double yend = 0.0;
    bool hasEnd = false;
    double colorValue = 0.0;
    bool hasColor = false;
    int group = -1;
    int sourceRow = -1;
    int index = -1;
    double weight = 1.0;
    double sizeValue = 0.0;
    bool hasSize = false;
    double alphaValue = 0.0;
    bool hasAlpha = false;
    QString shapeValue;
    int shapeCode = 16;
    bool hasShapeCode = false;
    bool hasShape = false;
    QString label;
};

struct Fit {
    bool valid = false;
    double slope = 0.0;
    double intercept = 0.0;
    double meanX = 0.0;
    double sxx = 0.0;
    double sigma = 0.0;
    int n = 0;
    double at(double x) const { return intercept + slope * x; }
    double se(double x) const {
        if (n < 3 || sxx <= 0.0) return 0.0;
        return sigma * std::sqrt(1.0 / n + (x - meanX) * (x - meanX) / sxx);
    }
};

Fit fit(const QVector<Point>& points) {
    Fit result;
    if (points.size() < 2) return result;
    double sumX = 0.0, sumY = 0.0;
    for (const Point& point : points) { sumX += point.x; sumY += point.y; }
    const double mx = sumX / points.size();
    const double my = sumY / points.size();
    double sxx = 0.0, sxy = 0.0;
    for (const Point& point : points) {
        sxx += (point.x - mx) * (point.x - mx);
        sxy += (point.x - mx) * (point.y - my);
    }
    if (sxx <= 0.0) return result;
    result.valid = true;
    result.meanX = mx;
    result.sxx = sxx;
    result.slope = sxy / sxx;
    result.intercept = my - result.slope * mx;
    result.n = points.size();
    double sse = 0.0;
    for (const Point& point : points) {
        const double residual = point.y - result.at(point.x);
        sse += residual * residual;
    }
    result.sigma = result.n > 2 ? std::sqrt(sse / (result.n - 2)) : 0.0;
    return result;
}

const int kLegendShapes[] = {16, 17, 15, 18, 8, 3, 4};
const int kLegendShapeCount =
    int(sizeof(kLegendShapes) / sizeof(kLegendShapes[0]));

int parsePointShape(const QJsonObject& params) {
    const QString shapeName =
        params.value(QStringLiteral("shape")).toString().toLower();
    bool numericShape = false;
    int shape = shapeName.toInt(&numericShape);
    if (numericShape) return shape;
    if (shapeName == QLatin1String("square")) return 15;
    if (shapeName == QLatin1String("triangle")) return 17;
    if (shapeName == QLatin1String("diamond")) return 18;
    if (shapeName == QLatin1String("plus")) return 3;
    if (shapeName == QLatin1String("cross")) return 4;
    if (shapeName == QLatin1String("star")) return 8;
    if (shapeName == QLatin1String("open_circle") ||
        shapeName == QLatin1String("circle_open"))
        return 1;
    if (shapeName == QLatin1String("open_square") ||
        shapeName == QLatin1String("square_open"))
        return 0;
    if (shapeName == QLatin1String("open_triangle") ||
        shapeName == QLatin1String("triangle_open"))
        return 2;
    if (shapeName == QLatin1String("open_diamond") ||
        shapeName == QLatin1String("diamond_open"))
        return 5;
    return 16;
}

void drawPointMarker(QPainter& painter, const QPointF& center, int shape,
                     const QColor& color, double radius) {
    const bool filled = shape >= 15 && shape <= 20;
    const bool stroke = shape == 3 || shape == 4 || shape == 8;
    const double r = stroke ? radius * 1.6 : radius;
    painter.setPen(QPen(color.darker(125),
                        stroke ? std::max(1.2, radius * 0.45) : 0.8));
    painter.setBrush(filled ? color : Qt::NoBrush);
    switch (shape) {
    case 0:
    case 15:
        painter.drawRect(QRectF(center.x() - r, center.y() - r, 2 * r,
                                2 * r));
        break;
    case 1:
    case 16:
        painter.drawEllipse(center, r, r);
        break;
    case 2:
    case 17: {
        QPolygonF triangle;
        triangle << QPointF(center.x(), center.y() - r * 1.15)
                 << QPointF(center.x() - r, center.y() + r * 0.85)
                 << QPointF(center.x() + r, center.y() + r * 0.85);
        painter.drawPolygon(triangle);
        break;
    }
    case 5:
    case 18: {
        QPolygonF diamond;
        diamond << QPointF(center.x(), center.y() - r * 1.2)
                << QPointF(center.x() + r * 1.2, center.y())
                << QPointF(center.x(), center.y() + r * 1.2)
                << QPointF(center.x() - r * 1.2, center.y());
        painter.drawPolygon(diamond);
        break;
    }
    case 3:
        painter.drawLine(QPointF(center.x() - r, center.y()),
                         QPointF(center.x() + r, center.y()));
        painter.drawLine(QPointF(center.x(), center.y() - r),
                         QPointF(center.x(), center.y() + r));
        break;
    case 4:
        painter.drawLine(QPointF(center.x() - r, center.y() - r),
                         QPointF(center.x() + r, center.y() + r));
        painter.drawLine(QPointF(center.x() - r, center.y() + r),
                         QPointF(center.x() + r, center.y() - r));
        break;
    case 8:
        painter.drawLine(QPointF(center.x() - r, center.y()),
                         QPointF(center.x() + r, center.y()));
        painter.drawLine(QPointF(center.x(), center.y() - r),
                         QPointF(center.x(), center.y() + r));
        painter.drawLine(QPointF(center.x() - r * 0.7, center.y() - r * 0.7),
                         QPointF(center.x() + r * 0.7, center.y() + r * 0.7));
        painter.drawLine(QPointF(center.x() - r * 0.7, center.y() + r * 0.7),
                         QPointF(center.x() + r * 0.7, center.y() - r * 0.7));
        break;
    default:
        painter.drawEllipse(center, r, r);
        break;
    }
}

void drawArrowHead(QPainter& painter, const QPointF& tip,
                   const QPointF& from, double size, const QColor& color) {
    const double dx = tip.x() - from.x();
    const double dy = tip.y() - from.y();
    const double length = std::hypot(dx, dy);
    if (length <= 0.0 || size <= 0.0) return;
    const double ux = dx / length;
    const double uy = dy / length;
    const double nx = -uy;
    const double ny = ux;
    const double half = size * 0.45;
    QPolygonF head;
    head << tip
         << QPointF(tip.x() - ux * size + nx * half,
                    tip.y() - uy * size + ny * half)
         << QPointF(tip.x() - ux * size - nx * half,
                    tip.y() - uy * size - ny * half);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(head);
}

double jitterUnit(int index, double salt) {
    const double value =
        std::sin(double(index) * 12.9898 + salt) * 43758.5453;
    return (value - std::floor(value)) * 2.0 - 1.0;
}

struct LoessCurve {
    bool valid = false;
    QVector<double> x;
    QVector<double> y;
    QVector<double> se;
};

// Local linear regression with tricube weights, evaluated on a grid. The
// standard errors use the global residual variance from the OLS fit.
LoessCurve loessFit(const QVector<Point>& points, double span, double xMin,
                    double xMax) {
    LoessCurve result;
    const int n = points.size();
    if (n < 3 || !(xMax > xMin)) return result;
    span = std::clamp(span, 0.05, 1.0);
    int neighbors = std::max(3, int(std::ceil(span * n)));
    neighbors = std::min(neighbors, n);
    const Fit global = fit(points);
    const double sigma2 = global.sigma * global.sigma;
    const int steps = 80;
    result.x.resize(steps + 1);
    result.y.resize(steps + 1);
    result.se.resize(steps + 1);
    std::vector<std::pair<double, int>> distances(n);
    for (int step = 0; step <= steps; ++step) {
        const double target = xMin + (xMax - xMin) * step / steps;
        for (int i = 0; i < n; ++i)
            distances[i] = {std::abs(points[i].x - target), i};
        std::partial_sort(distances.begin(), distances.begin() + neighbors,
                          distances.end());
        const double maxDistance = std::max(1e-12, distances[neighbors - 1].first);
        double s00 = 0.0, s01 = 0.0, s11 = 0.0;
        double sy = 0.0, sxy = 0.0;
        for (int i = 0; i < neighbors; ++i) {
            const int index = distances[i].second;
            const double u = distances[i].first / maxDistance;
            double weight = std::pow(1.0 - u * u * u, 3.0);
            if (!(weight > 0.0)) weight = 1e-9;
            const double x = points[index].x;
            const double y = points[index].y;
            s00 += weight;
            s01 += weight * x;
            s11 += weight * x * x;
            sy += weight * y;
            sxy += weight * x * y;
        }
        double a = 0.0, b = 0.0, variance = 0.0;
        const double det = s00 * s11 - s01 * s01;
        if (std::abs(det) > 1e-12) {
            a = (s11 * sy - s01 * sxy) / det;
            b = (s00 * sxy - s01 * sy) / det;
            variance = sigma2 * (s11 - 2.0 * target * s01 +
                                 target * target * s00) / det;
        } else {
            a = s00 > 0.0 ? sy / s00 : 0.0;
            variance = s00 > 0.0 ? sigma2 / s00 : 0.0;
        }
        result.x[step] = target;
        result.y[step] = a + b * target;
        result.se[step] = std::sqrt(std::max(0.0, variance));
    }
    result.valid = true;
    return result;
}

} // namespace

class GgNativePlugin : public QObject, public PluginInterface,
                       public PlotBackendInterface,
                       public VectorPlotBackendInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "ggnative.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface qnesto::sdk::PlotBackendInterface
                     qnesto::sdk::VectorPlotBackendInterface)
public:
    void initialize(HostContext* host) override {
        host_ = host;
        if (host_ && host_->shell()) host_->shell()->plotBackends().add(this);
    }
    QList<QObject*> extensions() override { return {}; }

    QString id() const override { return QStringLiteral("ggnative"); }
    QString title() const override { return QStringLiteral("ggnative"); }
    // The shell writes the DataFrame once per frame version; renderFile()
    // then reads the columnar snapshot instead of an inline JSON envelope.
    bool prefersDataFile() const override { return true; }

    QImage render(const QJsonObject& spec, const QJsonObject& data,
                  const QSize& size, bool dark, QString* error) override {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        if (!paintInto(painter, spec, data, size, dark, error))
            return QImage();
        painter.end();
        return image;
    }

    bool renderTo(QPainter* target, const QJsonObject& spec,
                  const QJsonObject& data, const QSize& size, bool dark,
                  QString* error) override {
        if (!target) return false;
        return paintInto(*target, spec, data, size, dark, error);
    }

    bool paintInto(QPainter& painter, const QJsonObject& spec,
                   const QJsonObject& data, const QSize& size, bool dark,
                   QString* error) {
        auto fail = [error](const QString& message) {
            if (error) *error = message;
            return false;
        };
        if (size.width() < 80 || size.height() < 60)
            return fail(QStringLiteral("ggnative: panel too small"));
        if (!spec.value(QStringLiteral("present")).toBool())
            return fail(QStringLiteral("ggnative: no graph spec"));
        if (data.value(QStringLiteral("kind")).toString() != QLatin1String("dataframe"))
            return fail(QStringLiteral("ggnative: needs a DataFrame"));
        // facet_wrap is composed from ordinary panel renders. facet_grid is
        // rewritten into a wrap over a synthetic row/column key.
        const QJsonObject facetSpec = spec.value(QStringLiteral("facet")).toObject();
        const QString facetType = facetSpec.value(QStringLiteral("type")).toString();
        if (facetType == QLatin1String("wrap")) {
            const QString by = facetSpec.value(QStringLiteral("by")).toString();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            QJsonArray facetValues;
            for (const QJsonValue& entry : sourceColumns) {
                const QJsonObject column = entry.toObject();
                if (column.value(QStringLiteral("name")).toString() == by) {
                    facetValues = column.value(QStringLiteral("values")).toArray();
                    break;
                }
            }
            if (facetValues.isEmpty())
                return fail(QStringLiteral("ggnative: facet column '%1' not found").arg(by));
            QStringList keys;
            QHash<QString, QVector<int>> selections;
            for (int i = 0; i < facetValues.size(); ++i) {
                const QString key = facetValues.at(i).toVariant().toString();
                if (!selections.contains(key)) keys << key;
                selections[key] << i;
            }
            // Share ranges across panels unless the spec set explicit limits
            // or the facet asks for free scales.
            const QString facetScales =
                facetSpec.value(QStringLiteral("scales")).toString().toLower();
            const bool freeX = facetScales == QLatin1String("free") ||
                               facetScales == QLatin1String("free_x");
            const bool freeY = facetScales == QLatin1String("free") ||
                               facetScales == QLatin1String("free_y");
            const QJsonObject sharedAes = spec.value(QStringLiteral("aes")).toObject();
            const QString sharedX = columnName(sharedAes, "x");
            const QString sharedY = columnName(sharedAes, "y");
            const QJsonObject xScale = spec.value(QStringLiteral("xScale")).toObject();
            const QJsonObject yScale = spec.value(QStringLiteral("yScale")).toObject();
            const int sharedXTrans = transKind(xScale);
            const int sharedYTrans = transKind(yScale);
            const bool sharedXDate =
                xScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
            const bool sharedYDate =
                yScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
            double sharedXMin = 0.0, sharedXMax = 0.0;
            double sharedYMin = 0.0, sharedYMax = 0.0;
            bool haveSharedX = false, haveSharedY = false;
            auto sourceValues = [&](const QString& name) {
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == name)
                        return column.value(QStringLiteral("values")).toArray();
                }
                return QJsonArray();
            };
            const QJsonArray sharedXValues = sourceValues(sharedX);
            const QJsonArray sharedYValues = sourceValues(sharedY);
            bool sharedXCategorical = false;
            QStringList sharedCategories;
            if (!sharedXDate) {
                QString sharedXType;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == sharedX)
                        sharedXType =
                            column.value(QStringLiteral("type")).toString().toLower();
                }
                int total = 0, numeric = 0;
                for (const QJsonValue& value : sharedXValues) {
                    double parsed = 0.0;
                    if (value.isNull() || value.isUndefined()) continue;
                    ++total;
                    if (number(value, &parsed)) ++numeric;
                }
                const bool declaredDiscrete = sharedXType == QLatin1String("string") ||
                                              sharedXType == QLatin1String("text") ||
                                              sharedXType == QLatin1String("category") ||
                                              sharedXType == QLatin1String("factor");
                const bool discreteScale =
                    xScale.value(QStringLiteral("type")).toString() ==
                    QLatin1String("discrete");
                sharedXCategorical = discreteScale || declaredDiscrete ||
                                     (total > 0 && numeric * 2 < total);
                if (sharedXCategorical) {
                    QSet<QString> seen;
                    for (const QJsonValue& value : sharedXValues) {
                        const QString key = value.toVariant().toString();
                        if (key.isEmpty() || seen.contains(key)) continue;
                        seen.insert(key);
                        sharedCategories << key;
                    }
                    std::sort(sharedCategories.begin(), sharedCategories.end());
                }
            }
            const QJsonArray sharedYMinValues = sourceValues(columnName(sharedAes, "ymin"));
            const QJsonArray sharedYMaxValues = sourceValues(columnName(sharedAes, "ymax"));
            for (int i = 0; i < sharedXValues.size() && i < sharedYValues.size(); ++i) {
                double x = 0.0, y = 0.0;
                const bool haveX = sharedXDate ? dateDays(sharedXValues.at(i), &x)
                                               : number(sharedXValues.at(i), &x);
                const bool haveY = sharedYDate ? dateDays(sharedYValues.at(i), &y)
                                               : number(sharedYValues.at(i), &y);
                if (!haveX || !haveY) continue;
                if ((sharedXTrans == 1 && x <= 0.0) || (sharedYTrans == 1 && y <= 0.0))
                    continue;
                x = transform(x, sharedXTrans);
                y = transform(y, sharedYTrans);
                if (!haveSharedX) { sharedXMin = sharedXMax = x; haveSharedX = true; }
                else { sharedXMin = std::min(sharedXMin, x); sharedXMax = std::max(sharedXMax, x); }
                if (!haveSharedY) { sharedYMin = sharedYMax = y; haveSharedY = true; }
                else { sharedYMin = std::min(sharedYMin, y); sharedYMax = std::max(sharedYMax, y); }
                double lo = 0.0, hi = 0.0;
                if (i < sharedYMinValues.size() && i < sharedYMaxValues.size() &&
                    number(sharedYMinValues.at(i), &lo) &&
                    number(sharedYMaxValues.at(i), &hi) &&
                    !(sharedYTrans == 1 && (lo <= 0.0 || hi <= 0.0))) {
                    sharedYMin = std::min(sharedYMin, transform(lo, sharedYTrans));
                    sharedYMax = std::max(sharedYMax, transform(hi, sharedYTrans));
                }
            }
            QJsonObject colorScales = spec.value(QStringLiteral("scales")).toObject();
            QString colorKey = QStringLiteral("color");
            QJsonObject sharedColorScale = colorScales.value(colorKey).toObject();
            if (sharedColorScale.isEmpty()) {
                colorKey = QStringLiteral("fill");
                sharedColorScale = colorScales.value(colorKey).toObject();
            }
            const bool sharedColorContinuous =
                sharedColorScale.value(QStringLiteral("type")).toString() ==
                QLatin1String("gradient");
            double sharedColorMin = 0.0, sharedColorMax = 0.0;
            bool haveSharedColor = false;
            if (sharedColorContinuous) {
                const QJsonObject facetAes = spec.value(QStringLiteral("aes")).toObject();
                QString colorName = columnName(facetAes, "color");
                if (colorName.isEmpty()) colorName = columnName(facetAes, "fill");
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() != colorName)
                        continue;
                    for (const QJsonValue& value :
                         column.value(QStringLiteral("values")).toArray()) {
                        double numberValue = 0.0;
                        if (!number(value, &numberValue)) continue;
                        if (!haveSharedColor) {
                            sharedColorMin = sharedColorMax = numberValue;
                            haveSharedColor = true;
                        } else {
                            sharedColorMin = std::min(sharedColorMin, numberValue);
                            sharedColorMax = std::max(sharedColorMax, numberValue);
                        }
                    }
                    break;
                }
            }

            bool sharedBars = false;
            for (const QJsonValue& entry : spec.value(QStringLiteral("layers")).toArray()) {
                const QString geom = entry.toObject().value(QStringLiteral("geom")).toString();
                if (geom == QLatin1String("bar") || geom == QLatin1String("col"))
                    sharedBars = true;
            }
            if (sharedBars && sharedYTrans == 0 && haveSharedY) {
                sharedYMin = std::min(sharedYMin, 0.0);
                sharedYMax = std::max(sharedYMax, 0.0);
            }
            auto sharedPad = [](double* lo, double* hi) {
                double span = *hi - *lo;
                if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
                *lo -= span * 0.05; *hi += span * 0.05;
            };
            if (haveSharedX) sharedPad(&sharedXMin, &sharedXMax);
            if (haveSharedY) sharedPad(&sharedYMin, &sharedYMax);

            int ncol = facetSpec.value(QStringLiteral("ncol")).toInt(0);
            if (ncol <= 0)
                ncol = qMax(1, int(std::ceil(std::sqrt(double(keys.size())))));
            const int nrow = qMax(1, (keys.size() + ncol - 1) / ncol);
            const int gap = 6;
            const int panelWidth = (size.width() - gap * (ncol - 1)) / ncol;
            const int panelHeight = (size.height() - gap * (nrow - 1)) / nrow;
            if (panelWidth < 80 || panelHeight < 60)
                return fail(QStringLiteral("ggnative: facets need a larger panel"));
            for (int index = 0; index < keys.size(); ++index) {
                const QString& key = keys[index];
                const QVector<int>& selected = selections[key];
                QJsonArray columns;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject source = entry.toObject();
                    const QJsonArray values = source.value(QStringLiteral("values")).toArray();
                    QJsonArray projected;
                    for (int row : selected) {
                        if (row >= 0 && row < values.size()) projected.append(values.at(row));
                    }
                    QJsonObject column = source;
                    column[QStringLiteral("values")] = projected;
                    columns.append(column);
                }
                QJsonObject subData{{"kind", "dataframe"}, {"n", selected.size()},
                                    {"columns", columns}};
                QJsonObject subSpec = spec;
                subSpec.remove(QStringLiteral("facet"));
                auto limitJson = [](double value, bool date, int kind) {
                    if (!date) return QJsonValue(untransform(value, kind));
                    return QJsonValue(QDate::fromJulianDay(qRound64(value))
                                          .toString(Qt::ISODate));
                };
                if (haveSharedX && !freeX &&
                    !xScale.contains(QStringLiteral("limits"))) {
                    QJsonObject scale = xScale;
                    scale[QStringLiteral("limits")] = QJsonArray{
                        limitJson(sharedXMin, sharedXDate, sharedXTrans),
                        limitJson(sharedXMax, sharedXDate, sharedXTrans)};
                    subSpec[QStringLiteral("xScale")] = scale;
                }
                if (haveSharedY && !freeY &&
                    !yScale.contains(QStringLiteral("limits"))) {
                    QJsonObject scale = yScale;
                    scale[QStringLiteral("limits")] = QJsonArray{
                        limitJson(sharedYMin, sharedYDate, sharedYTrans),
                        limitJson(sharedYMax, sharedYDate, sharedYTrans)};
                    subSpec[QStringLiteral("yScale")] = scale;
                }
                if (sharedColorContinuous && haveSharedColor &&
                    sharedColorMax > sharedColorMin) {
                    QJsonObject scales = subSpec.value(QStringLiteral("scales")).toObject();
                    QJsonObject scale = scales.value(colorKey).toObject();
                    scale[QStringLiteral("limits")] = QJsonArray{
                        sharedColorMin, sharedColorMax};
                    scales[colorKey] = scale;
                    subSpec[QStringLiteral("scales")] = scales;
                }
                if (sharedXCategorical && !freeX)
                    subSpec[QStringLiteral("xCategories")] =
                        QJsonArray::fromStringList(sharedCategories);
                QJsonObject labs = subSpec.value(QStringLiteral("labs")).toObject();
                labs[QStringLiteral("title")] = by + QStringLiteral(": ") + key;
                labs.remove(QStringLiteral("subtitle"));
                subSpec[QStringLiteral("labs")] = labs;
                const int col = index % ncol;
                const int row = index / ncol;
                painter.save();
                painter.translate(col * (panelWidth + gap),
                                  row * (panelHeight + gap));
                QString panelError;
                const bool panelOk = paintInto(painter, subSpec, subData,
                                               QSize(panelWidth, panelHeight),
                                               dark, &panelError);
                painter.restore();
                if (!panelOk) {
                    if (error) *error = panelError;
                    return false;
                }
            }
            return true;
        }
        if (facetType == QLatin1String("grid")) {
            const QString rowName = facetSpec.value(QStringLiteral("rows")).toString();
            const QString colName = facetSpec.value(QStringLiteral("cols")).toString();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            auto sourceValues = [&](const QString& name) {
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == name)
                        return column.value(QStringLiteral("values")).toArray();
                }
                return QJsonArray();
            };
            const QJsonArray rowValues = sourceValues(rowName);
            const QJsonArray colValues = sourceValues(colName);
            if ((!rowName.isEmpty() && rowValues.isEmpty()) ||
                (!colName.isEmpty() && colValues.isEmpty()) ||
                (rowName.isEmpty() && colName.isEmpty()))
                return fail(QStringLiteral("ggnative: facet_grid columns not found"));
            QStringList rowKeys, colKeys;
            QVector<QString> rowOf, colOf;
            const int rowCount = int(std::max(rowValues.size(), colValues.size()));
            for (int i = 0; i < rowCount; ++i) {
                const QString rowKey = rowName.isEmpty() || i >= rowValues.size()
                    ? QString() : rowValues.at(i).toVariant().toString();
                const QString colKey = colName.isEmpty() || i >= colValues.size()
                    ? QString() : colValues.at(i).toVariant().toString();
                rowOf << rowKey; colOf << colKey;
                if (!rowName.isEmpty() && !rowKeys.contains(rowKey)) rowKeys << rowKey;
                if (!colName.isEmpty() && !colKeys.contains(colKey)) colKeys << colKey;
            }
            if (rowKeys.isEmpty()) rowKeys << QString();
            if (colKeys.isEmpty()) colKeys << QString();

            QStringList orderedKeys;
            QHash<QString, QVector<int>> selections;
            for (const QString& rowKey : rowKeys) {
                for (const QString& colKey : colKeys) {
                    QString label;
                    if (!rowName.isEmpty() && !colName.isEmpty())
                        label = rowKey + QStringLiteral(" / ") + colKey;
                    else if (!rowName.isEmpty()) label = rowKey;
                    else label = colKey;
                    QVector<int> selected;
                    for (int i = 0; i < rowOf.size(); ++i) {
                        if (rowOf[i] != rowKey) continue;
                        if (!colName.isEmpty() && colOf[i] != colKey) continue;
                        selected << i;
                    }
                    if (selected.isEmpty()) continue;
                    orderedKeys << label;
                    selections[label] = selected;
                }
            }
            if (orderedKeys.isEmpty())
                return fail(QStringLiteral("ggnative: facet_grid has no rows"));

            QString keyColumn = rowName.isEmpty() ? colName
                : colName.isEmpty() ? rowName
                : rowName + QStringLiteral(" / ") + colName;
            if (keyColumn.isEmpty()) keyColumn = QStringLiteral("facet");
            while (true) {
                bool collision = false;
                for (const QJsonValue& entry : sourceColumns)
                    if (entry.toObject().value(QStringLiteral("name")).toString() == keyColumn)
                        collision = true;
                if (!collision) break;
                keyColumn += QStringLiteral("_");
            }
            QJsonArray columns;
            QVector<int> order;
            for (const QString& key : orderedKeys)
                order += selections.value(key);
            for (const QJsonValue& entry : sourceColumns) {
                const QJsonObject source = entry.toObject();
                const QJsonArray values = source.value(QStringLiteral("values")).toArray();
                QJsonArray projected;
                for (int index : order)
                    if (index >= 0 && index < values.size())
                        projected.append(values.at(index));
                QJsonObject column = source;
                column[QStringLiteral("values")] = projected;
                columns.append(column);
            }
            QJsonArray keyValues;
            for (const QString& key : orderedKeys)
                for (int i = 0; i < selections.value(key).size(); ++i)
                    keyValues.append(key);
            columns.append(QJsonObject{{"name", keyColumn}, {"type", "string"},
                                       {"values", keyValues}});
            QJsonObject subData{{"kind", "dataframe"}, {"n", order.size()},
                                {"columns", columns}};
            QJsonObject subSpec = spec;
            QJsonObject wrapFacet{
                {QStringLiteral("type"), QStringLiteral("wrap")},
                {QStringLiteral("by"), keyColumn},
                {QStringLiteral("ncol"), colName.isEmpty() ? 1 : colKeys.size()}};
            if (facetSpec.contains(QStringLiteral("scales")))
                wrapFacet[QStringLiteral("scales")] =
                    facetSpec.value(QStringLiteral("scales"));
            subSpec[QStringLiteral("facet")] = wrapFacet;
            return paintInto(painter, subSpec, subData, size, dark, error);
        }
        if (!facetType.isEmpty())
            return fail(QStringLiteral("ggnative: unknown facet type"));

        const QJsonObject aes = spec.value(QStringLiteral("aes")).toObject();
        const QString xName = columnName(aes, "x");
        const QString yName = columnName(aes, "y");
        const QString colorName = columnName(aes, "color").isEmpty()
            ? columnName(aes, "fill") : columnName(aes, "color");
        const QString groupName = columnName(aes, "group");
        const QString sizeName = columnName(aes, "size");
        const QString alphaName = columnName(aes, "alpha");
        const QString shapeName = columnName(aes, "shape");
        const QString angleName = columnName(aes, "angle");
        const QString radiusName = columnName(aes, "radius");
        const QJsonArray columns = data.value(QStringLiteral("columns")).toArray();
        QHash<QString, QJsonArray> values;
        for (const QJsonValue& entry : columns) {
            const QJsonObject column = entry.toObject();
            values.insert(column.value(QStringLiteral("name")).toString(),
                          column.value(QStringLiteral("values")).toArray());
        }
        const QJsonArray yminValues = values.value(columnName(aes, "ymin"));
        const QJsonArray ymaxValues = values.value(columnName(aes, "ymax"));
        const QJsonArray xminValues = values.value(columnName(aes, "xmin"));
        const QJsonArray xmaxValues = values.value(columnName(aes, "xmax"));

        if ((!xName.isEmpty() && !values.contains(xName)) ||
            (!yName.isEmpty() && !values.contains(yName)))
            return fail(QStringLiteral("ggnative: x/y column not found"));
        QJsonArray xValues = values.value(xName);
        if (xValues.isEmpty() && !xminValues.isEmpty())
            xValues = xminValues;
        QJsonArray yValues = yName.isEmpty() ? QJsonArray()
                                             : values.value(yName);
        if (yValues.isEmpty() && !yminValues.isEmpty())
            yValues = yminValues;
        const QJsonArray colorValues = values.value(colorName);
        const QJsonArray sizeValues = values.value(sizeName);
        const QJsonArray alphaValues = values.value(alphaName);
        const QJsonArray shapeValues = values.value(shapeName);
        const QJsonArray angleValues = values.value(angleName);
        const QJsonArray radiusValues = values.value(radiusName);
        const QJsonArray groupValues = values.value(groupName);
        const QString labelName = columnName(aes, "label");
        const QString weightName = columnName(aes, "weight");
        const QJsonArray weightValues = values.value(weightName);
        const QJsonArray xendValues = values.value(columnName(aes, "xend"));
        const QJsonArray yendValues = values.value(columnName(aes, "yend"));
        const QJsonArray labelValues = values.value(columnName(aes, "label"));
        const QJsonObject xScaleSpec = spec.value(QStringLiteral("xScale")).toObject();
        const QJsonObject yScaleSpec = spec.value(QStringLiteral("yScale")).toObject();
        QString xType;
        QString yType;
        for (const QJsonValue& entry : columns) {
            const QJsonObject column = entry.toObject();
            const QString name = column.value(QStringLiteral("name")).toString();
            if (name == xName)
                xType = column.value(QStringLiteral("type")).toString().toLower();
            if (name == yName)
                yType = column.value(QStringLiteral("type")).toString().toLower();
        }
        auto looksLikeDate = [](const QJsonArray& values) {
            int checked = 0;
            int parsed = 0;
            for (const QJsonValue& value : values) {
                if (!value.isString()) continue;
                const QString text = value.toString();
                if (!text.contains(QLatin1Char('-')) &&
                    !text.contains(QLatin1Char('/')))
                    continue;
                ++checked;
                double days = 0.0;
                if (dateDays(value, &days)) ++parsed;
            }
            return checked > 0 && parsed * 2 > checked;
        };
        const bool xDate =
            xScaleSpec.value(QStringLiteral("type")).toString() ==
                QLatin1String("date") ||
            xScaleSpec.value(QStringLiteral("date")).toBool(false) ||
            xType == QLatin1String("date") ||
            ((xType == QLatin1String("string") ||
              xType == QLatin1String("text")) &&
             looksLikeDate(xValues));
        const bool yDate =
            yScaleSpec.value(QStringLiteral("type")).toString() ==
                QLatin1String("date") ||
            yScaleSpec.value(QStringLiteral("date")).toBool(false) ||
            yType == QLatin1String("date") ||
            ((yType == QLatin1String("string") ||
              yType == QLatin1String("text")) &&
             looksLikeDate(yValues));
        bool categoricalX = false;
        if (!xDate) {
            int total = 0, numeric = 0;
            for (const QJsonValue& value : xValues) {
                double parsed = 0.0;
                if (value.isNull() || value.isUndefined()) continue;
                ++total;
                if (number(value, &parsed)) ++numeric;
            }
            const bool declaredDiscrete = xType == QLatin1String("string") ||
                                          xType == QLatin1String("text") ||
                                          xType == QLatin1String("category") ||
                                          xType == QLatin1String("factor");
            const bool discreteScale =
                xScaleSpec.value(QStringLiteral("type")).toString() ==
                QLatin1String("discrete");
            categoricalX = discreteScale || declaredDiscrete ||
                           (total > 0 && numeric * 2 < total);
        }
        QStringList xCategories;
        QHash<QString, int> xCategoryIndex;
        const QJsonArray configuredLimits =
            xScaleSpec.value(QStringLiteral("limits")).toArray();
        const bool xCategoryLimited =
            categoricalX && !configuredLimits.isEmpty();
        if (categoricalX) {
            for (const QJsonValue& value : spec.value(QStringLiteral("xCategories")).toArray()) {
                const QString key = value.toString();
                if (!xCategoryIndex.contains(key)) {
                    xCategoryIndex[key] = xCategories.size();
                    xCategories << key;
                }
            }
        }
        if (xCategoryLimited) {
            xCategories.clear();
            xCategoryIndex.clear();
            for (const QJsonValue& value : configuredLimits) {
                const QString key = value.isString() ? value.toString()
                                                     : value.toVariant().toString();
                if (key.isEmpty() || xCategoryIndex.contains(key)) continue;
                xCategoryIndex[key] = xCategories.size();
                xCategories << key;
            }
        }
        if (categoricalX && xCategories.isEmpty()) {
            QSet<QString> seen;
            auto collect = [&](const QJsonArray& values) {
                for (const QJsonValue& value : values) {
                    if (value.isNull() || value.isUndefined()) continue;
                    const QString key = value.toVariant().toString();
                    if (key.isEmpty() || seen.contains(key)) continue;
                    seen.insert(key);
                    xCategories << key;
                }
            };
            collect(xValues);
            collect(xendValues);
            std::sort(xCategories.begin(), xCategories.end());
            for (int i = 0; i < xCategories.size(); ++i)
                xCategoryIndex[xCategories[i]] = i;
        }
        auto categoryFor = [&](const QJsonValue& value) {
            const QString key = value.toVariant().toString();
            if (!xCategoryIndex.contains(key)) {
                if (xCategoryLimited) return -1;
                xCategoryIndex[key] = xCategories.size();
                xCategories << key;
            }
            return xCategoryIndex.value(key);
        };
        bool categoricalY = false;
        if (!yDate && !yName.isEmpty()) {
            int total = 0, numeric = 0;
            for (const QJsonValue& value : yValues) {
                double parsed = 0.0;
                if (value.isNull() || value.isUndefined()) continue;
                ++total;
                if (number(value, &parsed)) ++numeric;
            }
            const bool declaredDiscrete = yType == QLatin1String("string") ||
                                          yType == QLatin1String("text") ||
                                          yType == QLatin1String("category") ||
                                          yType == QLatin1String("factor");
            const bool discreteScale =
                yScaleSpec.value(QStringLiteral("type")).toString() ==
                QLatin1String("discrete");
            categoricalY = discreteScale || declaredDiscrete ||
                           (total > 0 && numeric * 2 < total);
        }
        QStringList yCategories;
        QHash<QString, int> yCategoryIndex;
        if (categoricalY) {
            QSet<QString> seen;
            auto collect = [&](const QJsonArray& values) {
                for (const QJsonValue& value : values) {
                    if (value.isNull() || value.isUndefined()) continue;
                    const QString key = value.toVariant().toString();
                    if (key.isEmpty() || seen.contains(key)) continue;
                    seen.insert(key);
                    yCategories << key;
                }
            };
            collect(yValues);
            collect(yendValues);
            std::sort(yCategories.begin(), yCategories.end());
            for (int i = 0; i < yCategories.size(); ++i)
                yCategoryIndex[yCategories[i]] = i;
        }
        const QJsonArray yConfiguredLimits =
            yScaleSpec.value(QStringLiteral("limits")).toArray();
        const bool yCategoriesLimited =
            categoricalY && !yConfiguredLimits.isEmpty();
        if (yCategoriesLimited) {
            yCategories.clear();
            yCategoryIndex.clear();
            for (const QJsonValue& value : yConfiguredLimits) {
                const QString key = value.isString() ? value.toString()
                                                     : value.toVariant().toString();
                if (key.isEmpty() || yCategoryIndex.contains(key)) continue;
                yCategoryIndex[key] = yCategories.size();
                yCategories << key;
            }
        }
        auto yCategoryFor = [&](const QJsonValue& value) {
            const QString key = value.toVariant().toString();
            if (!yCategoryIndex.contains(key)) {
                if (yCategoriesLimited) return -1;
                yCategoryIndex[key] = yCategories.size();
                yCategories << key;
            }
            return yCategoryIndex.value(key);
        };
        const int xTransKind = transKind(xScaleSpec);
        const int yTransKind = transKind(yScaleSpec);
        const bool xBinned =
            xScaleSpec.value(QStringLiteral("type")).toString() ==
            QLatin1String("binned");
        const bool yBinned =
            yScaleSpec.value(QStringLiteral("type")).toString() ==
            QLatin1String("binned");
        const bool xReverse =
            xScaleSpec.value(QStringLiteral("reverse")).toBool(false);
        const bool yReverse =
            yScaleSpec.value(QStringLiteral("reverse")).toBool(false);
        if ((xDate && xTransKind == 1) || (yDate && yTransKind == 1))
            return fail(QStringLiteral("ggnative: date axes cannot be logarithmic"));
        if (categoricalX && xTransKind == 1)
            return fail(QStringLiteral("ggnative: categorical x axes cannot be logarithmic"));
        if (categoricalY && yTransKind == 1)
            return fail(QStringLiteral("ggnative: categorical y axes cannot be logarithmic"));
        QJsonObject scale = spec.value(QStringLiteral("scales")).toObject()
                                .value(QStringLiteral("color")).toObject();
        if (scale.isEmpty())
            scale = spec.value(QStringLiteral("scales")).toObject()
                        .value(QStringLiteral("fill")).toObject();
        const bool continuousColor =
            scale.value(QStringLiteral("type")).toString() == QLatin1String("gradient");
        QStringList groups;
        QHash<QString, int> groupIndex;
        QVector<Point> points;
        for (int i = 0; i < xValues.size(); ++i) {
            if (!yValues.isEmpty() && i >= yValues.size()) continue;
            double x = 0.0, y = 0.0;
            if (xDate) {
                if (!dateDays(xValues.at(i), &x)) continue;
            } else if (categoricalX) {
                if (xValues.at(i).isNull() || xValues.at(i).isUndefined())
                    continue;
                const int category = categoryFor(xValues.at(i));
                if (category < 0) continue;
                x = double(category);
            } else if (!number(xValues.at(i), &x)) {
                continue;
            }
            if (yValues.isEmpty()) {
                y = 0.0;
            } else if (yDate) {
                if (!dateDays(yValues.at(i), &y)) continue;
            } else if (categoricalY) {
                if (yValues.at(i).isNull() || yValues.at(i).isUndefined())
                    continue;
                const int category = yCategoryFor(yValues.at(i));
                if (category < 0) continue;
                y = double(category);
            } else if (!number(yValues.at(i), &y)) {
                continue;
            }
            if ((xTransKind == 1 && x <= 0.0) || (yTransKind == 1 && y <= 0.0))
                continue;
            Point point;
            if (!weightValues.isEmpty() && i < weightValues.size()) {
                double weight = 0.0;
                if (number(weightValues.at(i), &weight)) point.weight = weight;
            }
            if (!sizeName.isEmpty() && i < sizeValues.size()) {
                double size = 0.0;
                if (number(sizeValues.at(i), &size)) {
                    point.sizeValue = size;
                    point.hasSize = true;
                }
            }
            if (!alphaName.isEmpty() && i < alphaValues.size()) {
                double alphaValue = 0.0;
                if (number(alphaValues.at(i), &alphaValue)) {
                    point.alphaValue = alphaValue;
                    point.hasAlpha = true;
                }
            }
            if (!angleValues.isEmpty() && !radiusValues.isEmpty() &&
                i < angleValues.size() && i < radiusValues.size()) {
                double angle = 0.0, radius = 0.0;
                if (number(angleValues.at(i), &angle) &&
                    number(radiusValues.at(i), &radius)) {
                    point.xend = point.x + radius * std::cos(angle);
                    point.yend = point.y + radius * std::sin(angle);
                    point.hasEnd = true;
                }
            }
            if (!shapeName.isEmpty() && i < shapeValues.size()) {
                const QString shapeKey =
                    shapeValues.at(i).toVariant().toString();
                if (!shapeKey.isEmpty()) {
                    point.shapeValue = shapeKey;
                    point.hasShape = true;
                }
            }
            point.sourceRow = i;
            point.index = points.size();
            point.x = transform(x, xTransKind);
            point.y = transform(y, yTransKind);
            if (continuousColor) {
                double colorValue = 0.0;
                if (!colorValues.isEmpty() && number(colorValues.at(i), &colorValue)) {
                    point.colorValue = colorValue;
                    point.hasColor = true;
                }
                point.group = 0;
            } else {
                QString key;
                if (!colorValues.isEmpty()) key = colorValues.at(i).toVariant().toString();
                else if (!groupValues.isEmpty()) key = groupValues.at(i).toVariant().toString();
                if (!groupIndex.contains(key)) {
                    groupIndex[key] = groups.size();
                    groups << key;
                }
                point.group = groupIndex.value(key);
            }
            if (i < xendValues.size()) {
                double xend = 0.0;
                bool ok = false;
                if (xDate) {
                    ok = dateDays(xendValues.at(i), &xend);
                } else if (categoricalX) {
                    if (!xendValues.at(i).isNull() &&
                        !xendValues.at(i).isUndefined()) {
                        const int category = categoryFor(xendValues.at(i));
                        if (category >= 0) {
                            xend = double(category);
                            ok = true;
                        }
                    }
                } else {
                    ok = number(xendValues.at(i), &xend);
                }
                if (ok && i < yendValues.size()) {
                    double yend = 0.0;
                    bool yok = false;
                    if (yDate) {
                        yok = dateDays(yendValues.at(i), &yend);
                    } else if (categoricalY) {
                        if (!yendValues.at(i).isNull() &&
                            !yendValues.at(i).isUndefined()) {
                            const int category = yCategoryFor(yendValues.at(i));
                            if (category >= 0) {
                                yend = double(category);
                                yok = true;
                            }
                        }
                    } else {
                        yok = number(yendValues.at(i), &yend);
                    }
                    if (yok) {
                        point.xend = transform(xend, xTransKind);
                        point.yend = transform(yend, yTransKind);
                        point.hasEnd = true;
                    }
                }
            }
            if (!yminValues.isEmpty() && !ymaxValues.isEmpty() &&
                i < yminValues.size() && i < ymaxValues.size()) {
                double lo = 0.0, hi = 0.0;
                if (number(yminValues.at(i), &lo) && number(ymaxValues.at(i), &hi) &&
                    !(yTransKind == 1 && (lo <= 0.0 || hi <= 0.0))) {
                    point.lo = transform(lo, yTransKind);
                    point.hi = transform(hi, yTransKind);
                    point.hasLo = point.hasHi = true;
                }
            }
            if (!xminValues.isEmpty() && !xmaxValues.isEmpty() &&
                i < xminValues.size() && i < xmaxValues.size()) {
                double lo = 0.0, hi = 0.0;
                if (number(xminValues.at(i), &lo) && number(xmaxValues.at(i), &hi) &&
                    !(xTransKind == 1 && (lo <= 0.0 || hi <= 0.0))) {
                    point.xlo = transform(lo, xTransKind);
                    point.xhi = transform(hi, xTransKind);
                    point.hasXRange = true;
                }
            }
            if (!labelValues.isEmpty())
                point.label = labelValues.at(i).toVariant().toString();
            points << point;
        }
        if (points.isEmpty())
            return fail(QStringLiteral("ggnative: no numeric x/y rows"));
        if (!continuousColor && groups.size() > 1) {
            QStringList sorted = groups;
            std::sort(sorted.begin(), sorted.end());
            QHash<QString, int> order;
            for (int i = 0; i < sorted.size(); ++i) order[sorted[i]] = i;
            QVector<int> remap(groups.size());
            for (int i = 0; i < groups.size(); ++i)
                remap[i] = order.value(groups[i], i);
            for (Point& point : points)
                point.group = remap.value(point.group, point.group);
            groups = sorted;
        }
        if (continuousColor)
            groups = QStringList{QString()};
        if (!continuousColor) {
            const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
            if (!limits.isEmpty()) {
                QStringList ordered;
                auto addUnique = [&](const QString& key) {
                    if (!key.isEmpty() && !ordered.contains(key)) ordered << key;
                };
                for (const QJsonValue& value : limits)
                    addUnique(value.isString() ? value.toString()
                                               : value.toVariant().toString());
                for (const QString& group : groups) addUnique(group);
                QHash<int, int> remap;
                for (int i = 0; i < groups.size(); ++i)
                    remap[i] = std::max(0, int(ordered.indexOf(groups[i])));
                for (Point& point : points)
                    point.group = remap.value(point.group, point.group);
                groups = ordered;
            }
        }
        double sizeMinimum = 0.0, sizeMaximum = 1.0;
        bool hasSizeScale = false;
        for (const Point& point : points) {
            if (!point.hasSize) continue;
            if (!hasSizeScale) {
                sizeMinimum = sizeMaximum = point.sizeValue;
                hasSizeScale = true;
            } else {
                sizeMinimum = std::min(sizeMinimum, point.sizeValue);
                sizeMaximum = std::max(sizeMaximum, point.sizeValue);
            }
        }
        double alphaMinimum = 0.0, alphaMaximum = 1.0;
        bool hasAlphaScale = false;
        for (const Point& point : points) {
            if (!point.hasAlpha) continue;
            if (!hasAlphaScale) {
                alphaMinimum = alphaMaximum = point.alphaValue;
                hasAlphaScale = true;
            } else {
                alphaMinimum = std::min(alphaMinimum, point.alphaValue);
                alphaMaximum = std::max(alphaMaximum, point.alphaValue);
            }
        }
        QStringList shapeKeys;
        QStringList shapeLabels;
        QJsonObject shapeScale;
        if (!shapeName.isEmpty()) {
            for (const Point& point : points) {
                if (point.hasShape && !shapeKeys.contains(point.shapeValue))
                    shapeKeys << point.shapeValue;
            }
            std::sort(shapeKeys.begin(), shapeKeys.end());
            shapeScale =
                spec.value(QStringLiteral("scales")).toObject()
                    .value(QStringLiteral("shape")).toObject();
            const QJsonArray limits =
                shapeScale.value(QStringLiteral("limits")).toArray();
            if (!limits.isEmpty()) {
                QStringList ordered;
                for (const QJsonValue& value : limits) {
                    const QString key = value.toVariant().toString();
                    if (!key.isEmpty() && !ordered.contains(key))
                        ordered << key;
                }
                for (const QString& key : shapeKeys)
                    if (!ordered.contains(key)) ordered << key;
                shapeKeys = ordered;
            }
            QHash<QString, int> shapeIndex;
            for (int i = 0; i < shapeKeys.size(); ++i)
                shapeIndex[shapeKeys[i]] = i;
            for (Point& point : points) {
                if (!point.hasShape) continue;
                const int index = shapeIndex.value(point.shapeValue, 0);
                point.shapeCode = kLegendShapes[index % kLegendShapeCount];
                point.hasShapeCode = true;
            }
            shapeLabels = shapeKeys;
            const QJsonArray labels =
                shapeScale.value(QStringLiteral("labels")).toArray();
            if (labels.size() == shapeKeys.size())
                for (int i = 0; i < shapeKeys.size(); ++i)
                    shapeLabels[i] = labels.at(i).toString();
        }
        const bool hasShapeScale = !shapeKeys.isEmpty();
        double colorMinimum = 0.0, colorMaximum = 1.0;
        if (continuousColor) {
            bool first = true;
            for (const Point& point : points) {
                if (!point.hasColor) continue;
                if (first) {
                    colorMinimum = colorMaximum = point.colorValue;
                    first = false;
                } else {
                    colorMinimum = std::min(colorMinimum, point.colorValue);
                    colorMaximum = std::max(colorMaximum, point.colorValue);
                }
            }
            const QJsonArray colorLimits =
                scale.value(QStringLiteral("limits")).toArray();
            if (colorLimits.size() >= 2) {
                const double low = colorLimits.at(0).toDouble();
                const double high = colorLimits.at(1).toDouble();
                if (low != high) {
                    colorMinimum = std::min(low, high);
                    colorMaximum = std::max(low, high);
                }
            }
        }

        QVector<QColor> palette(kPalette, kPalette + kPaletteCount);
        const QString scaleType = scale.value(QStringLiteral("type")).toString();
        if (scaleType == QLatin1String("manual")) {
            QVector<QColor> manual;
            for (const QJsonValue& value : scale.value(QStringLiteral("values")).toArray()) {
                const QColor color(value.toString());
                if (color.isValid()) manual << color;
            }
            if (!manual.isEmpty()) palette = manual;
        } else if (scaleType == QLatin1String("brewer")) {
            palette = namedPalette(scale.value(QStringLiteral("palette")).toString());
        }
        if (palette.isEmpty()) palette << QColor("#4e79a7");
        QVector<QVector<Point>> groupedPoints(qMax(1, groups.size()));
        for (const Point& point : points)
            groupedPoints[point.group < 0 ? 0 : point.group].append(point);
        struct LayerAes {
            bool hasOverride = false;
            QVector<int> groupOf;
            QStringList names;
            QVector<double> colorValues;
            QVector<char> hasColor;
            QVector<QString> labels;
        };
        QVector<LayerAes> layerAes;
        QString firstLayerLegend;
        const QJsonArray layerSpecs = spec.value(QStringLiteral("layers")).toArray();
        for (const QJsonValue& entry : layerSpecs) {
            const QJsonObject layer = entry.toObject();
            const QJsonObject local = layer.value(QStringLiteral("aes")).toObject();
            LayerAes la;
            la.hasOverride = !local.isEmpty();
            if (!la.hasOverride) {
                layerAes << la;
                continue;
            }
            if (firstLayerLegend.isEmpty()) {
                for (const char* key : {"color", "fill", "group"}) {
                    const QString value =
                        local.value(QString::fromLatin1(key)).toString();
                    if (!value.isEmpty()) {
                        firstLayerLegend = value;
                        break;
                    }
                }
            }
            QString layerColor = local.value(QStringLiteral("color")).toString();
            if (layerColor.isEmpty())
                layerColor = local.value(QStringLiteral("fill")).toString();
            if (layerColor.isEmpty()) layerColor = colorName;
            QString layerGroup = local.value(QStringLiteral("group")).toString();
            if (layerGroup.isEmpty()) layerGroup = groupName;
            QString layerLabel = local.value(QStringLiteral("label")).toString();
            if (layerLabel.isEmpty()) layerLabel = labelName;
            const QJsonArray layerColorValues = values.value(layerColor);
            const QJsonArray layerGroupValues = values.value(layerGroup);
            const QJsonArray layerLabelValues = values.value(layerLabel);
            la.groupOf.resize(points.size());
            la.colorValues.resize(points.size());
            la.hasColor.resize(points.size());
            la.labels.resize(points.size());
            bool numericColor = continuousColor && !layerColorValues.isEmpty();
            if (numericColor) {
                for (const QJsonValue& value : layerColorValues) {
                    double parsed = 0.0;
                    if (value.isNull() || value.isUndefined()) continue;
                    if (!number(value, &parsed)) { numericColor = false; break; }
                }
            }
            auto valueAt = [](const QJsonArray& array, int index) {
                return index >= 0 && index < array.size() ? array.at(index)
                                                          : QJsonValue();
            };
            QHash<QString, int> index;
            for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
                const int source = points[pointIndex].sourceRow;
                const QJsonValue colorValue = valueAt(layerColorValues, source);
                if (numericColor && number(colorValue, &la.colorValues[pointIndex]))
                    la.hasColor[pointIndex] = 1;
                QString key;
                if (!la.hasColor[pointIndex]) {
                    if (!layerColorValues.isEmpty())
                        key = colorValue.toVariant().toString();
                    else if (!layerGroupValues.isEmpty())
                        key = valueAt(layerGroupValues, source).toVariant().toString();
                }
                if (!index.contains(key)) {
                    index[key] = la.names.size();
                    la.names << key;
                }
                la.groupOf[pointIndex] = index.value(key);
                if (!layerLabelValues.isEmpty())
                    la.labels[pointIndex] =
                        valueAt(layerLabelValues, source).toVariant().toString();
            }
            if (la.names.size() > 1) {
                QStringList sorted = la.names;
                std::sort(sorted.begin(), sorted.end());
                const QJsonArray limits =
                    scale.value(QStringLiteral("limits")).toArray();
                if (!limits.isEmpty()) {
                    QStringList ordered;
                    auto addUnique = [&](const QString& key) {
                        if (!key.isEmpty() && !ordered.contains(key))
                            ordered << key;
                    };
                    for (const QJsonValue& value : limits)
                        addUnique(value.isString()
                                      ? value.toString()
                                      : value.toVariant().toString());
                    for (const QString& group : sorted) addUnique(group);
                    sorted = ordered;
                }
                QHash<QString, int> order;
                for (int i = 0; i < sorted.size(); ++i) order[sorted[i]] = i;
                QVector<int> remap(la.names.size());
                for (int i = 0; i < la.names.size(); ++i)
                    remap[i] = order.value(la.names[i], i);
                for (int& group : la.groupOf)
                    group = remap.value(group, group);
                la.names = sorted;
            }
            layerAes << la;
        }
        QStringList legendGroups = groups;
        for (const LayerAes& la : layerAes) {
            if (la.hasOverride && la.names.size() > 1) {
                legendGroups = la.names;
                break;
            }
        }
        const QJsonArray colorLabels = scale.value(QStringLiteral("labels")).toArray();
        if (colorLabels.size() == legendGroups.size()) {
            for (int i = 0; i < legendGroups.size(); ++i)
                legendGroups[i] = colorLabels.at(i).toString();
        }
        if (continuousColor) {
            bool first = true;
            double low = 0.0;
            double high = 0.0;
            auto include = [&](double value) {
                if (first) { low = high = value; first = false; }
                else { low = std::min(low, value); high = std::max(high, value); }
            };
            for (const Point& point : points)
                if (point.hasColor) include(point.colorValue);
            for (const LayerAes& la : layerAes)
                for (int i = 0; i < la.hasColor.size(); ++i)
                    if (la.hasColor[i]) include(la.colorValues[i]);
            if (!first) {
                colorMinimum = low;
                colorMaximum = high;
            }
            const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
            if (limits.size() >= 2) {
                const double l = limits.at(0).toDouble();
                const double h = limits.at(1).toDouble();
                if (l != h) {
                    colorMinimum = std::min(l, h);
                    colorMaximum = std::max(l, h);
                }
            }
        }
        auto axisStepFor = [&](bool vertical) {
            QVector<double> values;
            for (const Point& point : points)
                values << (vertical ? point.y : point.x);
            std::sort(values.begin(), values.end());
            double step = 0.0;
            for (int i = 1; i < values.size(); ++i) {
                const double delta = values[i] - values[i - 1];
                if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
            }
            if (!(step > 0.0)) {
                const double span = values.isEmpty()
                    ? 1.0 : values.last() - values.first();
                step = span > 0.0 ? span / 20.0 : 1.0;
            }
            return step;
        };

        double xMin = points.first().x, xMax = xMin;
        double yMin = points.first().y, yMax = yMin;
        bool hasBar = false;
        for (const Point& point : points) {
            xMin = std::min(xMin, point.x); xMax = std::max(xMax, point.x);
            yMin = std::min(yMin, point.y); yMax = std::max(yMax, point.y);
            if (point.hasLo) yMin = std::min(yMin, point.lo);
            if (point.hasHi) yMax = std::max(yMax, point.hi);
            if (point.hasXRange) {
                xMin = std::min(xMin, point.xlo);
                xMax = std::max(xMax, point.xhi);
            }
            if (point.hasEnd) {
                xMin = std::min(xMin, point.xend);
                xMax = std::max(xMax, point.xend);
                yMin = std::min(yMin, point.yend);
                yMax = std::max(yMax, point.yend);
            }
        }
        auto summaryValue = [](const QVector<double>& values,
                               const QString& method, double* value) {
            if (values.isEmpty()) return false;
            const QString stat =
                method.isEmpty() ? QStringLiteral("mean") : method.toLower();
            auto quantile = [&](double p) {
                if (values.isEmpty()) return 0.0;
                const double position = (values.size() - 1) * p;
                const int lower = int(std::floor(position));
                const int upper = int(std::ceil(position));
                return values[lower] +
                       (values[upper] - values[lower]) * (position - lower);
            };
            if (stat == QLatin1String("median") ||
                stat == QLatin1String("q2")) {
                *value = quantile(0.5);
            } else if (stat == QLatin1String("q1")) {
                *value = quantile(0.25);
            } else if (stat == QLatin1String("q3")) {
                *value = quantile(0.75);
            } else if (stat == QLatin1String("sum")) {
                *value = 0.0;
                for (double v : values) *value += v;
            } else if (stat == QLatin1String("min")) {
                *value = values.first();
            } else if (stat == QLatin1String("max")) {
                *value = values.last();
            } else if (stat == QLatin1String("sd") ||
                       stat == QLatin1String("se")) {
                double mean = 0.0;
                for (double v : values) mean += v;
                mean /= values.size();
                double variance = 0.0;
                for (double v : values)
                    variance += (v - mean) * (v - mean);
                variance /= std::max(1, int(values.size()) - 1);
                *value = std::sqrt(variance);
                if (stat == QLatin1String("se"))
                    *value /= std::sqrt(double(values.size()));
            } else {
                *value = 0.0;
                for (double v : values) *value += v;
                *value /= values.size();
            }
            return true;
        };
        auto summaryStats = [&](QVector<double> values, const QString& method,
                                const QString& error,
                                const QString& minMethod,
                                const QString& maxMethod, double* center,
                                double* low, double* high) {
            if (values.isEmpty()) return false;
            std::sort(values.begin(), values.end());
            if (!summaryValue(values, method, center)) return false;
            if (!minMethod.isEmpty() || !maxMethod.isEmpty()) {
                double lo = *center;
                double hi = *center;
                if (!minMethod.isEmpty())
                    summaryValue(values, minMethod, &lo);
                if (!maxMethod.isEmpty())
                    summaryValue(values, maxMethod, &hi);
                *low = std::min(lo, hi);
                *high = std::max(lo, hi);
                return true;
            }
            const QString kind =
                error.isEmpty() ? QStringLiteral("se") : error.toLower();
            if (kind == QLatin1String("none")) {
                *low = *high = *center;
                return true;
            }
            if (kind == QLatin1String("range")) {
                *low = values.first();
                *high = values.last();
                return true;
            }
            double spread = 0.0;
            if (kind == QLatin1String("sd") || kind == QLatin1String("se"))
                summaryValue(values, kind, &spread);
            *low = *center - spread;
            *high = *center + spread;
            return true;
        };
        const QJsonArray layerArray = spec.value(QStringLiteral("layers")).toArray();
        for (int layerIndex = 0; layerIndex < layerArray.size(); ++layerIndex) {
            const QJsonObject layer = layerArray.at(layerIndex).toObject();
            if (layer.value(QStringLiteral("geom")).toString() !=
                QLatin1String("summary"))
                continue;
            const QJsonObject params =
                layer.value(QStringLiteral("params")).toObject();
            const QString method = params.contains(QStringLiteral("fun"))
                ? params.value(QStringLiteral("fun")).toString()
                : params.value(QStringLiteral("method")).toString();
            const QString error = params.value(QStringLiteral("error")).toString();
            const QString minMethod =
                params.value(QStringLiteral("fun.min")).toString();
            const QString maxMethod =
                params.value(QStringLiteral("fun.max")).toString();
            const LayerAes& la = layerAes.value(layerIndex);
            std::map<std::pair<double, int>, QVector<double>> samples;
            for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
                const int group = la.hasOverride && !la.groupOf.isEmpty()
                    ? la.groupOf.value(pointIndex, 0)
                    : (points[pointIndex].group < 0 ? 0
                                                    : points[pointIndex].group);
                samples[{points[pointIndex].x, group}] << points[pointIndex].y;
            }
            for (const auto& entry : samples) {
                double center = 0.0, low = 0.0, high = 0.0;
                if (!summaryStats(entry.second, method, error, minMethod,
                                  maxMethod, &center, &low, &high))
                    continue;
                yMin = std::min(yMin, low);
                yMax = std::max(yMax, high);
            }
        }
        QString barPosition;
        bool hasHistogram = false;
        bool hasDensity = false;
        bool hasTile = false;
        bool hasAreaStack = false;
        bool areaFill = false;
        for (int layerScan = 0; layerScan < layerArray.size(); ++layerScan) {
            const QJsonObject layer = layerArray.at(layerScan).toObject();
            const QString geom = layer.value(QStringLiteral("geom")).toString();
            const QJsonObject scanParams =
                layer.value(QStringLiteral("params")).toObject();
            if ((geom == QLatin1String("bar") || geom == QLatin1String("col")) &&
                (scanParams.value(QStringLiteral("stat")).toString() ==
                     QLatin1String("count") ||
                 yName.isEmpty())) {
                const LayerAes& la = layerAes.value(layerScan);
                std::map<std::pair<double, int>, double> counts;
                for (int pointIndex = 0; pointIndex < points.size();
                     ++pointIndex) {
                    const int group = la.hasOverride && !la.groupOf.isEmpty()
                        ? la.groupOf.value(pointIndex, 0)
                        : (points[pointIndex].group < 0
                               ? 0 : points[pointIndex].group);
                    counts[{points[pointIndex].x, group}] +=
                        points[pointIndex].weight;
                }
                QString position =
                    scanParams.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = groups.size() > 1 ? QStringLiteral("stack")
                                                 : QStringLiteral("identity");
                yMin = std::min(yMin, 0.0);
                if (position == QLatin1String("fill")) {
                    yMax = std::max(yMax, 1.0);
                } else {
                    QHash<double, double> totals;
                    for (const auto& count : counts) {
                        yMax = std::max(yMax, count.second);
                        totals[count.first.first] += count.second;
                    }
                    if (position == QLatin1String("stack"))
                        for (double total : totals)
                            yMax = std::max(yMax, total);
                }
            }
            if (geom == QLatin1String("histogram") ||
                geom == QLatin1String("freqpoly"))
                hasHistogram = true;
            if (geom == QLatin1String("density")) hasDensity = true;
            if (geom == QLatin1String("ecdf")) {
                yMin = std::min(yMin, 0.0);
                yMax = std::max(yMax, 1.0);
            }
            if (geom == QLatin1String("tile")) hasTile = true;
            if (geom == QLatin1String("area")) {
                const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
                QString position = params.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = groups.size() > 1 ? QStringLiteral("stack")
                                                 : QStringLiteral("identity");
                if (yTransKind == 0 &&
                    (position == QLatin1String("stack") ||
                     position == QLatin1String("fill"))) {
                    hasAreaStack = true;
                    areaFill = position == QLatin1String("fill");
                }
            }
            if (geom == QLatin1String("bar") || geom == QLatin1String("col")) {
                hasBar = true;
                barPosition = layer.value(QStringLiteral("params")).toObject()
                                  .value(QStringLiteral("position")).toString();
            }
            if (geom == QLatin1String("abline")) {
                const QJsonObject params =
                    layer.value(QStringLiteral("params")).toObject();
                const double slope =
                    params.value(QStringLiteral("slope")).toDouble(1.0);
                const double intercept =
                    params.value(QStringLiteral("intercept")).toDouble(0.0);
                for (int i = 0; i <= 32; ++i) {
                    const double xValue = xMin + (xMax - xMin) * i / 32.0;
                    const double dataX = untransform(xValue, xTransKind);
                    const double dataY = intercept + slope * dataX;
                    if (yTransKind == 1 && dataY <= 0.0) continue;
                    const double yValue = transform(dataY, yTransKind);
                    yMin = std::min(yMin, yValue);
                    yMax = std::max(yMax, yValue);
                }
            }
            if (geom == QLatin1String("hline") || geom == QLatin1String("vline")) {
                const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
                if (geom == QLatin1String("hline")) {
                    const double value = transform(
                        params.value(QStringLiteral("yintercept")).toDouble(), yTransKind);
                    yMin = std::min(yMin, value); yMax = std::max(yMax, value);
                } else {
                    const double value = transform(
                        params.value(QStringLiteral("xintercept")).toDouble(), xTransKind);
                    xMin = std::min(xMin, value); xMax = std::max(xMax, value);
                }
            }
        }
        if (hasTile) {
            if (!categoricalX) {
                const double half = axisStepFor(false) * 0.45;
                xMin -= half;
                xMax += half;
            }
            if (!categoricalY) {
                const double half = axisStepFor(true) * 0.45;
                yMin -= half;
                yMax += half;
            }
        }
        if (hasAreaStack) {
            QHash<double, double> positive;
            QHash<double, double> negative;
            for (const Point& point : points) {
                if (point.y >= 0.0) positive[point.x] += point.y;
                else negative[point.x] += -point.y;
            }
            if (areaFill) {
                yMin = negative.isEmpty() ? 0.0 : -1.0;
                yMax = 1.0;
            } else {
                yMin = std::min(yMin, 0.0);
                for (double value : positive) yMax = std::max(yMax, value);
                for (double value : negative) yMin = std::min(yMin, -value);
            }
        }
        if (hasBar) {
            if (barPosition.isEmpty())
                barPosition = groups.size() > 1 ? QStringLiteral("stack")
                                                : QStringLiteral("identity");
            if (yTransKind == 0 && groups.size() > 1 &&
                (barPosition == QLatin1String("stack") ||
                 barPosition == QLatin1String("fill"))) {
                if (barPosition == QLatin1String("fill")) {
                    bool negative = false;
                    bool onlyBars = true;
                    for (const Point& point : points)
                        if (point.y < 0.0) negative = true;
                    for (const QJsonValue& entry : layerArray) {
                        const QString geom = entry.toObject()
                                                 .value(QStringLiteral("geom"))
                                                 .toString();
                        if (geom != QLatin1String("bar") &&
                            geom != QLatin1String("col"))
                            onlyBars = false;
                    }
                    if (onlyBars) {
                        yMin = negative ? -1.0 : 0.0;
                        yMax = 1.0;
                    } else {
                        yMin = std::min(yMin, 0.0);
                        yMax = std::max(yMax, 1.0);
                        if (negative) yMin = std::min(yMin, -1.0);
                    }
                } else {
                    QHash<double, double> positive;
                    QHash<double, double> negative;
                    for (const Point& point : points) {
                        if (point.y >= 0.0) positive[point.x] += point.y;
                        else negative[point.x] += -point.y;
                    }
                    for (double value : positive)
                        yMax = std::max(yMax, value);
                    for (double value : negative)
                        yMin = std::min(yMin, -value);
                }
            }
        }
        if (hasBar && yTransKind == 0) {
            yMin = std::min(yMin, 0.0);
            yMax = std::max(yMax, 0.0);
        }
        const double dataXMin = xMin;
        const double dataXMax = xMax;
        auto histogramFor = [&](const QVector<Point>& source,
                                const QJsonObject& params,
                                QVector<double>* edges,
                                QVector<double>* counts) {
            const double low = dataXMin;
            const double high = dataXMax;
            int bins = params.value(QStringLiteral("bins")).toInt(30);
            if (bins < 1) bins = 30;
            double binwidth = params.value(QStringLiteral("binwidth")).toDouble(0.0);
            if (!(binwidth > 0.0))
                binwidth = high > low ? (high - low) / bins : 1.0;
            if (!(binwidth > 0.0)) binwidth = 1.0;
            double start = low;
            if (params.contains(QStringLiteral("boundary"))) {
                const double boundary =
                    params.value(QStringLiteral("boundary")).toDouble();
                start = boundary +
                        std::floor((low - boundary) / binwidth) * binwidth;
            } else if (params.contains(QStringLiteral("center"))) {
                const double boundary =
                    params.value(QStringLiteral("center")).toDouble() -
                    binwidth / 2.0;
                start = boundary +
                        std::floor((low - boundary) / binwidth) * binwidth;
            }
            int count = int(std::ceil((high - start) / binwidth));
            if (count < 1) count = 1;
            count = std::min(count, 10000);
            edges->resize(count + 1);
            counts->fill(0.0, count);
            for (int i = 0; i <= count; ++i)
                (*edges)[i] = start + i * binwidth;
            const bool rightClosed =
                params.value(QStringLiteral("closed")).toString().toLower() ==
                QLatin1String("right");
            for (const Point& point : source) {
                const double position = (point.x - start) / binwidth;
                int index = rightClosed
                    ? int(std::ceil(position)) - 1
                    : int(std::floor(position));
                index = std::clamp(index, 0, count - 1);
                (*counts)[index] += point.weight;
            }
        };
        auto densityFor = [&](const QVector<Point>& source,
                              const QJsonObject& params,
                              QVector<double>* curveX,
                              QVector<double>* curveY) {
            if (source.size() < 2) return;
            QVector<double> values;
            values.reserve(source.size());
            for (const Point& point : source) values << point.x;
            std::sort(values.begin(), values.end());
            double sum = 0.0;
            for (double value : values) sum += value;
            const double mean = sum / values.size();
            double variance = 0.0;
            for (double value : values)
                variance += (value - mean) * (value - mean);
            variance /= std::max(1, int(values.size()) - 1);
            double bandwidth = 1.06 * std::sqrt(variance) *
                               std::pow(double(values.size()), -0.2);
            if (!(bandwidth > 0.0))
                bandwidth = std::max(1e-9, (values.last() - values.first()) / 5.0);
            bandwidth *= std::clamp(
                params.value(QStringLiteral("adjust")).toDouble(1.0), 0.05, 10.0);
            const int steps = 128;
            curveX->resize(steps + 1);
            curveY->resize(steps + 1);
            for (int i = 0; i <= steps; ++i) {
                const double x = xMin + (xMax - xMin) * i / steps;
                double total = 0.0;
                for (double value : values) {
                    const double z = (x - value) / bandwidth;
                    total += std::exp(-0.5 * z * z);
                }
                (*curveX)[i] = x;
                (*curveY)[i] = total /
                    (values.size() * bandwidth * 2.50662827463);
            }
        };
        if ((hasHistogram || hasDensity) && categoricalX)
            return fail(QStringLiteral(
                "ggnative: histogram/density need a continuous x axis"));
        if (categoricalX) {
            xMin = -0.5;
            xMax = std::max(0.5, double(xCategories.size()) - 0.5);
        }
        if (categoricalY) {
            yMin = -0.5;
            yMax = std::max(0.5, double(yCategories.size()) - 0.5);
        }
        const bool xLimited = categoricalX
            ? false
            : (xDate ? dateLimitsFor(xScaleSpec, &xMin, &xMax)
                     : limitsFor(xScaleSpec, xTransKind, &xMin, &xMax));
        const bool yLimited = categoricalY
            ? false
            : (yDate ? dateLimitsFor(yScaleSpec, &yMin, &yMax)
                     : limitsFor(yScaleSpec, yTransKind, &yMin, &yMax));
        auto pad = [](double* lo, double* hi, bool limited) {
            if (limited) return;
            double span = *hi - *lo;
            if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
            *lo -= span * 0.05; *hi += span * 0.05;
        };
        if (!categoricalX) pad(&xMin, &xMax, xLimited);
        if (hasHistogram) {
            yMin = std::min(yMin, 0.0);
            for (const QJsonValue& entry : layerArray) {
                const QJsonObject layer = entry.toObject();
                const QString geomName =
                    layer.value(QStringLiteral("geom")).toString();
                if (geomName != QLatin1String("histogram") &&
                    geomName != QLatin1String("freqpoly"))
                    continue;
                const QJsonObject params =
                    layer.value(QStringLiteral("params")).toObject();
                QString position = params.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = (geomName == QLatin1String("histogram") &&
                                groups.size() > 1)
                        ? QStringLiteral("stack") : QStringLiteral("identity");
                QVector<double> edges;
                QVector<QVector<double>> countsByGroup(groupedPoints.size());
                for (int group = 0; group < groupedPoints.size(); ++group)
                    histogramFor(groupedPoints[group], params, &edges,
                                  &countsByGroup[group]);
                if (position == QLatin1String("stack") &&
                    groups.size() > 1) {
                    for (int bin = 0; bin < edges.size() - 1; ++bin) {
                        double total = 0.0;
                        for (const QVector<double>& counts : countsByGroup)
                            total += counts.value(bin, 0.0);
                        yMax = std::max(yMax, total);
                    }
                } else if (position == QLatin1String("fill")) {
                    yMax = std::max(yMax, 1.0);
                } else {
                    for (const QVector<double>& counts : countsByGroup)
                        for (double count : counts)
                            yMax = std::max(yMax, count);
                }
            }
        }
        if (hasDensity) {
            yMin = std::min(yMin, 0.0);
            for (const QJsonValue& entry : layerArray) {
                const QJsonObject layer = entry.toObject();
                if (layer.value(QStringLiteral("geom")).toString() !=
                    QLatin1String("density"))
                    continue;
                const QJsonObject params =
                    layer.value(QStringLiteral("params")).toObject();
                const QString position =
                    params.value(QStringLiteral("position")).toString();
                const bool stack = position == QLatin1String("stack") ||
                                   position == QLatin1String("fill");
                const bool fill = position == QLatin1String("fill");
                QVector<double> totals;
                for (const QVector<Point>& group : groupedPoints) {
                    QVector<double> curveX;
                    QVector<double> curveY;
                    densityFor(group, params, &curveX, &curveY);
                    if (stack) {
                        if (totals.size() < curveY.size())
                            totals.resize(curveY.size());
                        for (int i = 0; i < curveY.size(); ++i)
                            totals[i] += curveY[i];
                    } else {
                        for (double value : curveY)
                            yMax = std::max(yMax, value);
                    }
                }
                if (fill) {
                    yMax = std::max(yMax, 1.0);
                } else if (stack) {
                    for (double value : totals)
                        yMax = std::max(yMax, value);
                }
            }
        }
        if (!categoricalY) pad(&yMin, &yMax, yLimited);
        auto applyCoordLimit = [&](const QJsonArray& limits, bool horizontal) {
            if (limits.size() < 2) return;
            if (horizontal ? categoricalX : categoricalY) {
                const QStringList& categories =
                    horizontal ? xCategories : yCategories;
                const int lowIndex = categories.indexOf(
                    limits.at(0).toVariant().toString());
                const int highIndex = categories.indexOf(
                    limits.at(1).toVariant().toString());
                if (lowIndex < 0 || highIndex < 0) return;
                const int low = std::min(lowIndex, highIndex);
                const int high = std::max(lowIndex, highIndex);
                if (horizontal) { xMin = low - 0.5; xMax = high + 0.5; }
                else { yMin = low - 0.5; yMax = high + 0.5; }
                return;
            }
            const bool date = horizontal ? xDate : yDate;
            const int kind = horizontal ? xTransKind : yTransKind;
            double low = 0.0;
            double high = 0.0;
            if (date) {
                if (!dateDays(limits.at(0), &low) ||
                    !dateDays(limits.at(1), &high))
                    return;
            } else {
                if (!number(limits.at(0), &low) ||
                    !number(limits.at(1), &high))
                    return;
                if (kind == 1 && (low <= 0.0 || high <= 0.0)) return;
                low = transform(low, kind);
                high = transform(high, kind);
            }
            const double lo = std::min(low, high);
            const double hi = std::max(low, high);
            if (!(hi > lo)) return;
            if (horizontal) { xMin = lo; xMax = hi; }
            else { yMin = lo; yMax = hi; }
        };
        applyCoordLimit(spec.value(QStringLiteral("xlim")).toArray(), true);
        applyCoordLimit(spec.value(QStringLiteral("ylim")).toArray(), false);

        struct BinGrid {
            int nx = 0;
            int ny = 0;
            double wx = 1.0;
            double wy = 1.0;
            QHash<qint64, double> counts;
        };
        struct HexGrid {
            double radius = 1.0;
            QHash<qint64, double> counts;
        };
        QVector<BinGrid> binGrids(layerSpecs.size());
        QVector<HexGrid> hexGrids(layerSpecs.size());
        double binCountMinimum = 0.0;
        double binCountMaximum = 0.0;
        bool haveBinCount = false;
        bool hasBin2d = false;
        auto accountCounts = [&](const QHash<qint64, double>& counts) {
            for (auto it = counts.constBegin(); it != counts.constEnd(); ++it) {
                if (!(it.value() > 0.0)) continue;
                if (!haveBinCount) {
                    binCountMinimum = binCountMaximum = it.value();
                    haveBinCount = true;
                } else {
                    binCountMinimum = std::min(binCountMinimum, it.value());
                    binCountMaximum = std::max(binCountMaximum, it.value());
                }
            }
        };
        for (int layerIndex = 0; layerIndex < layerSpecs.size(); ++layerIndex) {
            const QJsonObject layer = layerSpecs.at(layerIndex).toObject();
            const QString geom =
                layer.value(QStringLiteral("geom")).toString();
            if (geom != QLatin1String("bin2d") &&
                geom != QLatin1String("hex"))
                continue;
            hasBin2d = true;
            if (categoricalX || categoricalY)
                return fail(QStringLiteral(
                    "ggnative: geom_bin2d/geom_hex need continuous axes"));
            const QJsonObject params =
                layer.value(QStringLiteral("params")).toObject();
            if (geom == QLatin1String("hex")) {
                HexGrid grid;
                const int bins = std::clamp(
                    params.value(QStringLiteral("bins")).toInt(30), 2, 200);
                const double spanX = xMax - xMin;
                grid.radius = spanX > 0.0
                    ? spanX / (1.5 * (bins - 1))
                    : std::max(1e-9, (yMax - yMin) / (1.5 * (bins - 1)));
                if (!(grid.radius > 0.0)) grid.radius = 1e-9;
                const double dx = 1.5 * grid.radius;
                const double dy = std::sqrt(3.0) * grid.radius;
                for (const Point& point : points) {
                    const int cx =
                        int(std::round((point.x - xMin) / dx));
                    const double offset =
                        (std::abs(cx) % 2) != 0 ? 0.5 : 0.0;
                    const int cy = int(std::round(
                        (point.y - yMin) / dy - offset));
                    const qint64 key =
                        qint64(cy + 50000) * 100000 + (cx + 50000);
                    grid.counts[key] += point.weight;
                }
                accountCounts(grid.counts);
                hexGrids[layerIndex] = grid;
                continue;
            }
            int nx = params.value(QStringLiteral("bins")).toInt(30);
            int ny = nx;
            const QJsonArray widths =
                params.value(QStringLiteral("binwidth")).toArray();
            BinGrid grid;
            if (widths.size() >= 2) {
                grid.wx = std::max(1e-12, widths.at(0).toDouble());
                grid.wy = std::max(1e-12, widths.at(1).toDouble());
                nx = int(std::ceil((xMax - xMin) / grid.wx));
                ny = int(std::ceil((yMax - yMin) / grid.wy));
            } else {
                nx = std::clamp(nx, 1, 500);
                ny = std::clamp(ny, 1, 500);
                grid.wx = (xMax - xMin) / nx;
                grid.wy = (yMax - yMin) / ny;
            }
            nx = std::clamp(nx, 1, 500);
            ny = std::clamp(ny, 1, 500);
            if (!(grid.wx > 0.0)) grid.wx = (xMax - xMin) / nx;
            if (!(grid.wy > 0.0)) grid.wy = (yMax - yMin) / ny;
            grid.nx = nx;
            grid.ny = ny;
            for (const Point& point : points) {
                const int ix = std::clamp(
                    int((point.x - xMin) / grid.wx), 0, nx - 1);
                const int iy = std::clamp(
                    int((point.y - yMin) / grid.wy), 0, ny - 1);
                grid.counts[qint64(iy) * 100000 + ix] += point.weight;
            }
            accountCounts(grid.counts);
            binGrids[layerIndex] = grid;
        }

        QJsonObject binColorScale{
            {QStringLiteral("low"), QStringLiteral("#440154")},
            {QStringLiteral("mid"), QStringLiteral("#21918c")},
            {QStringLiteral("high"), QStringLiteral("#fde725")}};
        const QJsonObject declaredScales =
            spec.value(QStringLiteral("scales")).toObject();
        QJsonObject binSpec =
            declaredScales.value(QStringLiteral("fill")).toObject();
        if (binSpec.isEmpty())
            binSpec = declaredScales.value(QStringLiteral("color")).toObject();
        if (!binSpec.isEmpty())
            binColorScale = binSpec;

        const QString themeName =
            spec.value(QStringLiteral("theme")).toString().toLower();
        const bool grayTheme =
            themeName == QLatin1String("gray") ||
            themeName == QLatin1String("grey");
        const bool lightTheme = themeName == QLatin1String("light");
        const bool voidTheme = themeName == QLatin1String("void");
        const QJsonObject themeLabs =
            spec.value(QStringLiteral("labs")).toObject();
        bool showGrid =
            themeName != QLatin1String("classic") && !voidTheme;
        const QJsonValue gridSetting =
            themeLabs.value(QStringLiteral("panelGrid"));
        if (gridSetting.isBool())
            showGrid = gridSetting.toBool();
        else if (gridSetting.isString()) {
            const QString value = gridSetting.toString().toLower();
            showGrid = value != QLatin1String("none") &&
                       value != QLatin1String("blank") &&
                       value != QLatin1String("false");
        }
        const bool showAxes = !voidTheme;
        bool showAxisLine = showAxes;
        const QJsonValue lineSetting =
            themeLabs.value(QStringLiteral("axisLine"));
        if (lineSetting.isBool())
            showAxisLine = lineSetting.toBool();
        else if (lineSetting.isString()) {
            const QString value = lineSetting.toString().toLower();
            showAxisLine = value != QLatin1String("none") &&
                           value != QLatin1String("blank") &&
                           value != QLatin1String("false");
        }
        const bool panelBorder =
            themeLabs.value(QStringLiteral("panelBorder")).toBool(false);
        const bool surfaceDark = dark && !grayTheme && !lightTheme;
        painter.fillRect(QRectF(0, 0, size.width(), size.height()),
                         surfaceDark ? QColor("#1e1e1e") : QColor("#ffffff"));
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor ink = surfaceDark ? QColor("#d4d4d4")
            : ((grayTheme || lightTheme) ? QColor("#333333")
                                         : QColor("#222222"));
        QColor grid = surfaceDark ? QColor(255, 255, 255, 30)
            : (grayTheme ? QColor(255, 255, 255, 235)
                         : QColor(0, 0, 0, lightTheme ? 28 : 24));
        if (!showGrid) grid.setAlpha(0);
        const QColor tickInk = showAxes ? ink : QColor(0, 0, 0, 0);
        QFont font = painter.font();
        font.setPointSize(int(spec.value(QStringLiteral("baseSize")).toInt(11)));
        painter.setFont(font);
        const QFontMetrics metrics(font);

        const QJsonObject labs = spec.value(QStringLiteral("labs")).toObject();
        const QString title = labs.value(QStringLiteral("title")).toString();
        const QString subtitle = labs.value(QStringLiteral("subtitle")).toString();
        const QString caption = labs.value(QStringLiteral("caption")).toString();
        const QString tag = labs.value(QStringLiteral("tag")).toString();
        QString xLabel = labs.value(QStringLiteral("x")).toString();
        if (xLabel.isEmpty()) {
            xLabel = xScaleSpec.value(QStringLiteral("title")).toString();
            if (xLabel.isEmpty())
                xLabel = xScaleSpec.value(QStringLiteral("name")).toString();
            if (xLabel.isEmpty()) xLabel = xName;
        }
        QString yLabel = labs.value(QStringLiteral("y")).toString();
        if (yLabel.isEmpty()) {
            yLabel = yScaleSpec.value(QStringLiteral("title")).toString();
            if (yLabel.isEmpty())
                yLabel = yScaleSpec.value(QStringLiteral("name")).toString();
            if (yLabel.isEmpty()) yLabel = yName;
        }
        const QString coordKind = spec.value(QStringLiteral("coord")).toString();
        const bool flip = coordKind == QLatin1String("flip");
        const bool fixedAspect = coordKind == QLatin1String("fixed");
        QString legendTitle = labs.value(QStringLiteral("color")).toString();
        if (legendTitle.isEmpty())
            legendTitle = labs.value(QStringLiteral("fill")).toString();
        if (legendTitle.isEmpty())
            legendTitle = scale.value(QStringLiteral("title")).toString();
        if (legendTitle.isEmpty())
            legendTitle = scale.value(QStringLiteral("name")).toString();
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "color");
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "fill");
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "group");
        if (legendTitle.isEmpty()) legendTitle = firstLayerLegend;
        const int axisTextSize =
            labs.value(QStringLiteral("axisTextSize")).toInt(0);
        const int axisTextAngle =
            labs.value(QStringLiteral("axisTextAngle")).toInt(0);
        const int legendTitleSize =
            labs.value(QStringLiteral("legendTitleSize")).toInt(0);
        const int plotTitleSize =
            labs.value(QStringLiteral("titleSize")).toInt(0);
        const bool hasHeaderLine = !title.isEmpty() || !tag.isEmpty();
        const int topBase = 10 +
                            (hasHeaderLine ? metrics.height() + 7 : 0) +
                            (subtitle.isEmpty() ? 0 : metrics.height() + 2) +
                            (tag.isEmpty() ? 0 : 4);
        int left = 58 + metrics.height();
        if (flip && categoricalX) {
            int labelWidth = 0;
            for (const QString& category : xCategories)
                labelWidth = std::max(labelWidth,
                                      metrics.horizontalAdvance(category));
            left = std::max(left, labelWidth + 16);
        }
        if (!flip && categoricalY) {
            int labelWidth = 0;
            for (const QString& category : yCategories)
                labelWidth = std::max(labelWidth,
                                      metrics.horizontalAdvance(category));
            left = std::max(left, labelWidth + 16);
        }
        const QString legendPosition =
            labs.value(QStringLiteral("legendPosition")).toString();
        const bool showLegend = legendPosition != QLatin1String("none");
        const bool hasColorLegend =
            continuousColor || legendGroups.size() > 1;
        const bool hasSizeLegend =
            showLegend && hasSizeScale && !sizeName.isEmpty();
        const bool hasAlphaLegend =
            showLegend && hasAlphaScale && !alphaName.isEmpty();
        const bool hasShapeLegend =
            showLegend && hasShapeScale && !shapeName.isEmpty();
        const bool hasCountLegend =
            showLegend && hasBin2d && haveBinCount;
        const bool hasLegendContent =
            showLegend && (hasColorLegend || hasSizeLegend ||
                           hasAlphaLegend || hasShapeLegend || hasCountLegend);
        const bool legendBottom =
            hasLegendContent && legendPosition == QLatin1String("bottom");
        const bool legendTop =
            hasLegendContent && legendPosition == QLatin1String("top");
        const bool legendLeft =
            hasLegendContent && legendPosition == QLatin1String("left");
        const bool horizontalLegend = legendBottom || legendTop;
        const int legendGap = std::clamp(
            labs.value(QStringLiteral("legendSpacing")).toInt(8), 0, 40);
        const int legendPanel = qMin(140, size.width() / 3);
        int right = 12;
        int legendColumns = 1;
        int legendRows = 0;
        int legendEntryWidth = 0;
        if (hasColorLegend && !continuousColor) {
            const int count = std::min(8, int(legendGroups.size()));
            for (int i = 0; i < count; ++i)
                legendEntryWidth = std::max(
                    legendEntryWidth,
                    metrics.horizontalAdvance(legendGroups[i]) + 18);
            if (horizontalLegend) {
                const int available = size.width() - left - right;
                legendColumns =
                    std::max(1, available / std::max(1, legendEntryWidth));
                legendRows = (count + legendColumns - 1) / legendColumns;
            }
        }
        if (hasLegendContent) {
            if (!horizontalLegend && !legendLeft) right = legendPanel;
            if (legendLeft) left += legendPanel;
        }
        const bool hasSecondaryY =
            yScaleSpec.contains(QStringLiteral("secAxis")) &&
            yScaleSpec.value(QStringLiteral("secAxis")).toDouble() != 0.0;
        const bool hasSecondaryX =
            xScaleSpec.contains(QStringLiteral("secAxis")) &&
            xScaleSpec.value(QStringLiteral("secAxis")).toDouble() != 0.0;
        const bool secondaryRight =
            (hasSecondaryY && !flip) || (hasSecondaryX && flip);
        const bool secondaryTop =
            (hasSecondaryY && flip) || (hasSecondaryX && !flip);
        const int secondarySpace = secondaryRight ? 72 : 0;
        if (secondaryRight) right += secondarySpace;
        const QString secondaryTopTitle = hasSecondaryX && !flip
            ? xScaleSpec.value(QStringLiteral("secTitle")).toString()
            : (hasSecondaryY && flip
                   ? yScaleSpec.value(QStringLiteral("secTitle")).toString()
                   : QString());
        const int secondaryTopSpace = secondaryTop
            ? (metrics.height() + 6 +
               (secondaryTopTitle.isEmpty() ? 0 : metrics.height() + 4))
            : 0;
        double sizeLegendMax = 8.0;
        for (const QJsonValue& entry :
             spec.value(QStringLiteral("layers")).toArray()) {
            const QJsonObject layer = entry.toObject();
            const QString geom =
                layer.value(QStringLiteral("geom")).toString();
            if (geom != QLatin1String("point") &&
                geom != QLatin1String("jitter"))
                continue;
            const double configured = layer.value(QStringLiteral("params"))
                                          .toObject()
                                          .value(QStringLiteral("size"))
                                          .toDouble(0.0);
            if (configured > 0.0)
                sizeLegendMax = std::max(sizeLegendMax, configured);
        }
        QString sizeLegendTitle = labs.value(QStringLiteral("size")).toString();
        if (sizeLegendTitle.isEmpty()) sizeLegendTitle = sizeName;
        QString alphaLegendTitle =
            labs.value(QStringLiteral("alpha")).toString();
        if (alphaLegendTitle.isEmpty()) alphaLegendTitle = alphaName;
        QString shapeLegendTitle =
            labs.value(QStringLiteral("shape")).toString();
        if (shapeLegendTitle.isEmpty()) shapeLegendTitle = shapeName;
        QString countLegendTitle =
            labs.value(QStringLiteral("count")).toString();
        if (countLegendTitle.isEmpty())
            countLegendTitle = QStringLiteral("Count");
        int shapeColumns = 1;
        int shapeRows = 0;
        int shapeEntryWidth = 0;
        if (hasShapeLegend) {
            const int count = std::min(8, int(shapeLabels.size()));
            for (int i = 0; i < count; ++i)
                shapeEntryWidth = std::max(
                    shapeEntryWidth,
                    metrics.horizontalAdvance(shapeLabels[i]) + 22);
            if (horizontalLegend) {
                const int available = size.width() - left - right;
                shapeColumns =
                    std::max(1, available / std::max(1, shapeEntryWidth));
                shapeRows = (count + shapeColumns - 1) / shapeColumns;
            }
        }
        const int legendTitleHeight =
            (hasColorLegend && !legendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int colorContentHeight = !hasColorLegend
            ? 0
            : (continuousColor
                   ? 10 + metrics.height() + 8
                   : (horizontalLegend
                          ? legendRows * (metrics.height() + 3) + 6
                          : std::min(8, int(legendGroups.size())) *
                                    (metrics.height() + 3) + 6));
        const int colorBlockHeight =
            hasColorLegend ? legendTitleHeight + colorContentHeight : 0;
        const int sizeTitleHeight =
            (hasSizeLegend && !sizeLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int sizeContentHeight = !hasSizeLegend
            ? 0
            : (horizontalLegend ? metrics.height() + 6
                                : 3 * (metrics.height() + 3) + 6);
        const int sizeBlockHeight =
            hasSizeLegend ? sizeTitleHeight + sizeContentHeight : 0;
        const int alphaTitleHeight =
            (hasAlphaLegend && !alphaLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int alphaContentHeight = !hasAlphaLegend
            ? 0
            : (horizontalLegend ? metrics.height() + 6
                                : 3 * (metrics.height() + 3) + 6);
        const int alphaBlockHeight =
            hasAlphaLegend ? alphaTitleHeight + alphaContentHeight : 0;
        const int shapeTitleHeight =
            (hasShapeLegend && !shapeLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int shapeContentHeight = !hasShapeLegend
            ? 0
            : (horizontalLegend
                   ? shapeRows * (metrics.height() + 3) + 6
                   : std::min(8, int(shapeLabels.size())) *
                             (metrics.height() + 3) + 6);
        const int shapeBlockHeight =
            hasShapeLegend ? shapeTitleHeight + shapeContentHeight : 0;
        const bool hasPriorLegend =
            hasColorLegend || hasSizeLegend || hasAlphaLegend;
        const bool hasPriorForCount = hasPriorLegend || hasShapeLegend;
        const int countTitleHeight =
            (hasCountLegend && !countLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int countContentHeight = !hasCountLegend
            ? 0
            : (horizontalLegend ? 10 + metrics.height() + 8 : 78);
        const int countBlockHeight =
            hasCountLegend ? countTitleHeight + countContentHeight : 0;
        const int legendHeight = colorBlockHeight +
            ((hasColorLegend && hasSizeLegend) ? legendGap : 0) + sizeBlockHeight +
            (((hasColorLegend || hasSizeLegend) && hasAlphaLegend) ? legendGap : 0) +
            alphaBlockHeight +
            ((hasPriorLegend && hasShapeLegend) ? legendGap : 0) + shapeBlockHeight +
            ((hasPriorForCount && hasCountLegend) ? legendGap : 0) + countBlockHeight;
        bool rotateXLabels = false;
        int categoryLabelWidth = 0;
        if (categoricalX && !flip && !xCategories.isEmpty()) {
            for (const QString& category : xCategories)
                categoryLabelWidth = std::max(
                    categoryLabelWidth, metrics.horizontalAdvance(category));
            const int available = size.width() - left - right;
            const int slot = available / int(xCategories.size());
            rotateXLabels = slot > 0 && categoryLabelWidth > slot * 9 / 10;
        }
        int bottom = 16 + 2 * metrics.height();
        if (rotateXLabels)
            bottom += std::min(70, categoryLabelWidth / 2 + 10);
        if (axisTextAngle != 0 && !flip) {
            const double radians = std::abs(axisTextAngle) * 3.14159265358979 / 180.0;
            const int labelWidth = categoryLabelWidth > 0
                ? categoryLabelWidth : 50;
            bottom += std::min(80, int(std::sin(radians) * labelWidth) + 14);
        }
        if (legendBottom) bottom += legendHeight + 4;
        if (!caption.isEmpty()) bottom += metrics.height() + 4;
        int top = topBase;
        if (legendTop) top += legendHeight + 4;
        if (secondaryTop) top += secondaryTopSpace;
        QRectF plot(left, top, size.width() - left - right,
                    size.height() - top - bottom);
        if (fixedAspect && xMax > xMin && yMax > yMin) {
            const double ratio = std::max(
                0.01, labs.value(QStringLiteral("fixedRatio")).toDouble(1.0));
            const double desiredHeight =
                plot.width() * ratio * (yMax - yMin) / (xMax - xMin);
            const double desiredWidth =
                plot.height() * (xMax - xMin) / (ratio * (yMax - yMin));
            if (desiredHeight <= plot.height()) {
                plot.moveTop(plot.top() + (plot.height() - desiredHeight) / 2.0);
                plot.setHeight(desiredHeight);
            } else {
                plot.moveLeft(plot.left() + (plot.width() - desiredWidth) / 2.0);
                plot.setWidth(desiredWidth);
            }
        }
        if (plot.width() < 30 || plot.height() < 30)
            return fail(QStringLiteral("ggnative: panel too small"));
        if (grayTheme)
            painter.fillRect(plot, QColor("#EBEBEB"));
        if (lightTheme)
            painter.fillRect(plot, QColor("#FFFFFF"));
        const int axisInkX = legendLeft ? legendPanel : 0;
        auto ax = [&](double x) {
            const double t = (x - xMin) / (xMax - xMin);
            return xReverse ? plot.right() - t * plot.width()
                            : plot.left() + t * plot.width();
        };
        auto ay = [&](double y) {
            const double t = (y - yMin) / (yMax - yMin);
            return yReverse ? plot.top() + t * plot.height()
                            : plot.bottom() - t * plot.height();
        };
        auto fx = [&](double x) {
            const double t = (x - xMin) / (xMax - xMin);
            return xReverse ? plot.top() + t * plot.height()
                            : plot.bottom() - t * plot.height();
        };
        auto fy = [&](double y) {
            const double t = (y - yMin) / (yMax - yMin);
            return yReverse ? plot.right() - t * plot.width()
                            : plot.left() + t * plot.width();
        };
        auto mx = [&](double x) { return flip ? fx(x) : ax(x); };
        auto my = [&](double y) { return flip ? fy(y) : ay(y); };
        auto at = [&](double x, double y) {
            return flip ? QPointF(fy(y), fx(x)) : QPointF(ax(x), ay(y));
        };
        const QJsonObject sizeScale =
            spec.value(QStringLiteral("scales")).toObject()
                .value(QStringLiteral("size")).toObject();
        const QJsonArray sizeRange =
            sizeScale.value(QStringLiteral("range")).toArray();
        const bool haveSizeRange =
            sizeRange.size() >= 2 && sizeRange.at(1).toDouble() > 0.0;
        const double scaleDiameterMin =
            haveSizeRange ? std::max(0.5, sizeRange.at(0).toDouble()) : 0.0;
        const double scaleDiameterMax =
            haveSizeRange ? sizeRange.at(1).toDouble() : 0.0;
        const QJsonArray sizeLimits =
            sizeScale.value(QStringLiteral("limits")).toArray();
        const bool haveSizeLimits = sizeLimits.size() >= 2;
        const double sizeLimitLow =
            haveSizeLimits ? sizeLimits.at(0).toDouble() : sizeMinimum;
        const double sizeLimitHigh =
            haveSizeLimits ? sizeLimits.at(1).toDouble() : sizeMaximum;
        auto sizeRadius = [&](double value, double configured) {
            double maximumDiameter = configured > 0.0 ? configured : 8.0;
            double minimumDiameter =
                std::max(1.5, maximumDiameter * 0.4);
            if (haveSizeRange) {
                minimumDiameter = scaleDiameterMin;
                maximumDiameter = scaleDiameterMax;
            }
            const double low = haveSizeLimits
                ? std::min(sizeLimitLow, sizeLimitHigh) : sizeMinimum;
            const double high = haveSizeLimits
                ? std::max(sizeLimitLow, sizeLimitHigh) : sizeMaximum;
            double t = high > low ? (value - low) / (high - low) : 0.5;
            t = std::clamp(t, 0.0, 1.0);
            return (minimumDiameter +
                    (maximumDiameter - minimumDiameter) * std::sqrt(t)) / 2.0;
        };
        const QJsonObject alphaScale =
            spec.value(QStringLiteral("scales")).toObject()
                .value(QStringLiteral("alpha")).toObject();
        const QJsonArray alphaRange =
            alphaScale.value(QStringLiteral("range")).toArray();
        const bool haveAlphaRange = alphaRange.size() >= 2;
        const double alphaRangeLow = haveAlphaRange
            ? std::clamp(alphaRange.at(0).toDouble(), 0.0, 1.0) : 0.1;
        const double alphaRangeHigh = haveAlphaRange
            ? std::clamp(alphaRange.at(1).toDouble(), 0.0, 1.0) : 1.0;
        const QJsonArray alphaLimits =
            alphaScale.value(QStringLiteral("limits")).toArray();
        const bool haveAlphaLimits = alphaLimits.size() >= 2;
        const double alphaLimitLow = haveAlphaLimits
            ? alphaLimits.at(0).toDouble() : alphaMinimum;
        const double alphaLimitHigh = haveAlphaLimits
            ? alphaLimits.at(1).toDouble() : alphaMaximum;
        auto alphaLevel = [&](double value) {
            const double low = haveAlphaLimits
                ? std::min(alphaLimitLow, alphaLimitHigh) : alphaMinimum;
            const double high = haveAlphaLimits
                ? std::max(alphaLimitLow, alphaLimitHigh) : alphaMaximum;
            double t = high > low ? (value - low) / (high - low) : 0.5;
            t = std::clamp(t, 0.0, 1.0);
            return alphaRangeLow + (alphaRangeHigh - alphaRangeLow) * t;
        };
        auto pointAlpha = [&](const Point& point, double layerAlpha) {
            if (!point.hasAlpha) return layerAlpha;
            return std::clamp(layerAlpha * alphaLevel(point.alphaValue),
                              0.02, 1.0);
        };
        auto pointColor = [&](const Point& point) {
            if (continuousColor && point.hasColor)
                return gradientColor(point.colorValue, colorMinimum, colorMaximum, scale);
            return palette[(point.group < 0 ? 0 : point.group) % palette.size()];
        };

        QVector<double> xTicks;
        QStringList xTickLabels;
        auto binnedTicks = [&](const QJsonObject& scaleSpec, bool date,
                               int kind, double lo, double hi,
                               QVector<double>* ticks,
                               QStringList* labels) {
            const int bins = std::clamp(
                scaleSpec.value(QStringLiteral("bins")).toInt(10), 1, 50);
            QVector<double> edges;
            const QJsonArray breaks =
                scaleSpec.value(QStringLiteral("breaks")).toArray();
            if (breaks.size() >= 2) {
                for (const QJsonValue& value : breaks) {
                    double edge = 0.0;
                    const bool ok = date ? dateDays(value, &edge)
                                         : number(value, &edge);
                    if (!ok) continue;
                    edges << transform(edge, kind);
                }
            }
            if (edges.size() < 2) {
                edges.clear();
                for (int i = 0; i <= bins; ++i)
                    edges << lo + (hi - lo) * double(i) / double(bins);
            }
            const QJsonArray configured =
                scaleSpec.value(QStringLiteral("labels")).toArray();
            const int edgeBins = std::max(1, int(edges.size()) - 1);
            auto dateBinLabel = [](double low, double high) {
                const double width = high - low;
                const QDate middle =
                    QDate::fromJulianDay(qRound64((low + high) / 2.0));
                if (!middle.isValid())
                    return QString::number((low + high) / 2.0, 'f', 0);
                if (width >= 300.0)
                    return middle.toString(QStringLiteral("yyyy"));
                if (width >= 25.0)
                    return middle.toString(QStringLiteral("yyyy-MM"));
                return middle.toString(QStringLiteral("yyyy-MM-dd"));
            };
            for (int i = 0; i < edgeBins; ++i) {
                ticks->append((edges[i] + edges[i + 1]) / 2.0);
                if (configured.size() == edgeBins) {
                    labels->append(configured.at(i).toString());
                } else if (date) {
                    labels->append(dateBinLabel(edges[i], edges[i + 1]));
                } else {
                    labels->append(
                        axisText(edges[i], kind, hi - lo) +
                        QStringLiteral("–") +
                        axisText(edges[i + 1], kind, hi - lo));
                }
            }
        };
        if (xBinned) {
            binnedTicks(xScaleSpec, xDate, xTransKind, xMin, xMax, &xTicks,
                        &xTickLabels);
        } else if (categoricalX) {
            const QJsonArray configured = xScaleSpec.value(QStringLiteral("labels")).toArray();
            for (int i = 0; i < xCategories.size(); ++i) {
                xTicks << i;
                xTickLabels << (configured.size() == xCategories.size()
                                    ? configured.at(i).toString()
                                    : xCategories.at(i));
            }
        } else {
            xTicks = xDate ? dateTicks(xScaleSpec, xMin, xMax)
                           : ticksFor(xScaleSpec, xTransKind, xMin, xMax);
        }
        QVector<double> yTicks;
        QStringList yTickLabels;
        if (yBinned) {
            binnedTicks(yScaleSpec, yDate, yTransKind, yMin, yMax, &yTicks,
                        &yTickLabels);
        } else if (categoricalY) {
            const QJsonArray configured =
                yScaleSpec.value(QStringLiteral("labels")).toArray();
            for (int i = 0; i < yCategories.size(); ++i) {
                yTicks << i;
                yTickLabels << (configured.size() == yCategories.size()
                                    ? configured.at(i).toString()
                                    : yCategories.at(i));
            }
        } else {
            yTicks = yDate ? dateTicks(yScaleSpec, yMin, yMax)
                           : ticksFor(yScaleSpec, yTransKind, yMin, yMax);
        }
        auto xTickText = [&](double tick) {
            const QJsonArray configured =
                xScaleSpec.value(QStringLiteral("labels")).toArray();
            const int index = xTicks.indexOf(tick);
            if (index >= 0 && index < configured.size())
                return configured.at(index).toString();
            if (xBinned) return xTickLabels.value(index);
            return categoricalX
                ? xTickLabels.value(index)
                : (xDate ? dateLabel(tick, xMax - xMin)
                         : axisText(tick, xTransKind, xMax - xMin));
        };
        auto yTickText = [&](double tick) {
            const QJsonArray configured =
                yScaleSpec.value(QStringLiteral("labels")).toArray();
            const int index = yTicks.indexOf(tick);
            if (index >= 0 && index < configured.size())
                return configured.at(index).toString();
            if (yBinned) return yTickLabels.value(index);
            return categoricalY
                ? yTickLabels.value(index)
                : (yDate ? dateLabel(tick, yMax - yMin)
                         : axisText(tick, yTransKind, yMax - yMin));
        };
        QFont tickFont = font;
        if (axisTextSize > 0) tickFont.setPointSize(axisTextSize);
        painter.setFont(tickFont);
        if (!flip) {
            for (double tick : yTicks) {
                if (tick < yMin || tick > yMax) continue;
                const double y = ay(tick);
                painter.setPen(QPen(grid, 1, Qt::DotLine));
                painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
                painter.setPen(tickInk);
                painter.drawText(QRectF(4 + axisInkX,
                                        y - metrics.height() / 2.0,
                                        std::max(8.0, plot.left() - 8.0 -
                                                          (4 + axisInkX)),
                                        metrics.height()),
                                 Qt::AlignRight | Qt::AlignVCenter,
                                 yTickText(tick));
            }
            for (double tick : xTicks) {
                if (tick < xMin || tick > xMax) continue;
                const double x = ax(tick);
                painter.setPen(QPen(grid, 1, Qt::DotLine));
                painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
                painter.setPen(tickInk);
                const int xAngle = axisTextAngle != 0
                    ? axisTextAngle : (rotateXLabels ? -45 : 0);
                if (xAngle != 0) {
                    painter.save();
                    painter.translate(x, plot.bottom() + 4);
                    painter.rotate(xAngle);
                    painter.drawText(QRectF(-160, 0, 160, metrics.height()),
                                     (xAngle < 0 ? Qt::AlignRight
                                                 : Qt::AlignLeft) |
                                         Qt::AlignTop,
                                     xTickText(tick));
                    painter.restore();
                } else {
                    painter.drawText(QRectF(x - 50, plot.bottom() + 4,
                                            100, metrics.height()),
                                     Qt::AlignHCenter | Qt::AlignTop,
                                     xTickText(tick));
                }
            }
        } else {
            for (double tick : xTicks) {
                if (tick < xMin || tick > xMax) continue;
                const double y = fx(tick);
                painter.setPen(QPen(grid, 1, Qt::DotLine));
                painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
                painter.setPen(tickInk);
                painter.drawText(QRectF(4 + axisInkX,
                                        y - metrics.height() / 2.0,
                                        std::max(8.0, plot.left() - 8.0 -
                                                          (4 + axisInkX)),
                                        metrics.height()),
                                 Qt::AlignRight | Qt::AlignVCenter,
                                 xTickText(tick));
            }
            for (double tick : yTicks) {
                if (tick < yMin || tick > yMax) continue;
                const double x = fy(tick);
                painter.setPen(QPen(grid, 1, Qt::DotLine));
                painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
                painter.setPen(tickInk);
                painter.drawText(QRectF(x - 50, plot.bottom() + 4,
                                        100, metrics.height()),
                                 Qt::AlignHCenter | Qt::AlignTop,
                                 yTickText(tick));
            }
        }
        if (showAxisLine) {
            painter.setPen(QPen(ink, 1));
            painter.drawLine(plot.bottomLeft(), plot.bottomRight());
            painter.drawLine(plot.topLeft(), plot.bottomLeft());
        }

        painter.save();
        painter.setClipRect(plot);
        const QJsonArray layers = spec.value(QStringLiteral("layers")).toArray();
        for (int layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
            const QJsonObject layer = layers.at(layerIndex).toObject();
            const LayerAes& la = layerAes[layerIndex];
            auto groupOf = [&](int pointIndex) {
                if (la.hasOverride && !la.groupOf.isEmpty())
                    return la.groupOf.value(pointIndex, 0);
                return points[pointIndex].group < 0 ? 0 : points[pointIndex].group;
            };
            auto colorOf = [&](int pointIndex) {
                if (la.hasOverride && continuousColor && !la.hasColor.isEmpty() &&
                    la.hasColor[pointIndex])
                    return gradientColor(la.colorValues[pointIndex],
                                         colorMinimum, colorMaximum, scale);
                if (la.hasOverride && !la.groupOf.isEmpty())
                    return palette[groupOf(pointIndex) % palette.size()];
                return pointColor(points[pointIndex]);
            };
            auto labelOf = [&](int pointIndex) {
                if (la.hasOverride && !la.labels.isEmpty() &&
                    !la.labels[pointIndex].isEmpty())
                    return la.labels[pointIndex];
                return points[pointIndex].label;
            };
            const int layerGroupCount =
                la.hasOverride && la.names.size() > 1
                    ? int(la.names.size()) : int(groups.size());
            QVector<QVector<Point>> groupedLayer(qMax(1, layerGroupCount));
            for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
                const int group = groupOf(pointIndex);
                if (group >= 0 && group < groupedLayer.size())
                    groupedLayer[group] << points[pointIndex];
            }
            const QString geom = layer.value(QStringLiteral("geom")).toString();
            const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
            const QColor fixedColor(params.value(QStringLiteral("color")).toString());
            const QColor fixedFill(params.value(QStringLiteral("fill")).toString());
            QColor fixed = fixedColor.isValid() ? fixedColor : fixedFill;
            const double alpha = params.value(QStringLiteral("alpha")).toDouble(0.85);
            auto lineStyle = [&]() {
                const QString style = params.value(QStringLiteral("linetype")).toString().toLower();
                if (style == QLatin1String("dashed")) return Qt::DashLine;
                if (style == QLatin1String("dotted")) return Qt::DotLine;
                return Qt::SolidLine;
            };
            auto drawLineLabel = [&](const QString& text,
                                     const QPointF& position,
                                     double degrees) {
                if (text.isEmpty()) return;
                QFont labelFont = font;
                labelFont.setPointSizeF(std::clamp(
                    params.value(QStringLiteral("label.size")).toDouble(9.0),
                    6.0, 24.0));
                painter.setFont(labelFont);
                QColor color = fixedColor.isValid() ? fixedColor : palette[0];
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(color);
                const double nudgeX =
                    params.value(QStringLiteral("nudge_x")).toDouble(0.0);
                const double nudgeY =
                    params.value(QStringLiteral("nudge_y")).toDouble(0.0);
                painter.save();
                painter.translate(position + QPointF(nudgeX, nudgeY));
                painter.rotate(degrees);
                const QFontMetrics labelMetrics(labelFont);
                painter.drawText(
                    QRectF(-200, -labelMetrics.height() / 2.0, 400,
                           labelMetrics.height()),
                    Qt::AlignCenter, text);
                painter.restore();
                painter.setFont(font);
            };
            auto connectorLabel = [&](const Point& point) {
                QString text = labelOf(point.index);
                if (text.isEmpty())
                    text = params.value(QStringLiteral("label")).toString();
                return text;
            };
            auto readableAngle = [](double degrees) {
                if (degrees > 90.0) degrees -= 180.0;
                else if (degrees < -90.0) degrees += 180.0;
                return degrees;
            };
            if (geom == QLatin1String("point") ||
                geom == QLatin1String("jitter")) {
                const double configuredSize =
                    params.value(QStringLiteral("size")).toDouble(4.0);
                const double radius = configuredSize / 2.0;
                const int layerShape = parsePointShape(params);
                const bool jitter = geom == QLatin1String("jitter");
                double width = 0.0;
                double height = 0.0;
                if (jitter) {
                    width = params.contains(QStringLiteral("width"))
                        ? params.value(QStringLiteral("width")).toDouble(0.4)
                        : axisStepFor(false) * 0.4;
                    height = params.contains(QStringLiteral("height"))
                        ? params.value(QStringLiteral("height")).toDouble(0.4)
                        : axisStepFor(true) * 0.4;
                }
                const int maxPoints =
                    params.value(QStringLiteral("max_points")).toInt(0);
                int stride = 1;
                if (maxPoints > 0 && points.size() > maxPoints)
                    stride = (points.size() + maxPoints - 1) / maxPoints;
                for (int pointIndex = 0; pointIndex < points.size();
                     ++pointIndex) {
                    if (stride > 1 && pointIndex % stride != 0) continue;
                    const Point& point = points[pointIndex];
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    color.setAlphaF(pointAlpha(point,
                                               std::clamp(alpha, 0.05, 1.0)));
                    double x = point.x;
                    double y = point.y;
                    if (jitter) {
                        x += jitterUnit(point.index, 1.0) * width / 2.0;
                        y += jitterUnit(point.index, 78.233) * height / 2.0;
                    }
                    const double markerRadius = point.hasSize
                        ? sizeRadius(point.sizeValue, configuredSize)
                        : radius;
                    drawPointMarker(
                        painter, at(x, y),
                        point.hasShapeCode ? point.shapeCode : layerShape,
                        color, markerRadius);
                }
            } else if (geom == QLatin1String("line") || geom == QLatin1String("path") ||
                       geom == QLatin1String("step")) {
                const double width = params.value(QStringLiteral("linewidth")).toDouble(1.6);
                for (int group = 0; group < groupedLayer.size(); ++group) {
                    QVector<Point> line = groupedLayer[group];
                    if (line.size() < 2) continue;
                    if (geom != QLatin1String("path"))
                        std::sort(line.begin(), line.end(),
                                  [](const Point& a, const Point& b) { return a.x < b.x; });
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
                    QPainterPath path;
                    path.moveTo(at(line[0].x, line[0].y));
                    const QString direction =
                        params.value(QStringLiteral("direction"))
                            .toString().toLower();
                    for (int i = 1; i < line.size(); ++i) {
                        if (geom == QLatin1String("step")) {
                            if (direction == QLatin1String("vh")) {
                                path.lineTo(at(line[i - 1].x, line[i].y));
                            } else if (direction == QLatin1String("mid")) {
                                const double middle =
                                    (line[i - 1].x + line[i].x) / 2.0;
                                path.lineTo(at(middle, line[i - 1].y));
                                path.lineTo(at(middle, line[i].y));
                            } else {
                                path.lineTo(at(line[i].x, line[i - 1].y));
                            }
                        }
                        path.lineTo(at(line[i].x, line[i].y));
                    }
                    painter.drawPath(path);
                }
            } else if (geom == QLatin1String("area") || geom == QLatin1String("ribbon")) {
                const bool ribbon = geom == QLatin1String("ribbon");
                const double baseline = (yTransKind == 0 && yMin <= 0.0 && yMax >= 0.0)
                    ? 0.0 : yMin;
                const double alpha = std::clamp(
                    params.value(QStringLiteral("alpha")).toDouble(0.35), 0.05, 1.0);
                QString position = params.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = (!ribbon && groupedLayer.size() > 1)
                        ? QStringLiteral("stack") : QStringLiteral("identity");
                const bool stack = !ribbon && yTransKind == 0 &&
                                   (position == QLatin1String("stack") ||
                                    position == QLatin1String("fill"));
                const bool fill = stack && position == QLatin1String("fill");
                QVector<QVector<Point>> grouped;
                grouped.reserve(groupedLayer.size());
                for (const QVector<Point>& source : groupedLayer) {
                    QVector<Point> filtered;
                    for (const Point& point : source) {
                        if (ribbon && (!point.hasLo || !point.hasHi)) continue;
                        filtered << point;
                    }
                    grouped << filtered;
                }
                QHash<double, double> positiveTotal;
                QHash<double, double> negativeTotal;
                if (fill) {
                    for (const QVector<Point>& source : grouped) {
                        for (const Point& point : source) {
                            if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                            else negativeTotal[point.x] += -point.y;
                        }
                    }
                }
                QHash<double, double> positiveBase;
                QHash<double, double> negativeBase;
                for (int group = 0; group < grouped.size(); ++group) {
                    QVector<Point> line = grouped[group];
                    if (line.size() < 2) continue;
                    std::sort(line.begin(), line.end(),
                              [](const Point& a, const Point& b) { return a.x < b.x; });
                    QPolygonF polygon;
                    if (stack) {
                        QVector<QPointF> top;
                        QVector<QPointF> bottom;
                        for (const Point& point : line) {
                            double value = point.y;
                            if (fill) {
                                const double total = point.y >= 0.0
                                    ? positiveTotal.value(point.x)
                                    : negativeTotal.value(point.x);
                                value = total > 0.0 ? point.y / total : 0.0;
                            }
                            double low = 0.0;
                            double high = 0.0;
                            if (value >= 0.0) {
                                low = positiveBase.value(point.x);
                                high = low + value;
                                positiveBase[point.x] = high;
                            } else {
                                high = negativeBase.value(point.x);
                                low = high + value;
                                negativeBase[point.x] = low;
                            }
                            top << at(point.x, high);
                            bottom << at(point.x, low);
                        }
                        polygon = QPolygonF(top);
                        for (int i = bottom.size() - 1; i >= 0; --i)
                            polygon << bottom[i];
                    } else {
                        for (const Point& point : line)
                            polygon << at(point.x, ribbon ? point.hi : point.y);
                        for (int i = line.size() - 1; i >= 0; --i)
                            polygon << at(line[i].x, ribbon ? line[i].lo : baseline);
                    }
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    color.setAlphaF(alpha);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawPolygon(polygon);
                    if (fixedColor.isValid()) {
                        QColor outline = fixedColor;
                        outline.setAlphaF(alpha);
                        painter.setPen(QPen(
                            outline,
                            std::clamp(params.value(QStringLiteral("linewidth"))
                                           .toDouble(1.0),
                                       0.5, 4.0),
                            lineStyle()));
                        painter.setBrush(Qt::NoBrush);
                        painter.drawPolygon(polygon);
                    }
                }
            } else if (geom == QLatin1String("smooth")) {
                const bool byGroup = groupedLayer.size() > 1;
                const int count = byGroup ? groupedLayer.size() : 1;
                const QString method =
                    params.value(QStringLiteral("method")).toString().toLower();
                const bool loess = method == QLatin1String("loess");
                const double span =
                    params.value(QStringLiteral("span")).toDouble(0.75);
                for (int group = 0; group < count; ++group) {
                    const QVector<Point> set =
                        byGroup ? groupedLayer[group] : points;
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    const bool se =
                        params.value(QStringLiteral("se")).toBool(true);
                    QVector<double> curveX;
                    QVector<double> curveY;
                    QVector<double> curveSe;
                    if (loess) {
                        const LoessCurve curve =
                            loessFit(set, span, xMin, xMax);
                        if (!curve.valid) continue;
                        curveX = curve.x;
                        curveY = curve.y;
                        curveSe = curve.se;
                    } else {
                        const Fit result = fit(set);
                        if (!result.valid) continue;
                        curveX = {xMin, xMax};
                        curveY = {result.at(xMin), result.at(xMax)};
                        curveSe = {result.se(xMin), result.se(xMax)};
                        if (result.n <= 2) curveSe = {0.0, 0.0};
                    }
                    if (se && curveX.size() >= 2) {
                        QPainterPath band;
                        QVector<QPointF> lower, upper;
                        for (int i = 0; i < curveX.size(); ++i) {
                            const double width = 1.96 * curveSe.value(i, 0.0);
                            lower << at(curveX[i], curveY[i] - width);
                            upper << at(curveX[i], curveY[i] + width);
                        }
                        band.moveTo(lower.first());
                        for (int i = 1; i < lower.size(); ++i)
                            band.lineTo(lower[i]);
                        for (int i = upper.size() - 1; i >= 0; --i)
                            band.lineTo(upper[i]);
                        band.closeSubpath();
                        QColor fill = color;
                        fill.setAlpha(42);
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(fill);
                        painter.drawPath(band);
                    }
                    painter.setPen(QPen(color,
                                        params.value(QStringLiteral("linewidth"))
                                            .toDouble(2.0),
                                        Qt::SolidLine, Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    if (loess) {
                        QPainterPath path;
                        path.moveTo(at(curveX.first(), curveY.first()));
                        for (int i = 1; i < curveX.size(); ++i)
                            path.lineTo(at(curveX[i], curveY[i]));
                        painter.drawPath(path);
                    } else {
                        painter.drawLine(at(curveX.first(), curveY.first()),
                                         at(curveX.last(), curveY.last()));
                    }
                }
            } else if (geom == QLatin1String("bar") || geom == QLatin1String("col")) {
                const QString barStat =
                    params.value(QStringLiteral("stat")).toString().toLower();
                const bool countBars =
                    barStat == QLatin1String("count") || yName.isEmpty();
                QVector<Point> countedPoints;
                if (countBars) {
                    std::map<std::pair<double, int>, Point> aggregate;
                    for (const Point& point : points) {
                        const auto key =
                            std::make_pair(point.x, groupOf(point.index));
                        auto it = aggregate.find(key);
                        if (it == aggregate.end()) {
                            Point counted = point;
                            counted.y = 0.0;
                            counted.weight = 0.0;
                            it = aggregate.insert({key, counted}).first;
                        }
                        it->second.y += point.weight;
                    }
                    for (const auto& entry : aggregate)
                        countedPoints << entry.second;
                }
                const QVector<Point>& barPoints =
                    countBars ? countedPoints : points;
                double width =
                    params.value(QStringLiteral("width")).toDouble(0.0);
                if (categoricalX) {
                    if (!(width > 0.0)) width = 0.8;
                    width = std::clamp(width, 0.05, 0.95);
                } else {
                    QVector<double> xs;
                    for (const Point& point : barPoints) xs << point.x;
                    std::sort(xs.begin(), xs.end());
                    double step = 0.0;
                    for (int i = 1; i < xs.size(); ++i) {
                        const double delta = xs[i] - xs[i - 1];
                        if (delta > 0.0 && (step == 0.0 || delta < step))
                            step = delta;
                    }
                    if (!(width > 0.0))
                        width = step > 0.0 ? step * 0.8
                                           : (xMax - xMin) / 20.0;
                    width = std::clamp(width, (xMax - xMin) / 200.0,
                                       (xMax - xMin) / 3.0);
                }
                QString position = params.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = layerGroupCount > 1 ? QStringLiteral("stack")
                                                   : QStringLiteral("identity");
                const bool dodge = position == QLatin1String("dodge") &&
                                   layerGroupCount > 1;
                const bool stack = yTransKind == 0 && layerGroupCount > 1 &&
                                   (position == QLatin1String("stack") ||
                                    position == QLatin1String("fill"));
                const bool fill = stack && position == QLatin1String("fill");
                QHash<double, double> positiveTotal;
                QHash<double, double> negativeTotal;
                if (fill) {
                    for (const Point& point : barPoints) {
                        if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                        else negativeTotal[point.x] += -point.y;
                    }
                }
                std::map<double, std::set<int>> xGroups;
                if (dodge)
                    for (const Point& point : barPoints)
                        xGroups[point.x].insert(groupOf(point.index));
                const double baseline = (yTransKind == 0 && yMin <= 0.0 && yMax >= 0.0)
                    ? 0.0 : yMin;
                auto drawBar = [&](int pointIndex, double bottom, double top,
                                   double center, double slot) {
                    QColor color = fixed.isValid() ? fixed : colorOf(pointIndex);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color.darker(120), 0.8));
                    painter.setBrush(color);
                    if (flip) {
                        const double v0 = mx(center - slot / 2.0);
                        const double v1 = mx(center + slot / 2.0);
                        const double h0 = my(bottom);
                        const double h1 = my(top);
                        painter.drawRect(
                            QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                                   QPointF(std::max(h0, h1), std::max(v0, v1))));
                    } else {
                        const double x0 = mx(center - slot / 2.0);
                        const double x1 = mx(center + slot / 2.0);
                        const double y0 = my(bottom);
                        const double y1 = my(top);
                        painter.drawRect(
                            QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                                   QPointF(std::max(x0, x1), std::max(y0, y1))));
                    }
                };
                if (stack) {
                    QHash<double, double> positiveBase;
                    QHash<double, double> negativeBase;
                    for (int group = 0; group < layerGroupCount; ++group) {
                        for (const Point& point : barPoints) {
                            if (groupOf(point.index) != group)
                                continue;
                            double value = point.y;
                            if (fill) {
                                const double total = point.y >= 0.0
                                    ? positiveTotal.value(point.x)
                                    : negativeTotal.value(point.x);
                                value = total > 0.0 ? point.y / total : 0.0;
                            }
                            double bottom = 0.0;
                            double top = 0.0;
                            if (value >= 0.0) {
                                bottom = positiveBase.value(point.x);
                                top = bottom + value;
                                positiveBase[point.x] = top;
                            } else {
                                top = negativeBase.value(point.x);
                                bottom = top + value;
                                negativeBase[point.x] = bottom;
                            }
                            drawBar(point.index, bottom, top, point.x, width);
                        }
                    }
                } else {
                    for (const Point& point : barPoints) {
                        double center = point.x;
                        double slot = width;
                        if (dodge) {
                            const std::set<int>& set = xGroups[point.x];
                            const int count = int(set.size());
                            const int positionIndex = int(std::distance(
                                set.begin(), set.find(groupOf(point.index))));
                            slot = width / std::max(1, count);
                            center = point.x +
                                     (positionIndex - (count - 1) / 2.0) * slot;
                        }
                        drawBar(point.index, baseline, point.y, center, slot);
                    }
                }
            } else if (geom == QLatin1String("freqpoly")) {
                QString position =
                    params.value(QStringLiteral("position")).toString();
                const bool stack = position == QLatin1String("stack") &&
                                   layerGroupCount > 1;
                const double lineWidth = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.6),
                    0.5, 6.0);
                QVector<double> edges;
                QVector<QVector<double>> countsByGroup(groupedLayer.size());
                for (int group = 0; group < groupedLayer.size(); ++group)
                    histogramFor(groupedLayer[group], params, &edges,
                                  &countsByGroup[group]);
                QVector<double> base(edges.size() - 1, 0.0);
                for (int group = 0; group < countsByGroup.size(); ++group) {
                    const QVector<double>& counts = countsByGroup[group];
                    if (counts.isEmpty()) continue;
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, lineWidth, lineStyle(),
                                        Qt::RoundCap));
                    QPainterPath path;
                    for (int bin = 0; bin < counts.size(); ++bin) {
                        const double value =
                            stack ? base[bin] + counts[bin] : counts[bin];
                        if (stack) base[bin] = value;
                        const QPointF screen =
                            at((edges[bin] + edges[bin + 1]) / 2.0, value);
                        if (bin == 0) path.moveTo(screen);
                        else path.lineTo(screen);
                    }
                    painter.setBrush(Qt::NoBrush);
                    painter.drawPath(path);
                }
            } else if (geom == QLatin1String("histogram")) {
                QString position = params.value(QStringLiteral("position")).toString();
                if (position.isEmpty())
                    position = layerGroupCount > 1 ? QStringLiteral("stack")
                                                   : QStringLiteral("identity");
                const bool stack = position == QLatin1String("stack") &&
                                   layerGroupCount > 1;
                const bool fill = position == QLatin1String("fill");
                const bool dodge = position == QLatin1String("dodge") &&
                                   layerGroupCount > 1;
                const double fillAlpha = params.contains(QStringLiteral("alpha"))
                    ? std::clamp(alpha, 0.05, 1.0) : 0.75;
                QVector<double> edges;
                QVector<QVector<double>> countsByGroup(groupedLayer.size());
                for (int group = 0; group < groupedLayer.size(); ++group)
                    histogramFor(groupedLayer[group], params, &edges,
                                  &countsByGroup[group]);
                auto baseColor = [&](int group) {
                    return fixedFill.isValid()
                        ? fixedFill
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                };
                auto fillColor = [&](int group) {
                    QColor color = baseColor(group);
                    color.setAlphaF(fillAlpha);
                    return color;
                };
                auto outlineColor = [&](int group) {
                    return fixedColor.isValid() ? fixedColor
                                                : baseColor(group).darker(130);
                };
                auto drawHistogramBar = [&](double leftX, double rightX,
                                            double bottomY, double topY,
                                            const QColor& fill, const QColor& outline) {
                    painter.setPen(QPen(outline, 0.8));
                    painter.setBrush(fill);
                    if (flip) {
                        const double v0 = mx(leftX);
                        const double v1 = mx(rightX);
                        const double h0 = my(bottomY);
                        const double h1 = my(topY);
                        painter.drawRect(
                            QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                                   QPointF(std::max(h0, h1), std::max(v0, v1))));
                    } else {
                        const double x0 = mx(leftX);
                        const double x1 = mx(rightX);
                        const double y0 = my(bottomY);
                        const double y1 = my(topY);
                        painter.drawRect(
                            QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                                   QPointF(std::max(x0, x1), std::max(y0, y1))));
                    }
                };
                for (int bin = 0; bin < edges.size() - 1; ++bin) {
                    if (fill) {
                        double total = 0.0;
                        for (const QVector<double>& counts : countsByGroup)
                            total += counts.value(bin, 0.0);
                        if (total <= 0.0) continue;
                        double accumulator = 0.0;
                        for (int group = 0; group < countsByGroup.size(); ++group) {
                            const double count = countsByGroup[group].value(bin, 0.0);
                            if (count <= 0.0) continue;
                            const double bottom = accumulator / total;
                            const double top = (accumulator + count) / total;
                            drawHistogramBar(edges[bin], edges[bin + 1],
                                             bottom, top, fillColor(group),
                                             outlineColor(group));
                            accumulator += count;
                        }
                    } else if (stack) {
                        double accumulator = 0.0;
                        for (int group = 0; group < countsByGroup.size(); ++group) {
                            const double count = countsByGroup[group].value(bin, 0.0);
                            if (count <= 0.0) continue;
                            drawHistogramBar(edges[bin], edges[bin + 1],
                                             accumulator, accumulator + count,
                                             fillColor(group), outlineColor(group));
                            accumulator += count;
                        }
                    } else if (dodge) {
                        const int ng = std::max(1, int(countsByGroup.size()));
                        const double slot =
                            (edges[bin + 1] - edges[bin]) / ng;
                        for (int group = 0; group < countsByGroup.size(); ++group) {
                            const double count = countsByGroup[group].value(bin, 0.0);
                            if (count <= 0.0) continue;
                            const double left = edges[bin] + slot * group;
                            drawHistogramBar(left, left + slot, 0.0, count,
                                             fillColor(group), outlineColor(group));
                        }
                    } else {
                        for (int group = 0; group < countsByGroup.size(); ++group) {
                            const double count = countsByGroup[group].value(bin, 0.0);
                            if (count <= 0.0) continue;
                            drawHistogramBar(edges[bin], edges[bin + 1], 0.0,
                                             count, fillColor(group),
                                             outlineColor(group));
                        }
                    }
                }
            } else if (geom == QLatin1String("density_2d_filled")) {
                const int gridSize = std::clamp(
                    params.value(QStringLiteral("bins")).toInt(50), 20, 120);
                const int bandCount = std::clamp(
                    params.value(QStringLiteral("levels")).toInt(6), 2, 12);
                const double adjust = std::clamp(
                    params.value(QStringLiteral("adjust")).toDouble(1.0),
                    0.05, 10.0);
                const double alphaFill = std::clamp(
                    params.value(QStringLiteral("alpha")).toDouble(0.75),
                    0.05, 1.0);
                const double dx = (xMax - xMin) / gridSize;
                const double dy = (yMax - yMin) / gridSize;
                if (!(dx > 0.0) || !(dy > 0.0)) continue;
                const QJsonObject bandScale{
                    {QStringLiteral("low"), QStringLiteral("#440154")},
                    {QStringLiteral("mid"), QStringLiteral("#21918c")},
                    {QStringLiteral("high"), QStringLiteral("#fde725")}};
                for (int group = 0; group < groupedLayer.size(); ++group) {
                    const QVector<Point>& set = groupedLayer[group];
                    if (set.size() < 3) continue;
                    double meanX = 0.0, meanY = 0.0;
                    for (const Point& point : set) {
                        meanX += point.x;
                        meanY += point.y;
                    }
                    meanX /= set.size();
                    meanY /= set.size();
                    double varX = 0.0, varY = 0.0;
                    for (const Point& point : set) {
                        varX += (point.x - meanX) * (point.x - meanX);
                        varY += (point.y - meanY) * (point.y - meanY);
                    }
                    varX /= std::max(1, int(set.size()) - 1);
                    varY /= std::max(1, int(set.size()) - 1);
                    const double factor =
                        1.06 * std::pow(double(set.size()), -0.2) * adjust;
                    double bx = std::sqrt(varX) * factor;
                    double by = std::sqrt(varY) * factor;
                    if (!(bx > 0.0)) bx = std::max(1e-9, (xMax - xMin) / 10.0);
                    if (!(by > 0.0)) by = std::max(1e-9, (yMax - yMin) / 10.0);
                    const int side = gridSize + 1;
                    QVector<double> density(side * side, 0.0);
                    double maximum = 0.0;
                    const double norm =
                        1.0 / (2.0 * 3.14159265358979323846 * bx * by *
                               double(set.size()));
                    for (int j = 0; j <= gridSize; ++j) {
                        const double gy = yMin + j * dy;
                        for (int i = 0; i <= gridSize; ++i) {
                            const double gx = xMin + i * dx;
                            double total = 0.0;
                            for (const Point& point : set) {
                                const double zx = (gx - point.x) / bx;
                                const double zy = (gy - point.y) / by;
                                total += std::exp(-0.5 * (zx * zx + zy * zy));
                            }
                            const double value = total * norm;
                            density[j * side + i] = value;
                            maximum = std::max(maximum, value);
                        }
                    }
                    if (!(maximum > 0.0)) continue;
                    painter.setPen(Qt::NoPen);
                    for (int j = 0; j < gridSize; ++j) {
                        for (int i = 0; i < gridSize; ++i) {
                            const double value = density[j * side + i];
                            if (value < maximum / bandCount) continue;
                            const int band = std::clamp(
                                int(value / maximum * bandCount), 1,
                                bandCount - 1);
                            QColor color = gradientColor(
                                double(band) / double(bandCount), 0.0, 1.0,
                                bandScale);
                            color.setAlphaF(alphaFill);
                            painter.setBrush(color);
                            const double x0 = xMin + i * dx;
                            const double y0 = yMin + j * dy;
                            const QPointF a = at(x0, y0);
                            const QPointF b = at(x0 + dx, y0 + dy);
                            painter.drawRect(
                                QRectF(QPointF(std::min(a.x(), b.x()),
                                               std::min(a.y(), b.y())),
                                       QPointF(std::max(a.x(), b.x()),
                                               std::max(a.y(), b.y()))));
                        }
                    }
                }
            } else if (geom == QLatin1String("density_2d")) {
                const int gridSize = std::clamp(
                    params.value(QStringLiteral("bins")).toInt(60), 20, 120);
                const int levelCount = std::clamp(
                    params.value(QStringLiteral("levels")).toInt(5), 1, 12);
                const double adjust = std::clamp(
                    params.value(QStringLiteral("adjust")).toDouble(1.0),
                    0.05, 10.0);
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2),
                    0.5, 4.0);
                const double dx = (xMax - xMin) / gridSize;
                const double dy = (yMax - yMin) / gridSize;
                if (!(dx > 0.0) || !(dy > 0.0)) continue;
                for (int group = 0; group < groupedLayer.size(); ++group) {
                    const QVector<Point>& set = groupedLayer[group];
                    if (set.size() < 3) continue;
                    double meanX = 0.0, meanY = 0.0;
                    for (const Point& point : set) {
                        meanX += point.x;
                        meanY += point.y;
                    }
                    meanX /= set.size();
                    meanY /= set.size();
                    double varX = 0.0, varY = 0.0;
                    for (const Point& point : set) {
                        varX += (point.x - meanX) * (point.x - meanX);
                        varY += (point.y - meanY) * (point.y - meanY);
                    }
                    varX /= std::max(1, int(set.size()) - 1);
                    varY /= std::max(1, int(set.size()) - 1);
                    const double factor =
                        1.06 * std::pow(double(set.size()), -0.2) * adjust;
                    double bx = std::sqrt(varX) * factor;
                    double by = std::sqrt(varY) * factor;
                    if (!(bx > 0.0)) bx = std::max(1e-9, (xMax - xMin) / 10.0);
                    if (!(by > 0.0)) by = std::max(1e-9, (yMax - yMin) / 10.0);
                    const int side = gridSize + 1;
                    QVector<double> density(side * side, 0.0);
                    double maximum = 0.0;
                    const double norm =
                        1.0 / (2.0 * 3.14159265358979323846 * bx * by *
                               double(set.size()));
                    for (int j = 0; j <= gridSize; ++j) {
                        const double gy = yMin + j * dy;
                        for (int i = 0; i <= gridSize; ++i) {
                            const double gx = xMin + i * dx;
                            double total = 0.0;
                            for (const Point& point : set) {
                                const double zx = (gx - point.x) / bx;
                                const double zy = (gy - point.y) / by;
                                total += std::exp(-0.5 * (zx * zx + zy * zy));
                            }
                            const double value = total * norm;
                            density[j * side + i] = value;
                            maximum = std::max(maximum, value);
                        }
                    }
                    if (!(maximum > 0.0)) continue;
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, width, lineStyle(),
                                        Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    for (int levelIndex = 1; levelIndex <= levelCount;
                         ++levelIndex) {
                        const double level =
                            maximum * double(levelIndex) /
                            double(levelCount + 1);
                        QPainterPath path;
                        for (int j = 0; j < gridSize; ++j) {
                            for (int i = 0; i < gridSize; ++i) {
                                const double v00 = density[j * side + i];
                                const double v10 = density[j * side + i + 1];
                                const double v01 =
                                    density[(j + 1) * side + i];
                                const double v11 =
                                    density[(j + 1) * side + i + 1];
                                const double x0 = xMin + i * dx;
                                const double x1 = x0 + dx;
                                const double y0 = yMin + j * dy;
                                const double y1 = y0 + dy;
                                QVector<QPointF> crossings;
                                auto edge = [&](double a, double b,
                                                QPointF pa, QPointF pb) {
                                    if ((a - level) * (b - level) < 0.0) {
                                        const double t =
                                            (level - a) / (b - a);
                                        crossings << QPointF(
                                            pa.x() + (pb.x() - pa.x()) * t,
                                            pa.y() + (pb.y() - pa.y()) * t);
                                    }
                                };
                                edge(v00, v10, QPointF(x0, y0),
                                     QPointF(x1, y0));
                                edge(v10, v11, QPointF(x1, y0),
                                     QPointF(x1, y1));
                                edge(v11, v01, QPointF(x1, y1),
                                     QPointF(x0, y1));
                                edge(v01, v00, QPointF(x0, y1),
                                     QPointF(x0, y0));
                                for (int c = 0; c + 1 < crossings.size();
                                     c += 2) {
                                    path.moveTo(at(crossings[c].x(),
                                                   crossings[c].y()));
                                    path.lineTo(at(crossings[c + 1].x(),
                                                   crossings[c + 1].y()));
                                }
                            }
                        }
                        painter.drawPath(path);
                    }
                }
            } else if (geom == QLatin1String("ecdf")) {
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.6),
                    0.5, 6.0);
                for (int group = 0; group < groupedLayer.size(); ++group) {
                    QVector<double> values;
                    for (const Point& point : groupedLayer[group])
                        values << point.x;
                    if (values.isEmpty()) continue;
                    std::sort(values.begin(), values.end());
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, width, lineStyle(),
                                        Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    QPainterPath path;
                    path.moveTo(at(values.first(), 0.0));
                    for (int i = 0; i < values.size(); ++i) {
                        const double fraction =
                            double(i + 1) / double(values.size());
                        path.lineTo(at(values[i], fraction));
                        if (i + 1 < values.size())
                            path.lineTo(at(values[i + 1], fraction));
                    }
                    painter.drawPath(path);
                }
            } else if (geom == QLatin1String("density")) {
                const QString position =
                    params.value(QStringLiteral("position")).toString();
                const bool stack = layerGroupCount > 1 &&
                                   (position == QLatin1String("stack") ||
                                    position == QLatin1String("fill"));
                const bool fillPosition = position == QLatin1String("fill");
                const double fillAlpha = params.contains(QStringLiteral("alpha"))
                    ? std::clamp(alpha, 0.05, 1.0)
                    : (stack ? 0.5 : 0.25);
                const double lineWidth = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 4.0);
                QVector<QVector<double>> curvesX;
                QVector<QVector<double>> curvesY;
                curvesX.reserve(groupedLayer.size());
                curvesY.reserve(groupedLayer.size());
                QVector<double> totals;
                if (fillPosition) {
                    for (const QVector<Point>& group : groupedLayer) {
                        QVector<double> curveX;
                        QVector<double> curveY;
                        densityFor(group, params, &curveX, &curveY);
                        if (totals.size() < curveY.size())
                            totals.resize(curveY.size());
                        for (int i = 0; i < curveY.size(); ++i)
                            totals[i] += curveY[i];
                        curvesX << curveX;
                        curvesY << curveY;
                    }
                }
                QVector<double> base;
                for (int group = 0; group < groupedLayer.size(); ++group) {
                    QVector<double> curveX;
                    QVector<double> curveY;
                    if (fillPosition) {
                        curveX = curvesX.value(group);
                        curveY = curvesY.value(group);
                    } else {
                        densityFor(groupedLayer[group], params, &curveX,
                                   &curveY);
                    }
                    if (curveX.isEmpty()) continue;
                    QColor color = fixedColor.isValid()
                        ? fixedColor
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    QColor fill = fixedFill.isValid() ? fixedFill : color;
                    fill.setAlphaF(fillAlpha);
                    QPolygonF polygon;
                    QPainterPath path;
                    QPolygonF linePolygon;
                    if (stack) {
                        if (base.size() < curveY.size()) base.resize(curveY.size());
                        QVector<double> high(curveY.size());
                        for (int i = 0; i < curveY.size(); ++i) {
                            double value = curveY[i];
                            if (fillPosition)
                                value = totals[i] > 0.0 ? value / totals[i]
                                                        : 0.0;
                            high[i] = base[i] + value;
                            base[i] = high[i];
                            linePolygon << at(curveX[i], high[i]);
                        }
                        polygon = linePolygon;
                        for (int i = curveY.size() - 1; i >= 0; --i)
                            polygon << at(curveX[i],
                                          high[i] -
                                              (fillPosition
                                                   ? (totals[i] > 0.0
                                                          ? curveY[i] / totals[i]
                                                          : 0.0)
                                                   : curveY[i]));
                        path.moveTo(linePolygon.first());
                        for (int i = 1; i < linePolygon.size(); ++i)
                            path.lineTo(linePolygon[i]);
                    } else {
                        polygon << at(xMin, 0.0);
                        path.moveTo(at(curveX.first(), curveY.first()));
                        for (int i = 0; i < curveX.size(); ++i) {
                            polygon << at(curveX[i], curveY[i]);
                            if (i > 0) path.lineTo(at(curveX[i], curveY[i]));
                        }
                        polygon << at(xMax, 0.0);
                    }
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(fill);
                    painter.drawPolygon(polygon);
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(color, lineWidth));
                    painter.drawPath(path);
                }
            } else if (geom == QLatin1String("rect")) {
                const double lineWidth = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(0.8),
                    0.0, 4.0);
                for (const Point& point : points) {
                    if (!point.hasXRange || !point.hasLo || !point.hasHi)
                        continue;
                    QColor fill = fixedFill.isValid() ? fixedFill
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[(point.group < 0 ? 0 : point.group) %
                                         palette.size()]);
                    fill.setAlphaF(std::clamp(alpha, 0.02, 1.0));
                    const QColor outline = fixedColor.isValid()
                        ? fixedColor : fill.darker(115);
                    painter.setPen(QPen(outline, lineWidth));
                    painter.setBrush(fill);
                    const QPointF a = at(point.xlo, point.lo);
                    const QPointF b = at(point.xhi, point.hi);
                    painter.drawRect(
                        QRectF(QPointF(std::min(a.x(), b.x()),
                                       std::min(a.y(), b.y())),
                               QPointF(std::max(a.x(), b.x()),
                                       std::max(a.y(), b.y()))));
                }
            } else if (geom == QLatin1String("spoke")) {
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 6.0);
                const bool arrow =
                    params.value(QStringLiteral("arrow")).toBool(false);
                const double arrowSize = std::clamp(
                    params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                    2.0, 30.0);
                for (const Point& point : points) {
                    if (!point.hasEnd) continue;
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, width, lineStyle(),
                                        Qt::RoundCap));
                    const QPointF start = at(point.x, point.y);
                    const QPointF end = at(point.xend, point.yend);
                    painter.drawLine(start, end);
                    if (arrow)
                        drawArrowHead(painter, end, start, arrowSize, color);
                }
            } else if (geom == QLatin1String("segment")) {
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 6.0);
                const bool arrow =
                    params.value(QStringLiteral("arrow")).toBool(false);
                const double arrowSize = std::clamp(
                    params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                    2.0, 30.0);
                for (const Point& point : points) {
                    if (!point.hasEnd) continue;
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, width, lineStyle(), Qt::RoundCap));
                    const QPointF start = at(point.x, point.y);
                    const QPointF end = at(point.xend, point.yend);
                    painter.drawLine(start, end);
                    if (arrow)
                        drawArrowHead(painter, end, start, arrowSize, color);
                    const QString text = connectorLabel(point);
                    if (!text.isEmpty()) {
                        const double t = std::clamp(
                            params.contains(QStringLiteral("label_pos"))
                                ? params.value(QStringLiteral("label_pos")).toDouble(0.5)
                                : params.value(QStringLiteral("label.pos")).toDouble(0.5),
                            0.0, 1.0);
                        const QPointF position = start + (end - start) * t;
                        double degrees = params.contains(
                                             QStringLiteral("angle"))
                            ? params.value(QStringLiteral("angle")).toDouble()
                            : readableAngle(
                                  std::atan2(end.y() - start.y(),
                                             end.x() - start.x()) *
                                  180.0 / 3.14159265358979323846);
                        drawLineLabel(text, position, degrees);
                    }
                }
            } else if (geom == QLatin1String("curve")) {
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 6.0);
                const double curvature = std::clamp(
                    params.value(QStringLiteral("curvature")).toDouble(0.5),
                    -1.0, 1.0);
                const bool arrow =
                    params.value(QStringLiteral("arrow")).toBool(false);
                const double arrowSize = std::clamp(
                    params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                    2.0, 30.0);
                for (const Point& point : points) {
                    if (!point.hasEnd) continue;
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color, width, lineStyle(),
                                        Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    const QPointF start = at(point.x, point.y);
                    const QPointF end = at(point.xend, point.yend);
                    const double dx = end.x() - start.x();
                    const double dy = end.y() - start.y();
                    const double length = std::hypot(dx, dy);
                    QPointF control = (start + end) / 2.0;
                    if (length > 0.0) {
                        const double nx = -dy / length;
                        const double ny = dx / length;
                        control += QPointF(nx, ny) *
                                   (curvature * length * 0.5);
                    }
                    QPainterPath path;
                    path.moveTo(start);
                    path.quadTo(control, end);
                    painter.drawPath(path);
                    if (arrow)
                        drawArrowHead(painter, end, control, arrowSize, color);
                    const QString text = connectorLabel(point);
                    if (!text.isEmpty()) {
                        const double t = std::clamp(
                            params.contains(QStringLiteral("label_pos"))
                                ? params.value(QStringLiteral("label_pos")).toDouble(0.5)
                                : params.value(QStringLiteral("label.pos")).toDouble(0.5),
                            0.0, 1.0);
                        const QPointF position =
                            start * ((1 - t) * (1 - t)) +
                            control * (2 * (1 - t) * t) +
                            end * (t * t);
                        const QPointF tangent =
                            (control - start) * (2 * (1 - t)) +
                            (end - control) * (2 * t);
                        double degrees = params.contains(
                                             QStringLiteral("angle"))
                            ? params.value(QStringLiteral("angle")).toDouble()
                            : readableAngle(
                                  std::atan2(tangent.y(), tangent.x()) *
                                  180.0 / 3.14159265358979323846);
                        drawLineLabel(text, position, degrees);
                    }
                }
            } else if (geom == QLatin1String("bin2d")) {
                if (layerIndex >= binGrids.size() || !haveBinCount) continue;
                const BinGrid& grid = binGrids[layerIndex];
                if (grid.nx <= 0 || grid.ny <= 0) continue;
                const double countLow = binCountMaximum > binCountMinimum
                    ? binCountMinimum : 0.0;
                for (auto it = grid.counts.constBegin();
                     it != grid.counts.constEnd(); ++it) {
                    const double count = it.value();
                    if (!(count > 0.0)) continue;
                    const int ix = int(it.key() % 100000);
                    const int iy = int(it.key() / 100000);
                    const double x0 = xMin + ix * grid.wx;
                    const double x1 = x0 + grid.wx;
                    const double y0 = yMin + iy * grid.wy;
                    const double y1 = y0 + grid.wy;
                    QColor color = gradientColor(
                        count, countLow, binCountMaximum, binColorScale);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color.darker(115), 0.5));
                    painter.setBrush(color);
                    const double sx0 = mx(x0);
                    const double sx1 = mx(x1);
                    const double sy0 = my(y0);
                    const double sy1 = my(y1);
                    painter.drawRect(
                        QRectF(QPointF(std::min(sx0, sx1),
                                       std::min(sy0, sy1)),
                               QPointF(std::max(sx0, sx1),
                                       std::max(sy0, sy1))));
                }
            } else if (geom == QLatin1String("hex")) {
                if (layerIndex >= hexGrids.size() || !haveBinCount) continue;
                const HexGrid& grid = hexGrids[layerIndex];
                if (grid.counts.isEmpty()) continue;
                const double countLow = binCountMaximum > binCountMinimum
                    ? binCountMinimum : 0.0;
                const double dx = 1.5 * grid.radius;
                const double dy = std::sqrt(3.0) * grid.radius;
                for (auto it = grid.counts.constBegin();
                     it != grid.counts.constEnd(); ++it) {
                    const double count = it.value();
                    if (!(count > 0.0)) continue;
                    const int cx = int(it.key() % 100000) - 50000;
                    const int cy = int(it.key() / 100000) - 50000;
                    const double offset =
                        (std::abs(cx) % 2) != 0 ? 0.5 : 0.0;
                    const double centerX = xMin + cx * dx;
                    const double centerY = yMin + (cy + offset) * dy;
                    QPolygonF polygon;
                    for (int k = 0; k < 6; ++k) {
                        const double angle =
                            k * 3.14159265358979323846 / 3.0;
                        polygon << at(centerX +
                                          grid.radius * std::cos(angle),
                                      centerY +
                                          grid.radius * std::sin(angle));
                    }
                    QColor color = gradientColor(
                        count, countLow, binCountMaximum, binColorScale);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color.darker(115), 0.5));
                    painter.setBrush(color);
                    painter.drawPolygon(polygon);
                }
            } else if (geom == QLatin1String("tile")) {
                double tileW = params.value(QStringLiteral("width")).toDouble(0.0);
                double tileH = params.value(QStringLiteral("height")).toDouble(0.0);
                if (!(tileW > 0.0))
                    tileW = categoricalX ? 1.0 : axisStepFor(false) * 0.9;
                if (!(tileH > 0.0))
                    tileH = categoricalY ? 1.0 : axisStepFor(true) * 0.9;
                const double tileAlpha = params.contains(QStringLiteral("alpha"))
                    ? std::clamp(alpha, 0.05, 1.0) : 1.0;
                for (const Point& point : points) {
                    QColor color = fixedFill.isValid() ? fixedFill
                                                       : colorOf(point.index);
                    color.setAlphaF(tileAlpha);
                    const QColor outline = fixedColor.isValid()
                        ? fixedColor : color.darker(115);
                    painter.setPen(QPen(outline, 0.5));
                    painter.setBrush(color);
                    if (flip) {
                        const double v0 = mx(point.x - tileW / 2.0);
                        const double v1 = mx(point.x + tileW / 2.0);
                        const double h0 = my(point.y - tileH / 2.0);
                        const double h1 = my(point.y + tileH / 2.0);
                        painter.drawRect(
                            QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                                   QPointF(std::max(h0, h1), std::max(v0, v1))));
                    } else {
                        const double x0 = mx(point.x - tileW / 2.0);
                        const double x1 = mx(point.x + tileW / 2.0);
                        const double y0 = my(point.y - tileH / 2.0);
                        const double y1 = my(point.y + tileH / 2.0);
                        painter.drawRect(
                            QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                                   QPointF(std::max(x0, x1), std::max(y0, y1))));
                    }
                }
            } else if (geom == QLatin1String("summary")) {
                const QString method = params.contains(QStringLiteral("fun"))
                    ? params.value(QStringLiteral("fun")).toString()
                    : params.value(QStringLiteral("method")).toString();
                const QString error =
                    params.value(QStringLiteral("error")).toString();
                const QString minMethod =
                    params.value(QStringLiteral("fun.min")).toString();
                const QString maxMethod =
                    params.value(QStringLiteral("fun.max")).toString();
                const double configured =
                    params.value(QStringLiteral("width")).toDouble(0.0);
                double baseWidth = configured;
                if (!(baseWidth > 0.0)) {
                    if (categoricalX) {
                        baseWidth = 0.8;
                    } else {
                        const double step = axisStepFor(false);
                        baseWidth = step > 0.0 ? step * 0.6
                                               : (xMax - xMin) / 20.0;
                    }
                }
                baseWidth = std::clamp(baseWidth, (xMax - xMin) / 200.0,
                                       (xMax - xMin) / 3.0);
                std::map<std::pair<double, int>, QVector<double>> samples;
                for (const Point& point : points)
                    samples[{point.x, groupOf(point.index)}] << point.y;
                std::map<double, std::set<int>> xGroups;
                for (const Point& point : points)
                    xGroups[point.x].insert(groupOf(point.index));
                const bool dodge = layerGroupCount > 1 &&
                    params.value(QStringLiteral("position")).toString() !=
                        QLatin1String("identity");
                const double size = std::clamp(
                    params.value(QStringLiteral("size")).toDouble(4.0), 1.0,
                    12.0);
                const double lineWidth = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 4.0);
                for (const auto& entry : samples) {
                    double center = 0.0, low = 0.0, high = 0.0;
                    if (!summaryStats(entry.second, method, error, minMethod,
                                      maxMethod, &center, &low, &high))
                        continue;
                    const double x = entry.first.first;
                    const int group = entry.first.second;
                    double slot = baseWidth;
                    double centerX = x;
                    if (dodge) {
                        const std::set<int>& set = xGroups[x];
                        const int count = int(set.size());
                        const int position = int(std::distance(
                            set.begin(), set.find(group)));
                        slot = baseWidth / std::max(1, count);
                        centerX = x + (position - (count - 1) / 2.0) * slot;
                    }
                    QColor color = fixed.isValid() ? fixed
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    const double cap =
                        std::max((xMax - xMin) / 200.0, slot * 0.35);
                    painter.setPen(QPen(color, lineWidth, lineStyle(),
                                        Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawLine(at(centerX, low), at(centerX, high));
                    painter.drawLine(at(centerX - cap, low),
                                     at(centerX + cap, low));
                    painter.drawLine(at(centerX - cap, high),
                                     at(centerX + cap, high));
                    painter.setPen(QPen(color.darker(125), 0.8));
                    painter.setBrush(color);
                    painter.drawEllipse(at(centerX, center), size / 2.0,
                                        size / 2.0);
                }
            } else if (geom == QLatin1String("boxplot") ||
                       geom == QLatin1String("violin")) {
                const bool violin = geom == QLatin1String("violin");
                const double configured =
                    params.value(QStringLiteral("width")).toDouble(0.0);
                double baseWidth = configured;
                if (!(baseWidth > 0.0)) {
                    if (categoricalX) {
                        baseWidth = 0.8;
                    } else {
                        QVector<double> xs;
                        for (const Point& point : points) xs << point.x;
                        std::sort(xs.begin(), xs.end());
                        double step = 0.0;
                        for (int i = 1; i < xs.size(); ++i) {
                            const double delta = xs[i] - xs[i - 1];
                            if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
                        }
                        baseWidth = step > 0.0 ? step * 0.7
                                               : (xMax - xMin) / 20.0;
                    }
                }
                baseWidth = std::clamp(baseWidth, (xMax - xMin) / 200.0,
                                       (xMax - xMin) / 3.0);

                std::map<std::pair<double, int>, QVector<double>> samples;
                for (const Point& point : points)
                    samples[{point.x, groupOf(point.index)}] << point.y;
                std::map<double, std::set<int>> xGroups;
                for (const Point& point : points)
                    xGroups[point.x].insert(groupOf(point.index));
                const bool dodge = layerGroupCount > 1 &&
                    params.value(QStringLiteral("position")).toString() !=
                        QLatin1String("identity");
                const bool notch = params.value(QStringLiteral("notch")).toBool(false);
                const bool varwidth =
                    params.value(QStringLiteral("varwidth")).toBool(false);
                double maxSqrt = 0.0;
                if (varwidth) {
                    for (const auto& sample : samples)
                        maxSqrt = std::max(maxSqrt,
                                           std::sqrt(double(sample.second.size())));
                }

                auto quantile = [](const QVector<double>& sorted, double p) {
                    if (sorted.isEmpty()) return 0.0;
                    const double position = (sorted.size() - 1) * p;
                    const int lower = int(std::floor(position));
                    const int upper = int(std::ceil(position));
                    return sorted[lower] +
                           (sorted[upper] - sorted[lower]) * (position - lower);
                };
                for (auto& entry : samples) {
                    QVector<double> values = entry.second;
                    std::sort(values.begin(), values.end());
                    if (values.isEmpty()) continue;
                    if (violin && values.size() < 2) continue;
                    const double x = entry.first.first;
                    const int group = entry.first.second;
                    double slot = baseWidth;
                    double center = x;
                    if (dodge) {
                        const std::set<int>& set = xGroups[x];
                        const int count = int(set.size());
                        const int position = int(std::distance(set.begin(),
                                                               set.find(group)));
                        slot = baseWidth / std::max(1, count);
                        center = x + (position - (count - 1) / 2.0) * slot;
                    }
                    if (!violin && varwidth && maxSqrt > 0.0)
                        slot *= std::sqrt(double(values.size())) / maxSqrt;
                    QColor fill = fixedFill.isValid()
                        ? fixedFill
                        : (continuousColor
                               ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                               colorMinimum, colorMaximum, scale)
                               : palette[group % palette.size()]);
                    const QColor outline = fixedColor.isValid()
                        ? fixedColor : fill.darker(135);
                    const double lineWidth = std::clamp(
                        params.value(QStringLiteral("linewidth")).toDouble(1.0),
                        0.5, 4.0);
                    const double fillAlpha = params.contains(QStringLiteral("alpha"))
                        ? std::clamp(alpha, 0.05, 1.0)
                        : (violin ? 0.45 : 0.6);
                    fill.setAlphaF(fillAlpha);
                    if (!violin) {
                        const double q1 = quantile(values, 0.25);
                        const double median = quantile(values, 0.5);
                        const double q3 = quantile(values, 0.75);
                        const double iqr = q3 - q1;
                        const double coef = std::max(
                            0.0,
                            params.value(QStringLiteral("coef")).toDouble(1.5));
                        const double lowFence = q1 - coef * iqr;
                        const double highFence = q3 + coef * iqr;
                        double whiskerLow = values.first();
                        double whiskerHigh = values.last();
                        for (double value : values)
                            if (value >= lowFence) { whiskerLow = value; break; }
                        for (int i = values.size() - 1; i >= 0; --i)
                            if (values[i] <= highFence) { whiskerHigh = values[i]; break; }
                        const double notchHalf = notch && iqr > 0.0
                            ? std::min(1.58 * iqr /
                                           std::sqrt(double(values.size())),
                                       iqr / 2.0)
                            : 0.0;
                        const bool notched = notchHalf > 0.0;
                        painter.setPen(QPen(outline, lineWidth));
                        painter.setBrush(fill);
                        if (flip) {
                            const double v0 = mx(center - slot / 2.0);
                            const double v1 = mx(center + slot / 2.0);
                            const double h0 = my(q1);
                            const double h1 = my(q3);
                            const double top = std::min(v0, v1);
                            const double bottom = std::max(v0, v1);
                            const double left = std::min(h0, h1);
                            const double right = std::max(h0, h1);
                            if (notched) {
                                const double middle = mx(center);
                                const double medianX = my(median);
                                const double notchLow = my(median - notchHalf);
                                const double notchHigh = my(median + notchHalf);
                                QPolygonF polygon;
                                polygon << QPointF(left, top)
                                        << QPointF(notchLow, top)
                                        << QPointF(medianX, middle)
                                        << QPointF(notchHigh, top)
                                        << QPointF(right, top)
                                        << QPointF(right, bottom)
                                        << QPointF(notchHigh, bottom)
                                        << QPointF(medianX, middle)
                                        << QPointF(notchLow, bottom)
                                        << QPointF(left, bottom);
                                painter.drawPolygon(polygon);
                            } else {
                                painter.drawRect(QRectF(QPointF(left, top),
                                                        QPointF(right, bottom)));
                            }
                            painter.drawLine(QPointF(my(median), top),
                                             QPointF(my(median), bottom));
                            const double middle = mx(center);
                            const double cap = (bottom - top) / 4.0;
                            painter.drawLine(QPointF(my(q3), middle),
                                             QPointF(my(whiskerHigh), middle));
                            painter.drawLine(QPointF(my(q1), middle),
                                             QPointF(my(whiskerLow), middle));
                            painter.drawLine(QPointF(my(whiskerHigh), middle - cap),
                                             QPointF(my(whiskerHigh), middle + cap));
                            painter.drawLine(QPointF(my(whiskerLow), middle - cap),
                                             QPointF(my(whiskerLow), middle + cap));
                            painter.setBrush(outline);
                            painter.setPen(QPen(outline, 0.8));
                            for (double value : values) {
                                if (value >= lowFence && value <= highFence) continue;
                                painter.drawEllipse(QPointF(my(value), middle),
                                                    2.2, 2.2);
                            }
                        } else {
                            const double left = mx(center - slot / 2.0);
                            const double right = mx(center + slot / 2.0);
                            const double top = my(q3);
                            const double bottom = my(q1);
                            if (notched) {
                                const double middle = mx(center);
                                const double medianY = my(median);
                                const double notchLow = my(median - notchHalf);
                                const double notchHigh = my(median + notchHalf);
                                QPolygonF polygon;
                                polygon << QPointF(left, bottom)
                                        << QPointF(left, notchLow)
                                        << QPointF(middle, medianY)
                                        << QPointF(left, notchHigh)
                                        << QPointF(left, top)
                                        << QPointF(right, top)
                                        << QPointF(right, notchHigh)
                                        << QPointF(middle, medianY)
                                        << QPointF(right, notchLow)
                                        << QPointF(right, bottom);
                                painter.drawPolygon(polygon);
                            } else {
                                painter.drawRect(
                                    QRectF(QPointF(left, std::min(top, bottom)),
                                           QPointF(right, std::max(top, bottom))));
                            }
                            painter.drawLine(QPointF(left, my(median)),
                                             QPointF(right, my(median)));
                            const double middle = mx(center);
                            const double cap = (right - left) / 4.0;
                            painter.drawLine(QPointF(middle, my(q3)),
                                             QPointF(middle, my(whiskerHigh)));
                            painter.drawLine(QPointF(middle, my(q1)),
                                             QPointF(middle, my(whiskerLow)));
                            painter.drawLine(QPointF(middle - cap, my(whiskerHigh)),
                                             QPointF(middle + cap, my(whiskerHigh)));
                            painter.drawLine(QPointF(middle - cap, my(whiskerLow)),
                                             QPointF(middle + cap, my(whiskerLow)));
                            const double outlierSize = std::clamp(
                                params.value(QStringLiteral("outlier.size"))
                                    .toDouble(2.2),
                                1.0, 6.0);
                            const QColor outlierColor(
                                params.value(QStringLiteral("outlier.color"))
                                    .toString());
                            const QColor dot = outlierColor.isValid()
                                ? outlierColor : outline;
                            painter.setBrush(dot);
                            painter.setPen(QPen(dot.darker(120), 0.8));
                            for (double value : values) {
                                if (value >= lowFence && value <= highFence) continue;
                                painter.drawEllipse(QPointF(middle, my(value)),
                                                    outlierSize, outlierSize);
                            }
                        }
                    } else {
                        double sum = 0.0;
                        for (double value : values) sum += value;
                        const double mean = sum / values.size();
                        double variance = 0.0;
                        for (double value : values)
                            variance += (value - mean) * (value - mean);
                        variance /= std::max(1, int(values.size()) - 1);
                        double bandwidth = 1.06 * std::sqrt(variance) *
                                           std::pow(double(values.size()), -0.2);
                        if (!(bandwidth > 0.0))
                            bandwidth = std::max(
                                1e-9, (values.last() - values.first()) / 5.0);
                        bandwidth *= std::clamp(
                            params.value(QStringLiteral("adjust"))
                                .toDouble(1.0),
                            0.05, 10.0);
                        double low = values.first() - 2.0 * bandwidth;
                        double high = values.last() + 2.0 * bandwidth;
                        if (low == high) { low -= 1.0; high += 1.0; }
                        const int steps = 64;
                        QVector<double> density(steps + 1);
                        double maximum = 0.0;
                        for (int i = 0; i <= steps; ++i) {
                            const double y = low + (high - low) * i / steps;
                            double total = 0.0;
                            for (double value : values) {
                                const double z = (y - value) / bandwidth;
                                total += std::exp(-0.5 * z * z);
                            }
                            density[i] = total /
                                (values.size() * bandwidth * 2.50662827463);
                            maximum = std::max(maximum, density[i]);
                        }
                        if (maximum <= 0.0) continue;
                        const double centerPx = mx(center);
                        const double half = std::abs(mx(center + slot / 2.0) -
                                                     centerPx);
                        QPolygonF polygon;
                        for (int i = 0; i <= steps; ++i) {
                            const double y = low + (high - low) * i / steps;
                            const double offset = half * density[i] / maximum;
                            polygon << (flip
                                ? QPointF(my(y), centerPx + offset)
                                : QPointF(centerPx + offset, my(y)));
                        }
                        for (int i = steps; i >= 0; --i) {
                            const double y = low + (high - low) * i / steps;
                            const double offset = half * density[i] / maximum;
                            polygon << (flip
                                ? QPointF(my(y), centerPx - offset)
                                : QPointF(centerPx - offset, my(y)));
                        }
                        painter.setPen(QPen(outline, lineWidth));
                        painter.setBrush(fill);
                        painter.drawPolygon(polygon);
                    }
                }
            } else if (geom == QLatin1String("errorbar")) {
                const double width = std::clamp(
                    params.value(QStringLiteral("width")).toDouble(5.0), 1.0, 16.0);
                for (const Point& point : points) {
                    if (!point.hasLo || !point.hasHi) continue;
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    painter.setPen(QPen(color, std::clamp(
                        params.value(QStringLiteral("linewidth")).toDouble(1.2), 0.5, 4.0),
                        lineStyle()));
                    const QPointF top = at(point.x, point.hi);
                    const QPointF bottom = at(point.x, point.lo);
                    painter.drawLine(top, bottom);
                    if (flip) {
                        painter.drawLine(QPointF(top.x(), top.y() - width),
                                         QPointF(top.x(), top.y() + width));
                        painter.drawLine(QPointF(bottom.x(), bottom.y() - width),
                                         QPointF(bottom.x(), bottom.y() + width));
                    } else {
                        painter.drawLine(QPointF(top.x() - width, top.y()),
                                         QPointF(top.x() + width, top.y()));
                        painter.drawLine(QPointF(bottom.x() - width, bottom.y()),
                                         QPointF(bottom.x() + width, bottom.y()));
                    }
                }
            } else if (geom == QLatin1String("rug")) {
                const QString sides =
                    params.value(QStringLiteral("sides")).toString().isEmpty()
                        ? QStringLiteral("bl")
                        : params.value(QStringLiteral("sides")).toString();
                const double length = std::clamp(
                    params.value(QStringLiteral("length")).toDouble(0.03),
                    0.005, 0.2);
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.0),
                    0.5, 3.0);
                const bool bottom = sides.contains(QLatin1Char('b'));
                const bool left = sides.contains(QLatin1Char('l'));
                const bool top = sides.contains(QLatin1Char('t'));
                const bool rightSide = sides.contains(QLatin1Char('r'));
                for (const Point& point : points) {
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    color.setAlphaF(std::clamp(alpha, 0.02, 1.0));
                    painter.setPen(QPen(color, width));
                    const double alongX = mx(point.x);
                    const double alongY = my(point.y);
                    auto horizontalTick = [&](double position, bool fromLeft,
                                              bool fromRight) {
                        if (fromLeft)
                            painter.drawLine(
                                QPointF(plot.left(), position),
                                QPointF(plot.left() + length * plot.width(),
                                        position));
                        if (fromRight)
                            painter.drawLine(
                                QPointF(plot.right(), position),
                                QPointF(plot.right() - length * plot.width(),
                                        position));
                    };
                    auto verticalTick = [&](double position, bool fromBottom,
                                            bool fromTop) {
                        if (fromBottom)
                            painter.drawLine(
                                QPointF(position, plot.bottom()),
                                QPointF(position,
                                        plot.bottom() - length * plot.height()));
                        if (fromTop)
                            painter.drawLine(
                                QPointF(position, plot.top()),
                                QPointF(position,
                                        plot.top() + length * plot.height()));
                    };
                    if (flip) {
                        horizontalTick(alongX, left, rightSide);
                        verticalTick(alongY, bottom, top);
                    } else {
                        verticalTick(alongX, bottom, top);
                        horizontalTick(alongY, left, rightSide);
                    }
                }
            } else if (geom == QLatin1String("linerange") ||
                       geom == QLatin1String("pointrange")) {
                const bool drawPoint =
                    geom == QLatin1String("pointrange");
                const double width = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.4),
                    0.5, 4.0);
                const double size = std::clamp(
                    params.value(QStringLiteral("size")).toDouble(5.0), 1.0,
                    14.0);
                for (const Point& point : points) {
                    if (!point.hasLo || !point.hasHi) continue;
                    QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                    painter.setPen(QPen(color, width, lineStyle(),
                                        Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawLine(at(point.x, point.lo),
                                     at(point.x, point.hi));
                    if (drawPoint) {
                        painter.setPen(QPen(color.darker(125), 0.8));
                        painter.setBrush(color);
                        painter.drawEllipse(at(point.x, point.y),
                                            size / 2.0, size / 2.0);
                    }
                }
            } else if (geom == QLatin1String("abline")) {
                const double slope =
                    params.value(QStringLiteral("slope")).toDouble(1.0);
                const double intercept =
                    params.value(QStringLiteral("intercept")).toDouble(0.0);
                QColor color = fixed.isValid() ? fixed : palette[0];
                painter.setPen(QPen(color, std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2),
                    0.5, 4.0), lineStyle()));
                QPainterPath path;
                bool started = false;
                for (int i = 0; i <= 64; ++i) {
                    const double xValue = xMin + (xMax - xMin) * i / 64.0;
                    const double dataX = untransform(xValue, xTransKind);
                    const double dataY = intercept + slope * dataX;
                    if (yTransKind == 1 && dataY <= 0.0) {
                        started = false;
                        continue;
                    }
                    const QPointF screen = at(xValue, transform(dataY, yTransKind));
                    if (!started) {
                        path.moveTo(screen);
                        started = true;
                    } else {
                        path.lineTo(screen);
                    }
                }
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(path);
                const QString text =
                    params.value(QStringLiteral("label")).toString();
                if (!text.isEmpty()) {
                    const double labelX = params.contains(
                                              QStringLiteral("label_x"))
                        ? params.value(QStringLiteral("label_x")).toDouble()
                        : untransform((xMin + xMax) / 2.0, xTransKind);
                    const double labelY = intercept + slope * labelX;
                    if (!(yTransKind == 1 && labelY <= 0.0) &&
                        labelX >= untransform(xMin, xTransKind) &&
                        labelX <= untransform(xMax, xTransKind)) {
                        const double x0 = untransform(xMin, xTransKind);
                        const double x1 = untransform(xMax, xTransKind);
                        const double y0 = intercept + slope * x0;
                        const double y1 = intercept + slope * x1;
                        double degrees = params.contains(
                                             QStringLiteral("angle"))
                            ? params.value(QStringLiteral("angle")).toDouble()
                            : readableAngle(
                                  std::atan2(
                                      at(transform(x1, xTransKind),
                                         transform(y1, yTransKind)).y() -
                                          at(transform(x0, xTransKind),
                                             transform(y0, yTransKind)).y(),
                                      at(transform(x1, xTransKind),
                                         transform(y1, yTransKind)).x() -
                                          at(transform(x0, xTransKind),
                                             transform(y0, yTransKind)).x()) *
                                  180.0 / 3.14159265358979323846);
                        drawLineLabel(text,
                                      at(transform(labelX, xTransKind),
                                         transform(labelY, yTransKind)),
                                      degrees);
                    }
                }
            } else if (geom == QLatin1String("hline") || geom == QLatin1String("vline")) {
                const bool horizontal = geom == QLatin1String("hline");
                const double raw = horizontal
                    ? params.value(QStringLiteral("yintercept")).toDouble()
                    : params.value(QStringLiteral("xintercept")).toDouble();
                if ((horizontal ? yTransKind : xTransKind) == 1 && raw <= 0.0) continue;
                const double value = transform(raw, horizontal ? yTransKind : xTransKind);
                QColor color = fixed.isValid() ? fixed : palette[0];
                painter.setPen(QPen(color, std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2), 0.5, 4.0),
                    lineStyle()));
                if (flip) {
                    if (horizontal)
                        painter.drawLine(QPointF(my(value), plot.top()),
                                         QPointF(my(value), plot.bottom()));
                    else
                        painter.drawLine(QPointF(plot.left(), mx(value)),
                                         QPointF(plot.right(), mx(value)));
                } else if (horizontal) {
                    painter.drawLine(QPointF(plot.left(), my(value)),
                                     QPointF(plot.right(), my(value)));
                } else {
                    painter.drawLine(QPointF(mx(value), plot.top()),
                                     QPointF(mx(value), plot.bottom()));
                }
            } else if (geom == QLatin1String("text") ||
                       geom == QLatin1String("label")) {
                const bool boxed = geom == QLatin1String("label");
                QFont textFont = font;
                textFont.setPointSizeF(std::clamp(
                    params.value(QStringLiteral("size")).toDouble(9.0), 6.0, 24.0));
                painter.setFont(textFont);
                const QFontMetrics textMetrics(textFont);
                const QColor background = surfaceDark
                    ? QColor("#1e1e1e") : QColor("#ffffff");
                const QColor labelFill =
                    fixedFill.isValid() ? fixedFill : background;
                const double labelPadding = std::clamp(
                    params.value(QStringLiteral("label.padding")).toDouble(4.0),
                    0.0, 20.0);
                const double labelRadius = std::clamp(
                    params.value(QStringLiteral("label.radius")).toDouble(3.0),
                    0.0, 12.0);
                const double labelBorder = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(0.8),
                    0.0, 4.0);
                QString position =
                    params.value(QStringLiteral("position")).toString();
                const QString stat =
                    params.value(QStringLiteral("stat")).toString().toLower();
                const bool fillPosition = position == QLatin1String("fill");
                const bool stackPosition =
                    position == QLatin1String("stack") || fillPosition;
                const bool dodgePosition =
                    position == QLatin1String("dodge");
                const bool percent = stat == QLatin1String("percent") ||
                                     fillPosition;
                const bool count = stat == QLatin1String("count");
                QHash<double, double> positiveTotal;
                QHash<double, double> negativeTotal;
                if (percent) {
                    for (const Point& point : points) {
                        if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                        else negativeTotal[point.x] += -point.y;
                    }
                }
                std::map<std::pair<double, int>, int> counts;
                if (count) {
                    for (const Point& point : points)
                        counts[{point.x, groupOf(point.index)}] += 1;
                }
                auto valueOf = [&](const Point& point) {
                    if (count && yName.isEmpty())
                        return double(counts[{point.x, groupOf(point.index)}]);
                    return point.y;
                };
                QHash<double, double> countTotals;
                if (count && yName.isEmpty()) {
                    for (const Point& point : points)
                        countTotals[point.x] += valueOf(point);
                }
                std::map<double, std::set<int>> xGroups;
                if (dodgePosition)
                    for (const Point& point : points)
                        xGroups[point.x].insert(groupOf(point.index));
                double labelWidth = 0.0;
                if (dodgePosition) {
                    QVector<double> xs;
                    for (const Point& point : points) xs << point.x;
                    std::sort(xs.begin(), xs.end());
                    for (int i = 1; i < xs.size(); ++i) {
                        const double delta = xs[i] - xs[i - 1];
                        if (delta > 0.0 &&
                            (labelWidth == 0.0 || delta < labelWidth))
                            labelWidth = delta;
                    }
                    if (!(labelWidth > 0.0))
                        labelWidth = (xMax - xMin) / 20.0;
                    labelWidth *= 0.8;
                }
                auto drawLabel = [&](const Point& point, double x, double y,
                                     double value, double total) {
                    QString label = labelOf(point.index);
                    if (label.isEmpty())
                        label = params.value(QStringLiteral("label")).toString();
                    if (label.isEmpty()) {
                        if (count) {
                            label = QString::number(
                                counts[{point.x, groupOf(point.index)}]);
                        } else if (percent) {
                            const double share =
                                total > 0.0 ? 100.0 * value / total : 0.0;
                            label = QString::number(share, 'f', 1) +
                                    QLatin1Char('%');
                        } else {
                            label = format(point.y, yMax - yMin);
                        }
                    }
                    QColor color = boxed
                        ? (fixedColor.isValid() ? fixedColor
                                                : colorOf(point.index))
                        : (fixed.isValid() ? fixed : colorOf(point.index));
                    const double nudgeX =
                        params.value(QStringLiteral("nudge_x")).toDouble(4.0);
                    const double nudgeY =
                        params.value(QStringLiteral("nudge_y")).toDouble(-4.0);
                    const double angle =
                        params.value(QStringLiteral("angle")).toDouble(0.0);
                    const QString hjust =
                        params.value(QStringLiteral("hjust")).toString().toLower();
                    const QString vjust =
                        params.value(QStringLiteral("vjust")).toString().toLower();
                    const QRectF bounds = textMetrics.boundingRect(label);
                    double shiftX = 0.0;
                    if (hjust == QLatin1String("center"))
                        shiftX = -bounds.width() / 2.0;
                    else if (hjust == QLatin1String("right"))
                        shiftX = -bounds.width();
                    double baselineY = 0.0;
                    if (vjust == QLatin1String("top"))
                        baselineY = textMetrics.ascent();
                    else if (vjust == QLatin1String("middle"))
                        baselineY = textMetrics.ascent() - bounds.height() / 2.0;
                    else if (vjust == QLatin1String("bottom"))
                        baselineY = -textMetrics.descent();
                    const QPointF anchor = at(x, y) + QPointF(nudgeX, nudgeY);
                    if (boxed && angle == 0.0) {
                        QRectF box = bounds;
                        box.adjust(-labelPadding, -labelPadding / 2.0,
                                   labelPadding, labelPadding / 2.0);
                        box.moveCenter(anchor + QPointF(shiftX, baselineY));
                        const QRectF limits = plot.adjusted(1, 1, -1, -1);
                        if (box.width() <= limits.width()) {
                            if (box.left() < limits.left())
                                box.translate(limits.left() - box.left(), 0.0);
                            else if (box.right() > limits.right())
                                box.translate(
                                    limits.right() - box.right(), 0.0);
                        }
                        if (box.height() <= limits.height()) {
                            if (box.top() < limits.top())
                                box.translate(0.0, limits.top() - box.top());
                            else if (box.bottom() > limits.bottom())
                                box.translate(
                                    0.0, limits.bottom() - box.bottom());
                        }
                        painter.setPen(QPen(color, labelBorder));
                        painter.setBrush(labelFill);
                        painter.drawRoundedRect(box, labelRadius, labelRadius);
                        painter.setPen(color);
                        painter.drawText(box, Qt::AlignCenter, label);
                    } else {
                        painter.save();
                        painter.translate(anchor);
                        painter.rotate(angle);
                        if (boxed) {
                            QRectF box = bounds;
                            box.adjust(-labelPadding, -labelPadding / 2.0,
                                       labelPadding, labelPadding / 2.0);
                            box.moveCenter(QPointF(shiftX, baselineY));
                            painter.setPen(QPen(color, labelBorder));
                            painter.setBrush(labelFill);
                            painter.drawRoundedRect(box, labelRadius,
                                                    labelRadius);
                            painter.setPen(color);
                            painter.drawText(box, Qt::AlignCenter, label);
                        } else {
                            painter.setPen(color);
                            painter.drawText(QPointF(shiftX, baselineY), label);
                        }
                        painter.restore();
                    }
                };
                if (stackPosition) {
                    QHash<double, double> positiveBase;
                    QHash<double, double> negativeBase;
                    for (int group = 0; group < layerGroupCount; ++group) {
                        for (const Point& point : points) {
                            if (groupOf(point.index) != group) continue;
                            double value = valueOf(point);
                            double total = 1.0;
                            if (percent) {
                                total = countTotals.contains(point.x)
                                    ? countTotals.value(point.x)
                                    : (value >= 0.0
                                           ? positiveTotal.value(point.x)
                                           : negativeTotal.value(point.x));
                                value = total > 0.0 ? value / total : 0.0;
                            }
                            double low = 0.0;
                            double high = 0.0;
                            if (value >= 0.0) {
                                low = positiveBase.value(point.x);
                                high = low + value;
                                positiveBase[point.x] = high;
                            } else {
                                high = negativeBase.value(point.x);
                                low = high + value;
                                negativeBase[point.x] = low;
                            }
                            drawLabel(point, point.x, (low + high) / 2.0,
                                      point.y, total);
                        }
                    }
                } else {
                    for (const Point& point : points) {
                        double x = point.x;
                        if (dodgePosition) {
                            const std::set<int>& set = xGroups[point.x];
                            const int count = int(set.size());
                            const int index = int(std::distance(
                                set.begin(), set.find(groupOf(point.index))));
                            const double slot =
                                labelWidth / std::max(1, count);
                            x += (index - (count - 1) / 2.0) * slot;
                        }
                        const double pointValue = valueOf(point);
                        double total = 1.0;
                        if (percent)
                            total = countTotals.contains(point.x)
                                ? countTotals.value(point.x)
                                : (pointValue >= 0.0
                                       ? positiveTotal.value(point.x)
                                       : negativeTotal.value(point.x));
                        drawLabel(point, x, pointValue, pointValue, total);
                    }
                }
                painter.setFont(font);
            } else {
                return fail(QStringLiteral("ggnative: unsupported geom '%1'").arg(geom));
            }
        }
        painter.restore();

        painter.setPen(ink);
        int headerX = 10;
        if (!tag.isEmpty()) {
            QFont tagFont = font;
            tagFont.setBold(true);
            tagFont.setPointSize(font.pointSize() + 4);
            painter.setFont(tagFont);
            painter.setPen(ink);
            const QFontMetrics tagMetrics(tagFont);
            const int tagWidth = tagMetrics.horizontalAdvance(tag);
            painter.drawText(QRectF(10, 4, tagWidth + 6, metrics.height() + 6),
                             Qt::AlignLeft | Qt::AlignVCenter, tag);
            headerX = 10 + tagWidth + 10;
            painter.setFont(font);
        }
        if (!title.isEmpty()) {
            QFont titleFont = font;
            titleFont.setBold(true);
            titleFont.setPointSize(plotTitleSize > 0 ? plotTitleSize
                                                     : font.pointSize() + 2);
            painter.setFont(titleFont);
            painter.drawText(
                QRectF(headerX, 4, size.width() - headerX - 10,
                       metrics.height() + 6),
                Qt::AlignLeft | Qt::AlignVCenter, title);
            painter.setFont(font);
        }
        if (!subtitle.isEmpty()) {
            painter.setPen(QColor(ink.red(), ink.green(), ink.blue(), 170));
            painter.drawText(
                QRectF(headerX,
                       4 + (hasHeaderLine ? metrics.height() + 7 : 0),
                       size.width() - headerX - 10, metrics.height()),
                Qt::AlignLeft | Qt::AlignVCenter, subtitle);
        }
        painter.setFont(font);
        if (showAxes) {
            painter.setPen(ink);
            const QString bottomLabel = flip ? yLabel : xLabel;
            const QString leftLabel = flip ? xLabel : yLabel;
            painter.drawText(
                QRectF(plot.left(), plot.bottom() + 4 + metrics.height(),
                       plot.width(), metrics.height()),
                Qt::AlignHCenter | Qt::AlignTop, bottomLabel);
            if (!leftLabel.isEmpty()) {
                painter.save();
                painter.translate(4 + axisInkX, plot.center().y());
                painter.rotate(-90);
                painter.drawText(
                    QRectF(-plot.height() / 2.0, 0, plot.height(),
                           metrics.height() + 2),
                    Qt::AlignCenter, leftLabel);
                painter.restore();
            }
        }
        if (secondaryRight) {
            const bool yAxis = hasSecondaryY && !flip;
            const QJsonObject& scaleSpec = yAxis ? yScaleSpec : xScaleSpec;
            const QVector<double>& ticks = yAxis ? yTicks : xTicks;
            const int kind = yAxis ? yTransKind : xTransKind;
            const double multiplier =
                scaleSpec.value(QStringLiteral("secAxis")).toDouble();
            const double offset =
                scaleSpec.value(QStringLiteral("secOffset")).toDouble();
            const double span = std::abs(multiplier) *
                std::abs(untransform(yAxis ? yMax : xMax, kind) -
                         untransform(yAxis ? yMin : xMin, kind));
            painter.setFont(tickFont);
            painter.setPen(ink);
            for (double tick : ticks) {
                if (tick < (yAxis ? yMin : xMin) ||
                    tick > (yAxis ? yMax : xMax))
                    continue;
                const double position = yAxis ? ay(tick) : fx(tick);
                const double value =
                    offset + multiplier * untransform(tick, kind);
                painter.drawLine(QPointF(plot.right(), position),
                                 QPointF(plot.right() + 3, position));
                painter.drawText(
                    QRectF(plot.right() + 6,
                           position - metrics.height() / 2.0, 62,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    format(value, span));
            }
            const QString secondaryTitle =
                scaleSpec.value(QStringLiteral("secTitle")).toString();
            if (!secondaryTitle.isEmpty()) {
                painter.save();
                painter.translate(size.width() - 6, plot.center().y());
                painter.rotate(90);
                painter.drawText(
                    QRectF(-plot.height() / 2.0, 0, plot.height(),
                           metrics.height() + 2),
                    Qt::AlignCenter, secondaryTitle);
                painter.restore();
            }
            painter.setFont(font);
        }
        if (secondaryTop) {
            const bool yAxis = hasSecondaryY && flip;
            const QJsonObject& scaleSpec = yAxis ? yScaleSpec : xScaleSpec;
            const QVector<double>& ticks = yAxis ? yTicks : xTicks;
            const int kind = yAxis ? yTransKind : xTransKind;
            const double multiplier =
                scaleSpec.value(QStringLiteral("secAxis")).toDouble();
            const double offset =
                scaleSpec.value(QStringLiteral("secOffset")).toDouble();
            const double span = std::abs(multiplier) *
                std::abs(untransform(yAxis ? yMax : xMax, kind) -
                         untransform(yAxis ? yMin : xMin, kind));
            painter.setFont(tickFont);
            painter.setPen(ink);
            for (double tick : ticks) {
                if (tick < (yAxis ? yMin : xMin) ||
                    tick > (yAxis ? yMax : xMax))
                    continue;
                const double position = yAxis ? fy(tick) : ax(tick);
                const double value =
                    offset + multiplier * untransform(tick, kind);
                painter.drawLine(QPointF(position, plot.top() - 3),
                                 QPointF(position, plot.top()));
                painter.drawText(
                    QRectF(position - 50,
                           plot.top() - metrics.height() - 4, 100,
                           metrics.height()),
                    Qt::AlignHCenter | Qt::AlignBottom,
                    format(value, span));
            }
            if (!secondaryTopTitle.isEmpty()) {
                painter.drawText(
                    QRectF(plot.left(),
                           plot.top() - 2 * metrics.height() - 6,
                           plot.width(), metrics.height()),
                    Qt::AlignHCenter | Qt::AlignBottom,
                    secondaryTopTitle);
            }
            painter.setFont(font);
        }
        if (lightTheme || panelBorder) {
            painter.setPen(QPen(QColor(0, 0, 0, panelBorder ? 80 : 40), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(plot);
        }

        if (hasLegendContent) {
            const int legendX = legendLeft ? 10
                : (horizontalLegend ? int(plot.left())
                                    : int(plot.right() + 12 +
                                          secondarySpace));
            const int legendStartY = legendBottom
                ? int(plot.bottom()) + 4 + 2 * metrics.height()
                : (legendTop ? int(plot.top()) - legendHeight - 4
                             : int(plot.top()));
            const int legendRight = right - secondarySpace;
            const int titleWidth = horizontalLegend ? int(plot.width())
                : (legendLeft ? legendPanel - 20 : legendRight - 12);
            QStringList requestedOrder;
            const QJsonValue orderValue =
                labs.value(QStringLiteral("legendOrder"));
            if (orderValue.isArray()) {
                for (const QJsonValue& value : orderValue.toArray())
                    requestedOrder << value.toString().toLower();
            } else if (orderValue.isString()) {
                for (const QString& part :
                     orderValue.toString().split(QLatin1Char(',')))
                    requestedOrder << part.trimmed().toLower();
            }
            const QStringList defaultOrder{
                QStringLiteral("color"), QStringLiteral("size"),
                QStringLiteral("alpha"), QStringLiteral("shape"),
                QStringLiteral("count")};
            auto blockVisible = [&](const QString& name) {
                if (name == QLatin1String("color")) return hasColorLegend;
                if (name == QLatin1String("size")) return hasSizeLegend;
                if (name == QLatin1String("alpha")) return hasAlphaLegend;
                if (name == QLatin1String("shape")) return hasShapeLegend;
                if (name == QLatin1String("count")) return hasCountLegend;
                return false;
            };
            auto blockHeight = [&](const QString& name) {
                if (name == QLatin1String("color")) {
                    if (horizontalLegend) return colorBlockHeight;
                    if (continuousColor) {
                        const int contentStart =
                            legendStartY + legendTitleHeight;
                        const int barHeight = qMax(30, qMin(120,
                            int((plot.height() -
                                 (contentStart - plot.top())) / 2)));
                        return legendTitleHeight + barHeight + 6;
                    }
                    return legendTitleHeight +
                        std::min(8, int(legendGroups.size())) *
                            (metrics.height() + 3);
                }
                if (name == QLatin1String("size"))
                    return sizeTitleHeight + (horizontalLegend
                        ? metrics.height() : 3 * (metrics.height() + 3));
                if (name == QLatin1String("alpha"))
                    return alphaTitleHeight + (horizontalLegend
                        ? metrics.height() : 3 * (metrics.height() + 3));
                if (name == QLatin1String("shape"))
                    return shapeTitleHeight + (horizontalLegend
                        ? std::max(1, shapeRows) * (metrics.height() + 3)
                        : std::min(8, int(shapeLabels.size())) *
                              (metrics.height() + 3));
                if (name == QLatin1String("count"))
                    return countTitleHeight + (horizontalLegend
                        ? 10 + metrics.height() + 2 : 70);
                return 0;
            };
            QStringList resolvedOrder;
            for (const QString& name : requestedOrder) {
                if (blockVisible(name) && !resolvedOrder.contains(name))
                    resolvedOrder << name;
            }
            for (const QString& name : defaultOrder) {
                if (blockVisible(name) && !resolvedOrder.contains(name))
                    resolvedOrder << name;
            }
            int blockCount = 0;
            int fixedHeight = 0;
            int gradientCount = 0;
            for (const QString& name : resolvedOrder) {
                ++blockCount;
                const bool gradient = !horizontalLegend &&
                    ((name == QLatin1String("color") && continuousColor) ||
                     name == QLatin1String("count"));
                if (gradient)
                    ++gradientCount;
                else
                    fixedHeight += blockHeight(name);
            }
            const int gradientHeight = gradientCount > 0
                ? std::max(36, (int(plot.height()) - fixedHeight -
                                legendGap * std::max(0, blockCount - 1)) /
                                   gradientCount)
                : 0;
            auto finalHeight = [&](const QString& name) {
                const bool gradient = !horizontalLegend &&
                    ((name == QLatin1String("color") && continuousColor) ||
                     name == QLatin1String("count"));
                return gradient ? gradientHeight : blockHeight(name);
            };
            QHash<QString, int> blockStart;
            int cursorY = legendStartY;
            for (const QString& name : resolvedOrder) {
                blockStart[name] = cursorY;
                cursorY += finalHeight(name) + legendGap;
            }
            int legendY = blockStart.value(QStringLiteral("color"),
                                           legendStartY);
            int colorEndY = legendStartY;
            int sizeEndY = legendStartY;
            int alphaEndY = legendStartY;
            if (hasColorLegend) {
                if (!legendTitle.isEmpty()) {
                    QFont titleFont = font;
                    titleFont.setBold(true);
                    if (legendTitleSize > 0)
                        titleFont.setPointSize(legendTitleSize);
                    painter.setFont(titleFont);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, legendY, titleWidth, metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(legendTitle, Qt::ElideRight,
                                           qMax(10, titleWidth - 4)));
                    painter.setFont(font);
                    legendY += metrics.height() + 3;
                }
                if (horizontalLegend) {
                    if (continuousColor) {
                        const int barWidth = qMax(1, int(plot.width()));
                        const int barHeight = 10;
                        for (int i = 0; i < barWidth; ++i) {
                            const double t =
                                double(i) / qMax(1, barWidth - 1);
                            painter.setPen(gradientColor(
                                colorMinimum +
                                    (colorMaximum - colorMinimum) * t,
                                colorMinimum, colorMaximum, scale));
                            painter.drawLine(QPointF(legendX + i, legendY),
                                             QPointF(legendX + i,
                                                     legendY + barHeight));
                        }
                        painter.setPen(ink);
                        painter.drawText(
                            QRectF(legendX, legendY + barHeight + 2, 80,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignTop,
                            format(colorMinimum,
                                   colorMaximum - colorMinimum));
                        painter.drawText(
                            QRectF(legendX + barWidth - 80,
                                   legendY + barHeight + 2, 80,
                                   metrics.height()),
                            Qt::AlignRight | Qt::AlignTop,
                            format(colorMaximum,
                                   colorMaximum - colorMinimum));
                    } else {
                        const int count = std::min(8, int(legendGroups.size()));
                        for (int i = 0; i < count; ++i) {
                            const int col = i % legendColumns;
                            const int row = i / legendColumns;
                            const int ex =
                                int(plot.left()) + col * legendEntryWidth;
                            const int ey =
                                legendY + row * (metrics.height() + 3);
                            painter.setBrush(palette[i % palette.size()]);
                            painter.setPen(Qt::NoPen);
                            painter.drawEllipse(
                                QPointF(ex + 5,
                                        ey + metrics.height() / 2.0),
                                4, 4);
                            painter.setPen(ink);
                            painter.drawText(
                                QRectF(ex + 14, ey, legendEntryWidth - 16,
                                       metrics.height()),
                                Qt::AlignLeft | Qt::AlignVCenter,
                                metrics.elidedText(
                                    legendGroups[i], Qt::ElideRight,
                                    qMax(8, legendEntryWidth - 18)));
                        }
                    }
                    colorEndY = legendStartY + colorBlockHeight;
                } else if (continuousColor) {
                    const int colorStart = blockStart.value(
                        QStringLiteral("color"), legendStartY);
                    const int barHeight = std::max(
                        20, finalHeight(QStringLiteral("color")) -
                                (legendY - colorStart) - 6);
                    for (int i = 0; i < barHeight; ++i) {
                        const double t =
                            1.0 - double(i) / qMax(1, barHeight - 1);
                        painter.setPen(gradientColor(
                            colorMinimum +
                                (colorMaximum - colorMinimum) * t,
                            colorMinimum, colorMaximum, scale));
                        painter.drawLine(QPointF(legendX, legendY + i),
                                         QPointF(legendX + 10, legendY + i));
                    }
                    const int labelWidth =
                        legendLeft ? legendPanel - 20 : legendRight - 20;
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX + 16, legendY, labelWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(colorMaximum,
                               colorMaximum - colorMinimum));
                    painter.drawText(
                        QRectF(legendX + 16,
                               legendY + barHeight - metrics.height(),
                               labelWidth, metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(colorMinimum,
                               colorMaximum - colorMinimum));
                    colorEndY = legendY + barHeight + 6;
                } else {
                    const int entryWidth =
                        legendLeft ? legendPanel - 20 : legendRight - 18;
                    for (int i = 0;
                         i < qMin(8, int(legendGroups.size())); ++i) {
                        painter.setBrush(palette[i % palette.size()]);
                        painter.setPen(Qt::NoPen);
                        painter.drawEllipse(
                            QPointF(legendX + 5,
                                    legendY + metrics.height() / 2.0),
                            4, 4);
                        painter.setPen(ink);
                        painter.drawText(
                            QRectF(legendX + 14, legendY, entryWidth,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            metrics.elidedText(
                                legendGroups[i], Qt::ElideRight,
                                qMax(8, entryWidth - 2)));
                        legendY += metrics.height() + 3;
                    }
                    colorEndY = legendY;
                }
            }
            sizeEndY = colorEndY;
            if (hasSizeLegend) {
                int sizeY = blockStart.value(QStringLiteral("size"),
                                             legendStartY);
                if (!sizeLegendTitle.isEmpty()) {
                    QFont titleFont = font;
                    titleFont.setBold(true);
                    if (legendTitleSize > 0)
                        titleFont.setPointSize(legendTitleSize);
                    painter.setFont(titleFont);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, sizeY, titleWidth, metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(sizeLegendTitle, Qt::ElideRight,
                                           qMax(10, titleWidth - 4)));
                    painter.setFont(font);
                    sizeY += metrics.height() + 3;
                }
                const double values[3] = {
                    sizeMinimum, (sizeMinimum + sizeMaximum) / 2.0,
                    sizeMaximum};
                if (horizontalLegend) {
                    const int entryWidth =
                        qMax(80, int(plot.width()) / 3);
                    for (int i = 0; i < 3; ++i) {
                        const double radius =
                            sizeRadius(values[i], sizeLegendMax);
                        const double centerX =
                            legendX + i * entryWidth + radius + 4;
                        const double centerY =
                            sizeY + metrics.height() / 2.0;
                        painter.setPen(QPen(ink, 1));
                        QColor bubble = ink;
                        bubble.setAlphaF(0.35);
                        painter.setBrush(bubble);
                        painter.drawEllipse(QPointF(centerX, centerY),
                                            radius, radius);
                        painter.setPen(ink);
                        painter.drawText(
                            QRectF(centerX + radius + 4, sizeY, 60,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            format(values[i],
                                   sizeMaximum - sizeMinimum));
                    }
                } else {
                    for (int i = 0; i < 3; ++i) {
                        const double radius =
                            sizeRadius(values[i], sizeLegendMax);
                        const double rowY =
                            sizeY + i * (metrics.height() + 3);
                        const double centerX = legendX + 4 + radius;
                        const double centerY =
                            rowY + metrics.height() / 2.0;
                        painter.setPen(QPen(ink, 1));
                        QColor bubble = ink;
                        bubble.setAlphaF(0.35);
                        painter.setBrush(bubble);
                        painter.drawEllipse(QPointF(centerX, centerY),
                                            radius, radius);
                        painter.setPen(ink);
                        painter.drawText(
                            QRectF(legendX + 10 + radius * 2, rowY,
                                   titleWidth - radius * 2 - 10,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            format(values[i],
                                   sizeMaximum - sizeMinimum));
                    }
                }
                sizeEndY = sizeY + (horizontalLegend
                    ? metrics.height() : 3 * (metrics.height() + 3));
                painter.setFont(font);
            }
            alphaEndY = sizeEndY;
            if (hasAlphaLegend) {
                int alphaY = blockStart.value(QStringLiteral("alpha"),
                                              legendStartY);
                if (!alphaLegendTitle.isEmpty()) {
                    QFont titleFont = font;
                    titleFont.setBold(true);
                    if (legendTitleSize > 0)
                        titleFont.setPointSize(legendTitleSize);
                    painter.setFont(titleFont);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, alphaY, titleWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(alphaLegendTitle, Qt::ElideRight,
                                           qMax(10, titleWidth - 4)));
                    painter.setFont(font);
                    alphaY += metrics.height() + 3;
                }
                const double values[3] = {
                    alphaMinimum, (alphaMinimum + alphaMaximum) / 2.0,
                    alphaMaximum};
                const int entryWidth = qMax(80, int(plot.width()) / 3);
                for (int i = 0; i < 3; ++i) {
                    const double opacity = alphaLevel(values[i]);
                    const double radius = 5.0;
                    const double centerX = horizontalLegend
                        ? legendX + i * entryWidth + radius + 4
                        : legendX + 4 + radius;
                    const double centerY = horizontalLegend
                        ? alphaY + metrics.height() / 2.0
                        : alphaY + i * (metrics.height() + 3) +
                              metrics.height() / 2.0;
                    QColor bubble = ink;
                    bubble.setAlphaF(opacity);
                    painter.setPen(QPen(ink, 1));
                    painter.setBrush(bubble);
                    painter.drawEllipse(QPointF(centerX, centerY), radius,
                                        radius);
                    painter.setPen(ink);
                    const QRectF textRect = horizontalLegend
                        ? QRectF(centerX + radius + 4, alphaY, 60,
                                 metrics.height())
                        : QRectF(centerX + radius + 4,
                                 alphaY + i * (metrics.height() + 3),
                                 titleWidth - 20, metrics.height());
                    painter.drawText(
                        textRect, Qt::AlignLeft | Qt::AlignVCenter,
                        format(values[i], alphaMaximum - alphaMinimum));
                }
                alphaEndY = alphaY +
                    (horizontalLegend ? metrics.height()
                                      : 3 * (metrics.height() + 3));
                painter.setFont(font);
            }
            int shapeEndY = alphaEndY;
            if (hasShapeLegend) {
                int shapeY = blockStart.value(QStringLiteral("shape"),
                                              legendStartY);
                if (!shapeLegendTitle.isEmpty()) {
                    QFont titleFont = font;
                    titleFont.setBold(true);
                    if (legendTitleSize > 0)
                        titleFont.setPointSize(legendTitleSize);
                    painter.setFont(titleFont);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, shapeY, titleWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(shapeLegendTitle, Qt::ElideRight,
                                           qMax(10, titleWidth - 4)));
                    painter.setFont(font);
                    shapeY += metrics.height() + 3;
                }
                const int count = std::min(8, int(shapeLabels.size()));
                for (int i = 0; i < count; ++i) {
                    const int col = horizontalLegend ? i % shapeColumns : 0;
                    const int row = horizontalLegend ? i / shapeColumns : i;
                    const int ex = horizontalLegend
                        ? int(plot.left()) + col * shapeEntryWidth
                        : legendX;
                    const int ey =
                        shapeY + row * (metrics.height() + 3);
                    drawPointMarker(
                        painter, QPointF(ex + 8, ey + metrics.height() / 2.0),
                        kLegendShapes[i % kLegendShapeCount], ink, 4.5);
                    painter.setPen(ink);
                    const int labelWidth = horizontalLegend
                        ? shapeEntryWidth - 20 : titleWidth - 18;
                    painter.drawText(
                        QRectF(ex + 18, ey, labelWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(shapeLabels[i], Qt::ElideRight,
                                           qMax(8, labelWidth - 2)));
                }
                shapeEndY = shapeY +
                    (horizontalLegend
                         ? std::max(1, shapeRows) * (metrics.height() + 3)
                         : std::min(8, int(shapeLabels.size())) *
                               (metrics.height() + 3));
                painter.setFont(font);
            }
            if (hasCountLegend) {
                int countY = blockStart.value(QStringLiteral("count"),
                                              legendStartY);
                if (!countLegendTitle.isEmpty()) {
                    QFont titleFont = font;
                    titleFont.setBold(true);
                    if (legendTitleSize > 0)
                        titleFont.setPointSize(legendTitleSize);
                    painter.setFont(titleFont);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, countY, titleWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(countLegendTitle, Qt::ElideRight,
                                           qMax(10, titleWidth - 4)));
                    painter.setFont(font);
                    countY += metrics.height() + 3;
                }
                const double countLow = binCountMaximum > binCountMinimum
                    ? binCountMinimum : 0.0;
                if (horizontalLegend) {
                    const int barWidth = std::min(int(plot.width()), 240);
                    const int barHeight = 10;
                    for (int i = 0; i < barWidth; ++i) {
                        const double t = double(i) / qMax(1, barWidth - 1);
                        painter.setPen(gradientColor(
                            countLow +
                                (binCountMaximum - countLow) * t,
                            countLow, binCountMaximum, binColorScale));
                        painter.drawLine(QPointF(legendX + i, countY),
                                         QPointF(legendX + i,
                                                 countY + barHeight));
                    }
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX, countY + barHeight + 2, 80,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignTop,
                        format(countLow, binCountMaximum - countLow));
                    painter.drawText(
                        QRectF(legendX + barWidth - 80,
                               countY + barHeight + 2, 80,
                               metrics.height()),
                        Qt::AlignRight | Qt::AlignTop,
                        format(binCountMaximum,
                               binCountMaximum - countLow));
                } else {
                    const int countStart = blockStart.value(
                        QStringLiteral("count"), legendStartY);
                    const int barHeight = std::max(
                        20, finalHeight(QStringLiteral("count")) -
                                (countY - countStart) - 6);
                    for (int i = 0; i < barHeight; ++i) {
                        const double t =
                            1.0 - double(i) / qMax(1, barHeight - 1);
                        painter.setPen(gradientColor(
                            countLow +
                                (binCountMaximum - countLow) * t,
                            countLow, binCountMaximum, binColorScale));
                        painter.drawLine(QPointF(legendX, countY + i),
                                         QPointF(legendX + 12, countY + i));
                    }
                    painter.setPen(ink);
                    const int labelWidth = titleWidth - 16;
                    for (int i = 0; i < 3; ++i) {
                        const double t = i / 2.0;
                        const double value =
                            countLow + (binCountMaximum - countLow) * t;
                        painter.drawText(
                            QRectF(legendX + 16,
                                   countY + (barHeight - metrics.height()) *
                                                (1.0 - t),
                                   labelWidth, metrics.height()),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            format(value, binCountMaximum - countLow));
                    }
                }
                painter.setFont(font);
            }
        }
        if (!caption.isEmpty()) {
            painter.setFont(font);
            painter.setPen(QColor(ink.red(), ink.green(), ink.blue(), 170));
            painter.drawText(
                QRectF(10, size.height() - metrics.height() - 4,
                       size.width() - 20, metrics.height()),
                Qt::AlignRight | Qt::AlignVCenter,
                metrics.elidedText(caption, Qt::ElideRight,
                                   qMax(10, size.width() - 20)));
        }
        return true;
    }

private:
    HostContext* host_ = nullptr;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_ggnative() {
    return new GgNativePlugin;
}
#endif

#include "ggnative.moc"