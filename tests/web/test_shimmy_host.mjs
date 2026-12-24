// SPDX-License-Identifier: MIT
/* The parts of the page host that need no page. integration/web/page_test.mjs runs the rest in a browser. */
import assert from "node:assert/strict";
import test from "node:test";
import { HostError, inboxName, isolationProblems, listFiles, openGraphics, zipFiles } from "../../cmake/web/shimmy-host.mjs";

test("an isolated page has no problem", () => {
  assert.deepEqual(isolationProblems({ isolated: true }), []);
});

test("each missing header is named", () => {
  const page = { secure: true, isolated: false, framed: false };
  const none = isolationProblems({ ...page, coop: null, coep: null });
  assert.equal(none.length, 2);
  assert.match(none[0], /Cross-Origin-Opener-Policy is missing/);
  assert.match(none[1], /Cross-Origin-Embedder-Policy is missing/);
  const wrong = isolationProblems({ ...page, coop: "same-origin-allow-popups", coep: "credentialless" });
  assert.deepEqual(wrong, ["Cross-Origin-Opener-Policy is same-origin-allow-popups. The server must send same-origin."]);
  const reported = isolationProblems({ ...page, coop: 'same-origin; report-to="x"', coep: "require-corp" });
  assert.match(reported.join(), /did not isolate/);
});

test("an insecure address and an outer page are named", () => {
  assert.match(isolationProblems({ secure: false, isolated: false }).join(), /https/);
  const framed = { secure: true, isolated: false, framed: true, coop: "same-origin", coep: "require-corp" };
  assert.match(isolationProblems(framed).join(), /allow="cross-origin-isolated"/);
});

const device = { name: "device" };
const adapter = { requestDevice: async () => device };
const request = (found) => found.requestDevice();
const seam = (gpu, webgl2, notes = []) => ({ gpu, hasWebGL2: () => webgl2, note: (line) => notes.push(line) });

test("WebGPU comes first when it has an adapter", async () => {
  const opened = await openGraphics(["webgpu", "webgl2"], request, seam({ requestAdapter: async () => adapter }, true));
  assert.deepEqual(opened, { api: "webgpu", device });
});

test("WebGL2 follows when WebGPU is absent, has no adapter or fails", async () => {
  const failing = { requestDevice: async () => Promise.reject(new Error("no memory")) };
  const cases = [
    [undefined, /not available/],
    [{ requestAdapter: async () => null }, /no adapter/],
    [{ requestAdapter: async () => failing }, /no memory/],
  ];
  for (const [gpu, reason] of cases) {
    const notes = [];
    assert.deepEqual(await openGraphics(["webgpu", "webgl2"], request, seam(gpu, true, notes)), { api: "webgl2" });
    assert.match(notes.join(), reason);
  }
});

test("no usable graphics is a refusal", async () => {
  await assert.rejects(openGraphics(["webgpu"], request, seam(undefined, true)), HostError);
  await assert.rejects(openGraphics(["webgl2"], request, seam(undefined, false)), HostError);
});

test("an inbox name stays in the inbox and keeps to the accepted types", () => {
  assert.equal(inboxName("../a:b\\c.SAV", ".sav,.zip"), ".._a_b_c.SAV");
  assert.throws(() => inboxName("notes.txt", ".sav,.zip"), HostError);
});

test("the listing walks folders and skips only at the top", async () => {
  const folder = (entries) => ({ kind: "directory", entries: async function* () { yield* Object.entries(entries); } });
  const file = (name) => ({ kind: "file", getFile: async () => name });
  const root = folder({ settings: file("a"), inbox: folder({ big: file("b") }), slot: folder({ inbox: file("c") }) });
  assert.deepEqual(await listFiles(root, ["inbox"]), [
    { name: "settings", file: "a" },
    { name: "slot/inbox", file: "c" },
  ]);
});

test("the zip has the stored bytes, the checksum and one directory entry for each file", async () => {
  const file = (text) => new File([text], "x", { lastModified: new Date(2026, 0, 2, 3, 4, 6).getTime() });
  const zip = await zipFiles([{ name: "a", file: file("123456789") }, { name: "d/é", file: file("") }]);
  const view = new DataView(await zip.arrayBuffer());
  assert.equal(view.getUint32(0, true), 0x04034b50);
  assert.equal(view.getUint32(14, true), 0xcbf43926); // the check value of CRC-32
  assert.equal(view.getUint32(18, true), 9);
  assert.equal(new TextDecoder().decode(new Uint8Array(view.buffer, 30, 10)), "a123456789");
  const end = view.byteLength - 22;
  assert.equal(view.getUint32(end, true), 0x06054b50);
  assert.equal(view.getUint16(end + 10, true), 2);
  const directory = view.getUint32(end + 16, true);
  assert.equal(directory, 40 + 34);
  assert.equal(view.getUint32(directory, true), 0x02014b50);
  assert.equal(directory + view.getUint32(end + 12, true), end);
  assert.equal(view.getUint32(directory + 47 + 42, true), 40);
});
