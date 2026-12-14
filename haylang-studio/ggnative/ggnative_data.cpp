// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_data.h"

#include "ggnative_data_bins.h"
#include "ggnative_extensions.h"
#include "ggnative_stats.h"
#include "ggnative_util.h"

#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace ggnative {
namespace {

void applyAfterStatValue(Point& point, const QString& key, double value,
                         int xTransKind, int yTransKind) {
    if (key == QLatin1String("x")) {
        if (transDomain(value, xTransKind))
            point.x = transform(value, xTransKind);
    } else if (key == QLatin1String("y")) {
        if (transDomain(value, yTransKind))
            point.y = transform(value, yTransKind);
    } else if (key == QLatin1String("xend")) {
        if (transDomain(value, xTransKind)) {
            point.xend = transform(value, xTransKind);
            point.hasEnd = true;
        }
    } else if (key == QLatin1String("yend")) {
        if (transDomain(value, yTransKind)) {
            point.yend = transform(value, yTransKind);
            point.hasEnd = true;
        }
    } else if (key == QLatin1String("color") ||
               key == QLatin1String("fill")) {
        point.colorValue = value;
        point.hasColor = true;
    } else if (key == QLatin1String("size")) {
        point.sizeValue = value;
        point.hasSize = true;
    } else if (key == QLatin1String("alpha")) {
        point.alphaValue = value;
        point.hasAlpha = true;
    } else if (key == QLatin1String("linewidth")) {
        point.lineWidthValue = value;
        point.hasLineWidth = true;
    } else if (key == QLatin1String("shape")) {
        point.shapeCode = std::clamp(int(std::lround(value)), 0, 25);
        point.hasShapeCode = true;
    } else if (key == QLatin1String("linetype")) {
        point.lineType = std::clamp(int(std::lround(value)), 0, 5);
    } else if (key == QLatin1String("label")) {
        point.label = QString::number(value, 'g', 6);
    }
}

double normalQuantile(double p) {
    // Acklam's inverse normal CDF approximation.
    p = std::clamp(p, 1e-12, 1.0 - 1e-12);
    static const double a[] = {
        -3.969683028665376e+01, 2.209460984245205e+02,
        -2.759285104469687e+02, 1.383577518672690e+02,
        -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[] = {
        -5.447609879822406e+01, 1.615858368580409e+02,
        -1.556989798598866e+02, 6.680131188771972e+01,
        -1.328068155288572e+01};
    static const double c[] = {
        -7.784894002430293e-03, -3.223964580411365e-01,
        -2.400758277161838e+00, -2.549732539343734e+00,
        4.374664141464968e+00, 2.938163982698783e+00};
    static const double d[] = {
        7.784695709041462e-03, 3.224671290700398e-01,
        2.445134137142996e+00, 3.754408661907416e+00};
    const double low = 0.02425;
    if (p < low) {
        const double q = std::sqrt(-2.0 * std::log(p));
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) *
                    q + c[5]) /
               ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    if (p > 1.0 - low) {
        const double q = std::sqrt(-2.0 * std::log(1.0 - p));
        return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) *
                     q + c[5]) /
               ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    const double q = p - 0.5;
    const double r = q * q;
    return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) *
                r + a[5]) *
           q /
           (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) *
                r + 1.0);
}

void mergeScaleExtension(QJsonObject& scale) {
    const QString id = scale.value(QStringLiteral("extension")).toString();
    if (id.isEmpty()) return;
    const qnesto::sdk::ScaleExtension* extension = findScaleExtension(id);
    if (!extension) return;
    if (!scale.contains(QStringLiteral("limits"))) {
        const QJsonArray limits = extension->limits();
        if (!limits.isEmpty()) scale[QStringLiteral("limits")] = limits;
    }
    if (!scale.contains(QStringLiteral("labels"))) {
        const QStringList labels = extension->discreteLabels();
        if (!labels.isEmpty())
            scale[QStringLiteral("labels")] = QJsonArray::fromStringList(labels);
    }
}

} // namespace

