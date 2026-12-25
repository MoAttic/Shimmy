// SPDX-License-Identifier: MIT
/* Runs the smoke bundle in a real headless Chromium, as its own page and embedded in another one.
 *   node page_test.mjs <chromium> <bundle folder> [folder for screenshots]
 * It serves the bundle itself and speaks the DevTools protocol, so it needs no package. */
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createHash, randomBytes } from "node:crypto";
import { once } from "node:events";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { basename, extname, join } from "node:path";
import { createInterface } from "node:readline";

const [browserPath, bundle, shots] = process.argv.slice(2);
const game = basename(bundle);
const TYPES = { ".html": "text/html", ".mjs": "text/javascript", ".wasm": "application/wasm" };
const EMBED = `<!doctype html><title>Outer page</title><input id="outer">
<div id="game" style="width:320px;height:240px"></div>
<script type="module">
import { mountShimmy } from "/game/shimmy-host.mjs";
window.host = await mountShimmy(document.querySelector("#game"), { module: "/game/${game}.mjs", title: "Embedded" });
</script>`;

/* /game/ has the isolation headers, /plain/ is the same bundle without them, /embed is an outer page. */
const server = createServer(async (request, response) => {
  const { pathname } = new URL(request.url, "http://localhost");
  const [, area, name] = pathname.split("/");
  if (area !== "plain") {
    response.setHeader("Cross-Origin-Opener-Policy", "same-origin");
    response.setHeader("Cross-Origin-Embedder-Policy", "require-corp");
  }
  try {
    const body = area === "embed" ? EMBED : await readFile(join(bundle, basename(name || "index.html")));
    response.setHeader("Content-Type", TYPES[extname(name || "index.html")] ?? "application/octet-stream");
    response.end(body);
  } catch {
    response.writeHead(404).end();
  }
});
server.listen(0, "127.0.0.1");
await once(server, "listening");
const origin = `http://localhost:${server.address().port}`;

