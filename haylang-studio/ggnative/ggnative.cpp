// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: GPL-3.0-or-later

// ggnative — seed of an alternate grammar-of-graphics backend.
//
// The economic graph spec is already declarative. This plugin consumes that
// JSON and paints a first native subset (point/line/smooth) without linking R
// or copying ggplot2 code. More geoms/scales/facets will be added here; the
// native econograph renderer remains the fallback.

#include <QColor>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <QtMath>

#include <algorithm>
#include <cmath>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plot.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::PluginInterface;

namespace {

const QColor kPalette[] = {
    QColor("#4e79a7"), QColor("#f28e2b"), QColor("#e15759"),
    QColor("#76b7b2"), QColor("#59a14f"), QColor("#edc948"),
    QColor("#b07aa1"), QColor("#ff9da7")};
constexpr int kPaletteCount = int(sizeof(kPalette) / sizeof(kPalette[0]));

bool number(const QJsonValue& value, double* out) {
    if (!value.isDouble()) return false;
    *out = value.toDouble();
    return std::isfinite(*out);
}

QString columnName(const QJsonObject& aes, const char* key) {
    return aes.value(QString::fromLatin1(key)).toString();
}

QString format(double value, double span) {
    if (std::abs(value) < 1e-10) return QStringLiteral("0");
    const int digits = span < 1.0 ? 3 : span < 10.0 ? 2 : span < 100.0 ? 1 : 0;
    return QString::number(value, 'f', digits);
}

struct Point {
    double x = 0.0;
    double y = 0.0;
    int group = -1;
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

} // namespace

class GgNativePlugin : public QObject, public PluginInterface,
                       public PlotBackendInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "ggnative.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface qnesto::sdk::PlotBackendInterface)
public:
    void initialize(HostContext* host) override {
        host_ = host;
        if (host_ && host_->shell()) host_->shell()->plotBackends().add(this);
    }
    QList<QObject*> extensions() override { return {}; }

    QString id() const override { return QStringLiteral("ggnative"); }
    QString title() const override { return QStringLiteral("ggnative"); }

