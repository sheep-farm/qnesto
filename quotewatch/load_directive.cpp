// SPDX-License-Identifier: LGPL-3.0-or-later
#include "load_directive.h"

#include "quote_service.h"
#include "quote_types.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <algorithm>

namespace {

const QStringList kAllowedFields = {
    QStringLiteral("date"), QStringLiteral("ts"), QStringLiteral("open"),
    QStringLiteral("high"), QStringLiteral("low"), QStringLiteral("close"),
    QStringLiteral("adj_close"), QStringLiteral("volume"), QStringLiteral("source")
};
const QStringList kDefaultFields = {
    QStringLiteral("date"), QStringLiteral("open"), QStringLiteral("high"),
    QStringLiteral("low"), QStringLiteral("close"), QStringLiteral("adj_close"),
    QStringLiteral("volume")
};
const QStringList kAllowedIntervals = {
    QStringLiteral("15m"), QStringLiteral("30m"), QStringLiteral("1h"),
    QStringLiteral("1d"), QStringLiteral("1wk")
};

QString stripQuotes(QString text)
{
    text = text.trimmed();
    if (text.size() >= 2) {
        const QChar first = text.front();
        const QChar last = text.back();
        if ((first == QLatin1Char('"') && last == QLatin1Char('"')) ||
            (first == QLatin1Char('\'') && last == QLatin1Char('\'')))
            text = text.mid(1, text.size() - 2).trimmed();
    }
    return text;
}

QStringList splitTopLevel(const QString& text, QChar separator)
{
    QStringList parts;
    QString current;
    int bracketDepth = 0;
    int parenDepth = 0;
    QChar quote;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            current += c;
            if (c == quote && (i == 0 || text.at(i - 1) != QLatin1Char('\\')))
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            current += c;
        } else if (c == QLatin1Char('[')) {
            ++bracketDepth;
            current += c;
        } else if (c == QLatin1Char(']')) {
            --bracketDepth;
            current += c;
        } else if (c == QLatin1Char('(')) {
            ++parenDepth;
            current += c;
        } else if (c == QLatin1Char(')')) {
            --parenDepth;
            current += c;
        } else if (c == separator && bracketDepth == 0 && parenDepth == 0) {
            parts.append(current.trimmed());
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.trimmed().isEmpty() || !parts.isEmpty())
        parts.append(current.trimmed());
    return parts;
}

QString dateString(qint64 ts, const QString& interval)
{
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(ts, QTimeZone::UTC);
    if (interval == QLatin1String("1d") || interval == QLatin1String("1wk"))
        return dt.date().toString(Qt::ISODate);
    return dt.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
}

QJsonValue fieldValue(const Candle& candle, const QString& field,
                      const QString& interval)
{
    if (field == QLatin1String("date")) return dateString(candle.ts, interval);
    if (field == QLatin1String("ts")) return double(candle.ts);
    if (field == QLatin1String("open")) return candle.open;
    if (field == QLatin1String("high")) return candle.high;
    if (field == QLatin1String("low")) return candle.low;
    if (field == QLatin1String("close")) return candle.close;
    if (field == QLatin1String("adj_close"))
        return candle.adjClose > 0.0 ? candle.adjClose : candle.close;
    if (field == QLatin1String("volume")) return candle.volume;
    if (field == QLatin1String("source")) return candle.source;
    return {};
}

QString fieldType(const QString& field)
{
    return (field == QLatin1String("date") || field == QLatin1String("source"))
               ? QStringLiteral("string")
               : QStringLiteral("float");
}

QJsonObject columnObject(const QString& name, const QString& type,
                         const QJsonArray& values)
{
    return QJsonObject{{QStringLiteral("name"), name},
                       {QStringLiteral("type"), type},
                       {QStringLiteral("values"), values}};
}

QJsonObject dataframeEnvelope(const QJsonArray& columns, int rows)
{
    return QJsonObject{{QStringLiteral("kind"), QStringLiteral("dataframe")},
                       {QStringLiteral("n"), rows},
                       {QStringLiteral("columns"), columns}};
}

struct BuiltLoad {
    bool ok = false;
    QString error;
    QJsonObject envelope;
    QString info;
};

