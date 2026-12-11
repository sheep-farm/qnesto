// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_data_bins.h"

#include <QHash>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <map>

namespace ggnative {

BinPrep prepareBinGrids(const QJsonObject& spec, const QJsonArray& layerSpecs,
                        const QVector<Point>& points, double xMin,
                        double xMax, double yMin, double yMax,
                        bool categoricalX, bool categoricalY) {
    auto fail = [](const QString& message) {
        BinPrep result;
        result.ok = false;
        result.error = message;
        return result;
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
    BinPrep result;
    result.ok = true;
    result.binGrids = binGrids;
    result.hexGrids = hexGrids;
    result.hasBin2d = hasBin2d;
    result.haveBinCount = haveBinCount;
    result.countMinimum = binCountMinimum;
    result.countMaximum = binCountMaximum;
    result.colorScale = binColorScale;
    return result;
}

} // namespace ggnative
