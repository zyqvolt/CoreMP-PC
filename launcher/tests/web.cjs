"use strict";

const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { runInNewContext } = require("node:vm");
const { join } = require("node:path");

const version = readFileSync(join(__dirname, "../VERSION"), "utf8").trim();
const sent = [];
const ids = new Map();
class Element {
  constructor() {
    this.children = [];
    this.attributes = new Map();
    this.classList = { toggle() {}, remove() {}, add() {} };
    this.dataset = {};
    this.style = {};
    this.value = "";
    this.hidden = false;
    this.open = false;
    this.clientHeight = 350;
    this.scrollTop = 0;
    this.listeners = new Map();
  }

  get firstElementChild() { return this.children[0]; }
  addEventListener(name, action) { this.listeners.set(name, action); }
  setAttribute(name, value) { this.attributes.set(name, String(value)); }
  removeAttribute(name) { this.attributes.delete(name); }
  append(...items) { this.children.push(...items); }
  replaceChildren(...items) { this.children = items; }
  showModal() { this.open = true; }
  close() { this.open = false; this.listeners.get("close")?.(); }
  select() {}
  focus() {}
}

const document = new Element();
document.body = new Element();
document.documentElement = new Element();
const html = readFileSync(join(__dirname, "../web/index.html"), "utf8");
for (const match of html.matchAll(/\sid="([^"]+)"/g))
  ids.set(match[1], new Element());
document.getElementById = id => {
  assert(ids.has(id), "Missing HTML element " + id);
  return ids.get(id);
};
const tabs = ["favorites", "internet", "recent"].map(page => Object.assign(new Element(), { dataset: { page } }));
tabs[0].setAttribute("aria-current", "page");
const themes = ["dark", "light", "system"].map(themeChoice => Object.assign(new Element(), { dataset: { themeChoice } }));
document.querySelectorAll = selector => selector === "[data-page]" ? tabs : selector === "[data-theme-choice]" ? themes : [];
document.createElement = document.createElementNS = document.createDocumentFragment = () => new Element();

const window = new Element();
const channel = new Element();
channel.postMessage = message => sent.push(message);
window.chrome = { webview: channel };
const context = {
  document, window, getComputedStyle: () => ({ getPropertyValue: () => "50px" }),
  requestAnimationFrame: () => 1, setTimeout: () => 1, clearTimeout() {}
};
runInNewContext(readFileSync(join(__dirname, "../web/app.js"), "utf8"), context);
const receive = (type, value) => channel.listeners.get("message")({ data: { type, value } });
const click = id => ids.get(id).listeners.get("click")();
const submit = id => ids.get(id).listeners.get("submit")({ preventDefault() {} });

assert.equal(sent.shift().action, "ready");
receive("settings", { theme: "dark", light: false, nickname: "Player", folder: "C:\\GTA",
  version, defaultVersion: "R3", draggable: true, splashBranding: true,
  chatEnabled: true, chatTimestamps: true, chatTypingBackground: false });
assert.equal(document.documentElement.dataset.theme, "dark");
assert.equal(ids.get("version").textContent, version);
assert.equal(ids.get("splash-branding").checked, true);
ids.get("splash-branding").listeners.get("change")({ target: { checked: false } });
assert.equal(sent.at(-1).action, "splashBranding");
assert.equal(sent.at(-1).value, "off");
assert.equal(ids.get("chat-timestamps").checked, true);
assert.equal(ids.get("chat-typing-background").checked, false);
ids.get("chat-timestamps").listeners.get("change")({ target: { checked: false } });
assert.equal(sent.at(-1).action, "chatTimestamps");
assert.equal(sent.at(-1).value, "off");
ids.get("chat-typing-background").listeners.get("change")({ target: { checked: true } });
assert.equal(sent.at(-1).action, "chatTypingBackground");
assert.equal(sent.at(-1).value, "on");

const plain = { id: "192.0.2.1:7777", name: "Public", mode: "Racing", language: "English",
  players: 1000, capacity: 1000, ping: 999, version: "0.3.7-R3", openMp: false };
const locked = { ...plain, id: "192.0.2.2:7777", name: "Private", mode: "Roleplay",
  version: "open.mp 1.6.7.3218", openMp: true, password: true };
receive("list", { page: "favorites", status: "2 servers", rows: [plain, locked] });
assert.equal(sent.at(-1).value, plain.id);
ids.get("search").value = "ROLEPLAY";
ids.get("search").listeners.get("input")();
assert.equal(sent.at(-1).value, locked.id);
receive("detail", { id: locked.id, server: locked, favorite: true, client: "R5",
  version: locked.version, loading: false, players: [], rules: [{ name: "version", value: locked.version }] });
assert.equal(ids.get("server-stats").textContent, "1000/1000 players · 999 ms");
assert.equal(ids.get("favorite").attributes.get("aria-pressed"), "true");
click("play");
assert.equal(sent.at(-1).action, "prepareJoin");
receive("join", { id: locked.id, name: locked.name, client: "R5", locked: true, nickname: "Player", password: "" });
assert.equal(ids.get("join-dialog").open, true);
assert.equal(ids.get("join-secret-field").hidden, false);
ids.get("join-name").value = "invalid name";
submit("join-form");
assert.equal(ids.get("join-error").hidden, false);
ids.get("join-name").value = "Player_[1]";
submit("join-form");
assert.equal(sent.at(-1).action, "join");
assert.equal(sent.at(-1).nickname, "Player_[1]");
receive("busy", true);
assert.equal(ids.get("join-button").disabled, true);
receive("busy", false);
receive("joined", locked.id);
assert.equal(ids.get("join-dialog").open, false);

