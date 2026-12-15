// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

class ChartView : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Candles, Line };

    explicit ChartView(QWidget* parent = nullptr);

    void setCandles(const QVector<Candle>& candles, const QString& range);
    void setMode(Mode mode);
    Mode mode() const { return mode_; }
    void setLoading(bool loading);
    void setSymbol(const QString& symbol);
    void setAdjusted(bool adjusted);
    void setLogScale(bool logScale);
    bool adjusted() const { return adjusted_; }
    bool logScale() const { return logScale_; }
    void resetView();

    QSize minimumSizeHint() const override { return QSize(320, 220); }
    QSize sizeHint() const override { return QSize(640, 420); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRectF priceRect() const;
    QRectF volumeRect() const;
    QRectF plotRect() const;
    int indexAt(const QPointF& pos) const;
    void clampView();
    QString formatX(qint64 ts) const;

    QVector<Candle> candles_;
    QString range_ = QStringLiteral("1y");
    QString symbol_;
    Mode mode_ = Mode::Candles;
    bool loading_ = false;
    bool adjusted_ = false;
    bool logScale_ = false;

    int first_ = 0;
    int count_ = 0;

    int hoverIndex_ = -1;
    bool dragging_ = false;
    bool dragMoved_ = false;
    QPoint dragStartPos_;
    int dragStartFirst_ = 0;
};
