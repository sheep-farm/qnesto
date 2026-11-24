# Econograph tests

## Native probe

```sh
./run.sh
./run.sh ../examples/ols_demo.json
```

`run.sh` builds a probe plugin in `build/` and runs it through the QNesto host
with the offscreen platform. The probe covers the engine parser, macro
events, feedback inputs, the `hay-server` data plane and the canvas run loop.
A project path additionally runs that project and compares its outputs with
`<project>.expected.json`, which maps a node title to the expected
`portValueText` for each output.

The probe uses `hay-server` from `PATH` (or `HAY_SERVER`); without it the
canvas falls back to the one-shot `hay` process.

## wasm parity

```sh
./build_wasm.sh
```

Requirements:

- `wasm32-unknown-unknown` standard library (`rust-wasm` on Arch);
- `wasm-bindgen` CLI with the exact version from Hayashi's `Cargo.lock`;
- Hayashi sources in `~/Documents/hayashi` (override with `HAYASHI_DIR`);
- `hay-server` in `PATH`.

The script rebuilds the Hayashi wasm library, generates Node bindings in
`build/wasm/` and compares a DataFrame -> OLS graph against `hay-server`.
Summaries must match exactly; numbers are compared with a relative tolerance
of `1e-9`, because wasm32 and x86_64 may differ in the last bits. A perfect
fit is avoided on purpose: there the log-likelihood and information criteria
amplify those last bits.
