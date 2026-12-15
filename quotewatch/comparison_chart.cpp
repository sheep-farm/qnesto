// SPDX-License-Identifier: LGPL-3.0-or-later
#include "comparison_chart.h"

#include "chart_view.h"
#include "quote_types.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>

#include <algorithm>
#include <cmath>

namespace {
const QColor kColors[] = {
    QColor(QStringLiteral("#0072B2")), QColor(QStringLiteral("#E69F00")),
    QColor(QStringLiteral("#009E73")), QColor(QStringLiteral("#D55E00")),
    QColor(QStringLiteral("#CC79A7")), QColor(QStringLiteral("#56B4E9")),
    QColor(QStringLiteral("#8C564B")), QColor(QStringLiteral("#E377C2")),
    QColor(QStringLiteral("#F0E442")), QColor(QStringLiteral("#999999"))
};
constexpr int kColorCount = int(sizeof(kColors) / sizeof(kColors[0]));
}

ComparisonChart::ComparisonChart(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(460, 300);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(QStringLiteral("Normalized comparison chart"));
}

void ComparisonChart::setSeries(const QVector<ComparisonSeries>& series,
                                qint64 startTs, qint64 endTs)
{
    series_ = series;
    startTs_ = startTs;
    endTs_ = endTs;
    hovering_ = false;
    setAccessibleDescription(
        series_.isEmpty()
            ? QStringLiteral("No comparison series")
            : QStringLiteral("Normalized comparison of %1 tickers").arg(series_.size()));
    update();
}

void ComparisonChart::setLogScale(bool logScale)
{
    if (logScale_ == logScale) return;
    logScale_ = logScale;
    update();
}

QRectF ComparisonChart::plotRect() const
{
    return QRectF(82.0, 18.0, std::max<qreal>(10.0, width() - 98.0),
                  std::max<qreal>(10.0, height() - 46.0));
}

QString ComparisonChart::formatTimestamp(qint64 ts, qint64 span) const
{
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(ts);
    if (span <= 2 * 86400) return dt.toString(QStringLiteral("HH:mm"));
    if (span <= 40 * 86400) return dt.toString(QStringLiteral("dd/MM"));
    if (span <= 700 * 86400) return dt.toString(QStringLiteral("dd/MM/yy"));
    return dt.toString(QStringLiteral("yyyy"));
}

