// SPDX-License-Identifier: MIT
/* The browser host of a game built on the Shimmy runtime. The bundled page uses it, and so does any
 * other page that embeds a game:
 *
 *   import { mountShimmy } from "./shimmy-host.mjs";
 *   const host = await mountShimmy(document.querySelector("#game"), { module: "./game.mjs" });
 *
 * The container needs a size of its own. The host fills it with a canvas and its cards. */

const DEFAULTS = {
  module: null, // address of the module Emscripten wrote
  title: "Game",
  graphics: ["webgpu", "webgl2"], // the APIs the game can draw with, best first
  requestDevice: (adapter) => adapter.requestDevice(),
  inbox: null, // { accept: ".sav,.zip", chunkBytes: 4194304 } turns the drop zone on
  keyboard: "canvas", // "page" sends every key of the page to the game
};
const LOG_LINES = 60;
const PARTIAL = ".part";

const STYLE = `
.shimmy-host { position: relative; width: 100%; height: 100%; overflow: hidden; background: #000; color: #e8e8e8;
  font: 16px/1.4 system-ui, "Segoe UI", Roboto, sans-serif; }
.shimmy-host canvas { display: block; width: 100%; height: 100%; outline: none; touch-action: none; }
.shimmy-card { position: absolute; left: 50%; top: 50%; transform: translate(-50%, -50%); width: min(30rem, 90%);
  max-height: 90%; overflow: auto; box-sizing: border-box; background: #1b1b1f; border: 1px solid #44444c;
  border-radius: 10px; padding: 1.25rem 1.5rem; }
.shimmy-card h1 { margin: 0 0 .5rem; font-size: 1.15rem; }
.shimmy-card p { margin: .25rem 0; color: #bdbdc6; white-space: pre-line; }
.shimmy-card pre { max-height: 12rem; overflow: auto; background: #0d0d10; padding: .6rem; border-radius: 6px;
  font: 12px/1.35 ui-monospace, Consolas, monospace; white-space: pre-wrap; word-break: break-word; }
.shimmy-card button { margin: .5rem .5rem 0 0; padding: .45rem .9rem; border: 1px solid #5a5a66; border-radius: 6px;
  background: #2a2a31; color: inherit; font: inherit; cursor: pointer; }
.shimmy-card progress { width: 100%; margin-top: .75rem; accent-color: #f57873; }
.shimmy-drop { border-style: dashed; text-align: center; }
.shimmy-drop.shimmy-over { border-color: #f57873; background: #25191a; }
.shimmy-host [hidden] { display: none; }
`;

let canvases = 0;
let sheet = null;

/* A refusal the player can read. Any other error is a defect. */
export class HostError extends Error {
  name = "HostError";
}

function element(tag, properties = {}, ...children) {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children);
  return node;
}

function messageOf(reason) {
  return reason?.message || String(reason);
}

function readOptions(options) {
  for (const key of Object.keys(options))
    if (!(key in DEFAULTS)) throw new TypeError(`mountShimmy: unknown option ${key}`);
  const settings = { ...DEFAULTS, ...options };
  if (!settings.module) throw new TypeError("mountShimmy: module is required");
  if (!settings.graphics.length || settings.graphics.some((api) => api !== "webgpu" && api !== "webgl2"))
    throw new TypeError("mountShimmy: graphics takes webgpu and webgl2");
  if (settings.keyboard !== "page" && settings.keyboard !== "canvas")
    throw new TypeError("mountShimmy: keyboard is page or canvas");
  if (settings.inbox && !(settings.inbox.accept && settings.inbox.chunkBytes > 0))
    throw new TypeError("mountShimmy: inbox needs accept and chunkBytes");
  return settings;
}

/* Threads and shared memory exist only on a cross-origin isolated page. Names each cause it can see. */
export function isolationProblems({ secure, isolated, framed, coop, coep }) {
  if (isolated) return [];
  if (!secure) return ["The page must come from an https address or from localhost."];
  const policy = (value) => value?.split(";")[0].trim();
  const problems = [];
  if (policy(coop) !== "same-origin")
    problems.push(`Cross-Origin-Opener-Policy is ${coop ?? "missing"}. The server must send same-origin.`);
  if (policy(coep) !== "require-corp" && policy(coep) !== "credentialless")
    problems.push(`Cross-Origin-Embedder-Policy is ${coep ?? "missing"}. The server must send require-corp.`);
  if (framed)
    problems.push('The outer page must send both headers too, and its frame needs allow="cross-origin-isolated".');
  return problems.length ? problems : ["The browser did not isolate this page, although the server sent both headers."];
}

