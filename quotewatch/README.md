# Quote Watch

A standalone quote-tracking application plugin for QNesto. It owns its data
collection, SQLite database and UI; it does not depend on omastocks,
econograph or ggnative.

## Running

```bash
cd quotewatch && ./build.sh && cd ..
./build/qnesto --plugins-dir quotewatch
```

An explicit `--plugins-dir` selects only that plugin set, so this command loads
quotewatch alone (no haylang-studio, econograph or ggnative).

Open the application from **Tools → Quote Watch** (`Ctrl+Shift+Q`). It opens as
a single `center` tab; closing the tab keeps the background daemon collecting
enabled tickers. Opening the menu item again reuses the same tab.

The SQLite database lives at `~/.config/quotewatch/quotewatch.db`. Set
`QUOTEWATCH_DB` to point at a different file.

## Features

- **Ticker CRUD**: Add, Edit and Delete tickers (toolbar, context menu,
  `Insert`, `F2`, `Delete`). Fields: `symbol`, `name`, `note`, `enabled`.
  Symbols are normalized to uppercase and validated; changing a symbol clears
  that ticker's stored quotes and history after confirmation.
- **Watchlist table**: symbol, name, price, change, change %, last update.
  Sortable columns, live search (symbol/name/note) and paused tickers shown
  dimmed in italics.
- **Detail panel**: latest quote, day range, volume, market state, currency,
  note and chart.
- **Chart widget**: native candlestick/line chart with volume pane, OHLC
  crosshair readout, wheel zoom, drag pan and double-click reset. Ranges:
  `1D`, `5D`, `1M`, `6M`, `1Y`, `5Y`.
- **Background daemon**: polls enabled tickers every 30 seconds, stores quote
  snapshots, fetches daily history on add and refreshes the `1Y` series every
  15 minutes. Network errors keep the last good data and show an error in the
  status line.

## Layout

```text
quotewatch.cpp          plugin root, menu action, singleton center tab, daemon
quote_service.*         polling, CRUD orchestration, feed/store wiring
quote_store.*           SQLite schema and queries
yahoo_feed.*            asynchronous Yahoo Finance client (quotes + charts)
quote_types.*           Ticker/Quote/Candle structs and helpers
quote_watch_widget.*    main widget (toolbar, table, detail panel)
ticker_model.*          QAbstractTableModel for the watchlist
ticker_dialog.*         Add/Edit ticker dialog
chart_view.*            QPainter candlestick/line chart
```

## SQLite schema

```sql
tickers(id, symbol UNIQUE, name, note, enabled, created_at, updated_at)
quotes(ticker_id, fetched_at, name, price, change, percent, currency, state,
       day_high, day_low, volume, PRIMARY KEY (ticker_id, fetched_at))
candles(ticker_id, interval, ts, open, high, low, close, volume,
        PRIMARY KEY (ticker_id, interval, ts))
settings(key, value)
```

Foreign keys are enabled (`ON DELETE CASCADE`), so deleting a ticker removes
its quotes and candles. `poll_interval` in `settings` controls the poll
cadence in seconds (default 30, clamped to 6–3600).
