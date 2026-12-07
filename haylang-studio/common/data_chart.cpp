// SPDX-License-Identifier: LGPL-3.0-or-later
#include "data_chart.h"

#include <QDate>
#include <QDateTime>
#include <QFontMetrics>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QRegularExpression>
#include <QPolygonF>

#include <algorithm>
#include <limits>
#include <cmath>

namespace {

const QColor kSeriesColors[] = {
    QColor("#4e9cff"), QColor("#f2a93b"), QColor("#4fc3a1"),
    QColor("#e06c75"), QColor("#c678dd"), QColor("#56b6c2"),
    QColor("#d19a66"), QColor("#98c379"), QColor("#b39ddb"),
    QColor("#f78c6c"),
};
constexpr int kSeriesColorCount =
    int(sizeof(kSeriesColors) / sizeof(kSeriesColors[0]));

bool asNumber(const QString& text, double* out) {
    if (text.isEmpty()) return false;
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (!ok) return false;
    if (out) *out = value;
    return true;
}

bool asDate(const QString& text) {
    if (text.size() < 7) return false;
    if (QDate::fromString(text, Qt::ISODate).isValid()) return true;
    if (QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"))
            .isValid())
        return true;
    return false;
}

QString shortLabel(const QString& text) {
    if (text.size() > 10 && text.at(4) == QLatin1Char('-') &&
        text.at(7) == QLatin1Char('-'))
        return text.left(10);
    return text;
}

QString numberLabel(double value) {
    if (value != 0.0 && std::abs(value) < 1e-4)
        return QString::number(value, 'g', 4);
    return QString::number(value, 'g', 6);
}

} // namespace

DataChartView::DataChartView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("dataChartView"));
    setMinimumSize(320, 200);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void DataChartView::setSeriesMode(SeriesMode mode) {
    mode_ = mode;
    update();
}

void DataChartView::setData(const QString& title, const QStringList& columns,
                            const QVector<QStringList>& rows) {
    title_ = title;
    columns_ = columns;
    rows_ = rows;
    rebuild();
    update();
}

void DataChartView::rebuild() {
    series_.clear();
    xLabels_.clear();
    hasData_ = false;
    if (rows_.isEmpty() || columns_.isEmpty()) return;

    auto columnNumeric = [this](int column) {
        int total = 0, numeric = 0;
        for (const QStringList& row : rows_) {
            if (column >= row.size() || row[column].isEmpty()) continue;
            ++total;
            double value = 0.0;
            if (asNumber(row[column], &value)) ++numeric;
        }
        return total > 0 && numeric >= 2 && numeric * 5 >= total * 4;
    };
    auto columnDates = [this](int column) {
        int total = 0, dates = 0;
        for (const QStringList& row : rows_) {
            if (column >= row.size() || row[column].isEmpty()) continue;
            ++total;
            if (asDate(row[column])) ++dates;
        }
        return total > 0 && dates * 5 >= total * 4;
    };

    int xColumn = -1;
    const QString firstName = columns_.first().toLower();
    const bool timeName = firstName == QLatin1String("date") ||
                          firstName == QLatin1String("year") ||
                          firstName == QLatin1String("time") ||
                          firstName == QLatin1String("period") ||
                          firstName == QLatin1String("quarter") ||
                          firstName == QLatin1String("month") ||
                          firstName == QLatin1String("t");
    if (columns_.size() > 1 && (columnDates(0) || timeName)) {
        xColumn = 0;
        xLabels_.reserve(rows_.size());
        for (const QStringList& row : rows_)
            xLabels_ << (row.isEmpty() ? QString() : shortLabel(row[0]));
    }

    for (int column = 0; column < columns_.size(); ++column) {
        if (column == xColumn || !columnNumeric(column)) continue;
        Series s;
        s.name = columns_[column];
        s.values.resize(rows_.size());
        s.valid.resize(rows_.size());
        for (int row = 0; row < rows_.size(); ++row) {
            double value = 0.0;
            const bool ok = column < rows_[row].size() &&
                            asNumber(rows_[row][column], &value);
            s.values[row] = ok ? value : 0.0;
            s.valid[row] = ok;
        }
        series_.append(s);
        if (series_.size() >= 16) break; // keep the legend readable
    }
    hasData_ = !series_.isEmpty();
}