async function checkIsolation() {
  const env = { secure: isSecureContext, isolated: crossOriginIsolated, framed: window !== window.top };
  if (env.secure && !env.isolated) {
    const { headers } = await fetch(location.href, { method: "HEAD", cache: "no-store" });
    env.coop = headers.get("Cross-Origin-Opener-Policy");
    env.coep = headers.get("Cross-Origin-Embedder-Policy");
  }
  const problems = isolationProblems(env);
  if (problems.length) throw new HostError(`This page is not cross-origin isolated.\n${problems.join("\n")}`);
}

/* Opens the first API of the list that this browser can really use. */
export async function openGraphics(order, requestDevice, { gpu, hasWebGL2, note }) {
  for (const api of order) {
    if (api === "webgl2") {
      if (hasWebGL2()) return { api };
      note("WebGL2 is not available.");
      continue;
    }
    try {
      const adapter = await gpu?.requestAdapter();
      if (adapter) return { api, device: await requestDevice(adapter) };
      note(gpu ? "WebGPU has no adapter." : "WebGPU is not available.");
    } catch (error) {
      note(`WebGPU did not open: ${messageOf(error)}`);
    }
  }
  throw new HostError(`This browser has no graphics the game can use. It needs ${order.join(" or ")}.`);
}

function hasWebGL2() {
  const context = new OffscreenCanvas(1, 1).getContext("webgl2");
  context?.getExtension("WEBGL_lose_context")?.loseContext();
  return !!context;
}

/* The name a file gets in the inbox. Refuses a type the drop zone does not take. */
export function inboxName(name, accept) {
  const safe = name.replace(/[\\/:]/g, "_");
  const types = accept.split(",").map((type) => type.trim().toLowerCase());
  if (!types.some((type) => safe.toLowerCase().endsWith(type)))
    throw new HostError(`${name} is not a ${types.join(" or ")} file.`);
  return safe;
}

const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let bit = 0; bit < 8; bit++) n = n & 1 ? (n >>> 1) ^ 0xedb88320 : n >>> 1;
  return n;
});

async function crc32(blob) {
  const reader = blob.stream().getReader();
  let crc = 0xffffffff;
  for (let part = await reader.read(); !part.done; part = await reader.read())
    for (const byte of part.value) crc = CRC_TABLE[(crc ^ byte) & 0xff] ^ (crc >>> 8);
  return (crc ^ 0xffffffff) >>> 0;
}

function record(size, fields) {
  const view = new DataView(new ArrayBuffer(size));
  for (const [offset, bytes, value] of fields)
    if (bytes === 2) view.setUint16(offset, value, true);
    else view.setUint32(offset, value, true);
  return view.buffer;
}

/* Packs { name, file } entries into an uncompressed zip. The file bytes stay in the Blobs, so a large
 * save never sits whole in memory. */
export async function zipFiles(entries) {
  const total = entries.reduce((sum, { file }) => sum + file.size, 0);
  if (entries.length > 0xfffe || total > 0xf0000000) throw new HostError("The saves are too large for one zip file.");
  const parts = [];
  const directory = [];
  let offset = 0;
  let directorySize = 0;
  for (const { name, file } of entries) {
    const path = new TextEncoder().encode(name);
    const when = new Date(file.lastModified);
    const time = (when.getHours() << 11) | (when.getMinutes() << 5) | (when.getSeconds() >> 1);
    const date = ((when.getFullYear() - 1980) << 9) | ((when.getMonth() + 1) << 5) | when.getDate();
    const crc = await crc32(file);
    /* Version 2.0, UTF-8 names, no compression. The local and the central header share these fields. */
    const shared = (at) => [
      [at, 2, 20], [at + 2, 2, 0x0800], [at + 4, 2, 0], [at + 6, 2, time], [at + 8, 2, date],
      [at + 10, 4, crc], [at + 14, 4, file.size], [at + 18, 4, file.size], [at + 22, 2, path.length],
    ];
    parts.push(record(30, [[0, 4, 0x04034b50], ...shared(4)]), path, file);
    directory.push(record(46, [[0, 4, 0x02014b50], [4, 2, 20], ...shared(6), [42, 4, offset]]), path);
    offset += 30 + path.length + file.size;
    directorySize += 46 + path.length;
  }
  const end = record(22, [
    [0, 4, 0x06054b50], [8, 2, entries.length], [10, 2, entries.length], [12, 4, directorySize], [16, 4, offset],
  ]);
  return new Blob([...parts, ...directory, end], { type: "application/zip" });
}

