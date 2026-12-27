// SPDX-License-Identifier: MIT
/* The page host on a fake page: sizes, keys, files, saves and the card that says why a game stopped. */
import assert from "node:assert/strict";
import test from "node:test";
import { mountShimmy } from "../../cmake/web/shimmy-host.mjs";
import { FakeFiles, FakeFolder, MODULE, fire, openPage } from "./fake_page.mjs";

const inbox = { accept: ".bin", chunkBytes: 4 };
const settled = () => new Promise((resolve) => setImmediate(resolve));

/* A running game with its storage open. It records what the host tells it. */
async function play(context, { options = {}, files = new FakeFiles(), ...page } = {}) {
  const told = { sizes: [], uploads: [], env: {} };
  let module;
  const opened = openPage(context, {
    ...page,
    game: (given) => {
      module = given;
      module.FS = files;
      module.ENV = told.env;
      module._shimmy_video_host_resized = (...size) => told.sizes.push(size);
      module.ccall = (name, _answer, _types, values) => told.uploads.push([name, ...values]);
      for (const run of module.preRun) run();
      module.shimmyPersistMounted("/persist");
    },
  });
  const host = await mountShimmy(opened.container, { module: MODULE, inbox, ...options });
  return { page: opened, host, files, told, module };
}

test("the canvas follows its container in device pixels until the game ends", async (context) => {
  const { page, told, module, host } = await play(context);
  const [observer] = page.observers;
  assert.equal(observer.node, host.canvas);
  assert.deepEqual(observer.options, { box: "device-pixel-content-box" });
  observer.tell([{ contentRect: { width: 1600.4, height: 1199.6 } }]);
  observer.tell([{ contentRect: { width: 0, height: 480 } }]);
  assert.deepEqual(told.sizes, [[1600, 1200]]);
  module.onExit();
  assert.equal(observer.connected, false);
  observer.tell([{ contentRect: { width: 800, height: 480 } }]);
  assert.equal(told.sizes.length, 1);
});

test("the keys belong to the canvas in an outer page and to the whole page in a page of its own", async (context) => {
  const embedded = await play(context);
  const selector = `#${embedded.host.canvas.id}`;
  assert.deepEqual(embedded.told.env, { SDL_EMSCRIPTEN_CANVAS_SELECTOR: selector, SDL_EMSCRIPTEN_KEYBOARD_ELEMENT: selector });
  assert.equal(embedded.host.canvas.tabIndex, 0);
  assert.equal(embedded.host.canvas.focused, 0);
  fire(embedded.host.canvas, "pointerdown");
  assert.equal(embedded.host.canvas.focused, 1);
});

test("a page of its own sends every key to the game", async (context) => {
  const { told, host } = await play(context, { options: { keyboard: "page" } });
  assert.equal(told.env.SDL_EMSCRIPTEN_KEYBOARD_ELEMENT, "#window");
  assert.equal(host.canvas.tabIndex, -1);
});

test("a key pressed on a card does not reach the page", async (context) => {
  const { page } = await play(context);
  for (const type of ["keydown", "keypress", "keyup"]) assert.equal(fire(page.button("Choose files"), type).stopped, true);
});

test("a file of three chunks arrives whole, and a second time too", async (context) => {
  const { page, files, told } = await play(context);
  const picker = page.tag("input");
  for (let round = 1; round <= 2; round++) {
    picker.files = [new File(["0123456789"], "big.bin")];
    picker.value = "big.bin";
    fire(picker, "change");
    await settled();
    assert.equal(picker.value, "");
    assert.equal(told.uploads.length, round);
  }
  assert.deepEqual(files.writes, [4, 4, 2, 4, 4, 2]);
  assert.deepEqual([...files.files.keys()], ["/persist/inbox/big.bin"]);
  assert.equal(Buffer.from(files.files.get("/persist/inbox/big.bin")).toString(), "0123456789");
  assert.deepEqual(told.uploads[0], ["shimmy_files_upload_done", "/persist/inbox/big.bin", 10n]);
  assert.equal(page.find("shimmy-drop").hidden, true);
});

test("a file of another type is refused in words and the zone stays", async (context) => {
  const { page, files, told } = await play(context);
  const picker = page.tag("input");
  picker.files = [new File(["no"], "notes.txt")];
  fire(picker, "change");
  await settled();
  assert.match(page.find("shimmy-drop").textContent, /notes\.txt is not a \.bin file/);
  assert.equal(page.find("shimmy-drop").hidden, false);
  assert.deepEqual([files.files.size, told.uploads.length], [0, 0]);
});

test("a file that does not fit leaves nothing behind", async (context) => {
  const { host, files, told } = await play(context, { files: new FakeFiles(8) });
  await assert.rejects(host.addFiles([new File(["0123456789"], "big.bin")]), /big\.bin does not fit/);
  assert.deepEqual([files.files.size, told.uploads.length], [0, 0]);
});

test("a dropped file reaches the inbox once and never the canvas", async (context) => {
  const { page, host, told } = await play(context, { storage: new FakeFolder({ inbox: new FakeFolder({ "old.bin": new File([], "old.bin") }) }) });
  const card = page.find("shimmy-drop");
  const heard = [];
  for (const type of ["dragenter", "drop"]) host.canvas.addEventListener(type, () => heard.push(type));
  assert.equal(card.hidden, true);
  assert.equal(fire(host.canvas, "dragenter").prevented, true);
  assert.equal(card.hidden, false);
  assert.equal(fire(host.canvas, "drop", { dataTransfer: { files: [new File(["dropped"], "drop.bin")] } }).prevented, true);
  await settled();
  assert.deepEqual(told.uploads, [["shimmy_files_upload_done", "/persist/inbox/drop.bin", 7n]]);
  assert.equal(card.hidden, true);
  assert.deepEqual(heard, []);
});

