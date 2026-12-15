// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QVector>
#include <QWidget>

class ComparisonChart : public QWidget {
    Q_OBJECT
public:
    explicit ComparisonChart(QWidget* parent = nullptr);

    void setSeries(const QVector<ComparisonSeries>& series, qint64 startTs,
                   qint64 endTs);
    void setLogScale(bool logScale);
    bool logScale() const { return logScale_; }
    int seriesCount() const { return series_.size(); }

    QSize minimumSizeHint() const override { return QSize(460, 300); }
    QSize sizeHint() const override { return QSize(700, 460); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRectF plotRect() const;
    QString formatTimestamp(qint64 ts, qint64 span) const;

    QVector<ComparisonSeries> series_;
    qint64 startTs_ = 0;
    qint64 endTs_ = 0;
    bool logScale_ = false;
    bool hovering_ = false;
    QPointF hoverPos_;
};
