// SPDX-License-Identifier: LGPL-3.0-or-later
#include "yahoo_feed.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace {
constexpr int REQUEST_TIMEOUT_MS = 30 * 1000;
constexpr qint64 FULL_HISTORY_START = 946684800; // 2000-01-01T00:00:00Z

const char USER_AGENT[] =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36";

const char CIPHER_LIST[] =
    "ECDHE-ECDSA-AES128-GCM-SHA256:"
    "ECDHE-RSA-AES128-GCM-SHA256:"
    "ECDHE-ECDSA-AES256-GCM-SHA384:"
    "ECDHE-RSA-AES256-GCM-SHA384:"
    "ECDHE-ECDSA-CHACHA20-POLY1305:"
    "ECDHE-RSA-CHACHA20-POLY1305:"
    "ECDHE-RSA-AES128-SHA:"
    "ECDHE-RSA-AES256-SHA:"
    "AES128-GCM-SHA256:"
    "AES256-GCM-SHA384:"
    "AES128-SHA:"
    "AES256-SHA";

void mapRange(const QString& range, QString* yahooRange, QString* interval)
{
    *yahooRange = QStringLiteral("1y");
    *interval = QStringLiteral("1d");
    if (range == QLatin1String("1d")) {
        *yahooRange = QStringLiteral("1d");
        *interval = QStringLiteral("15m");
    } else if (range == QLatin1String("5d")) {
        *yahooRange = QStringLiteral("5d");
        *interval = QStringLiteral("30m");
    } else if (range == QLatin1String("1m")) {
        *yahooRange = QStringLiteral("1mo");
        *interval = QStringLiteral("1h");
    } else if (range == QLatin1String("6m")) {
        *yahooRange = QStringLiteral("6mo");
    } else if (range == QLatin1String("5y")) {
        *yahooRange = QStringLiteral("5y");
        *interval = QStringLiteral("1wk");
    } else if (range == QLatin1String("all")) {
        *yahooRange = QStringLiteral("max");
        *interval = QStringLiteral("1d");
    }
}

QString describeReplyError(QNetworkReply* reply, int status)
{
    if (reply->error() != QNetworkReply::NoError)
        return reply->errorString();
    if (status != 200)
        return QStringLiteral("HTTP %1").arg(status);
    return {};
}
}

YahooFeed::YahooFeed(QObject* parent)
    : QObject(parent)
{
}

YahooFeed::~YahooFeed() = default;

void YahooFeed::init()
{
    if (manager_) return;
    manager_ = new QNetworkAccessManager(this);
    manager_->setCookieJar(new QNetworkCookieJar(this));
    manager_->setRedirectPolicy(QNetworkRequest::RedirectPolicy::NoLessSafeRedirectPolicy);
}

QNetworkRequest YahooFeed::buildRequest(const QUrl& url, const QString& accept) const
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", USER_AGENT);
    request.setTransferTimeout(REQUEST_TIMEOUT_MS);
    if (!accept.isEmpty())
        request.setRawHeader("Accept", accept.toUtf8());

    if (QSslSocket::supportsSsl()) {
        QSslConfiguration sslConfig = QSslConfiguration::defaultConfiguration();
        const QList<QSslCipher> backendCiphers = QSslConfiguration::supportedCiphers();
        QStringList names;
        for (const QSslCipher& cipher : backendCiphers)
            names.append(cipher.name());
        const QStringList wanted =
            QString::fromLatin1(CIPHER_LIST).split(QLatin1Char(':'), Qt::SkipEmptyParts);
        QStringList filtered;
        for (const QString& name : wanted)
            if (names.contains(name)) filtered.append(name);
        if (!filtered.isEmpty()) {
            sslConfig.setCiphers(filtered.join(QLatin1Char(':')));
            request.setSslConfiguration(sslConfig);
        }
    }
    return request;
}

QNetworkReply* YahooFeed::send(const QUrl& url, const QString& accept)
{
    return manager_->get(buildRequest(url, accept));
}

