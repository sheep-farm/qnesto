// SPDX-License-Identifier: LGPL-3.0-or-later
#include "chart_view.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kLeftMargin = 72;
constexpr int kRightMargin = 16;
constexpr int kTopMargin = 14;
constexpr int kBottomMargin = 28;
constexpr int kVolumeHeight = 54;

QColor risingColor() { return QColor(QStringLiteral("#2e9e6b")); }
QColor fallingColor() { return QColor(QStringLiteral("#e05252")); }
QColor lineColor() { return QColor(QStringLiteral("#4e9af1")); }

double niceRange(double& minValue, double& maxValue)
{
    if (!(maxValue > minValue)) {
        const double center = minValue;
        const double delta = std::max(1.0, std::abs(center) * 0.01);
        minValue = center - delta;
        maxValue = center + delta;
    }
    const double pad = (maxValue - minValue) * 0.06;
    minValue -= pad;
    maxValue += pad;
    return maxValue - minValue;
}
}

void ChartPriceScale::fit(double minValue, double maxValue, bool useLog)
{
    logarithmic = useLog && minValue > 0.0 && maxValue > minValue;
    if (logarithmic) {
        logLow = std::log10(minValue);
        logHigh = std::log10(maxValue);
        const double pad = (logHigh - logLow) * 0.06;
        logLow -= pad;
        logHigh += pad;
        low = std::pow(10.0, logLow);
        high = std::pow(10.0, logHigh);
    } else {
        double lo = minValue;
        const double span = niceRange(lo, maxValue);
        low = lo;
        high = lo + span;
    }
}

double ChartPriceScale::fractionOf(double value) const
{
    if (logarithmic) {
        const double clamped = std::max(value, low);
        return (std::log10(clamped) - logLow) / (logHigh - logLow);
    }
    return (value - low) / (high - low);
}

double ChartPriceScale::valueAt(int tick, int tickCount) const
{
    const double ratio = tickCount > 1 ? double(tick) / (tickCount - 1) : 0.0;
    if (logarithmic)
        return std::pow(10.0, logLow + (logHigh - logLow) * ratio);
    return low + (high - low) * ratio;
}

ChartView::ChartView(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 220);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(QStringLiteral("Price chart"));
}

void ChartView::setCandles(const QVector<Candle>& candles, const QString& range)
{
    const bool sameContext = range == range_ && symbol_ == candlesSymbol_ &&
                             !candles_.isEmpty() && !candles.isEmpty();
    const bool wasFullyZoomed = first_ == 0 && count_ >= candles_.size();
    qint64 oldFirstTs = 0;
    qint64 oldLastTs = 0;
    if (sameContext && !wasFullyZoomed) {
        oldFirstTs = candles_.at(qBound(0, first_, candles_.size() - 1)).ts;
        oldLastTs = candles_.at(qBound(0, first_ + count_ - 1, candles_.size() - 1)).ts;
    }
    candles_ = candles;
    range_ = range;
    candlesSymbol_ = symbol_;
    if (sameContext && !wasFullyZoomed) {
        int newFirst = -1;
        int newLast = -1;
        for (int i = 0; i < candles_.size(); ++i) {
            const qint64 ts = candles_.at(i).ts;
            if (ts >= oldFirstTs && newFirst < 0) newFirst = i;
            if (ts <= oldLastTs) newLast = i;
        }
        if (newFirst >= 0 && newLast >= newFirst) {
            first_ = newFirst;
            count_ = newLast - newFirst + 1;
            hoverIndex_ = -1;
            dragging_ = false;
            clampView();
        } else {
            resetView();
        }
    } else {
        resetView();
    }
    update();
}

void ChartView::setMode(Mode mode)
{
    if (mode_ == mode) return;
    mode_ = mode;
    update();
}

void ChartView::setLoading(bool loading)
{
    loading_ = loading;
    update();
}

void ChartView::setSymbol(const QString& symbol)
{
    symbol_ = symbol;
    setAccessibleDescription(
        symbol_.isEmpty() ? QStringLiteral("No ticker selected")
                          : QStringLiteral("Price chart for %1").arg(symbol_));
    update();
}

void ChartView::setAdjusted(bool adjusted)
{
    if (adjusted_ == adjusted) return;
    adjusted_ = adjusted;
    update();
}