DataPrep prepareData(const QJsonObject& spec, const QJsonObject& data,
                     QString* error) {
    auto fail = [error](const QString& message) {
        if (error) *error = message;
        return DataPrep{};
    };
    const QJsonObject aes = spec.value(QStringLiteral("aes")).toObject();
    const QString marker = QStringLiteral("__after_stat__");
    QJsonObject globalAfterStat;
    auto aesName = [&](const char* key) {
        QString text = columnName(aes, key);
        if (text.startsWith(marker)) {
            globalAfterStat[QString::fromLatin1(key)] = text.mid(marker.size());
            return QString();
        }
        return text;
    };
    const QString xName = aesName("x");
    const QString yName = aesName("y");
    const QString colorName = aesName("color").isEmpty()
        ? aesName("fill") : aesName("color");
    const QString groupName = aesName("group");
    const QString sizeName = aesName("size");
    const QString alphaName = aesName("alpha");
    const QString shapeName = aesName("shape");
    const QString linetypeName = aesName("linetype");
    const QString lineWidthName = aesName("linewidth");
    const QString sampleName = aesName("sample");
    const QString angleName = aesName("angle");
    const QString radiusName = aesName("radius");
    const QString zName = aesName("z");
    const QJsonArray columns = data.value(QStringLiteral("columns")).toArray();
    QHash<QString, QJsonArray> values;
    for (const QJsonValue& entry : columns) {
        const QJsonObject column = entry.toObject();
        values.insert(column.value(QStringLiteral("name")).toString(),
                      column.value(QStringLiteral("values")).toArray());
    }
    const QJsonArray yminValues = values.value(aesName("ymin"));
    const QJsonArray ymaxValues = values.value(aesName("ymax"));
    const QJsonArray xminValues = values.value(aesName("xmin"));
    const QJsonArray xmaxValues = values.value(aesName("xmax"));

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
    const QJsonArray lineTypeValues = values.value(linetypeName);
    const QJsonArray lineWidthValues = values.value(lineWidthName);
    const QJsonArray sampleValues = values.value(sampleName);
    const QJsonArray angleValues = values.value(angleName);
    const QJsonArray radiusValues = values.value(radiusName);
    const QJsonArray zValues = values.value(zName);
    const QJsonArray groupValues = values.value(groupName);
    const QString labelName = aesName("label");
    const QString weightName = aesName("weight");
    const QJsonArray weightValues = values.value(weightName);
    const QJsonArray xendValues = values.value(aesName("xend"));
    const QJsonArray yendValues = values.value(aesName("yend"));
    const QJsonArray labelValues = values.value(columnName(aes, "label"));
    QJsonObject xScaleSpec = spec.value(QStringLiteral("xScale")).toObject();
    QJsonObject yScaleSpec = spec.value(QStringLiteral("yScale")).toObject();
    mergeScaleExtension(xScaleSpec);
    mergeScaleExtension(yScaleSpec);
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
    const QJsonObject coordLabs =
        spec.value(QStringLiteral("labs")).toObject();
    auto coordKind = [](const QJsonObject& labs, const char* key) {
        const QJsonValue value = labs.value(QString::fromLatin1(key));
        if (value.isUndefined()) return 0;
        QJsonObject scale{{QStringLiteral("trans"), value}};
        return transKind(scale);
    };
    const int xCoordKind =
        coordKind(coordLabs, "coordTransX");
    const int yCoordKind =
        coordKind(coordLabs, "coordTransY");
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
    if ((xDate && xTransKind != 0) || (yDate && yTransKind != 0))
        return fail(QStringLiteral("ggnative: date axes cannot be logarithmic"));
    if (categoricalX && xTransKind != 0)
        return fail(QStringLiteral("ggnative: categorical x axes cannot be logarithmic"));
    if (categoricalY && yTransKind != 0)
        return fail(QStringLiteral("ggnative: categorical y axes cannot be logarithmic"));
    QJsonObject scale = spec.value(QStringLiteral("scales")).toObject()
                            .value(QStringLiteral("color")).toObject();
    if (scale.isEmpty())
        scale = spec.value(QStringLiteral("scales")).toObject()
                    .value(QStringLiteral("fill")).toObject();
    mergeScaleExtension(scale);
    const bool continuousColor =
        scale.value(QStringLiteral("type")).toString() == QLatin1String("gradient");
    const bool identityColor =
        scale.value(QStringLiteral("type")).toString() == QLatin1String("identity");
    bool xOobLimited = false;
    bool yOobLimited = false;
    double xOobLow = 0.0, xOobHigh = 0.0;
    double yOobLow = 0.0, yOobHigh = 0.0;
    auto readOobLimits = [&](const QJsonObject& scaleSpec, bool date,
                             bool categorical, bool* limited,
                             double* low, double* high) {
        if (categorical) return;
        const QJsonArray limits =
            scaleSpec.value(QStringLiteral("limits")).toArray();
        if (limits.size() < 2) return;
        double lo = 0.0, hi = 0.0;
        if (date) {
            if (!dateDays(limits.at(0), &lo) ||
                !dateDays(limits.at(1), &hi)) return;
        } else {
            if (!number(limits.at(0), &lo) ||
                !number(limits.at(1), &hi)) return;
        }
        *low = std::min(lo, hi);
        *high = std::max(lo, hi);
        *limited = true;
    };
    readOobLimits(xScaleSpec, xDate, categoricalX, &xOobLimited,
                  &xOobLow, &xOobHigh);
    readOobLimits(yScaleSpec, yDate, categoricalY, &yOobLimited,
                  &yOobLow, &yOobHigh);
    auto oobMode = [](const QJsonObject& scaleSpec) {
        return scaleSpec.value(QStringLiteral("oob")).toString().toLower();
    };
    const QString xOob = oobMode(xScaleSpec);
    const QString yOob = oobMode(yScaleSpec);
    const bool xCensor = xOob == QLatin1String("censor") ||
                         xOob == QLatin1String("drop");
    const bool yCensor = yOob == QLatin1String("censor") ||
                         yOob == QLatin1String("drop");
    const bool xSquish = xOob == QLatin1String("squish") ||
                         xOob == QLatin1String("clamp");
    const bool ySquish = yOob == QLatin1String("squish") ||
                         yOob == QLatin1String("clamp");
    QStringList groups;
    QHash<QString, int> groupIndex;
    QVector<Point> points;
    if (xValues.isEmpty() && !sampleValues.isEmpty()) {
        for (int i = 0; i < sampleValues.size(); ++i) {
            double value = 0.0;
            if (!number(sampleValues.at(i), &value)) continue;
            Point point;
            point.x = 0.0;
            point.y = value;
            point.sourceRow = i;
            point.group = 0;
            points << point;
        }
    }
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
        if (xOobLimited && (x < xOobLow || x > xOobHigh)) {
            if (xCensor) continue;
            if (xSquish) x = std::clamp(x, xOobLow, xOobHigh);
        }
        if (yOobLimited && (y < yOobLow || y > yOobHigh)) {
            if (yCensor) continue;
            if (ySquish) y = std::clamp(y, yOobLow, yOobHigh);
        }
        if (!transDomain(x, xTransKind) || !transDomain(y, yTransKind))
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
        if (!linetypeName.isEmpty() && i < lineTypeValues.size()) {
            const QString key =
                lineTypeValues.at(i).toVariant().toString();
            if (!key.isEmpty()) point.lineTypeValue = key;
        }
        if (!lineWidthName.isEmpty() && i < lineWidthValues.size()) {
            double width = 0.0;
            if (number(lineWidthValues.at(i), &width)) {
                point.lineWidthValue = width;
                point.hasLineWidth = true;
            }
        }
        point.sourceRow = i;
        point.index = points.size();
        point.x = transform(x, xTransKind);
        point.y = transform(y, yTransKind);
        if (identityColor) {
            const QString colorText = i < colorValues.size()
                ? colorValues.at(i).toVariant().toString() : QString();
            if (!colorText.isEmpty()) {
                point.colorText = colorText;
                point.hasColorText = true;
            }
            point.group = 0;
        } else if (continuousColor) {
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
                transDomain(lo, yTransKind) && transDomain(hi, yTransKind)) {
                point.lo = transform(lo, yTransKind);
                point.hi = transform(hi, yTransKind);
                point.hasLo = point.hasHi = true;
            }
        }
        if (!xminValues.isEmpty() && !xmaxValues.isEmpty() &&
            i < xminValues.size() && i < xmaxValues.size()) {
            double lo = 0.0, hi = 0.0;
            if (number(xminValues.at(i), &lo) && number(xmaxValues.at(i), &hi) &&
                transDomain(lo, xTransKind) && transDomain(hi, xTransKind)) {
                point.xlo = transform(lo, xTransKind);
                point.xhi = transform(hi, xTransKind);
                point.hasXRange = true;
            }
        }
        if (!labelValues.isEmpty())
            point.label = labelValues.at(i).toVariant().toString();
        if (!zName.isEmpty() && i < zValues.size()) {
            double z = 0.0;
            if (number(zValues.at(i), &z)) {
                point.zValue = z;
                point.hasZ = true;
            }
        }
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
    QVector<LayerAes> layerAes;
    QString firstLayerLegend;
    const QJsonArray layerSpecs = spec.value(QStringLiteral("layers")).toArray();
    for (const QJsonValue& entry : layerSpecs) {
        const QJsonObject layer = entry.toObject();
        const QJsonObject local = layer.value(QStringLiteral("aes")).toObject();
        LayerAes la;
        const QJsonObject layerParams =
            layer.value(QStringLiteral("params")).toObject();
        la.inheritAes =
            layerParams.value(QStringLiteral("inherit.aes")).toBool(true);
        la.afterStat = la.inheritAes ? globalAfterStat : QJsonObject{};
        la.hasOverride = !local.isEmpty() || !la.inheritAes ||
                         layerParams.value(QStringLiteral("stat")).toString() ==
                             QLatin1String("unique") ||
                         layer.value(QStringLiteral("geom")).toString() ==
                             QLatin1String("count") ||
                         layer.value(QStringLiteral("geom")).toString() ==
                             QLatin1String("qq") ||
                         layer.value(QStringLiteral("geom")).toString() ==
                             QLatin1String("qq_line") ||
                         layerParams.value(QStringLiteral("stat")).toString() ==
                             QLatin1String("sum");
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
        if (layerColor.isEmpty() && la.inheritAes) layerColor = colorName;
        QString layerGroup = local.value(QStringLiteral("group")).toString();
        if (layerGroup.isEmpty() && la.inheritAes) layerGroup = groupName;
        QString layerLabel = local.value(QStringLiteral("label")).toString();
        if (layerLabel.isEmpty() && la.inheritAes) layerLabel = labelName;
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
        auto effectiveName = [&](const char* key,
                                 const QString& fallback) {
            const QString name = columnName(local, key);
            if (!name.isEmpty()) {
                if (name.startsWith(marker)) {
                    la.afterStat[QString::fromLatin1(key)] =
                        name.mid(marker.size());
                    return QString();
                }
                la.afterStat.remove(QString::fromLatin1(key));
                return name;
            }
            if (!la.inheritAes) {
                la.afterStat.remove(QString::fromLatin1(key));
                return QString();
            }
            if (la.afterStat.contains(QString::fromLatin1(key)))
                return QString();
            if (fallback.startsWith(marker)) {
                la.afterStat[QString::fromLatin1(key)] =
                    fallback.mid(marker.size());
                return QString();
            }
            return fallback;
        };
        const QString exName = effectiveName("x", xName);
        const QString eyName = effectiveName("y", yName);
        const QString exMin = effectiveName("xmin", columnName(aes, "xmin"));
        const QString exMax = effectiveName("xmax", columnName(aes, "xmax"));
        const QString eyMin = effectiveName("ymin", columnName(aes, "ymin"));
        const QString eyMax = effectiveName("ymax", columnName(aes, "ymax"));
        const QString exEnd = effectiveName("xend", columnName(aes, "xend"));
        const QString eyEnd = effectiveName("yend", columnName(aes, "yend"));
        const QString eSize = effectiveName("size", sizeName);
        const QString eAlpha = effectiveName("alpha", alphaName);
        const QString eShape = effectiveName("shape", shapeName);
        const QString eLineType = effectiveName("linetype", linetypeName);
        const QString eLineWidth = effectiveName("linewidth", lineWidthName);
        const QString eWeight = effectiveName("weight", weightName);
        const QString eZ = effectiveName("z", zName);
        const QString eLabel = effectiveName("label", labelName);
        const QJsonArray exValues = values.value(exName);
        const QJsonArray eyValues = values.value(eyName);
        const QJsonArray exMinValues = values.value(exMin);
        const QJsonArray exMaxValues = values.value(exMax);
        const QJsonArray eyMinValues = values.value(eyMin);
        const QJsonArray eyMaxValues = values.value(eyMax);
        const QJsonArray exEndValues = values.value(exEnd);
        const QJsonArray eyEndValues = values.value(eyEnd);
        const QJsonArray eSizeValues = values.value(eSize);
        const QJsonArray eAlphaValues = values.value(eAlpha);
        const QJsonArray eShapeValues = values.value(eShape);
        const QJsonArray eLineTypeValues = values.value(eLineType);
        const QJsonArray eLineWidthValues = values.value(eLineWidth);
        const QJsonArray eWeightValues = values.value(eWeight);
        const QJsonArray eZValues = values.value(eZ);
        const QJsonArray eLabelValues = values.value(eLabel);
        auto layerX = [&](const QJsonValue& value, double* out) {
            if (xDate) return dateDays(value, out);
            if (categoricalX) {
                if (value.isNull() || value.isUndefined()) return false;
                const int category = categoryFor(value);
                if (category < 0) return false;
                *out = double(category);
                return true;
            }
            return number(value, out);
        };
        auto layerY = [&](const QJsonValue& value, double* out) {
            if (yDate) return dateDays(value, out);
            if (categoricalY) {
                if (value.isNull() || value.isUndefined()) return false;
                const int category = yCategoryFor(value);
                if (category < 0) return false;
                *out = double(category);
                return true;
            }
            return number(value, out);
        };
        la.points = points;
        QStringList layerShapeKeys;
        QStringList layerLineTypeKeys;
        for (Point& point : la.points) {
            const int row = point.sourceRow;
            if (!exName.isEmpty() && row < exValues.size()) {
                double value = 0.0;
                if (layerX(exValues.at(row), &value) &&
                    transDomain(value, xTransKind))
                    point.x = transform(value, xTransKind);
            }
            if (!eyName.isEmpty() && row < eyValues.size()) {
                double value = 0.0;
                if (layerY(eyValues.at(row), &value) &&
                    transDomain(value, yTransKind))
                    point.y = transform(value, yTransKind);
            }
            if (!la.inheritAes) {
                point.hasEnd = false;
                point.hasLo = point.hasHi = false;
                point.hasXRange = false;
                point.hasSize = false;
                point.hasAlpha = false;
                point.hasShape = false;
                point.hasShapeCode = false;
                point.hasLineWidth = false;
                point.lineType = -1;
                point.lineTypeValue.clear();
                point.label.clear();
            }
            if (!exEnd.isEmpty() && !eyEnd.isEmpty() &&
                row < exEndValues.size() && row < eyEndValues.size()) {
                double xend = 0.0, yend = 0.0;
                if (layerX(exEndValues.at(row), &xend) &&
                    layerY(eyEndValues.at(row), &yend) &&
                    transDomain(xend, xTransKind) &&
                    transDomain(yend, yTransKind)) {
                    point.xend = transform(xend, xTransKind);
                    point.yend = transform(yend, yTransKind);
                    point.hasEnd = true;
                }
            }
            if (!eyMin.isEmpty() && !eyMax.isEmpty() &&
                row < eyMinValues.size() && row < eyMaxValues.size()) {
                double lo = 0.0, hi = 0.0;
                if (layerY(eyMinValues.at(row), &lo) &&
                    layerY(eyMaxValues.at(row), &hi) &&
                    transDomain(lo, yTransKind) &&
                    transDomain(hi, yTransKind)) {
                    point.lo = transform(lo, yTransKind);
                    point.hi = transform(hi, yTransKind);
                    point.hasLo = point.hasHi = true;
                }
            }
            if (!exMin.isEmpty() && !exMax.isEmpty() &&
                row < exMinValues.size() && row < exMaxValues.size()) {
                double lo = 0.0, hi = 0.0;
                if (layerX(exMinValues.at(row), &lo) &&
                    layerX(exMaxValues.at(row), &hi) &&
                    transDomain(lo, xTransKind) &&
                    transDomain(hi, xTransKind)) {
                    point.xlo = transform(lo, xTransKind);
                    point.xhi = transform(hi, xTransKind);
                    point.hasXRange = true;
                }
            }
            if (!eSize.isEmpty() && row < eSizeValues.size()) {
                double size = 0.0;
                if (number(eSizeValues.at(row), &size)) {
                    point.sizeValue = size;
                    point.hasSize = true;
                }
            }
            if (!eAlpha.isEmpty() && row < eAlphaValues.size()) {
                double alphaValue = 0.0;
                if (number(eAlphaValues.at(row), &alphaValue)) {
                    point.alphaValue = alphaValue;
                    point.hasAlpha = true;
                }
            }
            if (!eShape.isEmpty() && row < eShapeValues.size()) {
                const QString shape =
                    eShapeValues.at(row).toVariant().toString();
                if (!shape.isEmpty()) {
                    point.shapeValue = shape;
                    point.hasShape = true;
                    if (!layerShapeKeys.contains(shape))
                        layerShapeKeys << shape;
                }
            }
            if (!eLineType.isEmpty() && row < eLineTypeValues.size()) {
                const QString lineType =
                    eLineTypeValues.at(row).toVariant().toString();
                if (!lineType.isEmpty()) {
                    point.lineTypeValue = lineType;
                    if (!layerLineTypeKeys.contains(lineType))
                        layerLineTypeKeys << lineType;
                }
            }
            if (!eLineWidth.isEmpty() && row < eLineWidthValues.size()) {
                double width = 0.0;
                if (number(eLineWidthValues.at(row), &width)) {
                    point.lineWidthValue = width;
                    point.hasLineWidth = true;
                }
            }
            if (!eWeight.isEmpty() && row < eWeightValues.size()) {
                double weight = 0.0;
                if (number(eWeightValues.at(row), &weight)) point.weight = weight;
            }
            if (!eLabel.isEmpty() && row < eLabelValues.size())
                point.label = eLabelValues.at(row).toVariant().toString();
            if (!eZ.isEmpty() && row < eZValues.size()) {
                double z = 0.0;
                if (number(eZValues.at(row), &z)) {
                    point.zValue = z;
                    point.hasZ = true;
                }
            }
        }
        if (!layerShapeKeys.isEmpty()) {
            std::sort(layerShapeKeys.begin(), layerShapeKeys.end());
            QHash<QString, int> shapeIndex;
            for (int i = 0; i < layerShapeKeys.size(); ++i)
                shapeIndex[layerShapeKeys[i]] = i;
            for (Point& point : la.points) {
                if (!point.hasShape) continue;
                point.shapeCode = kLegendShapes[
                    shapeIndex.value(point.shapeValue, 0) %
                    kLegendShapeCount];
                point.hasShapeCode = true;
            }
        }
        if (!layerLineTypeKeys.isEmpty()) {
            std::sort(layerLineTypeKeys.begin(), layerLineTypeKeys.end());
            static const int styles[] = {
                int(Qt::SolidLine), int(Qt::DashLine), int(Qt::DotLine),
                int(Qt::DashDotLine), int(Qt::DashDotDotLine)};
            QHash<QString, int> lineTypeIndex;
            for (int i = 0; i < layerLineTypeKeys.size(); ++i)
                lineTypeIndex[layerLineTypeKeys[i]] = i;
            for (Point& point : la.points) {
                if (point.lineTypeValue.isEmpty()) continue;
                const int index =
                    lineTypeIndex.value(point.lineTypeValue, 0) % 5;
                point.lineType = styles[index];
            }
        }
        const QString statId =
            layerParams.value(QStringLiteral("stat")).toString();
        qnesto::sdk::StatExtension* statExtension =
            statId.isEmpty() ? nullptr : findStatExtension(statId);
        const QList<qnesto::sdk::PlotPoint> statPoints =
            toPlotPoints(la.points);
        static const QSet<QString> builtinTerms = {
            QStringLiteral("count"), QStringLiteral("n"),
            QStringLiteral("density"), QStringLiteral("prop"),
            QStringLiteral("sum"), QStringLiteral("mean"),
            QStringLiteral("median"), QStringLiteral("ecdf"),
            QStringLiteral("q1"), QStringLiteral("q3"),
            QStringLiteral("sd"), QStringLiteral("se"),
            QStringLiteral("min"), QStringLiteral("max")};
        for (auto it = la.afterStat.constBegin();
             it != la.afterStat.constEnd(); ++it) {
            const QString key = it.key();
            const QString term = it.value().toString();
            if (builtinTerms.contains(term)) continue;
            QVector<double> derived;
            if (statExtension) {
                const QList<double> column =
                    statExtension->column(term, statPoints, layerParams);
                if (column.size() == la.points.size())
                    for (double value : column) derived << value;
            }
            if (derived.isEmpty()) {
                const QJsonArray source = values.value(term);
                if (source.size() == la.points.size()) {
                    for (const Point& point : la.points) {
                        double value = 0.0;
                        if (point.sourceRow >= 0 &&
                            point.sourceRow < source.size() &&
                            number(source.at(point.sourceRow), &value))
                            derived << value;
                        else
                            derived << 0.0;
                    }
                }
            }
            if (derived.size() != la.points.size()) continue;
            for (int i = 0; i < la.points.size(); ++i)
                applyAfterStatValue(la.points[i], key, derived.at(i),
                                    xTransKind, yTransKind);
        }
        if (layer.value(QStringLiteral("geom")).toString() ==
                QLatin1String("count") ||
            layerParams.value(QStringLiteral("stat")).toString() ==
                QLatin1String("sum")) {
            QHash<QString, int> seen;
            QVector<Point> aggregated;
            for (const Point& point : la.points) {
                const QString key =
                    QString::number(point.x, 'g', 17) + QLatin1Char('|') +
                    QString::number(point.y, 'g', 17) + QLatin1Char('|') +
                    QString::number(point.group);
                const auto it = seen.constFind(key);
                if (it == seen.constEnd()) {
                    seen.insert(key, aggregated.size());
                    aggregated << point;
                    aggregated.last().sizeValue = 1.0;
                    aggregated.last().hasSize = true;
                } else {
                    aggregated[it.value()].sizeValue += 1.0;
                }
            }
            la.points = aggregated;
        }
        if (layerParams.value(QStringLiteral("stat")).toString() ==
            QLatin1String("unique")) {
            std::set<std::tuple<double, double, int, QString>> seen;
            QVector<Point> uniquePoints;
            for (const Point& point : la.points) {
                const auto key = std::make_tuple(
                    point.x, point.y, point.group, point.label);
                if (seen.insert(key).second) uniquePoints << point;
            }
            la.points = uniquePoints;
        }
        const QString geomKind =
            layer.value(QStringLiteral("geom")).toString();
        if (geomKind == QLatin1String("qq") ||
            geomKind == QLatin1String("qq_line")) {
            QHash<int, QVector<Point>> byGroup;
            for (const Point& point : la.points)
                byGroup[point.group] << point;
            QVector<Point> result;
            for (auto it = byGroup.constBegin(); it != byGroup.constEnd();
                 ++it) {
                QVector<Point> set = it.value();
                auto valueOf = [&](const Point& point) {
                    double value = point.y;
                    if (!sampleValues.isEmpty() && point.sourceRow >= 0 &&
                        point.sourceRow < sampleValues.size()) {
                        double sampled = 0.0;
                        if (number(sampleValues.at(point.sourceRow),
                                   &sampled))
                            value = sampled;
                    }
                    return value;
                };
                std::sort(set.begin(), set.end(),
                          [&](const Point& a, const Point& b) {
                              return valueOf(a) < valueOf(b);
                          });
                const int n = set.size();
                if (n == 0) continue;
                if (geomKind == QLatin1String("qq")) {
                    for (int i = 0; i < n; ++i) {
                        Point point = set[i];
                        point.x = normalQuantile((i + 0.5) / n);
                        point.y = valueOf(set[i]);
                        result << point;
                    }
                } else {
                    auto quantile = [&](double p) {
                        const double index = p * (n - 1);
                        const int lower = std::clamp(int(std::floor(index)),
                                                     0, n - 1);
                        const int upper = std::clamp(lower + 1, 0, n - 1);
                        const double f = index - lower;
                        return valueOf(set[lower]) * (1.0 - f) +
                               valueOf(set[upper]) * f;
                    };
                    Point first = set.first();
                    first.x = normalQuantile(0.25);
                    first.y = quantile(0.25);
                    Point last = set.last();
                    last.x = normalQuantile(0.75);
                    last.y = quantile(0.75);
                    result << first << last;
                }
            }
            la.points = result;
        }
        layerAes << la;
    }
    double sizeMinimum = 0.0, sizeMaximum = 1.0;
    bool hasSizeScale = false;
    auto includeSize = [&](double value) {
        if (!hasSizeScale) {
            sizeMinimum = sizeMaximum = value;
            hasSizeScale = true;
        } else {
            sizeMinimum = std::min(sizeMinimum, value);
            sizeMaximum = std::max(sizeMaximum, value);
        }
    };
    for (const Point& point : points)
        if (point.hasSize) includeSize(point.sizeValue);
    for (const LayerAes& layer : layerAes)
        for (const Point& point : layer.points)
            if (point.hasSize) includeSize(point.sizeValue);
    double alphaMinimum = 0.0, alphaMaximum = 1.0;
    bool hasAlphaScale = false;
    auto includeAlpha = [&](double value) {
        if (!hasAlphaScale) {
            alphaMinimum = alphaMaximum = value;
            hasAlphaScale = true;
        } else {
            alphaMinimum = std::min(alphaMinimum, value);
            alphaMaximum = std::max(alphaMaximum, value);
        }
    };
    for (const Point& point : points)
        if (point.hasAlpha) includeAlpha(point.alphaValue);
    for (const LayerAes& layer : layerAes)
        for (const Point& point : layer.points)
            if (point.hasAlpha) includeAlpha(point.alphaValue);
    QStringList shapeKeys;
    QStringList shapeLabels;
    QVector<int> resultShapeLegendCodes;
    QJsonObject shapeScale;
    if (!shapeName.isEmpty()) {
        for (const Point& point : points) {
            if (point.hasShape && !shapeKeys.contains(point.shapeValue))
                shapeKeys << point.shapeValue;
        }
    }
    for (const LayerAes& layer : layerAes)
        for (const Point& point : layer.points)
            if (point.hasShape && !shapeKeys.contains(point.shapeValue))
                shapeKeys << point.shapeValue;
    if (!shapeKeys.isEmpty()) {
        std::sort(shapeKeys.begin(), shapeKeys.end());
        shapeScale =
            spec.value(QStringLiteral("scales")).toObject()
                .value(QStringLiteral("shape")).toObject();
        mergeScaleExtension(shapeScale);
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
        const QJsonArray shapeManual =
            shapeScale.value(QStringLiteral("type")).toString() ==
                    QLatin1String("manual")
                ? shapeScale.value(QStringLiteral("values")).toArray()
                : QJsonArray();
        auto shapeCodeFor = [&](int index) {
            if (!shapeManual.isEmpty()) {
                QJsonObject params;
                params[QStringLiteral("shape")] =
                    shapeManual.at(index % shapeManual.size());
                return parsePointShape(params);
            }
            return kLegendShapes[index % kLegendShapeCount];
        };
        for (Point& point : points) {
            if (!point.hasShape) continue;
            const int index = shapeIndex.value(point.shapeValue, 0);
            point.shapeCode = shapeCodeFor(index);
            point.hasShapeCode = true;
        }
        for (LayerAes& layer : layerAes) {
            for (Point& point : layer.points) {
                if (!point.hasShape) continue;
                const int index = shapeIndex.value(point.shapeValue, 0);
                point.shapeCode = shapeCodeFor(index);
                point.hasShapeCode = true;
            }
        }
        for (int i = 0; i < shapeKeys.size(); ++i)
            resultShapeLegendCodes << shapeCodeFor(i);
        shapeLabels = shapeKeys;
        const QJsonArray labels =
            shapeScale.value(QStringLiteral("labels")).toArray();
        if (labels.size() == shapeKeys.size())
            for (int i = 0; i < shapeKeys.size(); ++i)
                shapeLabels[i] = labels.at(i).toString();
    }
    const bool hasShapeScale = !shapeKeys.isEmpty();

    double lineWidthMinimum = 0.0;
    double lineWidthMaximum = 1.0;
    bool hasLineWidthScale = false;
    auto includeLineWidth = [&](double value) {
        if (!hasLineWidthScale) {
            lineWidthMinimum = lineWidthMaximum = value;
            hasLineWidthScale = true;
        } else {
            lineWidthMinimum = std::min(lineWidthMinimum, value);
            lineWidthMaximum = std::max(lineWidthMaximum, value);
        }
    };
    for (const Point& point : points)
        if (point.hasLineWidth) includeLineWidth(point.lineWidthValue);
    for (const LayerAes& layer : layerAes)
        for (const Point& point : layer.points)
            if (point.hasLineWidth) includeLineWidth(point.lineWidthValue);

    QStringList lineTypeKeys;
    QStringList lineTypeLabels;
    QVector<int> lineTypeStyles;
    if (!linetypeName.isEmpty()) {
        for (const Point& point : points) {
            if (!point.lineTypeValue.isEmpty() &&
                !lineTypeKeys.contains(point.lineTypeValue))
                lineTypeKeys << point.lineTypeValue;
        }
    }
    for (const LayerAes& layer : layerAes)
        for (const Point& point : layer.points)
            if (!point.lineTypeValue.isEmpty() &&
                !lineTypeKeys.contains(point.lineTypeValue))
                lineTypeKeys << point.lineTypeValue;
    if (!lineTypeKeys.isEmpty()) {
        std::sort(lineTypeKeys.begin(), lineTypeKeys.end());
        QJsonObject lineTypeScale =
            spec.value(QStringLiteral("scales")).toObject()
                .value(QStringLiteral("linetype")).toObject();
        mergeScaleExtension(lineTypeScale);
        const QJsonArray limits =
            lineTypeScale.value(QStringLiteral("limits")).toArray();
        if (!limits.isEmpty()) {
            QStringList ordered;
            for (const QJsonValue& value : limits) {
                const QString key = value.toVariant().toString();
                if (!key.isEmpty() && !ordered.contains(key)) ordered << key;
            }
            for (const QString& key : lineTypeKeys)
                if (!ordered.contains(key)) ordered << key;
            lineTypeKeys = ordered;
        }
        static const int styles[] = {
            int(Qt::SolidLine), int(Qt::DashLine), int(Qt::DotLine),
            int(Qt::DashDotLine), int(Qt::DashDotDotLine)};
        const QJsonArray lineTypeManual =
            lineTypeScale.value(QStringLiteral("type")).toString() ==
                    QLatin1String("manual")
                ? lineTypeScale.value(QStringLiteral("values")).toArray()
                : QJsonArray();
        auto penStyleForValue = [](const QJsonValue& value) {
            if (value.isDouble()) return int(value.toDouble());
            const QString style = value.toString().toLower();
            if (style == QLatin1String("dashed") ||
                style == QLatin1String("dash"))
                return int(Qt::DashLine);
            if (style == QLatin1String("dotted") ||
                style == QLatin1String("dot"))
                return int(Qt::DotLine);
            if (style == QLatin1String("dotdash") ||
                style == QLatin1String("dashdot"))
                return int(Qt::DashDotLine);
            if (style == QLatin1String("longdash"))
                return int(Qt::DashDotDotLine);
            if (style == QLatin1String("blank") ||
                style == QLatin1String("none"))
                return int(Qt::NoPen);
            return int(Qt::SolidLine);
        };
        auto lineStyleFor = [&](int i) {
            if (!lineTypeManual.isEmpty())
                return penStyleForValue(
                    lineTypeManual.at(i % lineTypeManual.size()));
            return styles[i % 5];
        };
        QHash<QString, int> index;
        for (int i = 0; i < lineTypeKeys.size(); ++i)
            index[lineTypeKeys[i]] = i;
        auto applyLineStyle = [&](Point& point) {
            if (point.lineTypeValue.isEmpty()) return;
            const int i = index.value(point.lineTypeValue, 0);
            point.lineType = lineStyleFor(i);
            QVector<qreal> pattern;
            if (parseDashPattern(point.lineTypeValue, &pattern))
                point.dashPattern = pattern;
        };
        for (Point& point : points) applyLineStyle(point);
        for (LayerAes& layer : layerAes)
            for (Point& point : layer.points) applyLineStyle(point);
        lineTypeLabels = lineTypeKeys;
        const QJsonArray labels =
            lineTypeScale.value(QStringLiteral("labels")).toArray();
        if (labels.size() == lineTypeKeys.size())
            for (int i = 0; i < lineTypeKeys.size(); ++i)
                lineTypeLabels[i] = labels.at(i).toString();
        for (int i = 0; i < lineTypeKeys.size(); ++i)
            lineTypeStyles << lineStyleFor(i);
    }
    const bool hasLineTypeScale = !lineTypeKeys.isEmpty();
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

    QVector<QColor> palette = defaultPalette();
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

    bool qqRanges = false;
    for (const LayerAes& layer : layerAes) {
        Q_UNUSED(layer);
    }
    for (const QJsonValue& entry :
         spec.value(QStringLiteral("layers")).toArray()) {
        const QString geomKind =
            entry.toObject().value(QStringLiteral("geom")).toString();
        if (geomKind == QLatin1String("qq") ||
            geomKind == QLatin1String("qq_line"))
            qqRanges = true;
    }
    const QVector<Point>& rangeSeed =
        qqRanges && !layerAes.isEmpty() && !layerAes.first().points.isEmpty()
            ? layerAes.first().points
            : points;
    double xMin = rangeSeed.first().x, xMax = xMin;
    double yMin = rangeSeed.first().y, yMax = yMin;
    bool hasBar = false;
    for (const Point& point : (qqRanges ? QVector<Point>() : points)) {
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
    for (const LayerAes& la : layerAes) {
        for (const Point& point : la.points) {
            xMin = std::min(xMin, point.x);
            xMax = std::max(xMax, point.x);
            yMin = std::min(yMin, point.y);
            yMax = std::max(yMax, point.y);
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
    }
    for (const QJsonValue& entry :
         spec.value(QStringLiteral("annotations")).toArray()) {
        const QJsonObject annotation = entry.toObject();
        const QString type =
            annotation.value(QStringLiteral("type")).toString();
        auto forEachNumber = [](const QJsonValue& value, auto&& apply) {
            if (value.isArray()) {
                for (const QJsonValue& item : value.toArray())
                    if (item.isDouble()) apply(item.toDouble());
            } else if (value.isDouble()) {
                apply(value.toDouble());
            }
        };
        auto includeX = [&](const char* key) {
            forEachNumber(annotation.value(QString::fromLatin1(key)),
                          [&](double value) {
                              if (!transDomain(value, xTransKind)) return;
                              const double transformed = transform(value, xTransKind);
                              xMin = std::min(xMin, transformed);
                              xMax = std::max(xMax, transformed);
                          });
        };
        auto includeY = [&](const char* key) {
            forEachNumber(annotation.value(QString::fromLatin1(key)),
                          [&](double value) {
                              if (!transDomain(value, yTransKind)) return;
                              const double transformed = transform(value, yTransKind);
                              yMin = std::min(yMin, transformed);
                              yMax = std::max(yMax, transformed);
                          });
        };
        if (type == QLatin1String("rect")) {
            for (const char* key : {"xmin", "xmax"}) includeX(key);
            for (const char* key : {"ymin", "ymax"}) includeY(key);
        } else {
            includeX("x");
            includeY("y");
            includeX("xend");
            includeY("yend");
        }
    }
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
    bool hasDotplot = false;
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
            const QString yStat =
                la.afterStat.value(QStringLiteral("y")).toString();
            double totalWeight = 0.0;
            double maxCount = 0.0;
            QHash<double, double> totals;
            for (const auto& count : counts) {
                totalWeight += count.second;
                maxCount = std::max(maxCount, count.second);
                totals[count.first.first] += count.second;
            }
            double maxTotal = 0.0;
            for (double total : totals) maxTotal = std::max(maxTotal, total);
            const double barWidth = scanParams
                .value(QStringLiteral("binwidth")).toDouble(0.0) > 0.0
                ? scanParams.value(QStringLiteral("binwidth")).toDouble()
                : (xMax - xMin) /
                      std::max(1.0, double(scanParams
                          .value(QStringLiteral("bins")).toInt(30)));
            if (position == QLatin1String("fill")) {
                yMax = std::max(yMax, 1.0);
            } else if (yStat == QLatin1String("prop") &&
                       totalWeight > 0.0) {
                yMax = std::max(yMax, (position == QLatin1String("stack")
                                           ? maxTotal : maxCount) /
                                          totalWeight);
            } else if (yStat == QLatin1String("density") &&
                       totalWeight > 0.0 && barWidth > 0.0) {
                yMax = std::max(yMax, (position == QLatin1String("stack")
                                           ? maxTotal : maxCount) /
                                          (totalWeight * barWidth));
            } else if (position == QLatin1String("stack")) {
                yMax = std::max(yMax, maxTotal);
            } else {
                yMax = std::max(yMax, maxCount);
            }
        }
        if (geom == QLatin1String("histogram") ||
            geom == QLatin1String("freqpoly"))
            hasHistogram = true;
        if (geom == QLatin1String("density")) hasDensity = true;
        if (geom == QLatin1String("ecdf")) {
            yMin = std::min(yMin, 0.0);
            const QString yStat = layerAes.value(layerScan)
                .afterStat.value(QStringLiteral("y")).toString();
            if (yStat == QLatin1String("count")) {
                std::map<int, int> sizes;
                for (int pointIndex = 0; pointIndex < points.size();
                     ++pointIndex)
                    ++sizes[points[pointIndex].group < 0
                                ? 0 : points[pointIndex].group];
                for (const auto& size : sizes)
                    yMax = std::max(yMax, double(size.second));
            } else {
                yMax = std::max(yMax, 1.0);
            }
        }
        if (geom == QLatin1String("function")) {
            const QString fun = scanParams.value(QStringLiteral("fun"))
                .toString(QStringLiteral("identity"));
            const double a = scanParams.value(QStringLiteral("a")).toDouble(1.0);
            const double b = scanParams.value(QStringLiteral("b")).toDouble(1.0);
            const double c = scanParams.value(QStringLiteral("c")).toDouble(0.0);
            const int samples = std::clamp(
                scanParams.value(QStringLiteral("n")).toInt(101), 2, 1000);
            for (int i = 0; i <= samples; ++i) {
                const double xValue = xMin + (xMax - xMin) * i / samples;
                const double rawX = untransform(xValue, xTransKind);
                double y = 0.0;
                if (!evaluateFunction(fun, rawX, a, b, c, &y)) continue;
                if (!transDomain(y, yTransKind)) continue;
                const double yValue = transform(y, yTransKind);
                yMin = std::min(yMin, yValue);
                yMax = std::max(yMax, yValue);
            }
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
        if (geom == QLatin1String("dotplot")) {
            hasDotplot = true;
            const double bins = std::clamp(
                scanParams.value(QStringLiteral("bins")).toInt(30), 1, 200);
            const double binwidth =
                scanParams.value(QStringLiteral("binwidth")).toDouble(0.0);
            const double width = binwidth > 0.0
                ? binwidth : (xMax - xMin) / std::max(1.0, bins);
            if (width > 0.0) {
                QHash<int, int> counts;
                int maxStack = 0;
                for (const Point& point : points) {
                    const int bin = int(std::floor((point.x - xMin) / width));
                    const int count = ++counts[bin];
                    maxStack = std::max(maxStack, count);
                }
                yMin = std::min(yMin, 0.0);
                yMax = std::max(yMax, double(maxStack) + 1.0);
            }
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
                if (!transDomain(dataY, yTransKind)) continue;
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
    const double rawYMin = yMin;
    const double rawYMax = yMax;
    if (hasBar && yTransKind == 0) {
        yMin = std::min(yMin, 0.0);
        yMax = std::max(yMax, 0.0);
    }
    const double dataXMin = xMin;
    const double dataXMax = xMax;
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
    auto expandFor = [](const QJsonObject& scaleSpec, double* multiplier,
                        double* additive) {
        *multiplier = 0.05;
        *additive = 0.0;
        const QJsonValue expand =
            scaleSpec.value(QStringLiteral("expand"));
        if (expand.isBool()) {
            if (!expand.toBool()) *multiplier = 0.0;
        } else if (expand.isDouble()) {
            *multiplier = std::max(0.0, expand.toDouble());
        } else if (expand.isArray()) {
            const QJsonArray values = expand.toArray();
            if (!values.isEmpty() && values.at(0).isDouble())
                *multiplier = std::max(0.0, values.at(0).toDouble());
            if (values.size() > 1 && values.at(1).isDouble())
                *additive = std::max(0.0, values.at(1).toDouble());
        }
    };
    auto pad = [&](double* lo, double* hi, bool limited,
                   const QJsonObject& scaleSpec) {
        if (limited) return;
        double multiplier = 0.05, additive = 0.0;
        expandFor(scaleSpec, &multiplier, &additive);
        double span = *hi - *lo;
        if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
        *lo -= span * multiplier + additive;
        *hi += span * multiplier + additive;
    };
    if (!categoricalX) pad(&xMin, &xMax, xLimited, xScaleSpec);
    if (hasHistogram) {
        yMin = std::min(yMin, 0.0);
        int layerIndex = -1;
        for (const QJsonValue& entry : layerArray) {
            ++layerIndex;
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
                histogramFor(groupedPoints[group], params, dataXMin, dataXMax, &edges,
                              &countsByGroup[group]);
            const QString yStat = layerAes.value(layerIndex)
                .afterStat.value(QStringLiteral("y")).toString();
            double totalCount = 0.0;
            for (const QVector<double>& counts : countsByGroup)
                for (double count : counts) totalCount += count;
            auto includeValue = [&](double count, double binWidth,
                                    bool stacked) {
                double value = count;
                if (stacked) {
                    // For stacked bars the caller passes the bin total.
                    value = count;
                }
                if (yStat == QLatin1String("prop") && totalCount > 0.0)
                    value = count / totalCount;
                else if (yStat == QLatin1String("density") &&
                         totalCount > 0.0 && binWidth > 0.0)
                    value = count / (totalCount * binWidth);
                yMax = std::max(yMax, value);
            };
            if (position == QLatin1String("stack") &&
                groups.size() > 1) {
                for (int bin = 0; bin < edges.size() - 1; ++bin) {
                    double total = 0.0;
                    for (const QVector<double>& counts : countsByGroup)
                        total += counts.value(bin, 0.0);
                    includeValue(total, edges[bin + 1] - edges[bin], true);
                }
            } else if (position == QLatin1String("fill")) {
                yMax = std::max(yMax, 1.0);
            } else {
                for (const QVector<double>& counts : countsByGroup)
                    for (int bin = 0; bin < counts.size(); ++bin)
                        includeValue(counts.at(bin),
                                     edges.value(bin + 1) - edges.value(bin),
                                     false);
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
                densityFor(group, params, xMin, xMax, &curveX, &curveY);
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
    if (!categoricalY) pad(&yMin, &yMax, yLimited, yScaleSpec);
    if (hasDotplot && !yLimited) yMin = 0.0;
    if (hasBar && yTransKind == 0 && !yLimited) {
        // Bars start on the baseline: keep zero at the axis instead of the
        // default 5% expansion below it.
        if (rawYMin >= 0.0) yMin = 0.0;
        else if (rawYMax <= 0.0) yMax = 0.0;
    }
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
            if (kind != 0 && (low <= 0.0 || high <= 0.0)) return;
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

    BinPrep bins = prepareBinGrids(spec, layerSpecs, points, xMin, xMax,
                                   yMin, yMax, categoricalX, categoricalY);
    if (!bins.ok) {
        if (error) *error = bins.error;
        return DataPrep{};
    }
    QVector<BinGrid> binGrids = bins.binGrids;
    QVector<HexGrid> hexGrids = bins.hexGrids;
    const bool hasBin2d = bins.hasBin2d;
    const bool haveBinCount = bins.haveBinCount;
    const double binCountMinimum = bins.countMinimum;
    const double binCountMaximum = bins.countMaximum;
    const QJsonObject binColorScale = bins.colorScale;
    DataPrep result;
    QJsonObject sizeScale =
        spec.value(QStringLiteral("scales")).toObject()
            .value(QStringLiteral("size")).toObject();
    QJsonObject alphaScale =
        spec.value(QStringLiteral("scales")).toObject()
            .value(QStringLiteral("alpha")).toObject();
    QJsonObject lineWidthScale =
        spec.value(QStringLiteral("scales")).toObject()
            .value(QStringLiteral("linewidth")).toObject();
    mergeScaleExtension(sizeScale);
    mergeScaleExtension(alphaScale);
    mergeScaleExtension(lineWidthScale);
    auto manualMapping = [](const QJsonObject& scale,
                            const QJsonArray& raw,
                            QStringList* labels) {
        QHash<QString, double> mapping;
        const QJsonArray values =
            scale.value(QStringLiteral("values")).toArray();
        if (scale.value(QStringLiteral("type")).toString() !=
                QLatin1String("manual") ||
            values.isEmpty())
            return mapping;
        QStringList keys;
        for (const QJsonValue& entry : raw) {
            const QString key = entry.toVariant().toString();
            if (!keys.contains(key)) keys << key;
        }
        const QJsonArray configured =
            scale.value(QStringLiteral("labels")).toArray();
        for (int i = 0; i < keys.size(); ++i) {
            mapping.insert(keys.at(i),
                           values.at(i % values.size()).toDouble());
            if (configured.size() == keys.size())
                labels->append(configured.at(i).toString());
            else
                labels->append(keys.at(i));
        }
        return mapping;
    };
    QStringList sizeManualLabels, alphaManualLabels, lineWidthManualLabels;
    const QHash<QString, double> manualSize =
        manualMapping(sizeScale, sizeValues, &sizeManualLabels);
    const QHash<QString, double> manualAlpha =
        manualMapping(alphaScale, alphaValues, &alphaManualLabels);
    const QHash<QString, double> manualLineWidth =
        manualMapping(lineWidthScale, lineWidthValues,
                      &lineWidthManualLabels);
    if (!manualSize.isEmpty() || !manualAlpha.isEmpty() ||
        !manualLineWidth.isEmpty()) {
        for (Point& point : points) {
            if (point.sourceRow < 0) continue;
            if (!manualSize.isEmpty() &&
                point.sourceRow < sizeValues.size()) {
                const QString key =
                    sizeValues.at(point.sourceRow).toVariant().toString();
                if (manualSize.contains(key)) {
                    point.sizeValue = manualSize.value(key);
                    point.hasSize = true;
                }
            }
            if (!manualAlpha.isEmpty() &&
                point.sourceRow < alphaValues.size()) {
                const QString key =
                    alphaValues.at(point.sourceRow).toVariant().toString();
                if (manualAlpha.contains(key)) {
                    point.alphaValue = manualAlpha.value(key);
                    point.hasAlpha = true;
                }
            }
            if (!manualLineWidth.isEmpty() &&
                point.sourceRow < lineWidthValues.size()) {
                const QString key =
                    lineWidthValues.at(point.sourceRow).toVariant().toString();
                if (manualLineWidth.contains(key)) {
                    point.lineWidthValue = manualLineWidth.value(key);
                    point.hasLineWidth = true;
                }
            }
        }
    }
    result.ok = true;
    result.aes = aes;
    result.xName = xName;
    result.yName = yName;
    result.colorName = colorName;
    result.groupName = groupName;
    result.sizeName = sizeName;
    result.alphaName = alphaName;
    result.shapeName = shapeName;
    result.linetypeName = linetypeName;
    result.lineWidthName = lineWidthName;
    result.angleName = angleName;
    result.radiusName = radiusName;
    result.xScaleSpec = xScaleSpec;
    result.yScaleSpec = yScaleSpec;
    result.xDate = xDate;
    result.yDate = yDate;
    result.categoricalX = categoricalX;
    result.categoricalY = categoricalY;
    result.xBinned = xBinned;
    result.yBinned = yBinned;
    result.xReverse = xReverse;
    result.yReverse = yReverse;
    result.xTransKind = xTransKind;
    result.yTransKind = yTransKind;
    result.coordXKind = xCoordKind;
    result.coordYKind = yCoordKind;
    double mapXMin = xMin, mapXMax = xMax;
    double mapYMin = yMin, mapYMax = yMax;
    auto coordRange = [&](int kind, double rawLow, double rawHigh,
                          const QJsonObject& scaleSpec, double* outLow,
                          double* outHigh) {
        double low = transform(rawLow, kind);
        double high = transform(rawHigh, kind);
        if (!std::isfinite(low) || !std::isfinite(high)) {
            // Domain fallback: find the closest valid data bounds.
            low = kind == 1 || kind == 3 || kind == 4
                ? std::log10(1e-9) : 0.0;
            high = kind == 1 || kind == 3 || kind == 4
                ? std::log10(1e9) : 1.0;
        }
        if (low == high) { low -= 0.5; high += 0.5; }
        if (low > high) std::swap(low, high);
        double multiplier = 0.05, additive = 0.0;
        expandFor(scaleSpec, &multiplier, &additive);
        const double span = high - low;
        low -= span * multiplier + additive;
        high += span * multiplier + additive;
        *outLow = low;
        *outHigh = high;
    };
    if (xCoordKind != 0) {
        const double lowRaw = xLimited ? xMin : dataXMin;
        const double highRaw = xLimited ? xMax : dataXMax;
        coordRange(xCoordKind, lowRaw, highRaw, xScaleSpec, &mapXMin,
                   &mapXMax);
    }
    if (yCoordKind != 0) {
        const double lowRaw = yLimited ? yMin : rawYMin;
        const double highRaw = yLimited ? yMax : rawYMax;
        coordRange(yCoordKind, lowRaw, highRaw, yScaleSpec, &mapYMin,
                   &mapYMax);
    }
    result.mapXMin = mapXMin;
    result.mapXMax = mapXMax;
    result.mapYMin = mapYMin;
    result.mapYMax = mapYMax;
    result.xCategories = xCategories;
    result.yCategories = yCategories;
    result.groups = groups;
    result.legendGroups = legendGroups;
    result.shapeLabels = shapeLabels;
    result.sizeManualLabels = sizeManualLabels;
    result.alphaManualLabels = alphaManualLabels;
    result.lineWidthManualLabels = lineWidthManualLabels;
    result.shapeLegendCodes = resultShapeLegendCodes;
    result.lineTypeLabels = lineTypeLabels;
    result.lineTypeStyles = lineTypeStyles;
    result.firstLayerLegend = firstLayerLegend;
    result.points = points;
    result.layerAes = layerAes;
    result.palette = palette;
    result.scale = scale;
    result.sizeScale = sizeScale;
    result.alphaScale = alphaScale;
    result.lineWidthScale = lineWidthScale;
    result.continuousColor = continuousColor;
    result.hasSizeScale = hasSizeScale;
    result.hasAlphaScale = hasAlphaScale;
    result.hasShapeScale = hasShapeScale;
    result.hasLineTypeScale = hasLineTypeScale;
    result.hasLineWidthScale = hasLineWidthScale;
    result.lineWidthMinimum = lineWidthMinimum;
    result.lineWidthMaximum = lineWidthMaximum;
    result.hasBin2d = hasBin2d;
    result.haveBinCount = haveBinCount;
    result.colorMinimum = colorMinimum;
    result.colorMaximum = colorMaximum;
    result.sizeMinimum = sizeMinimum;
    result.sizeMaximum = sizeMaximum;
    result.alphaMinimum = alphaMinimum;
    result.alphaMaximum = alphaMaximum;
    result.binCountMinimum = binCountMinimum;
    result.binCountMaximum = binCountMaximum;
    result.xMin = xMin;
    result.xMax = xMax;
    result.yMin = yMin;
    result.yMax = yMax;
    result.dataXMin = dataXMin;
    result.dataXMax = dataXMax;
    result.binGrids = binGrids;
    result.hexGrids = hexGrids;
    result.binColorScale = binColorScale;
    return result;
}

} // namespace ggnative