    QImage render(const QJsonObject& spec, const QJsonObject& data,
                  const QSize& size, bool dark, QString* error) override {
        auto fail = [error](const QString& message) {
            if (error) *error = message;
            return QImage();
        };
        if (size.width() < 80 || size.height() < 60)
            return fail(QStringLiteral("ggnative: panel too small"));
        if (spec.value(QStringLiteral("coord")).toString() == QLatin1String("flip"))
            return fail(QStringLiteral("ggnative: coord_flip is not supported"));
        if (!spec.value(QStringLiteral("present")).toBool())
            return fail(QStringLiteral("ggnative: no graph spec"));
        if (data.value(QStringLiteral("kind")).toString() != QLatin1String("dataframe"))
            return fail(QStringLiteral("ggnative: needs a DataFrame"));

        // facet_wrap is composed from ordinary panel renders. That keeps the
        // seed backend small while giving useful small multiples; facet_grid
        // still falls back to the native renderer.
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
            int ncol = facetSpec.value(QStringLiteral("ncol")).toInt(0);
            if (ncol <= 0)
                ncol = qMax(1, int(std::ceil(std::sqrt(double(keys.size())))));
            const int nrow = qMax(1, (keys.size() + ncol - 1) / ncol);
            const int gap = 6;
            const int panelWidth = (size.width() - gap * (ncol - 1)) / ncol;
            const int panelHeight = (size.height() - gap * (nrow - 1)) / nrow;
            if (panelWidth < 80 || panelHeight < 60)
                return fail(QStringLiteral("ggnative: facets need a larger panel"));
            QImage out(size, QImage::Format_ARGB32_Premultiplied);
            out.fill(dark ? QColor("#1e1e1e") : QColor("#ffffff"));
            QPainter outPainter(&out);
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
                QJsonObject labs = subSpec.value(QStringLiteral("labs")).toObject();
                labs[QStringLiteral("title")] = by + QStringLiteral(": ") + key;
                labs.remove(QStringLiteral("subtitle"));
                subSpec[QStringLiteral("labs")] = labs;
                QString panelError;
                const QImage panel = render(subSpec, subData,
                                            QSize(panelWidth, panelHeight),
                                            dark, &panelError);
                if (panel.isNull()) {
                    if (error) *error = panelError;
                    return QImage();
                }
                const int col = index % ncol;
                const int row = index / ncol;
                outPainter.drawImage(col * (panelWidth + gap),
                                     row * (panelHeight + gap), panel);
            }
            return out;
        }
        if (!facetType.isEmpty())
            return fail(QStringLiteral("ggnative: facet_grid is not supported yet"));

        const QJsonObject aes = spec.value(QStringLiteral("aes")).toObject();
        const QString xName = columnName(aes, "x");
        const QString yName = columnName(aes, "y");
        const QString colorName = columnName(aes, "color").isEmpty()
            ? columnName(aes, "fill") : columnName(aes, "color");
        const QString groupName = columnName(aes, "group");
        const QJsonArray columns = data.value(QStringLiteral("columns")).toArray();
        QHash<QString, QJsonArray> values;
        for (const QJsonValue& entry : columns) {
            const QJsonObject column = entry.toObject();
            values.insert(column.value(QStringLiteral("name")).toString(),
                          column.value(QStringLiteral("values")).toArray());
        }
        if (!values.contains(xName) || !values.contains(yName))
            return fail(QStringLiteral("ggnative: x/y column not found"));
        const QJsonArray xValues = values.value(xName);
        const QJsonArray yValues = values.value(yName);
        const QJsonArray colorValues = values.value(colorName);
        const QJsonArray groupValues = values.value(groupName);

        QStringList groups;
        QHash<QString, int> groupIndex;
        QVector<Point> points;
        for (int i = 0; i < xValues.size() && i < yValues.size(); ++i) {
            double x = 0.0, y = 0.0;
            if (!number(xValues.at(i), &x) || !number(yValues.at(i), &y)) continue;
            QString key;
            if (!colorValues.isEmpty()) key = colorValues.at(i).toVariant().toString();
            else if (!groupValues.isEmpty()) key = groupValues.at(i).toVariant().toString();
            if (!groupIndex.contains(key)) {
                groupIndex[key] = groups.size();
                groups << key;
            }
            points.push_back({x, y, groupIndex.value(key)});
        }
        if (points.isEmpty())
            return fail(QStringLiteral("ggnative: no numeric x/y rows"));

        QVector<QColor> palette(kPalette, kPalette + kPaletteCount);
        QJsonObject scale = spec.value(QStringLiteral("scales")).toObject()
                                .value(QStringLiteral("color")).toObject();
        if (scale.isEmpty())
            scale = spec.value(QStringLiteral("scales")).toObject()
                        .value(QStringLiteral("fill")).toObject();
        if (scale.value(QStringLiteral("type")).toString() == QLatin1String("manual")) {
            QVector<QColor> manual;
            for (const QJsonValue& value : scale.value(QStringLiteral("values")).toArray()) {
                const QColor color(value.toString());
                if (color.isValid()) manual << color;
            }
            if (!manual.isEmpty()) palette = manual;
        }
        if (palette.isEmpty()) palette << QColor("#4e79a7");

        double xMin = points.first().x, xMax = xMin;
        double yMin = points.first().y, yMax = yMin;
        for (const Point& point : points) {
            xMin = std::min(xMin, point.x); xMax = std::max(xMax, point.x);
            yMin = std::min(yMin, point.y); yMax = std::max(yMax, point.y);
        }
        auto pad = [](double* lo, double* hi) {
            double span = *hi - *lo;
            if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
            *lo -= span * 0.05; *hi += span * 0.05;
        };
        pad(&xMin, &xMax); pad(&yMin, &yMax);

        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(dark ? QColor("#1e1e1e") : QColor("#ffffff"));
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor ink = dark ? QColor("#d4d4d4") : QColor("#222222");
        const QColor grid = dark ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 24);
        QFont font = painter.font();
        font.setPointSize(int(spec.value(QStringLiteral("baseSize")).toInt(11)));
        painter.setFont(font);
        const QFontMetrics metrics(font);

        const QJsonObject labs = spec.value(QStringLiteral("labs")).toObject();
        const QString title = labs.value(QStringLiteral("title")).toString();
        const QString subtitle = labs.value(QStringLiteral("subtitle")).toString();
        const QString xLabel = labs.value(QStringLiteral("x")).toString().isEmpty()
            ? xName : labs.value(QStringLiteral("x")).toString();
        const QString yLabel = labs.value(QStringLiteral("y")).toString().isEmpty()
            ? yName : labs.value(QStringLiteral("y")).toString();
        const int top = 10 + (title.isEmpty() ? 0 : metrics.height() + 7) +
                        (subtitle.isEmpty() ? 0 : metrics.height() + 2);
        const int left = 58 + metrics.height();
        const int right = (groups.size() > 1 ? qMin(140, size.width() / 3) : 12);
        const int bottom = 16 + 2 * metrics.height();
        const QRectF plot(left, top, size.width() - left - right,
                          size.height() - top - bottom);
        if (plot.width() < 30 || plot.height() < 30)
            return fail(QStringLiteral("ggnative: panel too small"));
        auto mx = [&](double x) {
            return plot.left() + (x - xMin) / (xMax - xMin) * plot.width();
        };
        auto my = [&](double y) {
            return plot.bottom() - (y - yMin) / (yMax - yMin) * plot.height();
        };
        auto at = [&](double x, double y) { return QPointF(mx(x), my(y)); };

        for (int i = 0; i <= 5; ++i) {
            const double value = yMax - (yMax - yMin) * i / 5;
            const double y = plot.top() + plot.height() * i / 5;
            painter.setPen(QPen(grid, 1, Qt::DotLine));
            painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            painter.setPen(ink);
            painter.drawText(QRectF(4, y - metrics.height() / 2.0,
                                    left - 12, metrics.height()),
                             Qt::AlignRight | Qt::AlignVCenter,
                             format(value, yMax - yMin));
            painter.setPen(QPen(grid, 1, Qt::DotLine));
            const double x = plot.left() + plot.width() * i / 5;
            painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            painter.setPen(ink);
            painter.drawText(QRectF(x - 50, plot.bottom() + 4, 100, metrics.height()),
                             Qt::AlignHCenter | Qt::AlignTop,
                             format(xMin + (xMax - xMin) * i / 5, xMax - xMin));
        }
        painter.setPen(QPen(ink, 1));
        painter.drawLine(plot.bottomLeft(), plot.bottomRight());
        painter.drawLine(plot.topLeft(), plot.bottomLeft());

        painter.save();
        painter.setClipRect(plot);
        const QJsonArray layers = spec.value(QStringLiteral("layers")).toArray();
        for (const QJsonValue& entry : layers) {
            const QJsonObject layer = entry.toObject();
            const QString geom = layer.value(QStringLiteral("geom")).toString();
            const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
            const QColor fixed(params.value(QStringLiteral("color")).toString());
            const double alpha = params.value(QStringLiteral("alpha")).toDouble(0.85);
            if (geom == QLatin1String("point")) {
                const double radius = params.value(QStringLiteral("size")).toDouble(4.0) / 2.0;
                for (const Point& point : points) {
                    QColor color = fixed.isValid() ? fixed
                                                   : palette[point.group % palette.size()];
                    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                    painter.setPen(QPen(color.darker(125), 0.8));
                    painter.setBrush(color);
                    painter.drawEllipse(at(point.x, point.y), radius, radius);
                }
            } else if (geom == QLatin1String("line") || geom == QLatin1String("path") ||
                       geom == QLatin1String("step")) {
                QVector<QVector<Point>> grouped(groups.size());
                for (const Point& point : points) grouped[point.group] << point;
                const double width = params.value(QStringLiteral("linewidth")).toDouble(1.6);
                for (int group = 0; group < grouped.size(); ++group) {
                    QVector<Point> line = grouped[group];
                    if (line.size() < 2) continue;
                    if (geom != QLatin1String("path"))
                        std::sort(line.begin(), line.end(),
                                  [](const Point& a, const Point& b) { return a.x < b.x; });
                    QColor color = fixed.isValid() ? fixed : palette[group % palette.size()];
                    painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
                    QPainterPath path;
                    path.moveTo(at(line[0].x, line[0].y));
                    for (int i = 1; i < line.size(); ++i) {
                        if (geom == QLatin1String("step")) {
                            path.lineTo(at(line[i].x, line[i - 1].y));
                            path.lineTo(at(line[i].x, line[i].y));
                        } else {
                            path.lineTo(at(line[i].x, line[i].y));
                        }
                    }
                    painter.drawPath(path);
                }
            } else if (geom == QLatin1String("smooth")) {
                QVector<QVector<Point>> grouped(groups.size());
                for (const Point& point : points) grouped[point.group] << point;
                const bool byGroup = groups.size() > 1;
                const int count = byGroup ? grouped.size() : 1;
                for (int group = 0; group < count; ++group) {
                    const QVector<Point> set = byGroup ? grouped[group] : points;
                    const Fit result = fit(set);
                    if (!result.valid) continue;
                    QColor color = fixed.isValid() ? fixed : palette[group % palette.size()];
                    painter.setPen(QPen(color, params.value(QStringLiteral("linewidth")).toDouble(2.0),
                                        Qt::SolidLine, Qt::RoundCap));
                    painter.drawLine(at(xMin, result.at(xMin)), at(xMax, result.at(xMax)));
                }
            } else {
                return fail(QStringLiteral("ggnative: unsupported geom '%1'").arg(geom));
            }
        }
        painter.restore();

        painter.setPen(ink);
        if (!title.isEmpty()) {
            QFont titleFont = font;
            titleFont.setBold(true);
            titleFont.setPointSize(font.pointSize() + 2);
            painter.setFont(titleFont);
            painter.drawText(QRectF(10, 4, size.width() - 20, metrics.height() + 6),
                             Qt::AlignLeft | Qt::AlignVCenter, title);
            painter.setFont(font);
        }
        if (!subtitle.isEmpty()) {
            painter.setPen(QColor(ink.red(), ink.green(), ink.blue(), 170));
            painter.drawText(QRectF(10, 4 + (title.isEmpty() ? 0 : metrics.height() + 7),
                                    size.width() - 20, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, subtitle);
        }
        painter.setPen(ink);
        painter.drawText(QRectF(plot.left(), plot.bottom() + 4 + metrics.height(),
                                plot.width(), metrics.height()),
                         Qt::AlignHCenter | Qt::AlignTop, xLabel);
        painter.save();
        painter.translate(4, plot.center().y());
        painter.rotate(-90);
        painter.drawText(QRectF(-plot.height() / 2.0, 0,
                                plot.height(), metrics.height() + 2),
                         Qt::AlignCenter, yLabel);
        painter.restore();

        if (groups.size() > 1) {
            int x = int(plot.right() + 12);
            int y = int(plot.top());
            painter.setPen(ink);
            for (int i = 0; i < qMin(8, int(groups.size())); ++i) {
                painter.setBrush(palette[i % palette.size()]);
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(QPointF(x + 5, y + metrics.height() / 2.0), 4, 4);
                painter.setPen(ink);
                painter.drawText(QRectF(x + 14, y, right - 18, metrics.height()),
                                 Qt::AlignLeft | Qt::AlignVCenter, groups[i]);
                y += metrics.height() + 3;
            }
        }
        painter.end();
        return image;
    }

private:
    HostContext* host_ = nullptr;
};

#include "ggnative.moc"
