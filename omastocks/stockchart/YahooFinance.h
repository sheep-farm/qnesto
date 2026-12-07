// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "Stock.h"

#include <QJsonDocument>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QStringList>
#include <QVariantList>

struct NetworkResponse {
    QByteArray body;
    int status = 0;
    QString error;
};

class YahooFinance : public QObject {
    Q_OBJECT

public:
    explicit YahooFinance(QObject *parent = nullptr);
    ~YahooFinance() override;

public slots:
    void init();
    void refresh(const QStringList &symbols);
    void searchSymbols(const QString &query);
    void fetchChart(const QString &symbol, const QString &range = QStringLiteral("5d"));
    void fetchMiniChart(const QString &symbol);
    void fetchMiniCharts(const QStringList &symbols);

signals:
    void quoteUpdated(const Stock &stock);
    void symbolSearchFinished(const QString &query, const QVariantList &results);
    void fetchFinished(bool success, const QString &error);
    void chartReady(const QString &symbol, const QVariantList &values);
    void miniChartReady(const QString &symbol, const QVariantList &values);
    void busyChanged(bool busy);

private:
    bool primeSession();
    NetworkResponse request(const QString &url, const QString &accept = QStringLiteral("application/json"));
    void doRefresh(const QStringList &symbols);
    Q_INVOKABLE void doFetchChart(const QString &symbol, const QString &range, int maxValues = -1, bool isMini = false);
    QVector<Stock> parseQuotes(const QByteArray &data);
    QVariantList parseChart(const QByteArray &data);
    void finishWithError(const QString &error);
    void finishSuccess();

    static QStringList chunkSymbols(const QStringList &symbols, int chunkSize);

    QNetworkAccessManager *m_manager = nullptr;
    QNetworkReply *m_searchReply = nullptr;
    QString m_crumb;
    bool m_sessionPrimed = false;
    bool m_busy = false;
    QMutex m_mutex;
    QStringList m_pendingSymbols;
    QString m_pendingChartSymbol;
    QString m_pendingChartRange;
    QStringList m_pendingMiniCharts;
    QString m_currentMiniChart;

    void processNextMiniChart();
};
