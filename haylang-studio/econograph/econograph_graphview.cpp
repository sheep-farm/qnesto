#include "econograph_graphview.h"

#include "econograph_canvas.h"
#include "econograph_inspector.h"
#include "econograph_runtime.h"

#include <QComboBox>
#include <QDateTime>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace econograph {

namespace {

constexpr int kMaxPlotRows = 5000;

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

struct PlotPoint {
    double x = 0.0;
    double y = 0.0;
    int group = -1;
};

int columnIndex(const QStringList& columns, const QString& name) {
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i] == name) return i;
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i].compare(name, Qt::CaseInsensitive) == 0) return i;
    return -1;
}

bool toNumber(const QString& text, double* out) {
    if (text.isEmpty()) return false;
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (!ok || !std::isfinite(value)) return false;
    *out = value;
    return true;
}

QString valueOf(const QStringList& row, int column) {
    return column >= 0 && column < row.size() ? row[column] : QString();
}

double jsonNumber(const QJsonObject& object, const char* key, double fallback) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool jsonBool(const QJsonObject& object, const char* key, bool fallback) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isBool() ? value.toBool() : fallback;
}

QString jsonString(const QJsonObject& object, const char* key) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isString() ? value.toString() : QString();
}

QColor colorFromParam(const QJsonObject& params, const QColor& fallback) {
    const QString text = jsonString(params, "color");
    if (text.isEmpty()) return fallback;
    const QColor color(text);
    return color.isValid() ? color : fallback;
}

QString formatTick(double value, double span) {
    if (std::abs(value) < 1e-10) return QStringLiteral("0");
    const int digits = span < 1.0 ? 3 : span < 10.0 ? 2 : span < 100.0 ? 1 : 0;
    return QString::number(value, 'f', digits);
}

void addLimit(QJsonObject scale, double* min, double* max, bool* hasLimit) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return;
    const double low = limits.at(0).toDouble();
    const double high = limits.at(1).toDouble();
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return;
    *min = std::min(low, high);
    *max = std::max(low, high);
    *hasLimit = true;
}

struct OLSFit {
    bool valid = false;
    double slope = 0.0;
    double intercept = 0.0;
    double meanX = 0.0;
    double sxx = 0.0;
    double sigma = 0.0;
    int n = 0;

    double at(double x) const { return intercept + slope * x; }
    double seAt(double x) const {
        if (n < 3 || sxx <= 0.0) return 0.0;
        return sigma * std::sqrt(1.0 / n + (x - meanX) * (x - meanX) / sxx);
    }
};

OLSFit fitOls(const QVector<PlotPoint>& points) {
    OLSFit fit;
    if (points.size() < 2) return fit;
    double sumX = 0.0, sumY = 0.0;
    for (const PlotPoint& p : points) { sumX += p.x; sumY += p.y; }
    const double meanX = sumX / points.size();
    const double meanY = sumY / points.size();
    double sxx = 0.0, sxy = 0.0;
    for (const PlotPoint& p : points) {
        sxx += (p.x - meanX) * (p.x - meanX);
        sxy += (p.x - meanX) * (p.y - meanY);
    }
    if (sxx <= 0.0) return fit;
    fit.valid = true;
    fit.meanX = meanX;
    fit.sxx = sxx;
    fit.slope = sxy / sxx;
    fit.intercept = meanY - fit.slope * meanX;
    fit.n = points.size();
    double sse = 0.0;
    for (const PlotPoint& p : points) {
        const double residual = p.y - fit.at(p.x);
        sse += residual * residual;
    }
    fit.sigma = fit.n > 2 ? std::sqrt(sse / (fit.n - 2)) : 0.0;
    return fit;
}

} // namespace

