// SPDX-License-Identifier: LGPL-3.0-or-later
#include "csv_io.h"

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>
#include <QTimeZone>
#include <QtMath>

namespace {
QString csvField(const QString& value)
{
    if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) &&
        !value.contains(QLatin1Char('\n')) && !value.contains(QLatin1Char('\r')))
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QStringList parseLine(const QString& line, QChar separator)
{
    QStringList fields;
    QString current;
    bool quoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (quoted) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                    current += QLatin1Char('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                current += c;
            }
        } else if (c == QLatin1Char('"')) {
            quoted = true;
        } else if (c == separator) {
            fields.append(current.trimmed());
            current.clear();
        } else {
            current += c;
        }
    }
    fields.append(current.trimmed());
    return fields;
}

QString normalizedHeader(const QString& name)
{
    QString key = name.trimmed().toLower();
    key.remove(QChar(0xFEFF));
    key.replace(QLatin1Char(' '), QLatin1Char('_'));
    key.replace(QLatin1Char('-'), QLatin1Char('_'));
    return key;
}

bool parseNumber(const QString& text, double* out)
{
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    if (!ok || !qIsFinite(value)) return false;
    *out = value;
    return true;
}

bool parseTimestamp(const QString& tsText, const QString& dateText, qint64* out)
{
    const QString ts = tsText.trimmed();
    if (!ts.isEmpty()) {
        bool ok = false;
        double numeric = ts.toDouble(&ok);
        if (ok && qIsFinite(numeric)) {
            if (numeric > 1e12) numeric /= 1000.0;
            *out = static_cast<qint64>(numeric);
            return true;
        }
    }
    const QString date = dateText.trimmed();
    if (date.isEmpty()) return false;
    if (date.size() == 10) {
        const QDate parsed = QDate::fromString(date, QStringLiteral("yyyy-MM-dd"));
        if (parsed.isValid()) {
            *out = QDateTime(parsed, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
            return true;
        }
    }
    QDateTime dt = QDateTime::fromString(date, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(date, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!dt.isValid()) return false;
    if (dt.timeSpec() == Qt::LocalTime) dt.setTimeZone(QTimeZone::UTC);
    *out = dt.toSecsSinceEpoch();
    return true;
}
}

bool writeCandlesCsv(const QString& path, const QVector<Candle>& candles, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    QTextStream out(&file);
    out << "ts,date,open,high,low,close,adj_close,volume,source,fetched_at\n";
    for (const Candle& candle : candles) {
        const QString date =
            QDateTime::fromSecsSinceEpoch(candle.ts, QTimeZone::UTC).toString(Qt::ISODate);
        out << candle.ts << ','
            << csvField(date) << ','
            << QString::number(candle.open, 'g', 17) << ','
            << QString::number(candle.high, 'g', 17) << ','
            << QString::number(candle.low, 'g', 17) << ','
            << QString::number(candle.close, 'g', 17) << ','
            << QString::number(candle.adjClose > 0.0 ? candle.adjClose : candle.close, 'g', 17) << ','
            << QString::number(candle.volume, 'g', 17) << ','
            << csvField(candle.source.isEmpty() ? QStringLiteral("csv") : candle.source) << ','
            << candle.fetchedAt << '\n';
    }
    out.flush();
    if (file.error() != QFile::NoError) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

bool writePanelCsv(const QString& path, const QStringList& columns,
                   const QStringList& dates,
                   const QVector<QVector<double>>& rows, QString* error)
{
    if (dates.size() != rows.size()) {
        if (error) *error = QStringLiteral("Panel dates and rows differ in size");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    QTextStream out(&file);
    out << "date";
    for (const QString& column : columns)
        out << ',' << csvField(column);
    out << '\n';
    for (int r = 0; r < rows.size(); ++r) {
        out << csvField(dates.at(r));
        for (double value : rows.at(r)) {
            out << ',';
            if (qIsFinite(value)) out << QString::number(value, 'g', 17);
        }
        out << '\n';
    }
    out.flush();
    if (file.error() != QFile::NoError) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

bool readTickerSymbolsCsv(const QString& path, QStringList* symbols, int* skipped,
                          QString* error)
{
    if (!symbols) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    QString text = QString::fromUtf8(file.readAll());
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r?\n")),
                                         Qt::SkipEmptyParts);
    if (lines.isEmpty()) {
        if (error) *error = QStringLiteral("CSV file is empty");
        return false;
    }
    const QString headerLine = lines.first();
    const QChar separator = headerLine.count(QLatin1Char(';')) > headerLine.count(QLatin1Char(','))
                                ? QLatin1Char(';')
                                : QLatin1Char(',');
    QStringList header = parseLine(headerLine, separator);
    int column = -1;
    int startLine = 0;
    for (int i = 0; i < header.size(); ++i) {
        const QString key = normalizedHeader(header.at(i));
        if (key == QLatin1String("symbol") || key == QLatin1String("ticker") ||
            key == QLatin1String("ticker_symbol") || key == QLatin1String("tickersymbol") ||
            key == QLatin1String("code")) {
            column = i;
            startLine = 1;
            break;
        }
    }
    if (column < 0) column = 0;
    int skippedRows = 0;
    symbols->clear();
    for (int i = startLine; i < lines.size(); ++i) {
        const QStringList fields = parseLine(lines.at(i), separator);
        if (fields.isEmpty()) continue;
        const QString symbol = fields.at(column).trimmed();
        if (symbol.isEmpty()) continue;
        if (!isValidSymbol(normalizeSymbol(symbol))) {
            ++skippedRows;
            continue;
        }
        symbols->append(normalizeSymbol(symbol));
    }
    if (skipped) *skipped = skippedRows;
    if (symbols->isEmpty()) {
        if (error) *error = QStringLiteral("CSV has no valid ticker symbols");
        return false;
    }
    return true;
}

bool readCandlesCsv(const QString& path, QVector<Candle>* candles, int* skipped,
                    QString* error)
{
    if (!candles) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray raw = file.readAll();
    QString text = QString::fromUtf8(raw);
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\\r?\\n")),
                                         Qt::SkipEmptyParts);
    if (lines.isEmpty()) {
        if (error) *error = QStringLiteral("CSV file is empty");
        return false;
    }
    const QString headerLine = lines.first();
    const QChar separator = headerLine.count(QLatin1Char(';')) > headerLine.count(QLatin1Char(','))
                                ? QLatin1Char(';')
                                : QLatin1Char(',');
    const QStringList headers = parseLine(headerLine, separator);
    QHash<QString, int> column;
    for (int i = 0; i < headers.size(); ++i)
        column.insert(normalizedHeader(headers.at(i)), i);

    auto columnIndex = [&](std::initializer_list<const char*> names) {
        for (const char* name : names) {
            const auto it = column.constFind(QString::fromLatin1(name));
            if (it != column.constEnd()) return it.value();
        }
        return -1;
    };
    const int dateCol = columnIndex({"date", "datetime", "day"});
    const int tsCol = columnIndex({"ts", "timestamp", "t", "epoch"});
    const int openCol = columnIndex({"open", "o"});
    const int highCol = columnIndex({"high", "h"});
    const int lowCol = columnIndex({"low", "l"});
    const int closeCol = columnIndex({"close", "c", "price"});
    const int adjCol = columnIndex({"adj_close", "adjclose", "adjusted_close", "adj"});
    const int volumeCol = columnIndex({"volume", "vol", "v"});
    const int sourceCol = columnIndex({"source"});
    const int fetchedCol = columnIndex({"fetched_at", "fetched", "fetchedat"});
    if ((dateCol < 0 && tsCol < 0) || closeCol < 0) {
        if (error)
            *error = QStringLiteral(
                "CSV needs a date/ts column and a close column");
        return false;
    }

    int skippedRows = 0;
    candles->clear();
    for (int lineIndex = 1; lineIndex < lines.size(); ++lineIndex) {
        const QStringList fields = parseLine(lines.at(lineIndex), separator);
        auto field = [&](int col) {
            return col >= 0 && col < fields.size() ? fields.at(col) : QString();
        };
        qint64 ts = 0;
        if (!parseTimestamp(field(tsCol), field(dateCol), &ts)) {
            ++skippedRows;
            continue;
        }
        double close = 0.0;
        if (!parseNumber(field(closeCol), &close) || close <= 0.0) {
            ++skippedRows;
            continue;
        }
        double open = close;
        double high = close;
        double low = close;
        const QString openText = field(openCol);
        const QString highText = field(highCol);
        const QString lowText = field(lowCol);
        if ((!openText.isEmpty() && !parseNumber(openText, &open)) ||
            (!highText.isEmpty() && !parseNumber(highText, &high)) ||
            (!lowText.isEmpty() && !parseNumber(lowText, &low))) {
            ++skippedRows;
            continue;
        }
        if (open <= 0.0 || high <= 0.0 || low <= 0.0 ||
            high + 1e-9 < low) {
            ++skippedRows;
            continue;
        }
        double adjClose = close;
        const QString adjText = field(adjCol);
        if (!adjText.isEmpty() && (!parseNumber(adjText, &adjClose) || adjClose <= 0.0)) {
            ++skippedRows;
            continue;
        }
        double volume = 0.0;
        const QString volumeText = field(volumeCol);
        if (!volumeText.isEmpty() && !parseNumber(volumeText, &volume)) {
            ++skippedRows;
            continue;
        }
        Candle candle;
        candle.ts = ts;
        candle.open = open;
        candle.high = high;
        candle.low = low;
        candle.close = close;
        candle.adjClose = adjClose;
        candle.volume = qMax(0.0, volume);
        candle.source = field(sourceCol).trimmed();
        if (candle.source.isEmpty()) candle.source = QStringLiteral("csv");
        double fetched = 0.0;
        if (parseNumber(field(fetchedCol), &fetched))
            candle.fetchedAt = static_cast<qint64>(fetched);
        candles->append(candle);
    }
    if (skipped) *skipped = skippedRows;
    if (candles->isEmpty()) {
        if (error) *error = QStringLiteral("CSV has no valid candle rows");
        return false;
    }
    return true;
}