const dl = { ...plain, id: "192.0.2.3:7777", name: "Downloads", version: "0.3.DL-R1", dl: true };
ids.get("search").value = "";
receive("list", { page: "favorites", status: "1 server", rows: [dl] });
assert.equal(runInNewContext('versionBadge({ version: "0.3.DL-R1", dl: true })', context), "DL");
receive("detail", { id: dl.id, server: dl, version: dl.version, dl: true, client: "DL", loading: true });
assert.equal(ids.get("play").disabled, true);
receive("detail", { id: dl.id, server: dl, version: dl.version, dl: true, client: "DL", loading: false });
assert.equal(ids.get("play").disabled, false);
assert.equal(ids.get("server-client").firstElementChild.disabled, true);
click("play");
assert.equal(sent.at(-1).id, dl.id);
receive("join", { id: dl.id, name: dl.name, client: "DL", dl: true, nickname: "Player", locked: false });
assert.equal(ids.get("join-client").dataset.value, "DL");
assert.equal(ids.get("join-client").firstElementChild.disabled, true);
receive("joined", dl.id);

click("theme-toggle");
assert.equal(sent.at(-1).value, "light");
receive("settings", { theme: "light", light: true, nickname: null, folder: null,
  version, defaultVersion: "R3", draggable: true, splashBranding: false,
  chatEnabled: false, chatTypingBackground: true });
assert.equal(ids.get("chat-typing-background").checked, true);
assert.equal(document.documentElement.dataset.theme, "light");
assert.equal(ids.get("splash-branding").checked, false);
assert.equal(ids.get("chat-enabled").checked, false);
assert.equal(ids.get("chat-options").hidden, true);
let prevented = 0;
const preventDefault = () => ++prevented;
document.listeners.get("contextmenu")({ preventDefault });
document.listeners.get("dragstart")({ preventDefault });
document.listeners.get("keydown")({ key: "F5", preventDefault });
document.listeners.get("keydown")({ key: "r", ctrlKey: true, preventDefault });
document.listeners.get("keydown")({ key: "ArrowLeft", altKey: true, preventDefault });
document.listeners.get("wheel")({ ctrlKey: true, preventDefault });
assert.equal(prevented, 6);
document.listeners.get("keydown")({ key: "c", ctrlKey: true, preventDefault });
assert.equal(prevented, 6);
click("settings-open");
assert.equal(ids.get("settings").open, true);
assert.equal(tabs.filter(tab => tab.attributes.has("aria-current")).length, 1);
tabs[1].listeners.get("click")();
assert.equal(sent.some(message => message.action === "page" && message.value === "internet"), true);
assert.equal(tabs.filter(tab => tab.attributes.has("aria-current")).length, 1);
receive("list", { page: "internet", status: "Could not load the open.mp list.", error: true, rows: [] });
assert.equal(ids.get("empty").hidden, false);
assert.equal(ids.get("empty-text").textContent, "Could not load the open.mp list.");
receive("clients", { open: true, requested: "R5", folder: "C:\\GTA", r3: true, r5: false, dl: true, download: false });
assert.equal(ids.get("clients-dialog").open, true);
assert.equal(ids.get("client-r3").textContent, "Installed");
assert.equal(ids.get("client-r5").textContent, "Missing");
assert.equal(ids.get("download-r3").hidden, true);
assert.equal(ids.get("download-r5").disabled, true);
assert.match(ids.get("clients-intro").textContent, /^0\.3\.7-R5 is not installed yet/);
assert.equal(ids.get("clients-summary").textContent, "Missing: 0.3.7-R5");
receive("clients", { open: true, requested: "DL", folder: "C:\\GTA", r3: true, r5: true, dl: false, download: true });
assert.equal(ids.get("client-dl").textContent, "Missing");
assert.match(ids.get("clients-intro").textContent, /official SA-MP 0\.3\.7-R3-1/);
click("download-dl");
assert.equal(sent.at(-1).value, "DL");
click("client-import");
assert.equal(sent.at(-1).action, "importClient");
receive("busy", true);
receive("clientSetup", { message: "Importing samp.saa", percent: 40, done: false, error: false, cancel: false });
assert.equal(ids.get("client-progress").hidden, false);
assert.equal(ids.get("client-bar").style.width, "40%");
assert.equal(ids.get("client-import").disabled, true);
receive("clientSetup", { message: "Client installed.", percent: 100, done: true, error: false, cancel: null });
receive("busy", false);
receive("clients", { open: false, requested: null, folder: "C:\\GTA", r3: true, r5: true, dl: true, download: true });
assert.equal(ids.get("clients-summary").textContent, "All game clients are available.");
receive("clients", { open: false, requested: null, folder: "", r3: false, r5: true, dl: false, download: true });
assert.equal(ids.get("download-r3").disabled, false);
click("download-r3");
assert.equal(sent.at(-1).action, "downloadClient");
assert.equal(sent.at(-1).value, "R3");
receive("clientSetup", { message: "Preparing", percent: 0, done: false, error: false, cancel: true });
assert.equal(ids.get("client-pause").hidden, false);
click("client-pause");
assert.equal(sent.at(-1).action, "pauseClient");
ids.get("manifest-url").value = " https://example.org/{version}.json ";
submit("manifest-form");
assert.equal(sent.at(-1).action, "saveManifest");
assert.equal(sent.at(-1).value, "https://example.org/{version}.json");
console.log("Web UI state tests passed.");