GrammarPlot::GrammarPlot(QWidget* parent) : QWidget(parent) {
    setMinimumSize(240, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void GrammarPlot::setSpec(const GraphSpec& spec) {
    spec_ = spec;
    update();
}

void GrammarPlot::setFrame(const PortValue& value) {
    value_ = value;
    update();
}

void GrammarPlot::setDataError(const QString& error) {
    dataError_ = error;
    update();
}

QString GrammarPlot::title() const {
    return spec_.labs.value(QStringLiteral("title")).toString();
}

QString GrammarPlot::error() const {
    return !spec_.error.isEmpty() ? spec_.error : dataError_;
}

void GrammarPlot::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor window = palette().color(QPalette::Window);
    QColor base = palette().color(QPalette::Base);
    if (spec_.theme == QLatin1String("dark")) base = QColor("#0d1117");
    const QColor text = palette().color(QPalette::Text);
    const QColor grid = QColor(text.red(), text.green(), text.blue(), 34);
    const bool drawGrid = spec_.theme != QLatin1String("classic");
    painter.fillRect(rect(), window);

    QFont baseFont = font();
    baseFont.setPointSize(qMax(8, spec_.baseSize));
    painter.setFont(baseFont);
    const QFontMetrics metrics(baseFont);

    auto drawMessage = [&](const QString& message, const QColor& color) {
        painter.setPen(color);
        painter.drawText(rect().adjusted(16, 16, -16, -16),
                         Qt::AlignCenter | Qt::TextWordWrap, message);
    };

    if (!dataError_.isEmpty()) {
        drawMessage(dataError_, QColor("#f0a35e"));
        return;
    }
    if (!spec_.present) {
        drawMessage(QStringLiteral("No @GRAPH specification for this output"), text);
        return;
    }
    if (!spec_.error.isEmpty()) {
        drawMessage(spec_.error, QColor("#f0a35e"));
        return;
    }
    if (spec_.coord == QLatin1String("flip")) {
        drawMessage(QStringLiteral("coord_flip is not supported yet"), QColor("#f0a35e"));
        return;
    }
    const QString xTrans = jsonString(spec_.xScale, "trans").toLower();
    const QString yTrans = jsonString(spec_.yScale, "trans").toLower();
    auto supportedTrans = [](const QString& trans) {
        return trans.isEmpty() || trans == QLatin1String("linear") ||
               trans == QLatin1String("identity");
    };
    if (!supportedTrans(xTrans) || !supportedTrans(yTrans)) {
        drawMessage(QStringLiteral("Only linear scales are supported yet"),
                    QColor("#f0a35e"));
        return;
    }
    if (!value_.hasValue || value_.kind != PortKind::DataFrame) {
        drawMessage(QStringLiteral("Run the node to produce a DataFrame"), text);
        return;
    }

    QStringList columns;
    const QVector<QStringList> rows =
        dataFrameTable(value_, &columns, kMaxPlotRows);
    const int xColumn = columnIndex(columns, QString::fromStdString(spec_.aes.x));
    const int yColumn = columnIndex(columns, QString::fromStdString(spec_.aes.y));
    if (xColumn < 0 || yColumn < 0) {
        drawMessage(QStringLiteral("Column '%1' or '%2' not found in the DataFrame")
                        .arg(QString::fromStdString(spec_.aes.x),
                             QString::fromStdString(spec_.aes.y)),
                    QColor("#f0a35e"));
        return;
    }
    int colorColumn = columnIndex(columns, QString::fromStdString(spec_.aes.color));
    if (colorColumn < 0)
        colorColumn = columnIndex(columns, QString::fromStdString(spec_.aes.fill));
    const int groupColumn = columnIndex(columns, QString::fromStdString(spec_.aes.group));

    QVector<PlotPoint> points;
    QStringList groupNames;
    QHash<QString, int> groupIndex;
    auto groupFor = [&](const QStringList& row) {
        QString key;
        if (colorColumn >= 0) key = valueOf(row, colorColumn);
        else if (groupColumn >= 0) key = valueOf(row, groupColumn);
        if (!groupIndex.contains(key)) {
            groupIndex[key] = groupNames.size();
            groupNames << key;
        }
        return groupIndex.value(key);
    };

    for (const QStringList& row : rows) {
        double x = 0.0, y = 0.0;
        if (!toNumber(valueOf(row, xColumn), &x) ||
            !toNumber(valueOf(row, yColumn), &y))
            continue;
        points.push_back({x, y, groupFor(row)});
    }
    if (points.isEmpty()) {
        drawMessage(QStringLiteral("No numeric rows for x/y"), text);
        return;
    }

    QVector<QColor> palette(kPalette, kPalette + kPaletteCount);
    QJsonObject colorScale = spec_.scales.value(QStringLiteral("color")).toObject();
    if (colorScale.isEmpty())
        colorScale = spec_.scales.value(QStringLiteral("fill")).toObject();
    if (colorScale.value(QStringLiteral("type")).toString() == QLatin1String("brewer"))
        palette = namedPalette(colorScale.value(QStringLiteral("palette")).toString());
    if (palette.isEmpty()) palette << QColor("#4e79a7");

    double xMin = points.first().x, xMax = xMin;
    double yMin = points.first().y, yMax = yMin;
    for (const PlotPoint& p : points) {
        xMin = std::min(xMin, p.x); xMax = std::max(xMax, p.x);
        yMin = std::min(yMin, p.y); yMax = std::max(yMax, p.y);
    }
    bool xLimited = false, yLimited = false;
    addLimit(spec_.xScale, &xMin, &xMax, &xLimited);
    addLimit(spec_.yScale, &yMin, &yMax, &yLimited);
    auto pad = [](double* lo, double* hi, bool limited) {
        if (limited) return;
        double span = *hi - *lo;
        if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
        *lo -= span * 0.05;
        *hi += span * 0.05;
    };
    pad(&xMin, &xMax, xLimited);
    pad(&yMin, &yMax, yLimited);
    if (xMin == xMax) { xMin -= 1.0; xMax += 1.0; }
    if (yMin == yMax) { yMin -= 1.0; yMax += 1.0; }

    const QString title = spec_.labs.value(QStringLiteral("title")).toString();
    const QString subtitle = spec_.labs.value(QStringLiteral("subtitle")).toString();
    const QString xTitle = spec_.xScale.value(QStringLiteral("title")).toString().isEmpty()
        ? spec_.labs.value(QStringLiteral("x")).toString() : spec_.xScale.value(QStringLiteral("title")).toString();
    const QString yTitle = spec_.yScale.value(QStringLiteral("title")).toString().isEmpty()
        ? spec_.labs.value(QStringLiteral("y")).toString() : spec_.yScale.value(QStringLiteral("title")).toString();
    const QString xLabel = xTitle.isEmpty() ? QString::fromStdString(spec_.aes.x) : xTitle;
    const QString yLabel = yTitle.isEmpty() ? QString::fromStdString(spec_.aes.y) : yTitle;
    QString legendTitle = spec_.labs.value(QStringLiteral("color")).toString();
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.color);
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.fill);
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.group);
    const bool hasLegend = (colorColumn >= 0 || groupColumn >= 0) &&
                           groupNames.size() > 1;

    const int legendWidth = hasLegend ? qMin(150, width() / 3) : 0;
    const int top = 8 + (title.isEmpty() ? 0 : metrics.height() + 8) +
                    (subtitle.isEmpty() ? 0 : metrics.height() + 2);
    const int bottom = 12 + metrics.height() * 2 + 8;
    const int yTitleSpace = yLabel.isEmpty() ? 0 : metrics.height() + 6;
    const int tickSpace = metrics.horizontalAdvance(QStringLiteral("000000")) + 10;
    const int left = 8 + yTitleSpace + tickSpace + 8;
    const int right = 12 + legendWidth;
    QRectF plot(rect().left() + left, rect().top() + top,
                rect().width() - left - right,
                rect().height() - top - bottom);
    if (plot.width() < 40 || plot.height() < 40) {
        drawMessage(QStringLiteral("Panel too small for a graph"), text);
        return;
    }
    painter.fillRect(plot, base);

    int yTicks = 5;
    for (int i = 0; i <= yTicks; ++i) {
        const double value = yMax - (yMax - yMin) * i / yTicks;
        const double y = plot.top() + plot.height() * i / yTicks;
        if (drawGrid) {
            painter.setPen(QPen(grid, 1, Qt::DotLine));
            painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
        painter.setPen(text);
        painter.drawText(QRectF(rect().left() + 4 + yTitleSpace,
                                y - metrics.height() / 2.0,
                                left - 6 - (4 + yTitleSpace),
                                metrics.height()),
                         Qt::AlignRight | Qt::AlignVCenter,
                         formatTick(value, yMax - yMin));
    }
    const int xTicks = 5;
    for (int i = 0; i <= xTicks; ++i) {
        const double value = xMin + (xMax - xMin) * i / xTicks;
        const double x = plot.left() + plot.width() * i / xTicks;
        if (drawGrid) {
            painter.setPen(QPen(grid, 1, Qt::DotLine));
            painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
        painter.setPen(text);
        painter.drawText(QRectF(x - 50, plot.bottom() + 4, 100, metrics.height()),
                         Qt::AlignHCenter | Qt::AlignTop,
                         formatTick(value, xMax - xMin));
    }

    auto mapX = [&](double x) {
        return plot.left() + (x - xMin) / (xMax - xMin) * plot.width();
    };
    auto mapY = [&](double y) {
        return plot.bottom() - (y - yMin) / (yMax - yMin) * plot.height();
    };

    auto pointFor = [&](double x, double y) {
        return QPointF(mapX(x), mapY(y));
    };

    painter.save();
    painter.setClipRect(plot);
    for (const GraphLayer& layer : spec_.layers) {
        QVector<QVector<PlotPoint>> grouped(groupNames.size());
        for (const PlotPoint& p : points)
            if (p.group >= 0 && p.group < grouped.size()) grouped[p.group] << p;

        if (layer.geom == "point") {
            const double size = std::clamp(jsonNumber(layer.params, "size", 4.0), 1.0, 14.0);
            const double alpha = std::clamp(jsonNumber(layer.params, "alpha", 0.85), 0.05, 1.0);
            for (const PlotPoint& p : points) {
                QColor color = palette[(p.group < 0 ? 0 : p.group) % palette.size()];
                if (layer.params.contains(QStringLiteral("color")))
                    color = colorFromParam(layer.params, color);
                color.setAlphaF(alpha);
                painter.setPen(QPen(color.darker(125), 0.8));
                painter.setBrush(color);
                painter.drawEllipse(pointFor(p.x, p.y), size / 2.0, size / 2.0);
            }
        } else if (layer.geom == "line" || layer.geom == "path" ||
                   layer.geom == "step") {
            const double width = std::clamp(jsonNumber(layer.params, "linewidth", 1.6),
                                            0.5, 6.0);
            for (int group = 0; group < grouped.size(); ++group) {
                QVector<PlotPoint> line = grouped[group];
                if (line.size() < 2) continue;
                if (layer.geom != "path")
                    std::sort(line.begin(), line.end(),
                              [](const PlotPoint& a, const PlotPoint& b) {
                                  return a.x < b.x;
                              });
                QColor color = palette[group % palette.size()];
                if (layer.params.contains(QStringLiteral("color")))
                    color = colorFromParam(layer.params, color);
                painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap,
                                    Qt::RoundJoin));
                QPainterPath path;
                path.moveTo(pointFor(line[0].x, line[0].y));
                for (int i = 1; i < line.size(); ++i) {
                    if (layer.geom == "step") {
                        path.lineTo(pointFor(line[i].x, line[i - 1].y));
                        path.lineTo(pointFor(line[i].x, line[i].y));
                    } else {
                        path.lineTo(pointFor(line[i].x, line[i].y));
                    }
                }
                painter.drawPath(path);
            }
        } else if (layer.geom == "smooth") {
            const bool byGroup = (colorColumn >= 0 || groupColumn >= 0) &&
                                 groupNames.size() > 1;
            const int groups = byGroup ? grouped.size() : 1;
            for (int group = 0; group < groups; ++group) {
                QVector<PlotPoint> set = byGroup ? grouped[group] : points;
                const OLSFit fit = fitOls(set);
                if (!fit.valid) continue;
                QColor color = palette[group % palette.size()];
                if (layer.params.contains(QStringLiteral("color")))
                    color = colorFromParam(layer.params, color);
                const bool se = jsonBool(layer.params, "se", true);
                if (se && fit.n > 2) {
                    QPainterPath band;
                    const int steps = 80;
                    QVector<QPointF> lower, upper;
                    lower.reserve(steps + 1); upper.reserve(steps + 1);
                    for (int i = 0; i <= steps; ++i) {
                        const double x = xMin + (xMax - xMin) * i / steps;
                        const double y = fit.at(x);
                        const double bandWidth = 1.96 * fit.seAt(x);
                        lower << pointFor(x, y - bandWidth);
                        upper << pointFor(x, y + bandWidth);
                    }
                    band.moveTo(lower.first());
                    for (int i = 1; i < lower.size(); ++i) band.lineTo(lower[i]);
                    for (int i = upper.size() - 1; i >= 0; --i) band.lineTo(upper[i]);
                    band.closeSubpath();
                    QColor fill = color;
                    fill.setAlpha(42);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(fill);
                    painter.drawPath(band);
                }
                painter.setPen(QPen(color, std::clamp(
                    jsonNumber(layer.params, "linewidth", 2.0), 0.5, 6.0),
                    Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(pointFor(xMin, fit.at(xMin)),
                                 pointFor(xMax, fit.at(xMax)));
            }
        }
    }
    painter.restore();

    painter.setPen(QPen(QColor(text.red(), text.green(), text.blue(), 90), 1));
    painter.drawLine(plot.bottomLeft(), plot.bottomRight());
    painter.drawLine(plot.topLeft(), plot.bottomLeft());

    if (!title.isEmpty()) {
        QFont titleFont = baseFont;
        titleFont.setBold(true);
        titleFont.setPointSize(baseFont.pointSize() + 2);
        painter.setFont(titleFont);
        painter.setPen(text);
        painter.drawText(QRectF(rect().left() + 12, rect().top() + 4,
                                rect().width() - 24, metrics.height() + 6),
                         Qt::AlignLeft | Qt::AlignVCenter, title);
        painter.setFont(baseFont);
    }
    if (!subtitle.isEmpty()) {
        painter.setPen(QColor(text.red(), text.green(), text.blue(), 170));
        painter.drawText(QRectF(rect().left() + 12,
                                rect().top() + 4 + (title.isEmpty() ? 0 : metrics.height() + 8),
                                rect().width() - 24, metrics.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, subtitle);
    }
    painter.setPen(text);
    painter.drawText(QRectF(plot.left(), plot.bottom() + 4 + metrics.height(),
                            plot.width(), metrics.height()),
                     Qt::AlignHCenter | Qt::AlignTop, xLabel);
    if (!yLabel.isEmpty()) {
        painter.save();
        painter.translate(rect().left() + 2, plot.center().y());
        painter.rotate(-90);
        const QString visible = metrics.elidedText(
            yLabel, Qt::ElideRight, int(plot.height()));
        painter.drawText(QRectF(-plot.height() / 2.0, 0,
                                plot.height(), yTitleSpace - 2),
                         Qt::AlignCenter, visible);
        painter.restore();
    }

    if (hasLegend) {
        const int x = qRound(plot.right() + 12);
        int y = qRound(plot.top());
        painter.setPen(text);
        QFont legendFont = baseFont;
        legendFont.setBold(true);
        painter.setFont(legendFont);
        painter.drawText(QRectF(x, y, legendWidth - 4, metrics.height()),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         legendTitle.isEmpty() ? QStringLiteral("group") : legendTitle);
        painter.setFont(baseFont);
        y += metrics.height() + 6;
        const int count = std::min(8, int(groupNames.size()));
        for (int i = 0; i < count; ++i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(palette[i % palette.size()]);
            painter.drawEllipse(QPointF(x + 5, y + metrics.height() / 2.0), 4, 4);
            painter.setPen(text);
            painter.drawText(QRectF(x + 14, y, legendWidth - 18, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, groupNames[i]);
            y += metrics.height() + 3;
        }
        if (groupNames.size() > count) {
            painter.setPen(QColor(text.red(), text.green(), text.blue(), 150));
            painter.drawText(QRectF(x + 14, y, legendWidth - 18, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("+%1 more").arg(groupNames.size() - count));
        }
    }
}

// ── Live panel ──────────────────────────────────────────────────────────────

LiveGraphView::LiveGraphView(GraphCanvas* source, int nodeId, int port,
                             QWidget* parent)
    : QWidget(parent), source_(source), nodeId_(nodeId), port_(port) {
    setProperty("econographGraphView", true);
    if (source_) setProperty("econographCanvas", QVariant::fromValue<QObject*>(source_));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    heading_ = new QLabel(this);
    heading_->setObjectName(QStringLiteral("econographGraphHeading"));
    QFont headingFont = heading_->font();
    headingFont.setBold(true);
    heading_->setFont(headingFont);
    header->addWidget(heading_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("econographGraphStatus"));
    status_->setStyleSheet(QStringLiteral("QLabel { color: #8b949e; }"));
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setMinimumWidth(90);
    header->addWidget(status_);

    intervalBox_ = new QComboBox(this);
    intervalBox_->setObjectName(QStringLiteral("econographGraphInterval"));
    intervalBox_->setToolTip(QStringLiteral("Refresh policy"));
    intervalBox_->setAccessibleName(QStringLiteral("Refresh policy"));
    intervalBox_->addItem(QStringLiteral("Off"), 0);
    intervalBox_->addItem(QStringLiteral("1 s"), 1000);
    intervalBox_->addItem(QStringLiteral("2 s"), 2000);
    intervalBox_->addItem(QStringLiteral("5 s"), 5000);
    intervalBox_->addItem(QStringLiteral("10 s"), 10000);
    intervalBox_->addItem(QStringLiteral("30 s"), 30000);
    intervalBox_->addItem(QStringLiteral("60 s"), 60000);
    header->addWidget(intervalBox_);

    refreshButton_ = new QPushButton(QStringLiteral("Refresh"), this);
    refreshButton_->setObjectName(QStringLiteral("econographGraphRefresh"));
    header->addWidget(refreshButton_);
    layout->addLayout(header);

    plot_ = new GrammarPlot(this);
    layout->addWidget(plot_, 1);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::CoarseTimer);
    connect(timer_, &QTimer::timeout, this, [this]() {
        if (runtime_) runtime_->refreshNow();
        updateStatus();
    });

    runtime_ = source_ ? source_->liveRuntime() : nullptr;
    if (runtime_) {
        connect(runtime_, &ModelRuntime::published, this,
                [this](quint64 version) {
                    if (version <= lastVersion_) return;
                    if (intervalMs_ <= 0 && !manualPending_) {
                        updateStatus();
                        return;
                    }
                    manualPending_ = false;
                    lastVersion_ = version;
                    applyFrame();
                    updateStatus();
                });
        connect(runtime_, &ModelRuntime::stateChanged, this,
                [this]() { updateStatus(); });
        connect(runtime_, &QObject::destroyed, this, [this]() {
            runtime_ = nullptr;
            if (timer_) timer_->stop();
            plot_->setDataError(QStringLiteral("Source project closed"));
            updateStatus();
        });
    }
    if (source_) {
        connect(source_, &QObject::destroyed, this, [this]() {
            source_ = nullptr;
            setProperty("econographCanvas", QVariant());
            if (timer_) timer_->stop();
            plot_->setDataError(QStringLiteral("Source project closed"));
            updateStatus();
        });
    }

    connect(intervalBox_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                setInterval(intervalBox_->itemData(index).toInt());
            });
    connect(refreshButton_, &QPushButton::clicked, this, [this]() {
        manualPending_ = true;
        if (runtime_) runtime_->refreshNow();
        else manualPending_ = false;
        updateStatus();
    });

    loadInterval();
    applyFrame();
    lastVersion_ = runtime_ ? runtime_->version() : 0;
    updateStatus();
}

QString LiveGraphView::graphTitle(const GraphSpec& spec) const {
    Q_UNUSED(spec);
    Graph* graph = source_ ? source_->graph() : nullptr;
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    const QString nodeTitle = node && !node->title.empty()
        ? QString::fromStdString(node->title) : QStringLiteral("Graph");
    QString outputTitle = QStringLiteral("output %1").arg(port_ + 1);
    if (node && port_ < (int)node->outLabels.size() && !node->outLabels[port_].empty())
        outputTitle = QString::fromStdString(node->outLabels[port_]);
    return QStringLiteral("%1 / %2").arg(nodeTitle, outputTitle);
}

void LiveGraphView::applyFrame() {
    if (!source_) {
        plot_->setSpec(GraphSpec{});
        plot_->setDataError(QStringLiteral("Source project closed"));
        return;
    }
    Graph* graph = source_->graph();
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    if (!node || port_ < 0 || port_ >= (int)node->outGraphs.size() ||
        !node->outGraphs[port_].present) {
        plot_->setSpec(GraphSpec{});
        plot_->setDataError(QStringLiteral("@GRAPH specification not found"));
        return;
    }
    const GraphSpec& spec = node->outGraphs[port_];
    plot_->setSpec(spec);
    heading_->setText(graphTitle(spec));
    if (!spec.error.isEmpty()) {
        plot_->setDataError(spec.error);
        return;
    }
    if (port_ >= (int)node->outputs.size() ||
        !node->outputs[port_].hasValue ||
        node->outputs[port_].kind != PortKind::DataFrame) {
        plot_->setDataError(QStringLiteral("Run the node to produce the DataFrame"));
        return;
    }
    plot_->setDataError(QString());
    plot_->setFrame(node->outputs[port_]);
}

void LiveGraphView::updateStatus() {
    if (!runtime_ || !source_) {
        status_->setText(QStringLiteral("Source closed"));
        status_->setStyleSheet(QStringLiteral("QLabel { color: #f0a35e; }"));
        return;
    }
    QString state;
    const QString plotError = plot_ ? plot_->error() : QString();
    if (!plotError.isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(plotError);
    } else if (!runtime_->lastError().isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(runtime_->lastError());
    } else if (runtime_->isRunning()) {
        state = QStringLiteral("Refreshing\u2026");
    } else if (runtime_->hasPublished()) {
        state = QStringLiteral("v%1 \u00b7 %2")
                    .arg(lastVersion_ <= 0 ? runtime_->version() : lastVersion_)
                    .arg(runtime_->updatedAt().toString(QStringLiteral("HH:mm:ss")));
        if (runtime_->version() > lastVersion_ && intervalMs_ <= 0 &&
            !manualPending_)
            state = QStringLiteral("Behind \u00b7 latest v%1")
                        .arg(runtime_->version());
    } else {
        state = QStringLiteral("Snapshot");
    }
    if (intervalMs_ > 0)
        state = QStringLiteral("Live %1s \u00b7 %2").arg(intervalMs_ / 1000).arg(state);
    else
        state = QStringLiteral("Manual \u00b7 %1").arg(state);
    status_->setText(state);
    status_->setToolTip(state);
    status_->setStyleSheet(plotError.isEmpty() && runtime_->lastError().isEmpty()
        ? QStringLiteral("QLabel { color: #8b949e; }")
        : QStringLiteral("QLabel { color: #f0a35e; }"));
}

void LiveGraphView::setInterval(int milliseconds) {
    intervalMs_ = std::max(0, milliseconds);
    if (timer_) {
        if (intervalMs_ > 0) timer_->start(intervalMs_);
        else timer_->stop();
    }
    saveInterval(intervalMs_);
    if (intervalMs_ > 0 && runtime_) runtime_->refreshNow();
    updateStatus();
}

void LiveGraphView::loadInterval() {
    const int saved = QSettings(QStringLiteral("QNEsto"),
                                QStringLiteral("Econograph"))
                          .value(settingsKey(), 0)
                          .toInt();
    int index = 0;
    for (int i = 0; i < intervalBox_->count(); ++i) {
        if (intervalBox_->itemData(i).toInt() == saved) {
            index = i;
            break;
        }
    }
    const QSignalBlocker blocker(intervalBox_);
    intervalBox_->setCurrentIndex(index);
    intervalMs_ = intervalBox_->itemData(index).toInt();
    if (intervalMs_ > 0) timer_->start(intervalMs_);
}

void LiveGraphView::saveInterval(int milliseconds) const {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
    if (milliseconds > 0) settings.setValue(settingsKey(), milliseconds);
    else settings.remove(settingsKey());
}

QString LiveGraphView::settingsKey() const {
    QString project = source_ ? source_->projectPath() : QString();
    if (project.isEmpty()) project = QStringLiteral("untitled");
    return QStringLiteral("live/%1/%2/%3/graphInterval")
        .arg(project).arg(nodeId_).arg(port_);
}

} // namespace econograph
