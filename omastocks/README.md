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

## Quote monitor (Econograph + ggnative)

`quotes_monitor.json` is an Econograph project that reads the SQLite database
and renders two ggnative graphs:

- **prices** — faceted daily close history for every ticker in `symbols`
  (loaded from `candles` with interval `1d`);
- **quotes** — latest quote snapshot per ticker (loaded from `quotes`),
  showing the daily change in percent coloured by direction.

Both graphs declare `interactive = true` so hover, zoom and pan are available.

### Run

1. Start QNesto with the omastocks plugin (Econograph and ggnative are found
   in `haylang-studio` automatically):

   ```bash
   ./build/qnesto --plugins-dir omastocks
   ```

   Leave it running so `stockdaemon` fills `~/.config/omastocks/omastocks.db`.
2. Open `omastocks/quotes_monitor.json` with **File -> Open Project...**.
3. Press **F5**, then double-click the `prices` or `quotes` output of the
   **Quotes monitor** node to open its graph.
4. Choose a refresh policy in the panel header (for example `5 s`) to reload
   the SQLite data continuously.

The watchlist is the `symbols` table. Add or remove tickers with SQLite and
restart QNesto so `stockdaemon` reloads the list:

```bash
sqlite3 ~/.config/omastocks/omastocks.db \
  "INSERT OR IGNORE INTO symbols(symbol, added_at) VALUES ('TSLA', strftime('%s','now'));"
```

`DB_PATH` at the top of the node script points to the database. Edit it to
monitor a different SQLite file; it expects the `symbols`, `quotes` and
`candles` tables described above.
