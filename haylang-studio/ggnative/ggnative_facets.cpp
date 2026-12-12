// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_facets.h"

#include "ggnative_util.h"

#include <QDate>
#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace ggnative {

namespace {
QStringList facetVars(const QJsonValue& value) {
    QStringList vars;
    if (value.isString()) {
        const QString name = value.toString();
        if (!name.isEmpty()) vars << name;
    } else if (value.isArray()) {
        for (const QJsonValue& entry : value.toArray()) {
            const QString name = entry.toString();
            if (!name.isEmpty()) vars << name;
        }
    }
    return vars;
}

QString facetLabel(const QStringList& vars, const QStringList& values,
                   const QString& labeller) {
    const bool both = labeller == QLatin1String("label_both");
    QStringList parts;
    for (int i = 0; i < values.size(); ++i) {
        if (both && i < vars.size())
            parts << vars[i] + QStringLiteral(": ") + values[i];
        else
            parts << values[i];
    }
    return parts.join(QStringLiteral(" / "));
}

auto failFn(QString* error) {
    return [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
}
} // namespace

bool paintFacetWrap(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint) {
    auto fail = failFn(error);
    const QJsonObject facetSpec =
        spec.value(QStringLiteral("facet")).toObject();

            const QStringList byVars =
                facetVars(facetSpec.value(QStringLiteral("by")));
            if (byVars.isEmpty())
                return fail(QStringLiteral("ggnative: facet needs a column"));
            const QString labeller =
                facetSpec.value(QStringLiteral("labeller"))
                    .toString(QStringLiteral("label_value")).toLower();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            QVector<QJsonArray> byValues;
            for (const QString& by : byVars) {
                QJsonArray values;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == by) {
                        values = column.value(QStringLiteral("values")).toArray();
                        break;
                    }
                }
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet column '%1' not found")
                                    .arg(by));
                byValues << values;
            }
            QStringList keys;
            QHash<QString, QString> labels;
            QHash<QString, QVector<int>> selections;
            const int facetRows = byValues.isEmpty()
                ? 0 : byValues.first().size();
            for (int i = 0; i < facetRows; ++i) {
                QStringList values;
                for (const QJsonArray& array : byValues)
                    values << (i < array.size()
                                   ? array.at(i).toVariant().toString()
                                   : QString());
                const QString key =
                    values.join(QStringLiteral("\x1f"));
                if (!selections.contains(key)) keys << key;
                labels[key] = facetLabel(byVars, values, labeller);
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
            const QJsonObject themeLabs =
                spec.value(QStringLiteral("labs")).toObject();
            const int gap = std::clamp(
                themeLabs.value(QStringLiteral("panel.spacing")).toInt(6),
                0, 40);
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
                labs[QStringLiteral("title")] = labels.value(key, key);
                labs[QStringLiteral("facetStrip")] = true;
                labs.remove(QStringLiteral("subtitle"));
                subSpec[QStringLiteral("labs")] = labs;
                const int col = index % ncol;
                const int row = index / ncol;
                painter.save();
                painter.translate(col * (panelWidth + gap),
                                  row * (panelHeight + gap));
                QString panelError;
                const bool panelOk = paint(painter, subSpec, subData,
                                               QSize(panelWidth, panelHeight),
                                               dark, &panelError);
                painter.restore();
                if (!panelOk) {
                    if (error) *error = panelError;
                    return false;
                }
            }
            return true;
    return true;
}

bool paintFacetGrid(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint) {
    auto fail = failFn(error);
    const QJsonObject facetSpec =
        spec.value(QStringLiteral("facet")).toObject();

            const QStringList rowVars =
                facetVars(facetSpec.value(QStringLiteral("rows")));
            const QStringList colVars =
                facetVars(facetSpec.value(QStringLiteral("cols")));
            const QString labeller =
                facetSpec.value(QStringLiteral("labeller"))
                    .toString(QStringLiteral("label_value")).toLower();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            auto sourceValues = [&](const QString& name) {
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == name)
                        return column.value(QStringLiteral("values")).toArray();
                }
                return QJsonArray();
            };
            QVector<QJsonArray> rowValues, colValues;
            for (const QString& name : rowVars) {
                const QJsonArray values = sourceValues(name);
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet_grid column '%1' not found")
                                    .arg(name));
                rowValues << values;
            }
            for (const QString& name : colVars) {
                const QJsonArray values = sourceValues(name);
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet_grid column '%1' not found")
                                    .arg(name));
                colValues << values;
            }
            if (rowVars.isEmpty() && colVars.isEmpty())
                return fail(QStringLiteral("ggnative: facet_grid columns not found"));
            QStringList rowKeys, colKeys;
            QVector<QString> rowOf, colOf;
            int rowCount = 0;
            for (const QJsonArray& values : rowValues)
                rowCount = std::max(rowCount, int(values.size()));
            for (const QJsonArray& values : colValues)
                rowCount = std::max(rowCount, int(values.size()));
            for (int i = 0; i < rowCount; ++i) {
                QStringList rowParts, colParts;
                for (const QJsonArray& values : rowValues)
                    rowParts << (i < values.size()
                                     ? values.at(i).toVariant().toString()
                                     : QString());
                for (const QJsonArray& values : colValues)
                    colParts << (i < values.size()
                                     ? values.at(i).toVariant().toString()
                                     : QString());
                const QString rowKey = facetLabel(rowVars, rowParts, labeller);
                const QString colKey = facetLabel(colVars, colParts, labeller);
                rowOf << rowKey; colOf << colKey;
                if (!rowVars.isEmpty() && !rowKeys.contains(rowKey)) rowKeys << rowKey;
                if (!colVars.isEmpty() && !colKeys.contains(colKey)) colKeys << colKey;
            }
            if (rowKeys.isEmpty()) rowKeys << QString();
            if (colKeys.isEmpty()) colKeys << QString();

            QStringList orderedKeys;
            QHash<QString, QVector<int>> selections;
            for (const QString& rowKey : rowKeys) {
                for (const QString& colKey : colKeys) {
                    QString label;
                    if (!rowVars.isEmpty() && !colVars.isEmpty())
                        label = rowKey + QStringLiteral(" / ") + colKey;
                    else if (!rowVars.isEmpty()) label = rowKey;
                    else label = colKey;
                    QVector<int> selected;
                    for (int i = 0; i < rowOf.size(); ++i) {
                        if (rowOf[i] != rowKey) continue;
                        if (!colVars.isEmpty() && colOf[i] != colKey) continue;
                        selected << i;
                    }
                    if (selected.isEmpty()) continue;
                    orderedKeys << label;
                    selections[label] = selected;
                }
            }
            if (orderedKeys.isEmpty())
                return fail(QStringLiteral("ggnative: facet_grid has no rows"));

            QString keyColumn = QStringLiteral("facet");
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
                {QStringLiteral("ncol"), colVars.isEmpty() ? 1 : colKeys.size()}};
            if (facetSpec.contains(QStringLiteral("scales")))
                wrapFacet[QStringLiteral("scales")] =
                    facetSpec.value(QStringLiteral("scales"));
            subSpec[QStringLiteral("facet")] = wrapFacet;
            return paint(painter, subSpec, subData, size, dark, error);
    return true;
}

} // namespace ggnative