test("a drag that leaves closes only the zone it opened", async (context) => {
  const { page, host } = await play(context);
  const card = page.find("shimmy-drop");
  fire(host.canvas, "dragenter");
  fire(host.canvas, "dragleave", { relatedTarget: null });
  assert.equal(card.hidden, false, "the empty inbox had opened it");
  card.hidden = true;
  fire(host.canvas, "dragenter");
  fire(host.canvas, "dragleave", { relatedTarget: host.canvas });
  assert.equal(card.hidden, false, "the drag is still inside");
  fire(host.canvas, "dragleave", { relatedTarget: null });
  assert.equal(card.hidden, true);
});

test("an unfinished file is gone on the next visit unless another tab still writes it", async (context) => {
  const files = { "big.bin": new File(["x"], "big.bin"), "cut.bin.part": new File([], "a"), "busy.bin.part": new File([], "b") };
  const folder = new FakeFolder(files, ["busy.bin.part"]);
  const { page } = await play(context, { storage: new FakeFolder({ inbox: folder }) });
  assert.deepEqual(Object.keys(folder.files), ["big.bin", "busy.bin.part"]);
  assert.equal(page.find("shimmy-drop").hidden, true);
});

test("the export holds the settings and not the inbox", async (context) => {
  const storage = new FakeFolder({ settings: new File(["count=7"], "settings"), inbox: new FakeFolder({ "big.bin": new File(["x"], "big.bin") }) });
  const { page, host } = await play(context, { storage, options: { title: "Smoke" } });
  await host.exportSaves();
  const [link] = page.downloads;
  assert.deepEqual([link.href, link.download], ["blob:saves", "Smoke-saves.zip"]);
  const zip = Buffer.from(await page.exported.arrayBuffer()).toString("latin1");
  assert.ok(zip.startsWith("PK\x03\x04") && zip.includes("settings") && zip.includes("count=7"));
  assert.ok(!zip.includes("big.bin"));
});

test("a game without an inbox takes no files", async (context) => {
  const { host, page } = await play(context, { options: { inbox: null } });
  await assert.rejects(host.addFiles([new File(["x"], "x.bin")]), /no inbox/);
  assert.equal(page.find("shimmy-drop"), undefined);
});

test("an error of the outer page is not the game's, and one of the game stops it", async (context) => {
  const { page } = await play(context);
  const card = page.find("shimmy-crash");
  fire(page.listeners, "error", { filename: "http://outer.test/app.js", message: "outer", error: new Error("outer") });
  fire(page.listeners, "unhandledrejection", { reason: new Error("outer") });
  assert.equal(card.hidden, true);
  fire(page.listeners, "error", { filename: MODULE, message: "bad index" });
  assert.equal(card.hidden, false);
  assert.match(card.textContent, /bad index/);
});

test("a page without the isolation headers says which are missing and starts no game", async (context) => {
  let started = 0;
  const page = openPage(context, { isolated: false, game: () => started++ });
  await assert.rejects(mountShimmy(page.container, { module: MODULE }), /not cross-origin isolated/);
  const card = page.find("shimmy-crash");
  assert.equal(card.hidden, false);
  assert.match(card.textContent, /Cross-Origin-Opener-Policy is missing/);
  assert.match(card.textContent, /Cross-Origin-Embedder-Policy is missing/);
  assert.equal(started, 0);
  assert.equal(page.button("Download saves").hidden, true);
});

test("an abort shows its reason, the last lines of the game and a way to the saves", async (context) => {
  const { page, module } = await play(context);
  module.print("Intentional abort requested by the page address");
  module.onAbort("native code called abort()");
  const card = page.find("shimmy-crash");
  assert.equal(card.hidden, false);
  assert.match(card.textContent, /The program aborted\. native code called abort\(\)/);
  assert.match(card.textContent, /Intentional abort requested/);
  assert.equal(page.button("Download saves").hidden, false);
  assert.equal(page.button("Reload").focused, 1);
  assert.equal(page.find("shimmy-drop").hidden, true);
});

test("the game gets the WebGPU device the host opened, and its loss stops the game", async (context) => {
  let lose;
  const device = { lost: new Promise((resolve) => { lose = resolve; }) };
  const gpu = { requestAdapter: async () => ({ requestDevice: async () => device }) };
  const { page, host, module } = await play(context, { gpu });
  assert.deepEqual([host.graphics, module.shimmyGraphics, module.preinitializedWebGPUDevice], ["webgpu", "webgpu", device]);
  lose({ reason: "unknown", message: "driver reset" });
  await settled();
  assert.match(page.find("shimmy-crash").textContent, /graphics device was lost\. driver reset/);
});

test("without WebGPU the game draws with WebGL2, and a lost context stops it", async (context) => {
  const { page, host, module } = await play(context);
  assert.deepEqual([host.graphics, module.preinitializedWebGPUDevice], ["webgl2", undefined]);
  fire(host.canvas, "webglcontextlost");
  assert.match(page.find("shimmy-crash").textContent, /graphics context was lost/);
});