/* Lists every file below an OPFS folder. The top folders named in skip stay out. */
export async function listFiles(folder, skip = [], prefix = "") {
  const found = [];
  for await (const [name, handle] of folder.entries()) {
    if (skip.includes(name)) continue;
    if (handle.kind === "directory") found.push(...(await listFiles(handle, [], `${prefix}${name}/`)));
    else found.push({ name: prefix + name, file: await handle.getFile() });
  }
  return found;
}

class Host {
  #settings;
  #address;
  #module = null;
  #storage = null; // where the game mounted its storage
  #running = false;
  #crashed = false;
  #log = [];
  #root;
  #status;
  #crash;
  #drop = null;
  #uploads = Promise.resolve();
  #ending = new AbortController(); // takes every listener down with the game

  constructor(container, settings) {
    this.#settings = settings;
    this.#address = new URL(settings.module, document.baseURI);
    this.canvas = element("canvas", {
      id: `shimmy-canvas-${++canvases}`,
      tabIndex: settings.keyboard === "canvas" ? 0 : -1,
      ariaLabel: settings.title,
    });
    this.#status = this.#card("shimmy-status", element("p"));
    this.#status.role = "status";
    this.#crash = this.#buildCrash();
    this.#root = element("div", { className: "shimmy-host" }, this.canvas, this.#status, this.#crash.card);
    if (settings.inbox) {
      this.#drop = this.#buildDrop();
      this.#root.append(this.#drop.card);
    }
    if (!sheet) {
      sheet = new CSSStyleSheet();
      sheet.replaceSync(STYLE);
      document.adoptedStyleSheets.push(sheet);
    }
    container.append(this.#root);
  }

  /* A key pressed on a card belongs to the card. SDL listens on the page and would swallow it. */
  #card(name, ...children) {
    const card = element("section", { className: `shimmy-card ${name}`, hidden: true }, ...children);
    for (const type of ["keydown", "keypress", "keyup"]) card.addEventListener(type, (event) => event.stopPropagation());
    return card;
  }

