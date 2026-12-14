// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_types.h"

#include <QRegularExpression>
#include <QtMath>

QString normalizeSymbol(const QString& input)
{
    return input.trimmed().toUpper();
}

bool isValidSymbol(const QString& symbol)
{
    static const QRegularExpression valid(
        QStringLiteral("^[A-Z0-9^][A-Z0-9.^=-]{0,19}$"));
    return valid.match(symbol).hasMatch();
}

QStringList chartRanges()
{
    return {QStringLiteral("1d"), QStringLiteral("5d"), QStringLiteral("1m"),
            QStringLiteral("6m"), QStringLiteral("1y"), QStringLiteral("5y"),
            QStringLiteral("all")};
}

QString intervalForRange(const QString& range)
{
    if (range == QLatin1String("1d")) return QStringLiteral("15m");
    if (range == QLatin1String("5d")) return QStringLiteral("30m");
    if (range == QLatin1String("1m")) return QStringLiteral("1h");
    if (range == QLatin1String("5y")) return QStringLiteral("1wk");
    return QStringLiteral("1d");
}

qint64 rangeDurationSeconds(const QString& range)
{
    if (range == QLatin1String("1d")) return 86400;
    if (range == QLatin1String("5d")) return 5 * 86400;
    if (range == QLatin1String("1m")) return 31 * 86400;
    if (range == QLatin1String("6m")) return 183 * 86400;
    if (range == QLatin1String("1y")) return 365 * 86400;
    if (range == QLatin1String("5y")) return 5 * 365 * 86400;
    return 0;
}

QString formatPrice(double value)
{
    if (!qIsFinite(value)) return QStringLiteral("\u2014");
    const double magnitude = qAbs(value);
    int decimals = 2;
    if (magnitude > 0.0 && magnitude < 1.0) decimals = 6;
    else if (magnitude >= 10000.0) decimals = 2;
    return QString::number(value, 'f', decimals);
}
