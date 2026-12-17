// SPDX-License-Identifier: MIT
// Boots a built Shimmy web bundle in headless Chromium/Chrome over CDP and asserts SMOKE PASS.
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const bundleDir = process.argv[2];
if (!bundleDir) {
  console.error("usage: node tests/web/boot_check.mjs <bundle-dir> [browser-bin]");
  process.exit(2);
}

const browser = process.argv[3] || process.env.CHROME_BIN || "google-chrome";
const httpPort = Number(process.env.SMOKE_HTTP_PORT || 8765);
const cdpPort = Number(process.env.SMOKE_CDP_PORT || 9222);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), "shimmy-wasm-ci-"));
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const server = spawn("python3", [path.join(bundleDir, "serve.py"), String(httpPort), bundleDir], {
  stdio: "ignore",
});
const chrome = spawn(
  browser,
  [
    "--headless=new",
    "--no-sandbox",
    "--disable-dev-shm-usage",
    "--use-angle=swiftshader",
    "--enable-unsafe-swiftshader",
    "--ignore-gpu-blocklist",
    "--autoplay-policy=no-user-gesture-required",
    "--window-size=1280,800",
    `--remote-debugging-port=${cdpPort}`,
    `--user-data-dir=${profile}`,
    "about:blank",
  ],
  { stdio: "ignore" }
);

let failed = false;
try {
  let page = null;
  for (let i = 0; i < 80; i++) {
    try {
      const res = await fetch(`http://127.0.0.1:${cdpPort}/json`);
      if (res.ok) {
        const targets = await res.json();
        page = targets.find((t) => t.type === "page" && t.webSocketDebuggerUrl);
        if (page) break;
      }
    } catch {}
    await sleep(250);
  }
  if (!page) throw new Error("headless browser did not expose a CDP page target");

  const ws = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    ws.addEventListener("open", resolve, { once: true });
    ws.addEventListener("error", reject, { once: true });
  });

  let nextId = 0;
  const pending = new Map();
  const logs = [];
  ws.addEventListener("message", (event) => {
    const msg = JSON.parse(event.data);
    if (msg.id && pending.has(msg.id)) {
      pending.get(msg.id)(msg);
      pending.delete(msg.id);
    } else if (msg.method === "Runtime.consoleAPICalled") {
      logs.push(msg.params.args.map((a) => a.value ?? a.description ?? "").join(" "));
    } else if (msg.method === "Runtime.exceptionThrown") {
      logs.push("EXCEPTION: " + (msg.params.exceptionDetails.exception?.description || msg.params.exceptionDetails.text));
    }
  });

  const send = (method, params = {}) =>
    new Promise((resolve) => {
      const id = ++nextId;
      pending.set(id, resolve);
      ws.send(JSON.stringify({ id, method, params }));
    });

  await send("Runtime.enable");
  await send("Page.enable");
  await send("Page.navigate", { url: `http://127.0.0.1:${httpPort}/` });

  let title = "";
  let isolated = false;
  for (let i = 0; i < 60; i++) {
    const t = await send("Runtime.evaluate", { expression: "document.title" });
    title = String(t.result?.result?.value ?? "");
    const iso = await send("Runtime.evaluate", { expression: "Boolean(self.crossOriginIsolated)" });
    isolated = Boolean(iso.result?.result?.value);
    if (title === "SMOKE PASS" || title === "SMOKE FAIL") break;
    await sleep(500);
  }

  console.log(`TITLE=${title} ISOLATED=${isolated}`);
  for (const line of logs) console.log(line);
  if (title !== "SMOKE PASS" || !isolated) {
    failed = true;
  }
  ws.close();
} finally {
  chrome.kill("SIGKILL");
  server.kill("SIGKILL");
  fs.rmSync(profile, { recursive: true, force: true });
}

if (failed) process.exit(1);
