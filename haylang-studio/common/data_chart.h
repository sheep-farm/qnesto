// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Minimal line chart for tabular data, drawn with QPainter. It is shared by
// the editor debugger and the econograph inspector, so both rich-data views
// use the same rendering and the same dark-theme palette.

#include <QStringList>
#include <QVector>
#include <QWidget>

class DataChartView : public QWidget {
public:
    enum class SeriesMode { Auto, Lines, Points };

    explicit DataChartView(QWidget* parent = nullptr);

    // rows are row-major cells, as produced by the table projections.
    void setData(const QString& title, const QStringList& columns,
                 const QVector<QStringList>& rows);
    void setSeriesMode(SeriesMode mode);
    SeriesMode seriesMode() const { return mode_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    struct Series {
        QString name;
        QVector<double> values;
        QVector<bool> valid;
    };

    void rebuild();
    void drawEmpty(QPainter& painter, const QString& message) const;

    QString title_;
    QStringList columns_;
    QVector<QStringList> rows_;
    QStringList xLabels_;   // empty: use row indices
    QVector<Series> series_;
    SeriesMode mode_ = SeriesMode::Auto;
    bool hasData_ = false;
};