void ComparisonChart::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPalette pal = palette();
    const QColor background = pal.color(QPalette::Base);
    const QColor textColor = pal.color(QPalette::Text);
    const QColor gridColor = pal.color(QPalette::Mid);
    painter.fillRect(rect(), background);

    const QRectF plot = plotRect();
    if (series_.isEmpty() || startTs_ <= 0 || endTs_ <= startTs_) {
        painter.setPen(textColor);
        painter.drawText(rect(), Qt::AlignCenter,
                         QStringLiteral("Select at least two tickers with data"));
        return;
    }

    double minValue = 0.0;
    double maxValue = 0.0;
    bool first = true;
    for (const ComparisonSeries& series : series_) {
        for (const ComparisonPoint& point : series.points) {
            if (first) {
                minValue = maxValue = point.value;
                first = false;
            } else {
                minValue = std::min(minValue, point.value);
                maxValue = std::max(maxValue, point.value);
            }
        }
    }
    ChartPriceScale scale;
    scale.fit(minValue, maxValue, logScale_);
    const double span = double(endTs_ - startTs_);
    auto xFor = [&](qint64 ts) {
        return plot.left() + double(ts - startTs_) / span * plot.width();
    };
    auto yFor = [&](double value) {
        return plot.bottom() - scale.fractionOf(value) * plot.height();
    };

    painter.setFont(QFont(font().family(), 9));
    const QColor faintGrid(gridColor.red(), gridColor.green(), gridColor.blue(), 90);
    constexpr int kYTicks = 5;
    for (int i = 0; i < kYTicks; ++i) {
        const double value = scale.valueAt(i, kYTicks);
        const double y = yFor(value);
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter.setPen(textColor);
        painter.drawText(QRectF(0, y - 8, plot.left() - 6, 16),
                         Qt::AlignRight | Qt::AlignVCenter, formatPrice(value));
    }
    // Reference line at the normalization base (100).
    if (100.0 >= scale.low && 100.0 <= scale.high) {
        const double yBase = yFor(100.0);
        if (yBase >= plot.top() && yBase <= plot.bottom()) {
            QPen basePen(textColor, 1, Qt::DashLine);
            basePen.setColor(QColor(textColor.red(), textColor.green(), textColor.blue(), 140));
            painter.setPen(basePen);
            painter.drawLine(QPointF(plot.left(), yBase), QPointF(plot.right(), yBase));
        }
    }
    // Axis caption.
    painter.save();
    painter.setPen(textColor);
    painter.translate(14, plot.center().y());
    painter.rotate(-90);
    painter.drawText(QRectF(-plot.height() / 2.0, -8, plot.height(), 16),
                     Qt::AlignCenter, QStringLiteral("Index (base 100)"));
    painter.restore();
    constexpr int kXTicks = 6;
    for (int i = 0; i < kXTicks; ++i) {
        const qint64 ts = startTs_ + qint64(span * double(i) / (kXTicks - 1));
        const double x = xFor(ts);
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        painter.setPen(textColor);
        painter.drawText(QRectF(x - 48, plot.bottom() + 6, 96, 16),
                         Qt::AlignHCenter | Qt::AlignTop, formatTimestamp(ts, endTs_ - startTs_));
    }

    for (int s = 0; s < series_.size(); ++s) {
        const ComparisonSeries& series = series_.at(s);
        if (series.points.isEmpty()) continue;
        painter.setPen(QPen(kColors[s % kColorCount], 2));
        painter.setBrush(Qt::NoBrush);
        QPainterPath path;
        for (int i = 0; i < series.points.size(); ++i) {
            const ComparisonPoint& point = series.points.at(i);
            const QPointF p(xFor(point.ts), yFor(point.value));
            if (i == 0) path.moveTo(p);
            else path.lineTo(p);
        }
        painter.drawPath(path);
    }

    // Legend (top-left inside the plot).
    const int legendCount = std::min<int>(series_.size(), 12);
    const double legendHeight = 16.0 * legendCount + 8.0;
    QRectF legend(plot.left() + 8, plot.top() + 8, 150,
                  std::min<double>(legendHeight, plot.height() - 16.0));
    QColor legendFill = background;
    legendFill.setAlpha(220);
    painter.setPen(QPen(faintGrid, 1));
    painter.setBrush(legendFill);
    painter.drawRoundedRect(legend, 4, 4);
    painter.setFont(QFont(font().family(), 9));
    for (int s = 0; s < legendCount; ++s) {
        const double y = legend.top() + 12 + 16.0 * s;
        if (y > legend.bottom() - 4) break;
        painter.setPen(QPen(kColors[s % kColorCount], 2));
        painter.drawLine(QPointF(legend.left() + 8, y), QPointF(legend.left() + 24, y));
        painter.setPen(textColor);
        painter.drawText(QRectF(legend.left() + 30, y - 8, 112, 16),
                         Qt::AlignLeft | Qt::AlignVCenter, series_.at(s).symbol);
    }

    // Hover crosshair with values at the nearest timestamp.
    if (hovering_ && plot.contains(hoverPos_)) {
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(hoverPos_.x(), plot.top()),
                         QPointF(hoverPos_.x(), plot.bottom()));
        const double fraction = (hoverPos_.x() - plot.left()) / plot.width();
        const qint64 hoverTs = startTs_ + qint64(fraction * span);
        QStringList lines;
        lines << QDateTime::fromSecsSinceEpoch(hoverTs)
                     .toString(QStringLiteral("yyyy-MM-dd"));
        for (int s = 0; s < series_.size() && s < 8; ++s) {
            const ComparisonSeries& series = series_.at(s);
            const ComparisonPoint* pick = nullptr;
            for (const ComparisonPoint& point : series.points) {
                if (point.ts <= hoverTs) pick = &point;
                else break;
            }
            if (pick) {
                lines << QStringLiteral("%1  %2  (%3)").arg(
                    series.symbol, QString::number(pick->value, 'f', 2),
                    formatPrice(pick->raw));
            }
        }
        QFontMetrics metrics(painter.font());
        const QRect bounds = metrics.boundingRect(QRect(0, 0, 280, 300),
                                                   Qt::AlignLeft, lines.join(QLatin1Char('\n')));
        QRectF box(hoverPos_.x() + 10, plot.top() + 10, bounds.width() + 16,
                   bounds.height() + 12);
        if (box.right() > plot.right()) box.moveLeft(hoverPos_.x() - box.width() - 10);
        painter.setPen(QPen(faintGrid, 1));
        painter.setBrush(legendFill);
        painter.drawRoundedRect(box, 4, 4);
        painter.setPen(textColor);
        painter.drawText(box.adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignVCenter,
                         lines.join(QLatin1Char('\n')));
    }
}

void ComparisonChart::mouseMoveEvent(QMouseEvent* event)
{
    hovering_ = true;
    hoverPos_ = event->position();
    update();
}

void ComparisonChart::leaveEvent(QEvent*)
{
    hovering_ = false;
    update();
}
