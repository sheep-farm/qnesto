// SPDX-License-Identifier: LGPL-3.0-or-later
#!/usr/bin/env node
// Compares the wasm session against hay-server for the exact programs the
// econograph canvas generates. Run through build_wasm.sh.

const path = require("path");
const { spawnSync } = require("child_process");

const wasmDir = process.env.WASM_DIR || path.join(__dirname, "build", "wasm");
const server = process.env.HAY_SERVER || "hay-server";

const { WasmSession } = require(path.join(wasmDir, "hayashi_lang.js"));

// Avoid a perfect fit: a degenerate R2 makes log-likelihood and the
// information criteria dominate last-bit differences between architectures.
const DATA_SOURCE =
  "input df x y\n1 3\n2 6\n3 7\n4 11\nend\n__n1_out_1 = df";
const MODEL_SOURCE = "__n2_in_1\n__n2_out_1 = ols(y ~ x, __n2_in_1)";

function summary(session, name) {
  return JSON.parse(session.get_summary_json(name));
}

function runWasm() {
  const session = new WasmSession();
  const data = JSON.parse(session.run(DATA_SOURCE));
  const dataSummary = summary(session, "__n1_out_1");
  const refError = session.set_input_ref("__n2_in_1", "__n1_out_1");
  const model = JSON.parse(session.run(MODEL_SOURCE));
  const modelSummary = summary(session, "__n2_out_1");
  const modelEnvelope = JSON.parse(session.get_output_json("__n2_out_1"));
  const dataEnvelope = JSON.parse(session.get_output_json("__n1_out_1"));
  return {
    data: { error: data.error, summary: dataSummary, frame: dataEnvelope },
    ref: refError,
    model: {
      error: model.error,
      summary: modelSummary,
      frame: modelEnvelope,
    },
  };
}

function runNative() {
  const requests = [
    { id: 1, cmd: "create" },
    { id: 2, cmd: "execute", session: "s1", source: DATA_SOURCE, outputs: ["__n1_out_1"] },
    { id: 3, cmd: "get_summary", session: "s1", name: "__n1_out_1" },
    {
      id: 4,
      cmd: "execute",
      session: "s1",
      source: MODEL_SOURCE,
      inputs: { __n2_in_1: { ref: "__n1_out_1" } },
      outputs: ["__n2_out_1"],
    },
    { id: 5, cmd: "get_summary", session: "s1", name: "__n2_out_1" },
    { id: 6, cmd: "get", session: "s1", name: "__n2_out_1" },
    { id: 7, cmd: "get", session: "s1", name: "__n1_out_1" },
  ];
  const payload = requests.map((request) => JSON.stringify(request)).join("\n") + "\n";
  const completed = spawnSync(server, [], { input: payload, encoding: "utf8" });
  if (completed.error) {
    console.error(`cannot run ${server}: ${completed.error.message}`);
    process.exit(2);
  }
  const byId = new Map(
    completed.stdout
      .split("\n")
      .filter(Boolean)
      .map((line) => JSON.parse(line))
      .map((response) => [response.id, response])
  );
  return {
    data: {
      error: byId.get(2).result.error,
      summary: byId.get(3).result,
      frame: byId.get(7).result,
    },
    ref: "",
    model: {
      error: byId.get(4).result.error,
      summary: byId.get(5).result,
      frame: byId.get(6).result,
    },
  };
}

// Numeric parity across architectures is approximate: OLS on wasm32 and
// x86_64 can differ in the last bits. Summaries must match exactly.
function compare(actual, expected, where, errors) {
  if (typeof expected === "number" && typeof actual === "number") {
    const scale = Math.max(1, Math.abs(expected));
    if (Math.abs(actual - expected) > 1e-9 * scale)
      errors.push(`${where}: ${actual} != ${expected}`);
    return;
  }
  if (Array.isArray(expected)) {
    if (!Array.isArray(actual) || actual.length !== expected.length) {
      errors.push(`${where}: array shape differs`);
      return;
    }
    expected.forEach((value, index) =>
      compare(actual[index], value, `${where}[${index}]`, errors)
    );
    return;
  }
  if (expected && typeof expected === "object") {
    if (!actual || typeof actual !== "object") {
      errors.push(`${where}: expected an object`);
      return;
    }
    for (const key of Object.keys(expected))
      compare(actual[key], expected[key], `${where}.${key}`, errors);
    return;
  }
  if (actual !== expected) errors.push(`${where}: '${actual}' != '${expected}'`);
}

const wasm = runWasm();
const native = runNative();
const errors = [];
for (const key of ["data", "model"]) {
  compare(wasm[key].summary, native[key].summary, `${key}.summary`, errors);
  compare(wasm[key].error, native[key].error, `${key}.error`, errors);
}
compare(wasm.data.frame.columns, native.data.frame.columns, "data.columns", errors);
for (const field of ["terms", "estimate", "stdError", "pValue", "stats", "summary", "modelType"]) {
  compare(wasm.model.frame[field], native.model.frame[field], `model.${field}`, errors);
}
if (wasm.ref !== "")
  errors.push(`ref: set_input_ref failed: '${wasm.ref}'`);

if (errors.length) {
  console.error(`[FAIL] wasm parity (${errors.length} differences)`);
  for (const error of errors) console.error(`  ${error}`);
  process.exit(1);
}
console.log("[PASS] wasm matches hay-server for the demo graph");
console.log(`  ${JSON.stringify(wasm.data.summary)}`);
console.log(`  ${JSON.stringify(wasm.model.summary)}`);
console.log(`  estimates: ${JSON.stringify(wasm.model.frame.estimate)}`);
