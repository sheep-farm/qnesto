// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QHash>
#include <QSqlDatabase>
#include <QString>
#include <QVector>
#include <optional>

class QuoteStore {
public:
    QuoteStore();
    ~QuoteStore();

    QuoteStore(const QuoteStore&) = delete;
    QuoteStore& operator=(const QuoteStore&) = delete;

    bool open(const QString& path, QString* error = nullptr);
    void close();
    bool isOpen() const { return db_.isOpen(); }
    QString path() const { return path_; }

    QVector<Ticker> tickers(bool enabledOnly = false,
                            bool watchlistOnly = false) const;
    std::optional<Ticker> ticker(int id) const;
    std::optional<Ticker> tickerBySymbol(const QString& symbol) const;
    int ensureTicker(const QString& symbol, QString* error = nullptr);

    int addTicker(const Ticker& ticker, QString* error = nullptr);
    bool updateTicker(const Ticker& ticker, QString* error = nullptr);
    bool deleteTicker(int id, QString* error = nullptr);

    // Returns true when an empty ticker name was filled from quote metadata.
    bool saveQuotes(const QVector<Quote>& quotes);
    QHash<int, Quote> latestQuotes() const;

    bool saveCandles(int tickerId, const QString& interval,
                     const QVector<Candle>& candles,
                     const QString& defaultSource = QStringLiteral("yahoo"));
    bool appendCandles(int tickerId, const QString& interval,
                       const QVector<Candle>& candles,
                       const QString& defaultSource, int* inserted = nullptr,
                       int* skipped = nullptr, QString* error = nullptr);
    QVector<Candle> candles(int tickerId, const QString& interval) const;

    bool saveCorporateActions(int tickerId, const QVector<CorporateAction>& actions);
    QVector<CorporateAction> corporateActions(int tickerId) const;

    DataQuality quality(int tickerId, const QString& interval) const;

    int pruneQuotes(qint64 olderThanTs);
    bool backupDatabase(const QString& path, QString* error = nullptr);

    int schemaVersion() const;

    QString setting(const QString& key, const QString& fallback = {}) const;
    bool setSetting(const QString& key, const QString& value);
    bool removeSetting(const QString& key);

private:
    bool ensureSchema(QString* error);
    bool ensureColumn(const QString& table, const QString& column,
                      const QString& definition, QString* error);
    bool validateTicker(const Ticker& ticker, QString* error) const;

    QSqlDatabase db_;
    QString connectionName_;
    QString path_;
};
