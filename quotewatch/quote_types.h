// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

struct Ticker {
    int id = -1;
    QString symbol;
    QString name;
    QString note;
    bool enabled = true;
    bool watched = true; // false: exists in the database but not in the watchlist
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
};

struct Quote {
    int tickerId = -1;
    QString symbol;
    QString name;
    QString currency;
    QString state;
    double price = 0.0;
    double change = 0.0;
    double percent = 0.0;
    double dayHigh = 0.0;
    double dayLow = 0.0;
    double volume = 0.0;
    qint64 fetchedAt = 0;
};

struct Candle {
    qint64 ts = 0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double adjClose = 0.0;
    double volume = 0.0;
    QString source;
    qint64 fetchedAt = 0;
};

struct CorporateAction {
    qint64 ts = 0;
    QString kind;       // "dividend" or "split"
    double value = 0.0; // dividend amount or split ratio (numerator / denominator)
};

struct ComparisonPoint {
    qint64 ts = 0;
    double value = 0.0; // normalized index (base 100 at common start)
    double raw = 0.0;   // original price at this date
};

struct ComparisonSeries {
    QString symbol;
    QVector<ComparisonPoint> points;
};

struct ComparisonStats {
    QString symbol;
    double totalReturnPct = 0.0;
    double annualizedVolPct = 0.0;
    double maxDrawdownPct = 0.0;
    bool hasBeta = false;
    double beta = 0.0;
    double correlation = 0.0;
};

struct DataQuality {
    QString interval;
    int rows = 0;
    int adjRows = 0;
    int actions = 0;
    qint64 firstTs = 0;
    qint64 lastTs = 0;
    qint64 lastFetched = 0;
    QStringList sources;
};

Q_DECLARE_METATYPE(Ticker)
Q_DECLARE_METATYPE(Quote)
Q_DECLARE_METATYPE(Candle)
Q_DECLARE_METATYPE(CorporateAction)

QString normalizeSymbol(const QString& input);
bool isValidSymbol(const QString& symbol);
QStringList chartRanges();
QString intervalForRange(const QString& range);
qint64 rangeDurationSeconds(const QString& range);
QString formatPrice(double value);