void ChartView::setLogScale(bool logScale)
{
    if (logScale_ == logScale) return;
    logScale_ = logScale;
    update();
}

void ChartView::resetView()
{
    first_ = 0;
    count_ = candles_.size();
    hoverIndex_ = -1;
    dragging_ = false;
    clampView();
}

void ChartView::clampView()
{
    const int total = candles_.size();
    if (total <= 0) {
        first_ = 0;
        count_ = 0;
        return;
    }
    count_ = qBound(1, count_, total);
    first_ = qBound(0, first_, total - count_);
}

QRectF ChartView::plotRect() const
{
    const qreal left = kLeftMargin;
    const qreal top = kTopMargin;
    const qreal plotWidth = std::max<qreal>(10.0, width() - kLeftMargin - kRightMargin);
    const qreal fullHeight = std::max<qreal>(10.0, height() - kTopMargin - kBottomMargin);
    return QRectF(left, top, plotWidth, fullHeight);
}

QRectF ChartView::volumeRect() const
{
    const QRectF plot = plotRect();
    if (plot.height() < 160.0) return QRectF();
    return QRectF(plot.left(), plot.bottom() - kVolumeHeight, plot.width(), kVolumeHeight);
}

QRectF ChartView::priceRect() const
{
    const QRectF plot = plotRect();
    const QRectF volume = volumeRect();
    if (volume.isNull()) return plot;
    return QRectF(plot.left(), plot.top(), plot.width(),
                  plot.height() - kVolumeHeight - 8.0);
}

int ChartView::indexAt(const QPointF& pos) const
{
    if (candles_.isEmpty() || count_ <= 0) return -1;
    const QRectF plot = plotRect();
    if (!plot.contains(pos)) return -1;
    const double slot = plot.width() / double(count_);
    const int offset = int(std::floor((pos.x() - plot.left()) / slot));
    if (offset < 0 || offset >= count_) return -1;
    return qBound(0, first_ + offset, candles_.size() - 1);
}

QString ChartView::formatX(qint64 ts) const
{
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(ts);
    if (range_ == QLatin1String("1d")) return dt.toString(QStringLiteral("HH:mm"));
    if (range_ == QLatin1String("5d")) return dt.toString(QStringLiteral("dd/MM HH:mm"));
    if (range_ == QLatin1String("1m") || range_ == QLatin1String("6m") ||
        range_ == QLatin1String("1y"))
        return dt.toString(QStringLiteral("dd/MM/yy"));
    return dt.toString(QStringLiteral("MMM/yy"));
}

