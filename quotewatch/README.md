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

The application opens automatically as a single `center` **Quote Watch** tab
when QNesto starts with this plugin loaded. Closing the tab keeps the
background daemon collecting enabled tickers; **Tools → Quote Watch**
(`Ctrl+Shift+Q`) reopens or focuses it.

The SQLite database lives at `~/.config/quotewatch/quotewatch.db`. Set
`QUOTEWATCH_DB` to point at a different file.

## Features

- **Ticker CRUD**: Add, Edit and Delete tickers (toolbar, context menu,
  `Insert`, `F2`, `Delete`). Fields: `symbol`, `name`, `note`, `enabled`.
  Symbols are normalized to uppercase and validated; changing a symbol clears
  that ticker's stored quotes and history after confirmation.
- **Watchlist table**: symbol, name, price, change, change %, last update.
  Sortable columns, live search (symbol/name/note), paused tickers shown
  dimmed in italics. Multi-selection uses the standard extended model:
  `Ctrl+Click` (or `Shift+Click`) selects several tickers; with two or more
  selected the plot area switches to a normalized comparison overlay and
  Edit/Delete apply only to a single selection.
- **Detail panel**: latest quote, day range, volume, market state, currency,
  note and chart.
- **Chart widget**: native candlestick/line chart with volume pane, OHLC
  crosshair readout, wheel zoom, drag pan and double-click reset. Ranges:
  `1D`, `5D`, `1M`, `6M`, `1Y`, `5Y` and `All` (daily history from
  2000-01-01). `Adj` toggles adjusted prices (adj close ratio applied to
  OHLC); `Log` toggles a logarithmic price axis with geometric ticks and
  linear fallback for non-positive data. A badge in the chart shows the
  active mode (`Raw/Adjusted · Linear/Log`).
- **Adjusted data and corporate actions**: `fetchChart` stores Yahoo's
  `adjclose` alongside OHLCV and persists dividends/splits in
  `corporate_actions`; the detail panel shows coverage, adjusted row count,
  action count, sources and last fetch time.
- **Hayashi tab**: a singleton `center` tab opened from the **Hayashi**
  toolbar button or **Tools → Quote Watch Hayashi** (`Ctrl+Shift+H`) with a
  script editor, `Run` (`Ctrl+Enter`/`F5`), session reset, open/save `.hay`
  files and a console output. It talks to a persistent `hay-server` session
  (requires Hayashi in `PATH` or `HAY_SERVER`); variables and models persist
  across runs until the session is reset.
- **`@LOAD` directive**: inside Hayashi scripts, `@LOAD(...)` reads stored
  candles directly from the SQLite buffer as a Hayashi DataFrame (read-only;
  scripts never modify the database). It works anywhere an expression is
  allowed and is resolved by quotewatch before sending the script:
  - `@LOAD(AAPL)` — all stored daily rows; default fields
    `date,open,high,low,close,adj_close,volume`.
  - `@LOAD(AAPL, start=2015-01-01, end=2025-12-31, interval=1d,
    fields=[date, adj_close, volume])`
  - `@LOAD([SPY, SQQQ], fields=[date, close])` — long format with a `ticker`
    column.
  - `@LOAD([SPY, SQQQ], wide=true, fields=[adj_close])` — aligned wide panel
    over common dates with columns `SPY_adj_close`, `SQQQ_adj_close`, etc.
  Allowed intervals: `15m`, `30m`, `1h`, `1d`, `1wk`; allowed fields: `date`,
  `ts`, `open`, `high`, `low`, `close`, `adj_close`, `volume`, `source`.
  Directives inside strings/comments are left untouched; errors report the
  original script line.
- **`@APPEND` directive (additive writes)**: a standalone statement that
  persists a Hayashi DataFrame back to the SQLite store without ever
  overwriting or deleting existing rows:
  ```hay
  res = some_transform(@LOAD(AAPL))
  @APPEND(res, ticker=AAPL, interval=1d)
  ```
  `ticker` is required; `interval` defaults to `1d`; `source` defaults to
  `hay`. Columns accept `date`/`ts`, `open, high, low, close, adj_close,
  volume` (missing OHLC/adj_close fall back to close; invalid rows are
  skipped). Writes use `INSERT OR IGNORE` keyed by `(ticker, interval, ts)`,
  so existing candles are never replaced. If the ticker does not exist it is
  created as a base-only ticker (`watched = 0`, not polled, hidden from the
  watchlist) and can still be read with `@LOAD`; adding the same symbol via
  **Add ticker** promotes it into the watchlist while keeping its stored data.
  The console reports `[store] @APPEND SYMBOL interval: N inserted, M
  skipped`; after inserts the chart/quality views refresh.
- **Data menu** (toolbar button or right-click): export the current range as
  CSV, import daily candles from CSV, export the whole watchlist as an aligned
  wide panel (raw or adjusted close), import a ticker list from CSV, inspect a
  detailed data quality report, backup the SQLite database and configure
  polling interval and quote-snapshot retention.
- **Comparison chart**: selecting two or more tickers in the watchlist
  (`Ctrl+Click`) plots them in the main plot area normalized to base 100 from
  the common start date, honoring the range, adjusted/raw and log-scale
  controls, with legend and hover readout. A dedicated summary panel below
  the chart (`Comparison summary`) shows a table with Ticker, Return,
  Vol (ann.), Max DD, β vs benchmark and ρ vs benchmark. It uses the first
  selected ticker as benchmark over overlapping dates; annualized volatility
  is the sample stddev of log returns annualized by median timestamp spacing
  with 252 trading days. The panel is hidden in single-ticker mode.