void YahooFeed::refreshQuotes(const QStringList& symbols)
{
    QStringList cleaned;
    for (const QString& symbol : symbols) {
        const QString normalized = normalizeSymbol(symbol);
        if (!normalized.isEmpty() && !cleaned.contains(normalized))
            cleaned.append(normalized);
    }
    if (cleaned.isEmpty()) return;
    init();
    for (Task& task : queue_) {
        if (task.kind == Task::Quotes) {
            task.symbols = cleaned;
            pump();
            return;
        }
    }
    Task task;
    task.kind = Task::Quotes;
    task.symbols = cleaned;
    queue_.append(task);
    pump();
}

void YahooFeed::fetchChart(const QString& symbol, const QString& range, qint64 since)
{
    const QString cleaned = normalizeSymbol(symbol);
    if (cleaned.isEmpty()) return;
    init();
    if (hasCurrent_ && current_.kind == Task::Chart &&
        current_.symbol == cleaned && current_.range == range)
        return;
    for (const Task& task : queue_) {
        if (task.kind == Task::Chart && task.symbol == cleaned &&
            task.range == range)
            return;
    }
    Task task;
    task.kind = Task::Chart;
    task.symbol = cleaned;
    task.range = range;
    task.since = since;
    queue_.append(task);
    pump();
}

void YahooFeed::pump()
{
    if (running_ || queue_.isEmpty() || !manager_) return;
    running_ = true;
    emit busyChanged(true);
    if (!primed_) startPrime();
    else startNextTask();
}

void YahooFeed::startPrime()
{
    // Seed cookies; fc.yahoo.com usually answers 404 but sets the session cookie.
    QNetworkReply* seed = send(QUrl(QStringLiteral("https://fc.yahoo.com/")),
                               QStringLiteral("*/*"));
    connect(seed, &QNetworkReply::finished, this, [this, seed]() {
        const int status =
            seed->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError errorCode = seed->error();
        const QString errorText = seed->errorString();
        seed->deleteLater();
        // A network-level failure is fatal; an HTTP status (usually 404) is
        // fine for the seed call because the cookie is still set.
        if (errorCode != QNetworkReply::NoError && status <= 0) {
            failQueue(QStringLiteral("session"), errorText);
            return;
        }
        requestCrumb();
    });
}

void YahooFeed::requestCrumb()
{
    QNetworkReply* reply =
        send(QUrl(QStringLiteral("https://query1.finance.yahoo.com/v1/test/getcrumb")),
             QStringLiteral("*/*"));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString error = describeReplyError(reply, status);
        reply->deleteLater();
        if (!error.isEmpty() || body.isEmpty()) {
            primed_ = false;
            failQueue(QStringLiteral("session"),
                      error.isEmpty() ? QStringLiteral("Empty session crumb") : error);
            return;
        }
        const QString crumb = QString::fromUtf8(body).trimmed();
        if (crumb.isEmpty() || crumb.size() > 64) {
            primed_ = false;
            failQueue(QStringLiteral("session"), QStringLiteral("Invalid session crumb"));
            return;
        }
        crumb_ = crumb;
        primed_ = true;
        startNextTask();
    });
}

void YahooFeed::startNextTask()
{
    if (queue_.isEmpty()) {
        hasCurrent_ = false;
        running_ = false;
        emit busyChanged(false);
        return;
    }
    current_ = queue_.takeFirst();
    hasCurrent_ = true;
    if (current_.kind == Task::Quotes) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("symbols"), current_.symbols.join(QLatin1Char(',')));
        query.addQueryItem(QStringLiteral("crumb"), crumb_);
        QUrl url(QStringLiteral("https://query1.finance.yahoo.com/v7/finance/quote"));
        url.setQuery(query);
        const Task task = current_;
        QNetworkReply* reply = send(url);
        connect(reply, &QNetworkReply::finished, this, [this, reply, task]() {
            handleQuotesReply(reply, task);
        });
    } else {
        QString yahooRange;
        QString interval;
        mapRange(current_.range, &yahooRange, &interval);
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("interval"), interval);
        if (current_.since > 0) {
            // Incremental refresh: only download the recent window that is
            // merged into the cached series on top of the stored candles.
            query.addQueryItem(QStringLiteral("period1"),
                               QString::number(current_.since));
            query.addQueryItem(QStringLiteral("period2"),
                               QString::number(QDateTime::currentSecsSinceEpoch()));
        } else if (current_.range == QLatin1String("all")) {
            query.addQueryItem(QStringLiteral("period1"),
                               QString::number(FULL_HISTORY_START));
            query.addQueryItem(QStringLiteral("period2"),
                               QString::number(QDateTime::currentSecsSinceEpoch()));
        } else {
            query.addQueryItem(QStringLiteral("range"), yahooRange);
        }
        query.addQueryItem(QStringLiteral("events"), QStringLiteral("div,splits"));
        query.addQueryItem(QStringLiteral("crumb"), crumb_);
        const QString encoded =
            QString::fromLatin1(QUrl::toPercentEncoding(current_.symbol));
        QUrl url(QStringLiteral("https://query1.finance.yahoo.com/v8/finance/chart/%1")
                     .arg(encoded));
        url.setQuery(query);
        const Task task = current_;
        QNetworkReply* reply = send(url);
        connect(reply, &QNetworkReply::finished, this, [this, reply, task]() {
            handleChartReply(reply, task);
        });
    }
}

