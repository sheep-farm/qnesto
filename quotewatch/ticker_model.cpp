// SPDX-License-Identifier: LGPL-3.0-or-later
#include "ticker_model.h"

#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QGuiApplication>
#include <QPalette>

namespace {
QColor risingColor() { return QColor(QStringLiteral("#2e9e6b")); }
QColor fallingColor() { return QColor(QStringLiteral("#e05252")); }
}

TickerTableModel::TickerTableModel(QObject* parent)
    : QAbstractTableModel(parent)
{
}

void TickerTableModel::setRows(const QVector<Ticker>& tickers,
                               const QHash<int, Quote>& quotes)
{
    beginResetModel();
    rows_.clear();
    rows_.reserve(tickers.size());
    for (const Ticker& ticker : tickers) {
        Row row;
        row.ticker = ticker;
        const auto it = quotes.constFind(ticker.id);
        if (it != quotes.constEnd()) {
            row.quote = *it;
            row.hasQuote = row.quote.fetchedAt > 0 && row.quote.price > 0.0;
        }
        rows_.append(row);
    }
    endResetModel();
}

int TickerTableModel::rowForId(int tickerId) const
{
    for (int i = 0; i < rows_.size(); ++i)
        if (rows_.at(i).ticker.id == tickerId) return i;
    return -1;
}

int TickerTableModel::idAt(int row) const
{
    return row >= 0 && row < rows_.size() ? rows_.at(row).ticker.id : -1;
}

const TickerTableModel::Row* TickerTableModel::rowAt(int row) const
{
    return row >= 0 && row < rows_.size() ? &rows_.at(row) : nullptr;
}

int TickerTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : rows_.size();
}

int TickerTableModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant TickerTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size() ||
        index.column() < 0 || index.column() >= ColumnCount)
        return {};

    const Row& row = rows_.at(index.row());
    const Quote& quote = row.quote;
    const Ticker& ticker = row.ticker;

    if (role == TickerIdRole) return ticker.id;
    if (role == TickerEnabledRole) return ticker.enabled;

    if (role == Qt::TextAlignmentRole) {
        if (index.column() == PriceColumn || index.column() == ChangeColumn ||
            index.column() == PercentColumn)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (index.column() == UpdatedColumn)
            return int(Qt::AlignCenter);
        return int(Qt::AlignLeft | Qt::AlignVCenter);
    }

    if (role == SortRole) {
        switch (index.column()) {
        case SymbolColumn: return ticker.symbol.toLower();
        case NameColumn:
            return (ticker.name.isEmpty() ? quote.name : ticker.name).toLower();
        case PriceColumn: return row.hasQuote ? quote.price : -1e300;
        case ChangeColumn: return row.hasQuote ? quote.change : -1e300;
        case PercentColumn: return row.hasQuote ? quote.percent : -1e300;
        case UpdatedColumn: return row.hasQuote ? quote.fetchedAt : 0LL;
        default: break;
        }
    }

    if (role == Qt::ForegroundRole) {
        if (!ticker.enabled) return QGuiApplication::palette().color(QPalette::Mid);
        if (row.hasQuote && (index.column() == ChangeColumn ||
                             index.column() == PercentColumn)) {
            if (quote.change > 0.0) return risingColor();
            if (quote.change < 0.0) return fallingColor();
        }
    }

    if (role == Qt::FontRole && !ticker.enabled) {
        QFont font = QGuiApplication::font();
        font.setItalic(true);
        return font;
    }

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case SymbolColumn:
            return ticker.symbol;
        case NameColumn:
            return ticker.name.isEmpty() ? quote.name : ticker.name;
        case PriceColumn:
            return row.hasQuote ? formatPrice(quote.price) : QStringLiteral("\u2014");
        case ChangeColumn:
            if (!row.hasQuote) return QStringLiteral("\u2014");
            return QStringLiteral("%1%2")
                .arg(quote.change > 0 ? QStringLiteral("+") : QString(),
                     formatPrice(quote.change));
        case PercentColumn:
            if (!row.hasQuote) return QStringLiteral("\u2014");
            return QStringLiteral("%1%2%")
                .arg(quote.percent > 0 ? QStringLiteral("+") : QString(),
                     QString::number(quote.percent, 'f', 2));
        case UpdatedColumn:
            if (!row.hasQuote) return QStringLiteral("\u2014");
            return QDateTime::fromSecsSinceEpoch(quote.fetchedAt)
                .toString(QStringLiteral("HH:mm:ss"));
        default:
            break;
        }
    }

    if (role == Qt::ToolTipRole) {
        QStringList lines;
        lines << ticker.symbol;
        if (!ticker.name.isEmpty()) lines << ticker.name;
        else if (!quote.name.isEmpty()) lines << quote.name;
        if (!ticker.enabled) lines << QStringLiteral("Paused (quotes disabled)");
        if (row.hasQuote) {
            lines << QStringLiteral("Updated %1")
                         .arg(QDateTime::fromSecsSinceEpoch(quote.fetchedAt)
                                  .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
            if (!quote.state.isEmpty()) lines << QStringLiteral("Market: %1").arg(quote.state);
        }
        if (!ticker.note.isEmpty()) lines << QStringLiteral("Note: %1").arg(ticker.note);
        return lines.join(QLatin1Char('\n'));
    }

    return {};
}

QVariant TickerTableModel::headerData(int section, Qt::Orientation orientation,
                                      int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case SymbolColumn: return QStringLiteral("Symbol");
    case NameColumn: return QStringLiteral("Name");
    case PriceColumn: return QStringLiteral("Price");
    case ChangeColumn: return QStringLiteral("Change");
    case PercentColumn: return QStringLiteral("Change %");
    case UpdatedColumn: return QStringLiteral("Updated");
    default: return {};
    }
}