  #button(text, action) {
    const button = element("button", { type: "button", textContent: text });
    button.addEventListener("click", action);
    return button;
  }

  #buildCrash() {
    const message = element("p", { className: "shimmy-message" });
    const log = element("pre");
    const reload = this.#button("Reload", () => location.reload());
    const copy = this.#button("Copy details", () =>
      navigator.clipboard
        .writeText(`${message.textContent}\n\n${log.textContent}\n\n${navigator.userAgent}`)
        .then(() => (copy.textContent = "Copied"), (error) => (copy.textContent = messageOf(error))),
    );
    const save = this.#button("Download saves", () => this.#exportOrTell());
    const card = this.#card("shimmy-crash", element("h1", { textContent: "The game stopped" }), message, log, copy, save, reload);
    card.role = "alertdialog";
    card.ariaLabel = "The game stopped";
    return { card, message, log, reload, save };
  }

  #buildDrop() {
    const { accept } = this.#settings.inbox;
    const picker = element("input", { type: "file", multiple: true, accept, hidden: true });
    picker.addEventListener("change", () => {
      const files = [...picker.files];
      picker.value = ""; // so the same file can be chosen again after a failure
      this.#receive(files);
    });
    const progress = element("progress", { max: 1, value: 0, hidden: true });
    const status = element("p", { role: "status" });
    const card = this.#card(
      "shimmy-drop",
      element("h1", { textContent: "Add your game files" }),
      element("p", {
        textContent: `Drop your ${accept.replaceAll(",", ", ")} files here, or choose them. They stay on this device and are kept between visits.`,
      }),
      picker,
      this.#button("Choose files", () => picker.click()),
      this.#button("Close", () => (card.hidden = true)),
      progress,
      status,
    );
    return { card, progress, status };
  }

  #remember(line) {
    this.#log.push(String(line));
    if (this.#log.length > LOG_LINES) this.#log.shift();
  }

  #note(line) {
    this.#remember(line);
    console.info(line);
  }

  #setStatus(text) {
    if (this.#crashed) return;
    this.#status.firstChild.textContent = text;
    this.#status.hidden = !text;
  }

  #stop() {
    this.#running = false;
    this.#ending.abort();
  }

  #fail(message) {
    if (this.#crashed) return;
    this.#crashed = true;
    this.#stop();
    this.#status.hidden = true;
    if (this.#drop) this.#drop.card.hidden = true;
    this.#crash.message.textContent = message;
    this.#crash.log.textContent = this.#log.join("\n");
    this.#crash.save.hidden = !this.#storage;
    this.#crash.card.hidden = false;
    this.#crash.reload.focus();
  }

  /* Only errors out of the game's own files end the game. An outer page keeps its own errors. */
  #watchErrors() {
    const { signal } = this.#ending;
    const stem = this.#address.href.replace(/\.mjs$/, ".");
    const ours = (...places) => places.some((place) => place?.includes(stem));
    addEventListener("error", (event) => {
      if (ours(event.filename, event.error?.stack)) this.#fail(event.message);
    }, { signal });
    addEventListener("unhandledrejection", ({ reason }) => {
      if (ours(reason?.stack)) this.#fail(messageOf(reason));
    }, { signal });
  }

  #watchCanvas(graphics) {
    const { signal } = this.#ending;
    this.canvas.addEventListener("contextmenu", (event) => event.preventDefault(), { signal });
    this.canvas.addEventListener("pointerdown", () => this.canvas.focus({ preventScroll: true }), { signal });
    if (graphics.device)
      graphics.device.lost.then((info) => {
        if (this.#running && info.reason !== "destroyed") this.#fail(`The graphics device was lost. ${info.message}`);
      });
    else
      this.canvas.addEventListener("webglcontextlost", () => {
        if (this.#running) this.#fail("The graphics context was lost.");
      }, { signal });
  }

  /* SDL sizes the canvas in device pixels, but it only listens to the window. The observer also sees
   * the container change. */
  #watchSize() {
    const observer = new ResizeObserver(([entry]) => {
      const width = Math.round(entry.contentRect.width);
      const height = Math.round(entry.contentRect.height);
      if (this.#running && width && height) this.#module._shimmy_video_host_resized(width, height);
    });
    const exact = "devicePixelContentBoxSize" in ResizeObserverEntry.prototype;
    observer.observe(this.canvas, { box: exact ? "device-pixel-content-box" : "content-box" });
    this.#ending.signal.addEventListener("abort", () => observer.disconnect());
  }

  /* The drop events stop here, before the canvas. SDL would read each dropped file whole into memory. */
  #watchDrops() {
    const { card } = this.#drop;
    const options = { capture: true, signal: this.#ending.signal };
    let opened = false;
    const over = (event) => {
      event.preventDefault();
      event.stopPropagation();
      if (card.hidden) opened = true;
      card.hidden = false;
      card.classList.add("shimmy-over");
    };
    this.#root.addEventListener("dragenter", over, options);
    this.#root.addEventListener("dragover", over, options);
    this.#root.addEventListener("dragleave", (event) => {
      event.stopPropagation();
      if (this.#root.contains(event.relatedTarget)) return;
      card.classList.remove("shimmy-over");
      if (opened) card.hidden = true;
      opened = false;
    }, options);
    this.#root.addEventListener("drop", (event) => {
      event.preventDefault();
      event.stopPropagation();
      card.classList.remove("shimmy-over");
      opened = false;
      this.#receive([...event.dataTransfer.files]);
    }, options);
  }

  /* Runs once the game has its storage. An unfinished file is one whose page closed half way. */
  async #openInbox() {
    const root = await navigator.storage.getDirectory();
    const inbox = await root.getDirectoryHandle("inbox");
    let ready = 0;
    for await (const name of inbox.keys()) {
      if (!name.endsWith(PARTIAL)) ready++;
      else
        await inbox.removeEntry(name).catch((error) => {
          /* Another tab is still writing it. */
          if (error.name !== "NoModificationAllowedError") throw error;
        });
    }
    if (!this.#running) return;
    this.#watchDrops();
    this.#drop.card.hidden = ready > 0;
  }

  /* Writes one file a chunk at a time, so a large file never sits whole in JavaScript memory. It gets
   * its real name only when it is complete. */
  async #store(file) {
    const { accept, chunkBytes } = this.#settings.inbox;
    const { FS } = this.#module;
    const { progress, status } = this.#drop;
    const name = inboxName(file.name, accept);
    const path = `${this.#storage}/inbox/${name}`;
    const partial = path + PARTIAL;
    status.textContent = `Adding ${name}`;
    const stream = FS.open(partial, "w");
    let done = 0;
    try {
      while (done < file.size) {
        const bytes = new Uint8Array(await file.slice(done, done + chunkBytes).arrayBuffer());
        if (!this.#running) throw new HostError("The game stopped.");
        if (FS.write(stream, bytes, 0, bytes.length, done) !== bytes.length)
          throw new HostError(`${name} does not fit. The browser is out of space.`);
        done += bytes.length;
        progress.value = done / file.size;
      }
    } finally {
      if (this.#running) {
        FS.close(stream);
        if (done < file.size) FS.unlink(partial);
      }
    }
    FS.rename(partial, path);
    this.#module.ccall("shimmy_files_upload_done", null, ["string", "number"], [path, BigInt(file.size)]);
    this.#remember(`Added ${path} (${file.size} bytes)`);
  }

  async #storeAll(files) {
    if (!this.#drop) throw new HostError("This game has no inbox.");
    if (!this.#running || !this.#storage) throw new HostError("The game has no storage open.");
    this.#drop.progress.hidden = false;
    try {
      for (const file of files) await this.#store(file);
    } finally {
      this.#drop.progress.hidden = true;
    }
    this.#note(`Storage is ${(await navigator.storage.persist()) ? "persistent" : "best effort"}.`);
  }

  async #receive(files) {
    if (!files.length) return;
    try {
      await this.addFiles(files);
      this.#drop.status.textContent = "";
      this.#drop.card.hidden = true;
    } catch (error) {
      this.#note(messageOf(error));
      this.#drop.status.textContent = messageOf(error);
      this.#drop.card.hidden = this.#crashed;
    }
  }

  async #exportOrTell() {
    try {
      await this.exportSaves();
    } catch (error) {
      this.#note(messageOf(error));
      if (this.#crashed) this.#crash.message.textContent = messageOf(error);
      else {
        this.#setStatus(messageOf(error));
        setTimeout(() => this.#setStatus(""), 4000);
      }
    }
  }

  /* Streams files into the inbox of the game, one batch after the other. */
  addFiles(files) {
    const batch = this.#uploads.then(() => this.#storeAll(files));
    this.#uploads = batch.catch(() => {});
    return batch;
  }

  /* Downloads everything the game keeps, without the inbox. It reads the browser storage itself, so it
   * still works after a crash. */
  async exportSaves() {
    if (!this.#storage) throw new HostError("The game has no storage open.");
    const entries = await listFiles(await navigator.storage.getDirectory(), ["inbox"]);
    if (!entries.length) throw new HostError("There are no saves yet.");
    const href = URL.createObjectURL(await zipFiles(entries));
    element("a", { href, download: `${this.#settings.title}-saves.zip` }).click();
    setTimeout(() => URL.revokeObjectURL(href), 60000);
  }

  async start() {
    const { graphics: order, requestDevice, keyboard } = this.#settings;
    this.#watchErrors();
    try {
      this.#setStatus("Loading");
      await checkIsolation();
      const note = (line) => this.#note(line);
      const graphics = await openGraphics(order, requestDevice, { gpu: navigator.gpu, hasWebGL2, note });
      this.graphics = graphics.api;
      this.#note(
        `Shimmy host: graphics ${graphics.api}, pointer lock ${"requestPointerLock" in this.canvas}, ` +
          `gamepad ${"getGamepads" in navigator}, touch ${navigator.maxTouchPoints > 0}`,
      );
      this.#watchCanvas(graphics);
      const { default: createModule } = await import(this.#address.href);
      const module = {
        canvas: this.canvas,
        shimmyGraphics: graphics.api,
        shimmyPersistMounted: (path) => {
          this.#storage = path;
        },
        shimmyExportSaves: () => this.#exportOrTell(),
        print: (line) => {
          this.#remember(line);
          console.log(line);
        },
        printErr: (line) => {
          this.#remember(line);
          console.warn(line);
        },
        setStatus: (text) => this.#setStatus(text),
        onAbort: (reason) => this.#fail(`The program aborted. ${reason ?? ""}`),
        onExit: () => this.#stop(),
        preRun: [
          () => {
            const selector = `#${this.canvas.id}`;
            module.ENV.SDL_EMSCRIPTEN_CANVAS_SELECTOR = selector;
            module.ENV.SDL_EMSCRIPTEN_KEYBOARD_ELEMENT = keyboard === "page" ? "#window" : selector;
          },
        ],
      };
      if (graphics.device) module.preinitializedWebGPUDevice = graphics.device;
      this.#module = module;
      this.#running = true;
      await createModule(module);
      this.#setStatus("");
      if (!this.#running) return;
      this.#watchSize();
      if (this.#drop && this.#storage) await this.#openInbox();
      else if (this.#drop) throw new HostError("The browser gave the game no storage. A private window does that.");
    } catch (error) {
      this.#fail(messageOf(error));
      throw error;
    }
  }
}

/* Puts a game into a container. Resolves once the game runs. Rejects, and shows why in the
 * container, when the page cannot run it. The result has canvas, graphics, addFiles and exportSaves. */
export async function mountShimmy(container, options) {
  const host = new Host(container, readOptions(options));
  await host.start();
  return host;
}