void YahooFeed::finishTask()
{
    hasCurrent_ = false;
    if (queue_.isEmpty()) {
        running_ = false;
        emit busyChanged(false);
    } else {
        QTimer::singleShot(0, this, [this]() { startNextTask(); });
    }
}

void YahooFeed::failQueue(const QString& context, const QString& message)
{
    queue_.clear();
    hasCurrent_ = false;
    running_ = false;
    emit busyChanged(false);
    emit errorOccurred(context, message);
}

bool YahooFeed::retryTask(const Task& task, int status, bool networkError)
{
    if (status == 401 || status == 403) primed_ = false;
    const bool retryable = networkError || status == 401 || status == 403 ||
                           status == 429 || status >= 500;
    if (!retryable || task.attempts >= 2) return false;
    Task retry = task;
    retry.attempts++;
    queue_.prepend(retry);
    hasCurrent_ = false;
    const int delayMs = 800 * retry.attempts;
    QTimer::singleShot(delayMs, this, [this]() {
        if (!primed_) startPrime();
        else startNextTask();
    });
    return true;
}

void YahooFeed::handleQuotesReply(QNetworkReply* reply, const Task& task)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString error = describeReplyError(reply, status);
    const bool networkError = reply->error() != QNetworkReply::NoError && status <= 0;
    reply->deleteLater();
    if (!error.isEmpty()) {
        if (retryTask(task, status, networkError)) return;
        emit errorOccurred(QStringLiteral("quotes"), error);
        finishTask();
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(body);
    const QJsonArray results = document.object()
                                   .value(QStringLiteral("quoteResponse"))
                                   .toObject()
                                   .value(QStringLiteral("result"))
                                   .toArray();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QVector<Quote> quotes;
    quotes.reserve(results.size());
    for (const QJsonValue& value : results) {
        const QJsonObject object = value.toObject();
        const QString symbol = object.value(QStringLiteral("symbol")).toString();
        const double price = object.value(QStringLiteral("regularMarketPrice")).toDouble();
        if (symbol.isEmpty() || price <= 0.0) continue;
        Quote quote;
        quote.symbol = normalizeSymbol(symbol);
        quote.name = object.value(QStringLiteral("longName")).toString();
        if (quote.name.isEmpty())
            quote.name = object.value(QStringLiteral("shortName")).toString();
        quote.price = price;
        quote.change = object.value(QStringLiteral("regularMarketChange")).toDouble();
        quote.percent = object.value(QStringLiteral("regularMarketChangePercent")).toDouble();
        quote.currency = object.value(QStringLiteral("currency")).toString();
        quote.state = object.value(QStringLiteral("marketState")).toString();
        quote.dayHigh = object.value(QStringLiteral("regularMarketDayHigh")).toDouble();
        quote.dayLow = object.value(QStringLiteral("regularMarketDayLow")).toDouble();
        quote.volume = object.value(QStringLiteral("regularMarketVolume")).toDouble();
        quote.fetchedAt = now;
        quotes.append(quote);
    }
    emit quotesReady(quotes);
    finishTask();
}

