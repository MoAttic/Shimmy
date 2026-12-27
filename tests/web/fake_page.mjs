// SPDX-License-Identifier: MIT
/* A page that is none: the elements, the storage and the module file system the page host uses, in memory. */

class FakeNode {
  constructor(tag = "") {
    Object.assign(this, { tag, childNodes: [], parent: null, listeners: [], className: "", hidden: false, focused: 0 });
    this.classList = {
      add: (name) => { if (!this.classes().includes(name)) this.className = [...this.classes(), name].join(" "); },
      remove: (name) => { this.className = this.classes().filter((one) => one !== name).join(" "); },
    };
  }

  classes() { return this.className.split(" ").filter(Boolean); }
  get firstChild() { return this.childNodes[0]; }
  get textContent() { return this.text ?? this.childNodes.map((one) => one.textContent).join("\n"); }
  set textContent(text) { this.text = String(text); }
  append(...nodes) {
    for (const node of nodes) {
      node.parent = this;
      this.childNodes.push(node);
    }
  }
  contains(node) { return node === this || this.childNodes.some((one) => one.contains(node)); }
  all() { return [this, ...this.childNodes.flatMap((one) => one.all())]; }
  focus() { this.focused++; }
  click() { fire(this, "click"); }
  addEventListener(type, run, { capture = false, signal } = {}) {
    if (!signal?.aborted) this.listeners.push({ type, run, capture, signal });
  }
}

/* Sends an event the way a page does: down to the target through the capturing listeners, and up again. */
export function fire(target, type, properties = {}) {
  const event = { type, prevented: false, stopped: false, ...properties };
  event.preventDefault = () => { event.prevented = true; };
  event.stopPropagation = () => { event.stopped = true; };
  const path = [];
  for (let node = target; node; node = node.parent) path.push(node);
  for (const [nodes, capture] of [[path.toReversed(), true], [path, false]])
    for (const node of nodes) {
      if (event.stopped) return event;
      for (const one of node.listeners)
        if (one.type === type && one.capture === capture && !one.signal?.aborted) one.run(event);
    }
  return event;
}

/* A folder of the browser storage. A file is a File, a folder is another FakeFolder. */
export class FakeFolder {
  kind = "directory";
  constructor(files = {}, locked = []) { Object.assign(this, { files, locked }); }
  async *entries() {
    for (const [name, one] of Object.entries(this.files))
      yield [name, one instanceof FakeFolder ? one : { kind: "file", getFile: async () => one }];
  }
  async *keys() { yield* Object.keys(this.files); }
  async getDirectoryHandle(name) { return this.files[name]; }
  async removeEntry(name) {
    if (this.locked.includes(name)) throw Object.assign(new Error(`${name} is open`), { name: "NoModificationAllowedError" });
    delete this.files[name];
  }
}

/* The file system of the module: whole files by path. It refuses to grow past its space. */
export class FakeFiles {
  constructor(space = Infinity) { Object.assign(this, { files: new Map(), space, open: this.start, writes: [] }); }
  start(path) {
    this.files.set(path, []);
    return { path };
  }
  write({ path }, bytes, offset, length, position) {
    const file = this.files.get(path);
    if (position + length > this.space) return 0;
    for (let at = 0; at < length; at++) file[position + at] = bytes[offset + at];
    this.writes.push(length);
    return length;
  }
  close() {}
  unlink(path) { this.files.delete(path); }
  rename(from, to) {
    this.files.set(to, this.files.get(from));
    this.files.delete(from);
  }
}

/* Puts a page into the globals for one test. The game is what the module of the host does when it starts. */
export function openPage(context, { game = () => {}, headers = {}, isolated = true, gpu, storage = new FakeFolder({ inbox: new FakeFolder() }) } = {}) {
  const page = { observers: [], downloads: [], listeners: new FakeNode(), storage, copied: [] };
  const createElement = (tag) => {
    const node = new FakeNode(tag);
    if (tag === "a") node.click = () => page.downloads.push(node);
    return node;
  };
  class ResizeObserver {
    constructor(tell) { Object.assign(this, { tell, connected: true }); page.observers.push(this); }
    observe(node, options) { Object.assign(this, { node, options }); }
    disconnect() { this.connected = false; }
  }
  const window = {};
  window.top = window;
  const globals = {
    document: { createElement, baseURI: "http://game.test/play/", adoptedStyleSheets: [] },
    window, ResizeObserver,
    location: { href: "http://game.test/play/", reload() {} },
    navigator: { gpu, maxTouchPoints: 0, userAgent: "fake", storage: { getDirectory: async () => storage, persist: async () => true } },
    CSSStyleSheet: class { replaceSync() {} },
    ResizeObserverEntry: class { get devicePixelContentBoxSize() { return []; } },
    OffscreenCanvas: class { getContext() { return { getExtension() {} }; } },
    isSecureContext: true,
    crossOriginIsolated: isolated,
    fetch: async () => ({ headers: new Headers(headers) }),
    addEventListener: (...listener) => page.listeners.addEventListener(...listener),
    runFakeGame: game,
  };
  const before = Object.fromEntries(Object.keys(globals).map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]));
  for (const [name, value] of Object.entries(globals)) Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
  context.after(() => {
    for (const [name, one] of Object.entries(before))
      if (one) Object.defineProperty(globalThis, name, one);
      else delete globalThis[name];
  });
  context.mock.method(console, "info", () => {});
  context.mock.method(console, "log", () => {});
  context.mock.method(console, "warn", () => {});
  context.mock.timers.enable({ apis: ["setTimeout"] });
  context.mock.method(URL, "createObjectURL", (blob) => { page.exported = blob; return "blob:saves"; });
  context.mock.method(URL, "revokeObjectURL", () => {});
  page.container = createElement("div");
  page.find = (name) => page.container.all().find((one) => one.classes().includes(name));
  page.tag = (tag) => page.container.all().find((one) => one.tag === tag);
  page.button = (text) => page.container.all().find((one) => one.tag === "button" && one.textContent === text);
  return page;
}

/* The address of a module that only calls the game of the page. */
export const MODULE = "data:text/javascript,export default (module) => globalThis.runFakeGame(module)";