async function eventually(what, probe) {
  const end = Date.now() + 20000;
  for (;;) {
    const value = await probe();
    if (value) return value;
    if (Date.now() > end) throw new Error(`Timed out: ${what}`);
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
}

class Browser {
  #socket;
  #session;
  #next = 1;
  #waiting = new Map();
  log = [];
  downloads = [];

  static async launch(folder, flags) {
    const browser = new Browser();
    browser.process = spawn(browserPath, [
      "--headless=new", "--no-sandbox", "--disable-dev-shm-usage", "--remote-debugging-port=0", "--no-first-run",
      "--autoplay-policy=document-user-activation-required", `--user-data-dir=${folder}`, ...flags, "about:blank",
      /* Chromium opens a socket in its temporary folder, and a socket path takes 107 bytes at most. */
    ], { stdio: ["ignore", "ignore", "pipe"], env: { ...process.env, TMPDIR: "/tmp" } });
    let address;
    for await (const line of createInterface(browser.process.stderr))
      if ((address = line.match(/DevTools listening on (\S+)/)?.[1])) break;
    assert(address, "Chromium did not start");
    browser.process.stderr.resume();
    browser.#socket = new WebSocket(address);
    await once(browser.#socket, "open");
    browser.#socket.addEventListener("message", ({ data }) => browser.#receive(JSON.parse(data)));
    const { targetInfos } = await browser.send("Target.getTargets");
    const { targetId } = targetInfos.find(({ type }) => type === "page");
    browser.#session = (await browser.send("Target.attachToTarget", { targetId, flatten: true })).sessionId;
    for (const domain of ["Runtime", "Page", "DOM"]) await browser.send(`${domain}.enable`);
    return browser;
  }

  #receive({ id, result, error, method, params }) {
    if (id) {
      const { resolve, reject, call } = this.#waiting.get(id);
      this.#waiting.delete(id);
      if (error) reject(new Error(`${call}: ${error.message}`));
      else resolve(result);
    }
    if (method === "Runtime.consoleAPICalled") this.log.push(params.args.map((arg) => arg.value ?? arg.description).join(" "));
    if (method === "Runtime.exceptionThrown") this.log.push(`exception ${params.exceptionDetails.exception?.description}`);
    if (method === "Browser.downloadProgress" && params.state === "completed") this.downloads.push(params.guid);
  }

  send(method, params = {}) {
    const id = this.#next++;
    const sessionId = method.startsWith("Browser.") ? undefined : this.#session;
    this.#socket.send(JSON.stringify({ id, method, params, sessionId }));
    return new Promise((resolve, reject) => this.#waiting.set(id, { resolve, reject, call: method }));
  }

  async evaluate(expression) {
    const { result, exceptionDetails } = await this.send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  }

  async open(path, width = 640, height = 480) {
    await this.resize(width, height);
    this.log.length = 0;
    await this.send("Page.navigate", { url: origin + path });
  }

  resize(width, height) {
    return this.send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 2, mobile: false });
  }

  said(text) {
    return eventually(`"${text}" in\n${this.log.join("\n")}`, () => this.log.some((line) => line.includes(text)));
  }

  count(text) {
    return this.log.filter((line) => line.includes(text)).length;
  }

  async key(key, code, keyCode) {
    for (const type of ["rawKeyDown", "keyUp"])
      await this.send("Input.dispatchKeyEvent", { type, key, code, windowsVirtualKeyCode: keyCode });
  }

  async click(x, y) {
    for (const type of ["mousePressed", "mouseReleased"])
      await this.send("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: 1 });
  }

  async shoot(name) {
    if (!shots) return;
    const { data } = await this.send("Page.captureScreenshot", { format: "png" });
    await writeFile(join(shots, `${name}.png`), Buffer.from(data, "base64"));
  }

  async close() {
    const ended = once(this.process, "exit");
    this.send("Browser.close").catch(() => {});
    await ended;
  }
}

const scratch = await mkdtemp(join(tmpdir(), "shimmy-page-"));
const inboxFile = (name) => `navigator.storage.getDirectory().then((d) => d.getDirectoryHandle("inbox"))
  .then((d) => d.getFileHandle("${name}")).then((h) => h.getFile())`;
const visible = (card) => `document.querySelector(".shimmy-${card}")?.hidden === false`;
const crashText = `document.querySelector(".shimmy-crash").innerText`;

/* The game loop keeps printing behind the crash card, so passing output does not show a healthy page. */
async function noCrash(browser) {
  assert(!(await browser.evaluate(visible("crash"))), await browser.evaluate(crashText));
}

async function standalone(browser, api) {
  await browser.open("/game/index.html?stay");
  await browser.said("SMOKE PASS");
  assert.equal(browser.count("SMOKE FAIL"), 0);
  assert(browser.count(`graphics ${api}`), browser.log.join("\n"));
  assert.equal(await browser.evaluate("document.title"), "Shimmy smoke");

  /* One canvas pixel for each device pixel, at the start and after a resize. */
  assert.equal(await browser.evaluate(`document.querySelector("canvas").width`), 1280);
  await browser.resize(800, 600);
  await browser.said("pixels 1600x1200");
  await browser.shoot("runtime");

  /* Escape is no gesture. A click is one, and it also locks the pointer. */
  await browser.key("Escape", "Escape", 27);
  await browser.said("key Escape");
  assert.equal(browser.count("audio unlocked"), 0);
  await browser.click(400, 300);
  await browser.said("audio unlocked");
  await browser.said("capture 1");
  await eventually("pointer lock", () => browser.evaluate(`document.pointerLockElement?.tagName === "CANVAS"`));
  await browser.evaluate("document.exitPointerLock()");

  /* A file of three chunks arrives whole. A wrong type is refused in words. */
  const bytes = randomBytes(9 * 1024 * 1024 + 7);
  const big = join(scratch, "big.bin");
  await writeFile(big, bytes);
  await writeFile(join(scratch, "notes.txt"), "no");
  const pick = async (file) => {
    const { root } = await browser.send("DOM.getDocument");
    const { nodeId } = await browser.send("DOM.querySelector", { nodeId: root.nodeId, selector: "input[type=file]" });
    await browser.send("DOM.setFileInputFiles", { nodeId, files: [file] });
  };
  for (let round = 1; round <= 2; round++) {
    await pick(big);
    await eventually("the upload", () => browser.count(`upload /persist/inbox/big.bin ${bytes.length}`) === round);
  }
  const digest = await browser.evaluate(`${inboxFile("big.bin")}.then((f) => f.arrayBuffer())
    .then((b) => crypto.subtle.digest("SHA-256", b)).then((d) => new Uint8Array(d).toHex?.() ?? [...new Uint8Array(d)].map((v) => v.toString(16).padStart(2, "0")).join(""))`);
  assert.equal(digest, createHash("sha256").update(bytes).digest("hex"));
  await pick(join(scratch, "notes.txt"));
  await browser.said("notes.txt is not a .bin file");

  /* A drop on the canvas reaches the inbox once and never the drop handler of SDL. */
  const drag = (type) => `{
    const data = new DataTransfer();
    data.items.add(new File(["dropped"], "drop.bin"));
    document.querySelector("canvas").dispatchEvent(new DragEvent("${type}", { dataTransfer: data, bubbles: true, cancelable: true }));
  }`;
  await browser.evaluate(drag("dragenter"));
  assert(await browser.evaluate(visible("drop")));
  await browser.shoot("dropzone");
  await browser.evaluate(drag("drop"));
  await browser.said("upload /persist/inbox/drop.bin 7");
  await eventually("the drop zone to close", async () => !(await browser.evaluate(visible("drop"))));

  /* The export holds the settings and not the inbox. */
  await browser.send("Browser.setDownloadBehavior", { behavior: "allowAndName", downloadPath: scratch, eventsEnabled: true });
  await browser.key("s", "KeyS", 83);
  const [guid] = await eventually("the download", () => browser.downloads.length && browser.downloads);
  const zip = await readFile(join(scratch, guid), "latin1");
  assert(zip.startsWith("PK\x03\x04") && zip.includes("settings") && zip.includes("count=7"));
  assert(!zip.includes("big.bin"));
  await noCrash(browser);

  /* The files are there on the next visit. An unfinished one is gone. */
  await browser.evaluate(`navigator.storage.getDirectory().then((d) => d.getDirectoryHandle("inbox"))
    .then((d) => d.getFileHandle("cut.bin.part", { create: true }))`);
  await browser.open("/game/index.html?stay");
  await browser.said("SMOKE PASS");
  assert.equal(await browser.evaluate(`${inboxFile("big.bin")}.then((f) => f.size)`), bytes.length);
  await eventually("the unfinished file to go", () => browser.evaluate(`${inboxFile("cut.bin.part")}.then(() => false, () => true)`));
}

async function embedded(browser) {
  await browser.open("/embed?stay", 700, 500);
  await browser.said("SMOKE PASS");
  await eventually("the host", () => browser.evaluate("!!window.host"));
  assert.equal(await browser.evaluate("host.canvas.width"), 640);
  await browser.evaluate(`document.querySelector("#game").style.width = "400px"`);
  await browser.said("pixels 800x480");

  /* Keys belong to the outer page until the player clicks the game. */
  await browser.evaluate(`document.querySelector("#outer").focus()`);
  await browser.key("a", "KeyA", 65);
  await browser.click(100, 150);
  await browser.key("b", "KeyB", 66);
  await browser.said("key B");
  assert.equal(browser.count("key A"), 0);
  await browser.evaluate("document.exitPointerLock()");
  await browser.send("Input.dispatchTouchEvent", { type: "touchStart", touchPoints: [{ x: 100, y: 150 }] });
  await browser.said("touches 1");

  /* An error of the outer page is not the game's. */
  await browser.evaluate(`setTimeout(() => { throw new Error("outer"); })`);
  await browser.said("outer");
  await noCrash(browser);
  await assert.rejects(browser.evaluate(`host.addFiles([new File(["x"], "x.bin")])`), /no inbox/);
}

async function refusals(browser) {
  await browser.open("/plain/index.html");
  await eventually("the refusal", () => browser.evaluate(visible("crash")));
  const refusal = await browser.evaluate(crashText);
  assert.match(refusal, /Cross-Origin-Opener-Policy is missing/);
  assert.match(refusal, /Cross-Origin-Embedder-Policy is missing/);

  await browser.open("/game/index.html?abort", 800, 600);
  await eventually("the crash card", () => browser.evaluate(visible("crash")));
  const crash = await browser.evaluate(crashText);
  assert.match(crash, /The program aborted/);
  assert.match(crash, /Intentional abort requested/);
  assert.match(crash, /Download saves/);
  await browser.shoot("crash");
}

const software = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"];
/* A WebGPU canvas needs SwiftShader as the Vulkan driver too. With ANGLE alone Chromium cannot always
 * back the swap chain texture, and then it loses the device. */
const webgpu = ["--enable-unsafe-webgpu", "--use-webgpu-adapter=swiftshader",
  "--enable-features=Vulkan", "--use-vulkan=swiftshader"];
try {
  /* Without a GPU, Chromium still has navigator.gpu but no adapter. The host has to see the difference. */
  for (const [api, flags] of [
    ["webgl2", []],
    ["webgpu", webgpu],
  ]) {
    const browser = await Browser.launch(join(scratch, api), [...software, ...flags]);
    try {
      await standalone(browser, api);
      await embedded(browser);
      await refusals(browser);
      console.log(`page test passed with ${api}`);
    } catch (error) {
      console.log(`page test failed with ${api}. The page said:\n${browser.log.join("\n")}`);
      throw error;
    } finally {
      await browser.close();
    }
  }
} finally {
  server.close();
  await rm(scratch, { recursive: true, force: true });
}
