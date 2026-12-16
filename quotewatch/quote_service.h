// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_store.h"
#include "quote_types.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

class YahooFeed;
class QTimer;

class QuoteService : public QObject {
    Q_OBJECT
public:
    explicit QuoteService(QObject* parent = nullptr);
    ~QuoteService() override;

    bool start(const QString& dbPath, QString* error = nullptr);
    void stop();
    bool isOpen() const { return store_.isOpen(); }
    QString databasePath() const { return store_.path(); }

    QVector<Ticker> tickers(bool enabledOnly = false,
                            bool watchlistOnly = false) const;
    std::optional<Ticker> ticker(int id) const;
    std::optional<Ticker> tickerBySymbol(const QString& symbol) const;
    QVector<Candle> storedCandles(int tickerId, const QString& interval) const;
    QHash<int, Quote> latestQuotes() const;
    QVector<Candle> candles(int tickerId, const QString& range) const;

    int addTicker(const QString& symbol, const QString& name,
                  const QString& note, bool enabled, QString* error = nullptr);
    bool updateTicker(const Ticker& ticker, QString* error = nullptr);
    bool deleteTicker(int id, QString* error = nullptr);

    void refreshNow();
    void requestChart(int tickerId, const QString& range);
    int pollIntervalSeconds() const;
    void setPollIntervalSeconds(int seconds);
    int quoteRetentionDays() const;
    void setQuoteRetentionDays(int days);

    DataQuality quality(int tickerId, const QString& range) const;
    bool exportCandlesCsv(int tickerId, const QString& range, const QString& path,
                          QString* error = nullptr);
    bool importCandlesCsv(int tickerId, const QString& path,
                          int* importedCount = nullptr, int* skippedCount = nullptr,
                          QString* error = nullptr);
    bool backupDatabase(const QString& path, QString* error = nullptr);
    bool importWatchlistCsv(const QString& path, bool enable = true,
                            int* addedCount = nullptr,
                            int* skippedCount = nullptr, QString* error = nullptr);
    bool appendScriptDataFrame(const QJsonObject& envelope, const QString& ticker,
                               const QString& interval, const QString& source,
                               int* insertedCount = nullptr,
                               int* skippedCount = nullptr,
                               QString* error = nullptr);
    bool exportPanelCsv(const QString& path, bool adjusted,
                        QString* error = nullptr);
    QString qualityReport(int tickerId) const;
    QVector<ComparisonSeries> comparisonSeries(const QStringList& symbols,
                                               const QString& range,
                                               bool adjusted,
                                               qint64* startTs = nullptr,
                                               qint64* endTs = nullptr) const;
    QVector<ComparisonStats> comparisonStats(const QStringList& symbols,
                                             const QString& range,
                                             bool adjusted,
                                             QString* benchmarkSymbol = nullptr) const;

signals:
    void tickersChanged();
    void quotesUpdated();
    void chartUpdated(int tickerId, const QString& range);
    void statusChanged(const QString& message);
    void errorOccurred(const QString& message);

private slots:
    void onQuotesReady(const QVector<Quote>& quotes);
    void onChartReady(const QString& symbol, const QString& range,
                      const QString& interval, const QVector<Candle>& candles,
                      const QVector<CorporateAction>& actions);
    void onFeedError(const QString& context, const QString& message);
    void poll();

private:
    void refreshEnabledQuotes();
    void scheduleHistory();
    void pruneQuotesIfNeeded();

    QuoteStore store_;
    YahooFeed* feed_ = nullptr;
    QTimer* pollTimer_ = nullptr;
    QTimer* historyTimer_ = nullptr;
    QSet<QString> pendingCharts_;
};