void ChartView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPalette pal = palette();
    const QColor background = pal.color(QPalette::Base);
    const QColor textColor = pal.color(QPalette::Text);
    const QColor gridColor = pal.color(QPalette::Mid);
    painter.fillRect(rect(), background);

    const QRectF plot = plotRect();
    const QRectF price = priceRect();
    const QRectF volume = volumeRect();

    if (candles_.isEmpty()) {
        painter.setPen(textColor);
        painter.drawText(rect(), Qt::AlignCenter,
                         loading_ ? QStringLiteral("Loading\u2026")
                                  : QStringLiteral("No data yet"));
        return;
    }

    const int begin = qBound(0, first_, candles_.size() - 1);
    const int end = qBound(begin + 1, begin + count_, candles_.size());
    auto valuesAt = [this](int index, double* open, double* high, double* low,
                           double* close) {
        const Candle& candle = candles_.at(index);
        double factor = 1.0;
        if (adjusted_ && candle.close > 0.0 && candle.adjClose > 0.0)
            factor = candle.adjClose / candle.close;
        *open = candle.open * factor;
        *high = candle.high * factor;
        *low = candle.low * factor;
        *close = candle.close * factor;
    };
    double minValue = 0.0;
    double maxValue = 0.0;
    double maxVolume = 0.0;
    for (int i = begin; i < end; ++i) {
        double open, high, low, close;
        valuesAt(i, &open, &high, &low, &close);
        if (i == begin) {
            minValue = low;
            maxValue = high;
        } else {
            minValue = std::min(minValue, low);
            maxValue = std::max(maxValue, high);
        }
        maxVolume = std::max(maxVolume, candles_.at(i).volume);
    }
    ChartPriceScale scale;
    scale.fit(minValue, maxValue, logScale_);
    auto yFor = [&](double value) {
        return price.bottom() - scale.fractionOf(value) * price.height();
    };
    const double slot = plot.width() / double(std::max(1, count_));
    auto xFor = [&](int index) {
        return plot.left() + (index - begin + 0.5) * slot;
    };

    painter.setFont(QFont(font().family(), 9));
    const QColor faintGrid = QColor(gridColor.red(), gridColor.green(), gridColor.blue(), 90);

    // Horizontal price grid and labels.
    constexpr int kPriceTicks = 5;
    for (int i = 0; i < kPriceTicks; ++i) {
        const double value = scale.valueAt(i, kPriceTicks);
        const double y = yFor(value);
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(price.left(), y), QPointF(price.right(), y));
        painter.setPen(textColor);
        const QRectF labelRect(0, y - 8, price.left() - 6, 16);
        painter.drawText(labelRect, Qt::AlignRight | Qt::AlignVCenter, formatPrice(value));
    }

    // Vertical time grid and labels.
    constexpr int kTimeTicks = 6;
    const int tickCount = std::min(kTimeTicks, std::max(2, count_));
    for (int i = 0; i < tickCount; ++i) {
        const int index = begin + int(std::lround(double(i) * (count_ - 1) / (tickCount - 1)));
        const int clamped = qBound(0, index, candles_.size() - 1);
        const double x = xFor(clamped);
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(x, price.top()), QPointF(x, plot.bottom()));
        painter.setPen(textColor);
        const QString label = formatX(candles_.at(clamped).ts);
        const QRectF labelRect(x - 48, plot.bottom() + 6, 96, 16);
        painter.drawText(labelRect, Qt::AlignHCenter | Qt::AlignTop, label);
    }

    // Price series.
    if (mode_ == Mode::Candles) {
        const int stride = slot < 1.0 ? int(std::ceil(1.0 / slot)) : 1;
        const double bodyWidth = qBound(1.0, slot * stride * 0.66, 16.0);
        for (int i = begin; i < end; i += stride) {
            double open, high, low, close;
            valuesAt(i, &open, &high, &low, &close);
            const double x = xFor(i);
            const QColor color = close >= open ? risingColor() : fallingColor();
            painter.setPen(QPen(color, 1));
            painter.drawLine(QPointF(x, yFor(high)), QPointF(x, yFor(low)));
            const double openY = yFor(open);
            const double closeY = yFor(close);
            QRectF body(x - bodyWidth / 2.0, std::min(openY, closeY), bodyWidth,
                        std::max(1.0, std::abs(closeY - openY)));
            painter.fillRect(body, color);
        }
    } else {
        QPainterPath path;
        for (int i = begin; i < end; ++i) {
            double open, high, low, close;
            valuesAt(i, &open, &high, &low, &close);
            const QPointF point(xFor(i), yFor(close));
            if (i == begin) path.moveTo(point);
            else path.lineTo(point);
        }
        painter.setPen(QPen(lineColor(), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
    }

    // Volume pane.
    if (!volume.isNull()) {
        painter.setPen(QPen(faintGrid, 1));
        painter.drawLine(QPointF(volume.left(), volume.top() - 3),
                         QPointF(volume.right(), volume.top() - 3));
        if (maxVolume > 0.0) {
            const int stride = slot < 1.0 ? int(std::ceil(1.0 / slot)) : 1;
            const double barWidth = qBound(1.0, slot * stride * 0.6, 14.0);
            for (int i = begin; i < end; i += stride) {
                const Candle& candle = candles_.at(i);
                const double height =
                    std::max(1.0, (candle.volume / maxVolume) * (volume.height() - 2));
                QColor color = candle.close >= candle.open ? risingColor() : fallingColor();
                color.setAlpha(130);
                const double x = xFor(i);
                painter.fillRect(QRectF(x - barWidth / 2.0, volume.bottom() - height,
                                        barWidth, height),
                                 color);
            }
        }
        painter.setPen(textColor);
        painter.drawText(QRectF(0, volume.top(), price.left() - 6, 16),
                         Qt::AlignRight | Qt::AlignTop, QStringLiteral("Vol"));
    }

    // Hover crosshair and readout.
    if (hoverIndex_ >= begin && hoverIndex_ < end) {
        const Candle& candle = candles_.at(hoverIndex_);
        double open, high, low, close;
        valuesAt(hoverIndex_, &open, &high, &low, &close);
        const double x = xFor(hoverIndex_);
        const double y = yFor(close);
        QPen dashed(textColor, 1, Qt::DashLine);
        dashed.setColor(QColor(textColor.red(), textColor.green(), textColor.blue(), 150));
        painter.setPen(dashed);
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

        const QString text =
            QStringLiteral("%1  %2\nO %3  H %4\nL %5  C %6\nVol %7")
                .arg(QDateTime::fromSecsSinceEpoch(candle.ts)
                         .toString(QStringLiteral("yyyy-MM-dd HH:mm")))
                .arg(close >= open ? QStringLiteral("+") : QStringLiteral("-"))
                .arg(formatPrice(open), formatPrice(high),
                     formatPrice(low), formatPrice(close))
                .arg(candle.volume, 0, 'f', 0);
        QFontMetrics metrics(painter.font());
        const QRect textBounds = metrics.boundingRect(QRect(0, 0, 260, 200),
                                                       Qt::AlignLeft, text);
        QRectF box(plot.left() + 10, plot.top() + 8, textBounds.width() + 16,
                   textBounds.height() + 12);
        painter.setPen(QPen(faintGrid, 1));
        QColor boxFill = background;
        boxFill.setAlpha(225);
        painter.setBrush(boxFill);
        painter.drawRoundedRect(box, 4, 4);
        painter.setPen(textColor);
        painter.drawText(box.adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignVCenter, text);
    }

    QString modeLabel = adjusted_ ? QStringLiteral("Adjusted") : QStringLiteral("Raw");
    modeLabel += scale.logarithmic ? QStringLiteral(" \u00b7 Log") : QStringLiteral(" \u00b7 Linear");
    if (loading_) modeLabel += QStringLiteral(" \u00b7 Updating\u2026");
    painter.setPen(textColor);
    painter.drawText(QRectF(price.right() - 220, price.top() + 4, 216, 16),
                     Qt::AlignRight, modeLabel);
}

void ChartView::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_ && (event->buttons() & Qt::LeftButton) && !candles_.isEmpty()) {
        const QRectF plot = plotRect();
        const double slot = plot.width() / double(std::max(1, count_));
        const int shift = int(std::lround((dragStartPos_.x() - event->position().x()) / slot));
        if (shift != 0) dragMoved_ = true;
        first_ = dragStartFirst_ + shift;
        clampView();
        hoverIndex_ = -1;
        update();
        return;
    }
    hoverIndex_ = indexAt(event->position());
    update();
}

