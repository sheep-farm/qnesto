// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

class YahooFeed : public QObject {
    Q_OBJECT
public:
    explicit YahooFeed(QObject* parent = nullptr);
    ~YahooFeed() override;

    void init();
    bool isBusy() const { return running_; }
    void refreshQuotes(const QStringList& symbols);
    void fetchChart(const QString& symbol, const QString& range, qint64 since = 0);

signals:
    void quotesReady(const QVector<Quote>& quotes);
    void chartReady(const QString& symbol, const QString& range,
                    const QString& interval, const QVector<Candle>& candles);
    void errorOccurred(const QString& context, const QString& message);
    void busyChanged(bool busy);

private:
    struct Task {
        enum Kind { Quotes, Chart };
        Kind kind = Quotes;
        QStringList symbols;
        QString symbol;
        QString range;
        qint64 since = 0;
    };

    void pump();
    void startPrime();
    void requestCrumb();
    void startNextTask();
    void finishTask();
    void failQueue(const QString& context, const QString& message);
    QNetworkRequest buildRequest(const QUrl& url, const QString& accept) const;
    QNetworkReply* send(const QUrl& url, const QString& accept = {});
    void handleQuotesReply(QNetworkReply* reply);
    void handleChartReply(QNetworkReply* reply, const Task& task);

    QNetworkAccessManager* manager_ = nullptr;
    QList<Task> queue_;
    Task current_;
    bool hasCurrent_ = false;
    bool running_ = false;
    bool primed_ = false;
    QString crumb_;
};