BuiltLoad buildLoad(const QString& rawArgs, const QuoteService* service)
{
    BuiltLoad out;
    if (!service) {
        out.error = QStringLiteral("quote service is not available");
        return out;
    }
    const QStringList args = splitTopLevel(rawArgs, QLatin1Char(','));
    if (args.isEmpty() || args.first().trimmed().isEmpty()) {
        out.error = QStringLiteral("expected a ticker or [ticker,...] list");
        return out;
    }

    QStringList symbols;
    const QString first = args.first().trimmed();
    if (first.startsWith(QLatin1Char('['))) {
        if (!first.endsWith(QLatin1Char(']'))) {
            out.error = QStringLiteral("unterminated ticker list");
            return out;
        }
        const QStringList items =
            splitTopLevel(first.mid(1, first.size() - 2), QLatin1Char(','));
        for (const QString& item : items) {
            const QString symbol = normalizeSymbol(stripQuotes(item));
            if (symbol.isEmpty()) continue;
            if (!symbols.contains(symbol)) symbols.append(symbol);
        }
    } else {
        const QString symbol = normalizeSymbol(stripQuotes(first));
        if (!symbol.isEmpty()) symbols.append(symbol);
    }
    if (symbols.isEmpty()) {
        out.error = QStringLiteral("no ticker specified");
        return out;
    }

    QDate start;
    QDate end;
    QString interval = QStringLiteral("1d");
    QStringList fields = kDefaultFields;
    bool wide = false;
    QStringList seenOptions;

    for (int i = 1; i < args.size(); ++i) {
        const QString arg = args.at(i).trimmed();
        if (arg.isEmpty()) continue;
        const int equals = arg.indexOf(QLatin1Char('='));
        if (equals < 0) {
            out.error = QStringLiteral(
                "unexpected argument '%1' (use @LOAD([A,B]) for multiple tickers)").arg(arg);
            return out;
        }
        const QString key = arg.left(equals).trimmed().toLower();
        const QString value = arg.mid(equals + 1).trimmed();
        if (key != QLatin1String("start") && key != QLatin1String("end") &&
            key != QLatin1String("interval") && key != QLatin1String("fields") &&
            key != QLatin1String("wide")) {
            out.error = QStringLiteral("unknown option '%1'").arg(key);
            return out;
        }
        if (seenOptions.contains(key)) {
            out.error = QStringLiteral("option '%1' repeated").arg(key);
            return out;
        }
        seenOptions.append(key);
        if (key == QLatin1String("start") || key == QLatin1String("end")) {
            const QString text = stripQuotes(value);
            const QDate date = QDate::fromString(text, QStringLiteral("yyyy-MM-dd"));
            if (!date.isValid()) {
                out.error = QStringLiteral("option '%1' expects a YYYY-MM-DD date").arg(key);
                return out;
            }
            if (key == QLatin1String("start")) start = date;
            else end = date;
        } else if (key == QLatin1String("interval")) {
            const QString text = stripQuotes(value).toLower();
            if (!kAllowedIntervals.contains(text)) {
                out.error = QStringLiteral("unsupported interval '%1'").arg(text);
                return out;
            }
            interval = text;
        } else if (key == QLatin1String("fields")) {
            if (!value.startsWith(QLatin1Char('[')) || !value.endsWith(QLatin1Char(']'))) {
                out.error = QStringLiteral("option 'fields' expects a [field,...] list");
                return out;
            }
            const QStringList items =
                splitTopLevel(value.mid(1, value.size() - 2), QLatin1Char(','));
            QStringList parsed;
            for (const QString& item : items) {
                const QString field = stripQuotes(item).toLower();
                if (field.isEmpty()) continue;
                if (!kAllowedFields.contains(field)) {
                    out.error = QStringLiteral("unknown field '%1'").arg(field);
                    return out;
                }
                if (!parsed.contains(field)) parsed.append(field);
            }
            if (parsed.isEmpty()) {
                out.error = QStringLiteral("option 'fields' cannot be empty");
                return out;
            }
            fields = parsed;
        } else if (key == QLatin1String("wide")) {
            const QString text = stripQuotes(value).toLower();
            if (text == QLatin1String("true") || text == QLatin1String("1") ||
                text == QLatin1String("yes"))
                wide = true;
            else if (text == QLatin1String("false") || text == QLatin1String("0") ||
                     text == QLatin1String("no"))
                wide = false;
            else {
                out.error = QStringLiteral("option 'wide' expects true or false");
                return out;
            }
        }
    }
    if (start.isValid() && end.isValid() && start > end) {
        out.error = QStringLiteral("start date is after end date");
        return out;
    }
    if (wide && symbols.size() < 2) {
        out.error = QStringLiteral("wide=true requires a list of at least two tickers");
        return out;
    }

    struct TickerRows {
        QString symbol;
        QVector<Candle> candles;
        QHash<QString, QHash<QString, double>> byDate; // date -> field -> value
    };
    QVector<TickerRows> tickerRows;
    for (const QString& symbol : symbols) {
        const auto ticker = service->tickerBySymbol(symbol);
        if (!ticker) {
            out.error = QStringLiteral("ticker '%1' is not in the watchlist").arg(symbol);
            return out;
        }
        QVector<Candle> all = service->storedCandles(ticker->id, interval);
        TickerRows rows;
        rows.symbol = ticker->symbol;
        for (const Candle& candle : all) {
            const QDate date =
                QDateTime::fromSecsSinceEpoch(candle.ts, QTimeZone::UTC).date();
            if (start.isValid() && date < start) continue;
            if (end.isValid() && date > end) continue;
            rows.candles.append(candle);
        }
        if (rows.candles.isEmpty()) {
            out.error = QStringLiteral(
                "ticker '%1' has no %2 candles in the requested range")
                            .arg(ticker->symbol, interval);
            return out;
        }
        tickerRows.append(rows);
    }

    QJsonArray columns;
    int rowCount = 0;
    if (wide) {
        QStringList valueFields;
        for (const QString& field : fields) {
            if (field == QLatin1String("date")) continue;
            if (field == QLatin1String("ts") || field == QLatin1String("source")) {
                out.error = QStringLiteral(
                    "field '%1' is not supported with wide=true").arg(field);
                return out;
            }
            valueFields.append(field);
        }
        if (valueFields.isEmpty()) {
            out.error = QStringLiteral(
                "wide=true requires at least one value field");
            return out;
        }
        QSet<QString> commonDates;
        bool firstTicker = true;
        for (TickerRows& rows : tickerRows) {
            QSet<QString> dates;
            for (const Candle& candle : rows.candles) {
                const QString date = dateString(candle.ts, interval);
                dates.insert(date);
                for (const QString& field : valueFields) {
                    const QJsonValue value = fieldValue(candle, field, interval);
                    rows.byDate[date].insert(field, value.toDouble());
                }
            }
            if (firstTicker) {
                commonDates = dates;
                firstTicker = false;
            } else {
                commonDates.intersect(dates);
            }
        }
        QStringList dates = commonDates.values();
        std::sort(dates.begin(), dates.end());
        if (dates.isEmpty()) {
            out.error = QStringLiteral(
                "wide=true has no common dates across the selected tickers");
            return out;
        }
        rowCount = dates.size();
        QJsonArray dateValues;
        for (const QString& date : dates) dateValues.append(date);
        columns.append(columnObject(QStringLiteral("date"),
                                    QStringLiteral("string"), dateValues));
        for (const TickerRows& rows : tickerRows) {
            for (const QString& field : valueFields) {
                QJsonArray values;
                for (const QString& date : dates)
                    values.append(rows.byDate.value(date).value(field, 0.0));
                columns.append(columnObject(
                    rows.symbol + QLatin1Char('_') + field,
                    QStringLiteral("float"), values));
            }
        }
    } else {
        // Column-oriented arrays built in row order.
        QVector<QJsonArray> fieldValues;
        for (int f = 0; f < fields.size(); ++f)
            fieldValues.append(QJsonArray());
        QJsonArray tickerColumn;
        for (const TickerRows& rows : tickerRows) {
            for (const Candle& candle : rows.candles) {
                if (symbols.size() > 1) tickerColumn.append(rows.symbol);
                for (int f = 0; f < fields.size(); ++f)
                    fieldValues[f].append(fieldValue(candle, fields.at(f), interval));
                ++rowCount;
            }
        }
        if (symbols.size() > 1)
            columns.append(columnObject(QStringLiteral("ticker"),
                                        QStringLiteral("string"), tickerColumn));
        for (int f = 0; f < fields.size(); ++f)
            columns.append(columnObject(fields.at(f), fieldType(fields.at(f)),
                                        fieldValues.at(f)));
    }

    out.envelope = dataframeEnvelope(columns, rowCount);
    out.info = QStringLiteral("@LOAD %1: %2 rows x %3 columns (interval=%4)")
                   .arg(wide ? QLatin1Char('[') + symbols.join(QLatin1Char(',')) + QLatin1Char(']')
                             : symbols.first())
                   .arg(rowCount)
                   .arg(columns.size())
                   .arg(interval);
    out.ok = true;
    return out;
}