void YahooFeed::handleChartReply(QNetworkReply* reply, const Task& task)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString error = describeReplyError(reply, status);
    const bool networkError = reply->error() != QNetworkReply::NoError && status <= 0;
    reply->deleteLater();
    if (!error.isEmpty()) {
        if (retryTask(task, status, networkError)) return;
        emit errorOccurred(QStringLiteral("chart:%1:%2").arg(task.symbol, task.range),
                           error);
        finishTask();
        return;
    }
    QString yahooRange;
    QString interval;
    mapRange(task.range, &yahooRange, &interval);

    const QJsonDocument document = QJsonDocument::fromJson(body);
    const QJsonArray results = document.object()
                                   .value(QStringLiteral("chart"))
                                   .toObject()
                                   .value(QStringLiteral("result"))
                                   .toArray();
    QVector<Candle> candles;
    QVector<CorporateAction> actions;
    if (!results.isEmpty()) {
        const QJsonObject result = results.first().toObject();
        const QJsonArray timestamps =
            result.value(QStringLiteral("timestamp")).toArray();
        const QJsonObject indicators = result.value(QStringLiteral("indicators")).toObject();
        const QJsonObject quote = indicators.value(QStringLiteral("quote"))
                                      .toArray()
                                      .first()
                                      .toObject();
        const QJsonArray adjCloses =
            indicators.value(QStringLiteral("adjclose")).toArray().isEmpty()
                ? QJsonArray()
                : indicators.value(QStringLiteral("adjclose"))
                      .toArray()
                      .first()
                      .toObject()
                      .value(QStringLiteral("adjclose"))
                      .toArray();
        const QJsonArray opens = quote.value(QStringLiteral("open")).toArray();
        const QJsonArray highs = quote.value(QStringLiteral("high")).toArray();
        const QJsonArray lows = quote.value(QStringLiteral("low")).toArray();
        const QJsonArray closes = quote.value(QStringLiteral("close")).toArray();
        const QJsonArray volumes = quote.value(QStringLiteral("volume")).toArray();
        auto valueAt = [](const QJsonArray& array, int index, double fallback) {
            if (index >= 0 && index < array.size() && array.at(index).isDouble())
                return array.at(index).toDouble();
            return fallback;
        };
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        for (int i = 0; i < timestamps.size(); ++i) {
            if (!timestamps.at(i).isDouble() || i >= closes.size() ||
                !closes.at(i).isDouble())
                continue;
            const double close = closes.at(i).toDouble();
            Candle candle;
            candle.ts = static_cast<qint64>(timestamps.at(i).toDouble());
            candle.open = valueAt(opens, i, close);
            candle.high = valueAt(highs, i, close);
            candle.low = valueAt(lows, i, close);
            candle.close = close;
            const double adjusted = valueAt(adjCloses, i, close);
            candle.adjClose = adjusted > 0.0 ? adjusted : close;
            candle.volume = valueAt(volumes, i, 0.0);
            candle.source = QStringLiteral("yahoo");
            candle.fetchedAt = now;
            candles.append(candle);
        }

        const QJsonObject events = result.value(QStringLiteral("events")).toObject();
        auto parseActions = [&actions](const QJsonObject& map, const QString& kind) {
            for (auto it = map.begin(); it != map.end(); ++it) {
                bool ok = false;
                double tsValue = it.key().toDouble(&ok);
                if (!ok || tsValue <= 0.0) continue;
                if (tsValue > 1e12) tsValue /= 1000.0;
                const QJsonObject object = it.value().toObject();
                double value = 0.0;
                if (kind == QLatin1String("dividend")) {
                    value = object.value(QStringLiteral("amount")).toDouble();
                } else {
                    const double numerator = object.value(QStringLiteral("numerator")).toDouble();
                    const double denominator = object.value(QStringLiteral("denominator")).toDouble();
                    if (numerator > 0.0 && denominator > 0.0)
                        value = numerator / denominator;
                }
                if (value > 0.0) {
                    CorporateAction action;
                    action.ts = static_cast<qint64>(tsValue);
                    action.kind = kind;
                    action.value = value;
                    actions.append(action);
                }
            }
        };
        parseActions(events.value(QStringLiteral("dividends")).toObject(),
                     QStringLiteral("dividend"));
        parseActions(events.value(QStringLiteral("splits")).toObject(),
                     QStringLiteral("split"));
    }
    emit chartReady(task.symbol, task.range, interval, candles, actions);
    finishTask();
}