void ChartView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && !candles_.isEmpty()) {
        dragging_ = true;
        dragMoved_ = false;
        dragStartPos_ = event->pos();
        dragStartFirst_ = first_;
        setCursor(Qt::ClosedHandCursor);
    }
    QWidget::mousePressEvent(event);
}

void ChartView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && dragging_) {
        dragging_ = false;
        unsetCursor();
    }
    QWidget::mouseReleaseEvent(event);
}

void ChartView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        resetView();
        update();
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ChartView::wheelEvent(QWheelEvent* event)
{
    if (candles_.size() <= 2) {
        QWidget::wheelEvent(event);
        return;
    }
    const int total = candles_.size();
    const int oldCount = std::max(1, count_);
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0) return;
    const double factor = std::pow(1.2, steps);
    const int newCount = qBound(std::min(total, 8),
                                int(std::lround(oldCount / factor)), total);
    if (newCount == oldCount) {
        event->accept();
        return;
    }
    const int hovered = indexAt(event->position());
    if (hovered >= 0) {
        const double anchor = double(hovered - first_) / oldCount;
        first_ = int(std::lround(hovered - anchor * newCount));
    } else {
        first_ += (oldCount - newCount) / 2;
    }
    count_ = newCount;
    clampView();
    hoverIndex_ = indexAt(event->position());
    update();
    event->accept();
}

void ChartView::leaveEvent(QEvent*)
{
    hoverIndex_ = -1;
    update();
}
