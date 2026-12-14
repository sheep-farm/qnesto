# omastocks

Data collection plugin for QNesto. It polls Yahoo Finance for quotes and
daily OHLC history, stores them in SQLite and publishes the latest quotes on
the bus. Visualization is out of scope; use `ggnative` to plot the data.

## Plugin

`stockdaemon` runs in the background. On start it opens
`~/.config/omastocks/omastocks.db`, creates the schema and seeds `symbols`
with a default watchlist if the table is empty. It refreshes quotes every
60 seconds and OHLC history (`1y`, daily) every 15 minutes.

## Bus channels

- `stocks.quotes` — `QVariantList` of maps with `symbol`, `name`, `price`,
  `change`, `percent`, `currency`, `state`.
- `stocks.status` — `"ok"` or `"error <detail>"`.

## SQLite schema

- `symbols(symbol TEXT PRIMARY KEY, added_at INTEGER NOT NULL)`
- `quotes(symbol, fetched_at, name, price, change, percent, currency, state)`
  — quote snapshots, primary key `(symbol, fetched_at)`.
- `candles(symbol, interval, ts, open, high, low, close, volume)`
  — OHLCV history, primary key `(symbol, interval, ts)`.
