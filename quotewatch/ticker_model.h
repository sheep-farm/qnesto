// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QVector>

class TickerTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column {
        SymbolColumn = 0,
        NameColumn,
        PriceColumn,
        ChangeColumn,
        PercentColumn,
        UpdatedColumn,
        ColumnCount
    };
    enum Role {
        SortRole = Qt::UserRole + 1,
        TickerIdRole,
        TickerEnabledRole
    };

    struct Row {
        Ticker ticker;
        Quote quote;
        bool hasQuote = false;
    };

    explicit TickerTableModel(QObject* parent = nullptr);

    void setRows(const QVector<Ticker>& tickers, const QHash<int, Quote>& quotes);
    int rowForId(int tickerId) const;
    int idAt(int row) const;
    const Row* rowAt(int row) const;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    QVector<Row> rows_;
};