- **Chart continuity**: refreshing data for the same ticker/range keeps the
  current zoom/pan window; changing range resets to the full series.
- **Background daemon**: polls enabled tickers every 30 seconds, stores quote
  snapshots, backfills daily history since 2000 on add (and once for existing
  tickers after upgrade), and refreshes the `1Y` series every 15 minutes.
  Network errors keep the last good data and show an error in the status line.
- **SQLite as a buffer**: switching ranges or selecting a ticker reads stored
  candles immediately. When a request is needed, existing cache is reused and
  only a small recent window (`period1 = last cached candle - overlap` up to
  now) is fetched and merged with `INSERT OR REPLACE`; a full download only
  happens when the cache is empty or a ticker has not been backfilled yet.
  Ranges sharing an interval (`1Y`/`6M`/`All` share daily) share the same
  buffer and one in-flight request.

## Persistence

Everything read from the network is persisted in SQLite:

- `quotes`: one row per symbol per poll (`INSERT OR REPLACE` keyed by
  `(ticker_id, fetched_at)`); snapshots accumulate for as long as the ticker
  is enabled (at 30 s polling this is about 2,880 rows per ticker per day).
- `candles`: every OHLCV candle returned by `fetchChart`, keyed by
  `(ticker_id, interval, ts)`. Ranges share interval tables (`1d/6m/1y/all`
  use `1d`, `5d` uses `30m`, `1m` uses `1h`, `5y` uses `1wk`), and existing
  rows are replaced rather than duplicated. A ticker backfilled with `All`
  keeps the daily series from 2000 onward; the `1Y`/`6M` views filter that
  series by date, and the 15-minute refresh only adds/replaces recent rows.
- `tickers` and `settings` (including the `backfill:<id>` marker so the full
  history is not downloaded on every start).

Changing a ticker's symbol clears its quotes/candles and backfill marker;
deleting a ticker cascades to its quotes and candles. `quotes` history is
never pruned automatically.

## Layout

```text
quotewatch.cpp          plugin root, menu actions, singleton tabs, daemon
quote_service.*         polling, CRUD orchestration, feed/store wiring
quote_store.*           SQLite schema, migrations and queries
csv_io.*                CSV import/export (candles, panels, ticker lists)
load_directive.*        @LOAD parser and SQLite-to-Hayashi DataFrame builder
hay_client.*            persistent hay-server JSON-lines client
hayashi_widget.*        Hayashi script tab (editor, run, session, output)
comparison_chart.*      normalized multi-ticker overlay chart
yahoo_feed.*            asynchronous Yahoo Finance client (quotes + charts)
quote_types.*           Ticker/Quote/Candle/action/quality structs
quote_watch_widget.*    main widget (toolbar, table, detail panel)
ticker_model.*          QAbstractTableModel for the watchlist
ticker_dialog.*         Add/Edit ticker dialog
chart_view.*            QPainter candlestick/line chart
```

## SQLite schema (version 4)

```sql
tickers(id, symbol UNIQUE, name, note, enabled, watched, created_at, updated_at)
quotes(ticker_id, fetched_at, name, price, change, percent, currency, state,
       day_high, day_low, volume, PRIMARY KEY (ticker_id, fetched_at))
candles(ticker_id, interval, ts, open, high, low, close, adj_close, volume,
        source, fetched_at, PRIMARY KEY (ticker_id, interval, ts))
corporate_actions(ticker_id, ts, kind, value, PRIMARY KEY (ticker_id, kind, ts))
settings(key, value)
```

Databases created by earlier versions are migrated in place (`ALTER TABLE`,
synthetic `adj_close = close` rows are invalidated, `backfill:*` markers are
cleared so one full refresh downloads real adjusted closes and corporate
actions, `tickers.watched` defaults to 1); `PRAGMA user_version` records
schema version 4. `watched = 0` marks data-only tickers created by `@APPEND`
that exist in the database but are not part of the watchlist. Foreign keys
are enabled (`ON DELETE CASCADE`), so deleting a ticker removes its quotes,
candles and actions. The database runs in WAL mode.

`settings` keys: `poll_interval` (seconds, default 30, 6–3600),
`quotes_retention_days` (0 = keep all), and `backfill:<id>` markers.

## CSV format

Exports/imports daily candles with the header:

```text
ts,date,open,high,low,close,adj_close,volume,source,fetched_at
```

Import also accepts common aliases (`date`/`datetime`/`ts`, `o/h/l/c`,
`adj_close`, `vol`), comma or semicolon delimiters and ISO dates or epoch
timestamps. Invalid rows are skipped and reported. Imported data is stored
as interval `1d` with per-row `source` and marks the ticker as backfilled so
a full Yahoo download does not overwrite it.

## Tests

```bash
cd quotewatch/tests && ./run.sh
```

Covers schema migrations (legacy and v2), CRUD/cascade, adjusted data and
corporate actions, quality reports, quote retention, backup, CSV
roundtrip/import/export, wide panel export, ticker-list import, normalized
comparison series, watchlist multi-selection switching the plot to the
comparison chart, chart zoom preservation, linear/log scale math, @LOAD
directive parsing/data frames, @APPEND additive writes/collision rules/base
ticker promotion, hay-server session execution and offscreen widget smoke
tests.
