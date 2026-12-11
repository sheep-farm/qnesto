// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_stats.h"

#include <algorithm>
#include <cmath>

namespace ggnative {

bool summaryValue(const QVector<double>& values,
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
bool summaryStats(QVector<double> values, const QString& method,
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
}

void histogramFor(const QVector<Point>& source, const QJsonObject& params,
                  double low, double high, QVector<double>* edges,
                  QVector<double>* counts) {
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
}

void densityFor(const QVector<Point>& source, const QJsonObject& params,
                double xMin, double xMax, QVector<double>* curveX,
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
}
} // namespace ggnative