int lineAt(const QString& text, int position)
{
    return text.left(position).count(QLatin1Char('\n')) + 1;
}

QString renameLoadVariables(const QString& script, const QHash<QString, QString>& mapping)
{
    QString out = script;
    QStringList oldNames = mapping.keys();
    std::sort(oldNames.begin(), oldNames.end(), [](const QString& a, const QString& b) {
        return a.size() > b.size();
    });
    for (const QString& oldName : oldNames)
        out.replace(oldName, mapping.value(oldName));
    return out;
}

} // namespace

HayashiLoadResult preprocessHayashiLoads(const QString& script,
                                         const QuoteService* service)
{
    HayashiLoadResult result;
    QString out;
    out.reserve(script.size());
    int i = 0;
    int loadIndex = 0;
    int appendIndex = 0;
    while (i < script.size()) {
        const QChar c = script.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const QChar quote = c;
            out += c;
            ++i;
            while (i < script.size()) {
                const QChar q = script.at(i);
                out += q;
                if (q == QLatin1Char('\\') && i + 1 < script.size()) {
                    out += script.at(i + 1);
                    i += 2;
                    continue;
                }
                ++i;
                if (q == quote) break;
            }
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < script.size() &&
            script.at(i + 1) == QLatin1Char('/')) {
            const int newline = script.indexOf(QLatin1Char('\n'), i);
            const int endPos = newline < 0 ? script.size() : newline;
            out += script.mid(i, endPos - i);
            i = endPos;
            continue;
        }
        if (c == QLatin1Char('@') && script.mid(i, 7) == QLatin1String("@APPEND")) {
            const int line = lineAt(script, i);
            // @APPEND must be a standalone statement.
            const int lineStart = script.lastIndexOf(QLatin1Char('\n'), i);
            const QString prefix =
                script.mid(lineStart + 1, i - (lineStart + 1)).trimmed();
            if (!prefix.isEmpty()) {
                result.error = QStringLiteral(
                    "line %1: @APPEND must be a standalone statement").arg(line);
                return result;
            }
            int pos = i + 7;
            while (pos < script.size() && script.at(pos).isSpace()) ++pos;
            if (pos >= script.size() || script.at(pos) != QLatin1Char('(')) {
                result.error = QStringLiteral("line %1: @APPEND expects '('").arg(line);
                return result;
            }
            const int openPos = pos;
            int depth = 0;
            QChar quote;
            int closePos = -1;
            for (int p = openPos; p < script.size(); ++p) {
                const QChar ch = script.at(p);
                if (!quote.isNull()) {
                    if (ch == quote && script.at(p - 1) != QLatin1Char('\\'))
                        quote = QChar();
                    continue;
                }
                if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                    quote = ch;
                } else if (ch == QLatin1Char('(')) {
                    ++depth;
                } else if (ch == QLatin1Char(')')) {
                    --depth;
                    if (depth == 0) {
                        closePos = p;
                        break;
                    }
                }
            }
            if (closePos < 0) {
                result.error = QStringLiteral("line %1: @APPEND is not closed").arg(line);
                return result;
            }
            const QString rawArgs =
                script.mid(openPos + 1, closePos - openPos - 1);
            const QStringList args = splitTopLevel(rawArgs, QLatin1Char(','));
            if (args.isEmpty() || args.first().trimmed().isEmpty()) {
                result.error = QStringLiteral(
                    "line %1: @APPEND expects an expression").arg(line);
                return result;
            }
            QString expression = args.first().trimmed();
            if (expression.contains(QLatin1String("@LOAD")) ||
                expression.contains(QLatin1String("@APPEND"))) {
                const HayashiLoadResult nested =
                    preprocessHayashiLoads(expression, service);
                if (!nested.ok) {
                    result.error = nested.error;
                    return result;
                }
                if (!nested.appends.isEmpty()) {
                    result.error = QStringLiteral(
                        "line %1: nested @APPEND is not supported").arg(line);
                    return result;
                }
                QHash<QString, QString> renames;
                for (auto it = nested.inputs.constBegin(); it != nested.inputs.constEnd(); ++it) {
                    const QString newName =
                        QStringLiteral("__qw_load_%1").arg(++loadIndex);
                    renames.insert(it.key(), newName);
                    result.inputs.insert(newName, it.value());
                }
                expression = renameLoadVariables(nested.script, renames);
                result.info.append(nested.info);
            }
            QString tickerText;
            QString interval = QStringLiteral("1d");
            QString source = QStringLiteral("hay");
            QStringList seen;
            for (int a = 1; a < args.size(); ++a) {
                const QString arg = args.at(a).trimmed();
                if (arg.isEmpty()) continue;
                const int equals = arg.indexOf(QLatin1Char('='));
                if (equals < 0) {
                    result.error = QStringLiteral(
                        "line %1: @APPEND: unexpected argument '%2'").arg(line).arg(arg);
                    return result;
                }
                const QString key = arg.left(equals).trimmed().toLower();
                const QString value = arg.mid(equals + 1).trimmed();
                if (key != QLatin1String("ticker") && key != QLatin1String("interval") &&
                    key != QLatin1String("source")) {
                    result.error = QStringLiteral(
                        "line %1: @APPEND: unknown option '%2'").arg(line).arg(key);
                    return result;
                }
                if (seen.contains(key)) {
                    result.error = QStringLiteral(
                        "line %1: @APPEND: option '%2' repeated").arg(line).arg(key);
                    return result;
                }
                seen.append(key);
                if (key == QLatin1String("ticker")) {
                    tickerText = stripQuotes(value);
                } else if (key == QLatin1String("interval")) {
                    interval = stripQuotes(value).toLower();
                    if (!kAllowedIntervals.contains(interval)) {
                        result.error = QStringLiteral(
                            "line %1: @APPEND: unsupported interval '%2'")
                                           .arg(line).arg(interval);
                        return result;
                    }
                } else {
                    source = stripQuotes(value);
                    if (source.isEmpty()) source = QStringLiteral("hay");
                    if (source.size() > 64) source = source.left(64);
                }
            }
            const QString symbol = normalizeSymbol(tickerText);
            if (symbol.isEmpty()) {
                result.error = QStringLiteral(
                    "line %1: @APPEND requires ticker=SYMBOL").arg(line);
                return result;
            }
            if (!isValidSymbol(symbol)) {
                result.error = QStringLiteral(
                    "line %1: @APPEND: invalid ticker '%2'").arg(line).arg(tickerText);
                return result;
            }
            HayashiAppendSpec spec;
            spec.variable = QStringLiteral("__qw_append_%1").arg(++appendIndex);
            spec.ticker = symbol;
            spec.interval = interval;
            spec.source = source;
            result.outputs.append(spec.variable);
            result.appends.append(spec);
            result.info.append(QStringLiteral("@APPEND %1 [%2] scheduled")
                                   .arg(symbol, interval));
            const QString directive = script.mid(i, closePos - i + 1);
            const int originalNewlines = directive.count(QLatin1Char('\n'));
            const int expressionNewlines = expression.count(QLatin1Char('\n'));
            out += spec.variable + QStringLiteral(" = (") + expression + QLatin1Char(')');
            if (originalNewlines > expressionNewlines)
                out += QString(originalNewlines - expressionNewlines, QLatin1Char('\n'));
            i = closePos + 1;
            continue;
        }
        if (c == QLatin1Char('@') && script.mid(i, 5) == QLatin1String("@LOAD")) {
            const int line = lineAt(script, i);
            int pos = i + 5;
            while (pos < script.size() && script.at(pos).isSpace()) ++pos;
            if (pos >= script.size() || script.at(pos) != QLatin1Char('(')) {
                result.error = QStringLiteral("line %1: @LOAD expects '('").arg(line);
                return result;
            }
            const int openPos = pos;
            int depth = 0;
            QChar quote;
            int closePos = -1;
            for (int p = openPos; p < script.size(); ++p) {
                const QChar ch = script.at(p);
                if (!quote.isNull()) {
                    if (ch == quote && script.at(p - 1) != QLatin1Char('\\'))
                        quote = QChar();
                    continue;
                }
                if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                    quote = ch;
                } else if (ch == QLatin1Char('(')) {
                    ++depth;
                } else if (ch == QLatin1Char(')')) {
                    --depth;
                    if (depth == 0) {
                        closePos = p;
                        break;
                    }
                }
            }
            if (closePos < 0) {
                result.error = QStringLiteral("line %1: @LOAD is not closed").arg(line);
                return result;
            }
            const QString rawArgs =
                script.mid(openPos + 1, closePos - openPos - 1);
            const BuiltLoad built = buildLoad(rawArgs, service);
            if (!built.ok) {
                result.error = QStringLiteral("line %1: @LOAD: %2").arg(line).arg(built.error);
                return result;
            }
            const QString variable =
                QStringLiteral("__qw_load_%1").arg(++loadIndex);
            result.inputs.insert(variable,
                                 QJsonObject{{QStringLiteral("value"), built.envelope}});
            result.info.append(built.info);
            const QString directive = script.mid(i, closePos - i + 1);
            const int newlines = directive.count(QLatin1Char('\n'));
            out += variable;
            if (newlines > 0) out += QString(newlines, QLatin1Char('\n'));
            i = closePos + 1;
            continue;
        }
        out += c;
        ++i;
    }
    result.script = out;
    result.ok = true;
    return result;
}