void DataChartView::drawEmpty(QPainter& painter, const QString& message) const {
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawText(rect(), Qt::AlignCenter, message);
}

void DataChartView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor background = palette().color(QPalette::Window);
    const QColor text = palette().color(QPalette::Text);
    const QColor plotBackground = palette().color(QPalette::Base);

    painter.fillRect(rect(), background);
    const QRect full = rect().adjusted(12, 8, -12, -8);

    QFont titleFont = font();
    titleFont.setBold(true);
    painter.setFont(titleFont);
    painter.setPen(text);
    painter.drawText(full, Qt::AlignLeft | Qt::AlignTop, title_);
    painter.setFont(font());

    if (!hasData_) {
        drawEmpty(painter, QStringLiteral("No numeric series to plot"));
        return;
    }

    // Legend layout above the plot.
    const QFontMetrics metrics(font());
    const int legendTop = full.top() + metrics.height() + 6;
    const int swatch = 9;
    int legendX = full.left();
    int legendRows = 1;
    for (int i = 0; i < series_.size(); ++i) {
        const int width = swatch + 6 + metrics.horizontalAdvance(series_[i].name) + 16;
        if (legendX > full.left() && legendX + width > full.right()) {
            legendX = full.left();
            legendRows++;
        }
        const int y = legendTop + (legendRows - 1) * (metrics.height() + 4);
        const QColor color = kSeriesColors[i % kSeriesColorCount];
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(legendX, y + 3, swatch, swatch), 2, 2);
        painter.setPen(text);
        painter.drawText(legendX + swatch + 6,
                         y + metrics.ascent(), series_[i].name);
        legendX += width;
    }

    QRectF plot(full.left() + 56,
                legendTop + legendRows * (metrics.height() + 4) + 6,
                full.width() - 56 - 10,
                full.height() - (legendTop - full.top()) -
                    legendRows * (metrics.height() + 4) - 6 - 28);
    if (plot.width() < 40 || plot.height() < 40) {
        drawEmpty(painter, QStringLiteral("Not enough room to plot"));
        return;
    }

    double yMin = std::numeric_limits<double>::infinity();
    double yMax = -std::numeric_limits<double>::infinity();
    for (const Series& s : series_)
        for (int i = 0; i < s.values.size(); ++i)
            if (s.valid[i]) {
                yMin = std::min(yMin, s.values[i]);
                yMax = std::max(yMax, s.values[i]);
            }
    if (!std::isfinite(yMin) || !std::isfinite(yMax)) {
        drawEmpty(painter, QStringLiteral("No numeric series to plot"));
        return;
    }
    if (yMax - yMin < 1e-12) {
        const double pad = std::max(1.0, std::abs(yMin) * 0.1);
        yMin -= pad;
        yMax += pad;
    } else {
        const double pad = (yMax - yMin) * 0.06;
        yMin -= pad;
        yMax += pad;
    }

    painter.fillRect(plot, plotBackground);

    // Horizontal grid and Y labels.
    const QColor grid(text.red(), text.green(), text.blue(), 28);
    const QColor axis(text.red(), text.green(), text.blue(), 80);
    const int yTicks = 5;
    for (int i = 0; i <= yTicks; ++i) {
        const double t = double(i) / yTicks;
        const double y = plot.bottom() - t * plot.height();
        painter.setPen(QPen(grid, 1));
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter.setPen(QColor(text.red(), text.green(), text.blue(), 170));
        painter.drawText(QRectF(full.left(), y - metrics.height() / 2.0,
                                50, metrics.height()),
                         Qt::AlignRight | Qt::AlignVCenter,
                         numberLabel(yMin + t * (yMax - yMin)));
    }
    painter.setPen(QPen(axis, 1));
    painter.drawLine(plot.bottomLeft(), plot.bottomRight());
    painter.drawLine(plot.topLeft(), plot.bottomLeft());

    // X labels: dates when available, row indices otherwise.
    const int count = rows_.size();
    const int maxTicks = xLabels_.isEmpty() ? 8 : 6;
    const int xTicks = std::max(2, std::min(maxTicks, int(plot.width() / 90)));
    for (int i = 0; i < xTicks; ++i) {
        const int index = xTicks == 1 ? 0
            : qRound(double(i) * (count - 1) / (xTicks - 1));
        const double x = plot.left() +
            (count <= 1 ? 0.0 : double(index) * plot.width() / (count - 1));
        painter.setPen(QPen(grid, 1, Qt::DotLine));
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        const QString label = !xLabels_.isEmpty() && index < xLabels_.size()
            ? xLabels_[index]
            : QString::number(index);
        painter.setPen(QColor(text.red(), text.green(), text.blue(), 170));
        QRectF labelRect(x - 45, plot.bottom() + 4, 90, metrics.height());
        int align = Qt::AlignHCenter | Qt::AlignTop;
        if (i == 0) {
            labelRect.moveLeft(x);
            align = Qt::AlignLeft | Qt::AlignTop;
        } else if (i == xTicks - 1) {
            labelRect.moveRight(x);
            align = Qt::AlignRight | Qt::AlignTop;
        }
        painter.drawText(labelRect, align, label);
    }

    // Series. In Auto mode a cross-section (no date axis) is drawn as points,
    // while fitted/predicted series stay as lines; a date axis is a time
    // series and uses lines.
    const bool timeSeries = !xLabels_.isEmpty();
    auto isFittedName = [](const QString& name) {
        const QString lower = name.toLower();
        static const QRegularExpression separators(QStringLiteral("[^a-z0-9]+"));
        const QStringList tokens = lower.split(separators, Qt::SkipEmptyParts);
        static const QStringList fittedNames = {
            QStringLiteral("yhat"), QStringLiteral("fitted"),
            QStringLiteral("fit"), QStringLiteral("pred"),
            QStringLiteral("predicted"), QStringLiteral("prediction"),
            QStringLiteral("xb"), QStringLiteral("trend"),
            QStringLiteral("smooth")};
        for (const QString& token : tokens)
            if (fittedNames.contains(token)) return true;
        return false;
    };

    const int stride = count > 4000 ? int(std::ceil(count / 3000.0)) : 1;
    for (int s = 0; s < series_.size(); ++s) {
        const Series& data = series_[s];
        const QColor color = kSeriesColors[s % kSeriesColorCount];
        bool points = false;
        if (mode_ == SeriesMode::Points) points = true;
        else if (mode_ == SeriesMode::Auto)
            points = !timeSeries && !isFittedName(data.name);

        auto pointAt = [&](int i) {
            return QPointF(plot.left() +
                               (count <= 1 ? 0.0
                                           : double(i) * plot.width() / (count - 1)),
                           plot.bottom() -
                               (data.values[i] - yMin) / (yMax - yMin) *
                                   plot.height());
        };

        if (points) {
            painter.setPen(QPen(color.darker(130), 0.8));
            painter.setBrush(color);
            for (int i = 0; i < count; i += stride)
                if (data.valid[i])
                    painter.drawEllipse(pointAt(i), 2.4, 2.4);
            continue;
        }

        painter.setPen(QPen(color, 1.6));
        QPolygonF segment;
        auto flush = [&painter, &segment]() {
            if (segment.size() >= 2) painter.drawPolyline(segment);
            segment.clear();
        };
        for (int i = 0; i < count; i += stride) {
            if (!data.valid[i]) {
                flush();
                continue;
            }
            segment << pointAt(i);
        }
        flush();
    }
}
