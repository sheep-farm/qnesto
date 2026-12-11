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

#include "ggnative_types.h"
#include "ggnative_facets.h"
#include "ggnative_layers.h"
#include "ggnative_stats.h"
#include "ggnative_util.h"

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plot.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::VectorPlotBackendInterface;

using namespace ggnative;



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
        const QJsonObject facetSpec =
            spec.value(QStringLiteral("facet")).toObject();
        const QString facetType =
            facetSpec.value(QStringLiteral("type")).toString();
        if (facetType == QLatin1String("wrap"))
            return paintFacetWrap(
                painter, spec, data, size, dark, error,
                [this](QPainter& target, const QJsonObject& subSpec,
                       const QJsonObject& subData, const QSize& subSize,
                       bool subDark, QString* subError) {
                    return paintInto(target, subSpec, subData, subSize,
                                     subDark, subError);
                });
        if (facetType == QLatin1String("grid"))
            return paintFacetGrid(
                painter, spec, data, size, dark, error,
                [this](QPainter& target, const QJsonObject& subSpec,
                       const QJsonObject& subData, const QSize& subSize,
                       bool subDark, QString* subError) {
                    return paintInto(target, subSpec, subData, subSize,
                                     subDark, subError);
                });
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
                    histogramFor(groupedPoints[group], params, dataXMin, dataXMax, &edges,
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

        LayerRenderState layerState;
        layerState.painter = &painter;
        layerState.plot = plot;
        layerState.points = points;
        layerState.layerAes = layerAes;
        layerState.groups = groups;
        layerState.palette = palette;
        layerState.scale = scale;
        layerState.aes = spec.value(QStringLiteral("aes")).toObject();
        layerState.layers = spec.value(QStringLiteral("layers")).toArray();
        layerState.colorMinimum = colorMinimum;
        layerState.colorMaximum = colorMaximum;
        layerState.continuousColor = continuousColor;
        layerState.flip = flip;
        layerState.categoricalX = categoricalX;
        layerState.categoricalY = categoricalY;
        layerState.xDate = xDate;
        layerState.yDate = yDate;
        layerState.xReverse = xReverse;
        layerState.yReverse = yReverse;
        layerState.xTransKind = xTransKind;
        layerState.yTransKind = yTransKind;
        layerState.xMin = xMin;
        layerState.xMax = xMax;
        layerState.yMin = yMin;
        layerState.yMax = yMax;
        layerState.dataXMin = dataXMin;
        layerState.dataXMax = dataXMax;
        layerState.sizeMinimum = sizeMinimum;
        layerState.sizeMaximum = sizeMaximum;
        layerState.sizeScale = sizeScale;
        layerState.alphaMinimum = alphaMinimum;
        layerState.alphaMaximum = alphaMaximum;
        layerState.alphaScale = alphaScale;
        layerState.binGrids = binGrids;
        layerState.hexGrids = hexGrids;
        layerState.haveBinCount = haveBinCount;
        layerState.binCountMinimum = binCountMinimum;
        layerState.binCountMaximum = binCountMaximum;
        layerState.binColorScale = binColorScale;
        layerState.font = font;
        layerState.ink = ink;
        layerState.surfaceDark = surfaceDark;
        layerState.xName = xName;
        layerState.yName = yName;
        if (!paintLayers(layerState, error))
            return false;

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