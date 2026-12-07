// SPDX-License-Identifier: LGPL-3.0-or-later
// Headless smoke test: loads the wasm app, waits for Qt to boot and exercises
// the Hayashi data plane through window.qnestoHay.
const base = `http://127.0.0.1:${process.env.CDP_PORT || "9222"}`;
const pageUrl = process.env.QNESTO_URL || "http://127.0.0.1:8123/index.html";

function delay(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

const targets = await (await fetch(base + "/json")).json();
const page = targets.find((target) => target.type === "page");
if (!page) {
  console.error("no page target");
  process.exit(2);
}

const socket = new WebSocket(page.webSocketDebuggerUrl);
let nextId = 1;
const pending = new Map();
const consoleErrors = [];

socket.addEventListener("message", (event) => {
  const message = JSON.parse(event.data);
  if (message.id && pending.has(message.id)) {
    pending.get(message.id)(message);
    pending.delete(message.id);
    return;
  }
  if (message.method === "Runtime.consoleAPICalled" &&
      (message.params.type === "error" || message.params.type === "warning")) {
    consoleErrors.push(message.params.args.map((arg) => arg.value ?? arg.description).join(" "));
  }
  if (message.method === "Runtime.exceptionThrown") {
    consoleErrors.push(message.params.exceptionDetails.text);
  }
});

await new Promise((resolve) => socket.addEventListener("open", resolve));

function send(method, params = {}) {
  const id = nextId++;
  socket.send(JSON.stringify({ id, method, params }));
  return new Promise((resolve) => pending.set(id, resolve));
}

async function evaluate(expression) {
  const response = await send("Runtime.evaluate", {
    expression,
    awaitPromise: true,
    returnByValue: true,
  });
  if (response.result?.exceptionDetails) {
    throw new Error(response.result.exceptionDetails.text);
  }
  return response.result?.result?.value;
}

await send("Runtime.enable");
await send("Page.enable");
await send("Page.navigate", { url: pageUrl });

let loaded = false;
for (let attempt = 0; attempt < 120; ++attempt) {
  await delay(500);
  loaded = await evaluate("window.__qnestoLoaded === true").catch(() => false);
  if (loaded) break;
  const failed = await evaluate("window.__qnestoError || null").catch(() => null);
  if (failed) {
    console.error("startup failed:", failed);
    process.exit(1);
  }
}

if (!loaded) {
  console.error("Qt did not finish loading within 60s");
  console.error("console:", consoleErrors.slice(0, 10));
  process.exit(1);
}

const rendered = await evaluate(`(() => {
  const host = document.getElementById('qt-shadow-container');
  const root = host && host.shadowRoot;
  return !!root && root.querySelectorAll('canvas').length > 0;
})()`);
const hayashi = await evaluate(`
  (() => {
    if (!window.qnestoHay) return null;
    const data = JSON.parse(window.qnestoHay.execute({
      source: "input df x y\\n1 3\\n2 6\\n3 7\\n4 11\\nend\\n__demo_data = df",
      inputs: {},
      outputs: ["__demo_data"],
    }));
    const model = JSON.parse(window.qnestoHay.execute({
      source: "__demo_in\\n__demo_model = ols(y ~ x, __demo_in)",
      inputs: { __demo_in: { ref: "__demo_data" } },
      outputs: ["__demo_model"],
    }));
    return {
      dataError: data.error,
      dataKind: data.outputs.__demo_data && data.outputs.__demo_data.kind,
      modelError: model.error,
      modelType: model.outputs.__demo_model && model.outputs.__demo_model.modelType,
      estimate: model.outputs.__demo_model && model.outputs.__demo_model.estimate,
    };
  })()
`);

console.log(JSON.stringify({ loaded, rendered, hayashi, consoleErrors }, null, 2));
process.exit(0);
