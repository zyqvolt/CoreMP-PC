"use strict";

const byId = id => document.getElementById(id);
const host = window.chrome?.webview;
function send(action, data = {}) {
  const message = { action, ...data };
  if (window.corempNative) window.corempNative(message).catch(() => {});
  else host?.postMessage(message);
}
const native = (action, value, data = {}) => send(action, { value, ...data });
const labels = { favorites: "Favorites", internet: "Internet", recent: "Recent" };
const versions = { R3: "0.3.7-R3", R5: "0.3.7-R5", DL: "0.3.DL (CoreMP)" };
const state = {
  page: "favorites", lists: new Map(), selections: new Map(), logos: new Map(),
  requested: new Set(), filtered: [], detail: null, join: null, busy: false,
  defaultVersion: "R3", clients: { r3: false, r5: false, dl: false, download: false, folder: "" }
};
const scroll = byId("server-scroll");
const rowTrack = byId("server-track");
const rowContent = byId("server-rows");
const search = byId("search");
const joinDialog = byId("join-dialog");
const addDialog = byId("add-dialog");
const clientsDialog = byId("clients-dialog");
const rowHeight = parseFloat(getComputedStyle(document.documentElement).getPropertyValue("--row"));
let listFrame = 0;
let activePicker = null;
let noticeTimer = 0;
let folderTimer = 0;

function node(tag, className = "", value = "") {
  const item = document.createElement(tag);
  if (className) item.className = className;
  item.textContent = value;
  return item;
}

function icon(name) {
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  const path = document.createElementNS(ns, "use");
  path.setAttribute("href", "#i-" + name);
  svg.setAttribute("aria-hidden", "true");
  svg.append(path);
  return svg;
}

function dataImage(image) {
  return typeof image === "string" && /^data:image\/png;base64,[a-z0-9+/=]+$/i.test(image) ? image : "";
}

function selected() {
  return state.selections.get(state.page) ?? "";
}

function forServer(action, data = {}) {
  const id = selected();
  if (id) send(action, { id, ...data });
}

function select(id, peek = false) {
  const previous = selected();
  state.selections.set(state.page, id);
  if (previous !== id) {
    state.detail = null;
    byId("rules").open = false;
    setBanner("");
    renderDetail();
    native("select", id);
  }
  if (peek && id) document.body.dataset.peek = "true";
  scheduleRows();
}

function openPage(page, announce = true) {
  if (state.page === page && announce) return;
  state.page = page;
  state.detail = null;
  document.body.dataset.peek = "false";
  setBanner("");
  byId("rules").open = false;
  for (const button of document.querySelectorAll("[data-page]")) {
    if (button.dataset.page === page) button.setAttribute("aria-current", "page");
    else button.removeAttribute("aria-current");
  }
  if (announce) native("page", page);
  scroll.scrollTop = 0;
  updateList();
  if (selected()) native("select", selected());
  renderDetail();
}

function matchRows(rows, query) {
  const filter = query.trim().toLocaleLowerCase();
  if (!filter) return rows;
  return rows.filter(row => [row.name, row.mode, row.language, row.id]
    .some(text => text.toLocaleLowerCase().includes(filter)));
}

function updateList() {
  const list = state.lists.get(state.page);
  state.filtered = matchRows(list?.rows ?? [], search.value);
  const status = list?.status ?? "Loading " + labels[state.page].toLowerCase() + "…";
  byId("list-status").textContent = status;
  byId("list-status").classList.toggle("error", !!list?.error);
  byId("list-status").dataset.clip = status;
  byId("empty").hidden = state.filtered.length > 0;
  const endMessage = { favorites: "No favorites yet. Use + to add a server.",
    internet: "No servers returned by open.mp.", recent: "Servers you play on will appear here." };
  byId("empty-text").textContent = !list || list.loading || list.error ? status :
    list.rows.length ? "No servers match your search." : endMessage[state.page];
  const id = selected();
  if (!state.filtered.some(row => row.id === id)) select(state.filtered[0]?.id ?? "");
  rowTrack.style.height = state.filtered.length * rowHeight + "px";
  scheduleRows();
}

function versionBadge(row) {
  const version = row.version;
  const label = row.dl ? "DL" :
    version.match(/\bR[35]\b/i)?.[0].toUpperCase();
  if (row.openMp) return label ? label + " · omp" : "open.mp";
  return label || version;
}

function rowNode(row, index) {
  const item = node("button", "server-row columns");
  item.type = "button";
  item.tabIndex = -1;
  item.id = "server-row-" + index;
  item.dataset.server = row.id;
  item.setAttribute("role", "option");
  item.setAttribute("aria-posinset", index + 1);
  item.setAttribute("aria-setsize", state.filtered.length);
  item.setAttribute("aria-selected", row.id === selected());
  const label = node("span", "server-label");
  const logo = state.logos.get(row.id);
  if (logo) {
    const img = node("img");
    img.alt = "";
    img.src = logo;
    label.append(img);
  }
  const text = node("span");
  const name = node("span", "server-name", row.name || row.id);
  name.dataset.clip = row.name ? row.name + "\n" + row.id : row.id;
  if (!row.name) name.dataset.tip = row.id;
  text.append(name);
  if (row.name) {
    const address = node("span", "address", row.id);
    address.dataset.tip = row.id;
    text.append(address);
  }
  label.append(text);
  if (row.password) {
    const lock = icon("lock");
    lock.dataset.tip = "Password protected";
    label.append(lock);
  }
  item.append(label);
  const values = [
    ["numerical", row.players === null ? "—" : row.players + "/" + row.capacity],
    ["numerical " + (row.ping === null ? "" : row.ping < 90 ? "ping-good" : row.ping < 180 ? "ping-fair" : "ping-slow"),
      row.ping === null ? "—" : row.ping + " ms"],
    ["mode-column", row.mode || "—"], ["language-column", row.language || "—"]
  ];
  for (const [style, value] of values) {
    const cell = node("span", "cell " + style, value);
    cell.dataset.clip = value;
    item.append(cell);
  }
  const badge = versionBadge(row);
  const chip = node("span", "badge" + (row.openMp ? " open" : ""), badge);
  if (badge) chip.dataset.tip = row.version || badge;
  else chip.hidden = true;
  item.append(chip);
  return item;
}

function scheduleRows() {
  if (!listFrame) listFrame = requestAnimationFrame(renderRows);
}

function renderRows() {
  listFrame = 0;
  if (!scroll.clientHeight) return;
  const top = Math.max(0, Math.floor(scroll.scrollTop / rowHeight) - 2);
  const count = Math.ceil(scroll.clientHeight / rowHeight) + 5;
  const bottom = Math.min(state.filtered.length, top + count);
  const fragment = document.createDocumentFragment();
  const logos = [];
  scroll.removeAttribute("aria-activedescendant");
  for (let i = top; i < bottom; i++) {
    const row = state.filtered[i];
    const item = rowNode(row, i);
    if (row.id === selected()) scroll.setAttribute("aria-activedescendant", item.id);
    fragment.append(item);
    if (logos.length < 40 && row.logo && !state.logos.has(row.id) && !state.requested.has(row.id)) {
      logos.push(row.id);
      state.requested.add(row.id);
    }
  }
  rowContent.style.top = top * rowHeight + "px";
  rowContent.replaceChildren(fragment);
  if (logos.length) send("logos", { ids: logos });
}

function setBanner(value) {
  const image = byId("banner-image");
  const src = dataImage(value);
  image.hidden = !src;
  if (src) image.src = src;
  else image.removeAttribute("src");
}

function paintBrand() {
  const logo = byId("brand-logo");
  const id = state.detail?.server ? state.detail.id : "";
  const own = id && state.logos.get(id);
  byId("banner-lockup").hidden = !!own;
  byId("brand-server").hidden = !own;
  logo.hidden = !own;
  if (own) {
    logo.src = own;
    setText("brand-name", state.detail.server.name || id, true);
    setText("brand-note", id);
  } else {
    logo.removeAttribute("src");
  }
}

function setText(id, value, clipped = false) {
  const element = byId(id);
  element.textContent = value;
  if (clipped) element.dataset.clip = value;
}

function infoList(id, details, loading, unavailable, empty, rule = false) {
  const list = byId(id);
  const current = list.scrollTop;
  if (!details?.length) {
    list.replaceChildren(node("span", "info-empty", loading ? "Loading…" : !details ? unavailable : empty));
    return;
  }
  const fragment = document.createDocumentFragment();
  for (const entry of details) {
    const row = node("div", "info-row" + (rule ? " rule" : ""));
    row.append(node("span", "", entry.name), node("span", "", String(rule ? entry.value : entry.score)));
    fragment.append(row);
  }
  list.replaceChildren(fragment);
  list.scrollTop = current;
}

function renderDetail() {
  const detail = state.detail;
  const server = detail?.server;
  byId("detail-content").hidden = !server;
  byId("detail-empty").hidden = !!server;
  byId("play").disabled = !server || state.busy || !!detail.loading;
  paintBrand();
  if (!server) return;
  setText("server-name", server.name || detail.id, true);
  setText("server-address", detail.id, true);
  byId("server-address").dataset.tip = detail.id;
  const stats = server.players === null ? "Waiting for server" : server.players + "/" + server.capacity + " players";
  setText("server-stats", stats + (server.ping === null ? "" : " · " + server.ping + " ms"));
  setText("server-mode", [server.mode, server.language].filter(Boolean).join(" · "));
  const tags = [detail.version, server.partner && "Partner", server.verified && "Verified"].filter(Boolean);
  byId("server-tags").replaceChildren(...tags.map(tag => {
    const badge = node("span", "badge" + (server.openMp ? " open" : ""), tag);
    badge.dataset.tip = tag;
    return badge;
  }));
  byId("server-tags").hidden = !tags.length;
  const favorite = byId("favorite");
  const caption = detail.favorite ? "Remove from favorites" : "Add to favorites";
  favorite.dataset.tip = caption;
  favorite.setAttribute("aria-label", caption);
  favorite.setAttribute("aria-pressed", detail.favorite);
  for (const id of ["discord", "website"]) {
    byId(id).hidden = !detail[id];
    byId(id).dataset.tip = (id === "website" ? "Website" : "Discord") + "\n" + detail[id];
  }
  byId("server-links").hidden = !detail.discord && !detail.website;
  paintPicker("server-client", detail.client ?? "default", true, !!detail.dl);
  infoList("player-list", detail.players, detail.loading, "Player list unavailable", "No players online");
  infoList("rule-list", detail.rules, detail.loading, "Rules unavailable", "No rules reported", true);
}

function pickerCaption(value) {
  return value === "default" ? "Use default · " + versions[state.defaultVersion] : versions[value];
}

function paintPicker(id, value, fallback = false, locked = false) {
  const root = byId(id);
  const disabled = state.busy || locked;
  if (activePicker === root) {
    if (root.dataset.value === value && !disabled) return;
    closePicker();
  }
  if (root.dataset.value === value && root.dataset.disabled === String(disabled) &&
      root.dataset.default === state.defaultVersion) return;
  root.dataset.value = value;
  root.dataset.default = state.defaultVersion;
  root.dataset.disabled = String(disabled);
  const button = node("button");
  button.type = "button";
  button.disabled = disabled;
  button.setAttribute("aria-haspopup", "listbox");
  button.setAttribute("aria-expanded", "false");
  button.setAttribute("aria-labelledby", id + "-label " + id + "-value");
  const label = node("span", "", pickerCaption(value));
  label.id = id + "-value";
  button.append(label, icon("chevron"));
  button.addEventListener("click", () => {
    if (activePicker === root) closePicker(true);
    else openPicker(root, fallback ? ["default", ...Object.keys(versions)] : Object.keys(versions));
  });
  root.replaceChildren(button);
}

function openPicker(root, choices) {
  closePicker();
  const button = root.firstElementChild;
  const menu = node("div", "picker-menu");
  menu.setAttribute("role", "listbox");
  if (root.getBoundingClientRect().bottom + choices.length * 33 > window.innerHeight - 8)
    menu.classList.add("up");
  for (const choice of choices) {
    const option = node("button", "", pickerCaption(choice));
    option.type = "button";
    option.setAttribute("role", "option");
    option.setAttribute("aria-selected", choice === root.dataset.value);
    option.addEventListener("click", () => chooseVersion(root.id, choice));
    menu.append(option);
  }
  menu.addEventListener("keydown", event => {
    if (event.key === "Escape") {
      event.preventDefault();
      event.stopPropagation();
      closePicker(true);
    } else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      event.preventDefault();
      const next = event.key === "ArrowDown" ? document.activeElement.nextElementSibling :
        document.activeElement.previousElementSibling;
      (next || (event.key === "ArrowDown" ? menu.firstElementChild : menu.lastElementChild)).focus();
    }
  });
  root.append(menu);
  activePicker = root;
  button.setAttribute("aria-expanded", "true");
  menu.querySelector('[aria-selected="true"]')?.focus();
}

function closePicker(focus = false) {
  if (!activePicker) return;
  const button = activePicker.firstElementChild;
  activePicker.querySelector(".picker-menu")?.remove();
  button.setAttribute("aria-expanded", "false");
  if (focus && !button.disabled) button.focus();
  activePicker = null;
}

function chooseVersion(id, value) {
  closePicker(true);
  if (state.busy) return;
  if (id === "default-client") {
    clearTimeout(folderTimer);
    native("defaultVersion", value, { folder: byId("folder").value });
  } else {
    if (id === "join-client" && (!state.join || selected() !== state.join.id)) return;
    forServer("serverVersion", { value });
  }
}

function updateControls() {
  paintPicker("default-client", state.defaultVersion);
  const detail = state.detail;
  if (detail) paintPicker("server-client", detail.client ?? "default", true, !!detail.dl);
  if (state.join) paintPicker("join-client", detail?.client ?? state.defaultVersion, false, !!detail?.dl);
  byId("play").disabled = state.busy || !detail || !!detail.loading;
  byId("join-button").disabled = state.busy;
  byId("save").disabled = state.busy;
  byId("browse-folder").disabled = state.busy;
  byId("folder").disabled = state.busy;
  byId("manifest-save").disabled = state.busy;
  renderClients();
}

function renderClients(requested = null) {
  const clients = state.clients;
  const missing = [];
  for (const version of Object.keys(versions)) {
    const key = version.toLowerCase();
    const installed = !!clients[key];
    if (!installed) missing.push(versions[version]);
    const label = byId("client-" + key);
    label.textContent = installed ? "Installed" : "Missing";
    label.classList.toggle("installed", installed);
    const button = byId("download-" + key);
    button.hidden = installed || (version === "DL" && !clients.r3);
    button.disabled = state.busy || !clients.download;
  }
  byId("client-import").disabled = state.busy;
  setText("client-folder", clients.folder ? "Import reads samp.dll and its files from " + clients.folder :
    "Choose your GTA San Andreas folder in Settings to import.");
  setText("clients-summary", missing.length ? "Missing: " + missing.join(", ") : "All game clients are available.");
  if (requested === null) return;
  const download = clients.download ? " or download it" : "";
  const extra = clients.download ? "" : " Downloads need a client manifest URL in Settings → Advanced.";
  const dlHelp = "0.3.DL (CoreMP) uses the official SA-MP 0.3.7-R3-1 files. Import them from your SA-MP install" +
    (clients.download ? " or download them." : ".");
  setText("clients-intro", requested === "DL" && !clients.dl ? dlHelp + extra : requested && missing.includes(versions[requested])
    ? versions[requested] + " is not installed yet. Import it from your SA-MP install" + download + "." + extra
    : "Core Multiplayer plays with your own SA-MP 0.3.7-R3 or 0.3.7-R5 client files." + extra);
}

function showClients(value) {
  state.clients = value;
  renderClients(value.requested ?? "");
  if (!value.open || clientsDialog.open) return;
  closePicker();
  if (joinDialog.open) joinDialog.close();
  if (!state.busy) byId("client-progress").hidden = true;
  clientsDialog.showModal();
}

function clientProgress(value) {
  const progress = byId("client-progress");
  progress.hidden = false;
  progress.classList.toggle("error", value.error);
  byId("client-bar").style.width = Math.min(100, Math.max(0, value.percent)) + "%";
  setText("client-message", value.message);
  if (value.cancel !== null) byId("client-pause").hidden = !value.cancel;
  if (value.done) byId("client-pause").hidden = true;
}

function receiveSettings(value) {
  document.documentElement.dataset.theme = value.light ? "light" : "dark";
  const toggle = byId("theme-toggle");
  toggle.dataset.tip = value.light ? "Switch to dark mode" : "Switch to light mode";
  toggle.setAttribute("aria-label", toggle.dataset.tip);
  document.body.dataset.drag = String(value.draggable);
  state.defaultVersion = value.defaultVersion;
  byId("splash-branding").checked = value.splashBranding !== false;
  byId("chat-enabled").checked = value.chatEnabled !== false;
  byId("chat-timestamps").checked = value.chatTimestamps === true;
  byId("chat-typing-background").checked = value.chatTypingBackground !== false;
  byId("chat-options").hidden = value.chatEnabled === false;
  for (const button of document.querySelectorAll("[data-theme-choice]"))
    button.setAttribute("aria-pressed", button.dataset.themeChoice === value.theme);
  if (value.nickname !== null) byId("nickname").value = value.nickname;
  if (value.folder !== null) byId("folder").value = value.folder;
  if (value.manifestUrl != null) byId("manifest-url").value = value.manifestUrl;
  setText("version", value.version);
  updateControls();
}

function showJoin(value) {
  if (value.id !== selected() || joinDialog.open) return;
  closePicker();
  state.join = value;
  setText("join-title", value.name);
  setText("join-address", value.id);
  byId("join-name").value = value.nickname;
  byId("join-secret-field").hidden = !value.locked;
  byId("join-secret").required = value.locked;
  byId("join-secret").value = value.locked ? value.password : "";
  byId("join-error").hidden = true;
  paintPicker("join-client", value.client, false, !!value.dl);
  joinDialog.showModal();
  byId("join-name").select();
}

function showNotice(value) {
  if (value.join && joinDialog.open && value.error) {
    byId("join-error").hidden = false;
    setText("join-error", value.message);
  }
  const notice = byId("settings").open ? byId("settings-notice") : byId("notice");
  notice.classList.toggle("error", value.error);
  notice.textContent = value.message;
  notice.hidden = false;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => { notice.hidden = true; }, value.error ? 7800 : 3600);
}

function receive({ type, value }) {
  switch (type) {
    case "settings": receiveSettings(value); break;
    case "list":
      state.lists.set(value.page, value);
      if (state.page === value.page) updateList();
      break;
    case "detail":
      if (value && value.id !== selected()) break;
      state.detail = value;
      renderDetail();
      if (joinDialog.open && value?.id === state.join?.id)
        paintPicker("join-client", value.client ?? state.defaultVersion, false, !!value.dl);
      break;
    case "logo": {
      state.requested.delete(value.id);
      state.logos.set(value.id, dataImage(value.image));
      if (state.logos.size > 256) state.logos.delete(state.logos.keys().next().value);
      scheduleRows();
      if (value.id === state.detail?.id) paintBrand();
      break;
    }
    case "banner": setBanner(value); break;
    case "clientStatus": setText("client-status", value); break;
    case "busy":
      state.busy = value;
      updateControls();
      break;
    case "notice": showNotice(value); break;
    case "join": showJoin(value); break;
    case "joined":
      if (joinDialog.open && state.join?.id === value) joinDialog.close();
      break;
    case "nickname": byId("nickname").value = value; break;
    case "added":
      addDialog.close();
      search.value = "";
      openPage("favorites", false);
      select(value);
      updateList();
      break;
    case "addError":
      setText("add-error", value);
      byId("add-error").hidden = false;
      break;
    case "folder":
      byId("folder").value = value;
      checkFolder();
      break;
    case "clients": showClients(value); break;
    case "clientSetup": clientProgress(value); break;
    case "elevate":
      setText("elevate-message", value);
      if (!byId("elevate-dialog").open) byId("elevate-dialog").showModal();
      break;
  }
}

function checkFolder() {
  clearTimeout(folderTimer);
  folderTimer = setTimeout(() => native("folderStatus", byId("folder").value), 250);
}

function bindClick(id, action) {
  byId(id).addEventListener("click", action);
}

for (const button of document.querySelectorAll("[data-page]"))
  button.addEventListener("click", () => openPage(button.dataset.page));
for (const button of document.querySelectorAll("[data-window]"))
  button.addEventListener("click", () => native("window", button.dataset.window));
for (const button of document.querySelectorAll("[data-theme-choice]"))
  button.addEventListener("click", () => native("theme", button.dataset.themeChoice));
for (const button of document.querySelectorAll("[data-dismiss]"))
  button.addEventListener("click", () => button.closest("dialog").close());

const drag = byId("drag-region");
let dragOrigin = null;
drag.addEventListener("mousedown", event => {
  if (event.button !== 0 || document.body.dataset.drag === "true") return;
  if (event.detail === 2) {
    dragOrigin = null;
    native("window", "maximize");
  } else {
    dragOrigin = [event.screenX, event.screenY];
  }
});
document.addEventListener("mousemove", event => {
  if (!dragOrigin || !(event.buttons & 1)) return;
  if (Math.abs(event.screenX - dragOrigin[0]) + Math.abs(event.screenY - dragOrigin[1]) > 4) {
    dragOrigin = null;
    native("window", "drag");
  }
});
document.addEventListener("mouseup", () => { dragOrigin = null; });
document.addEventListener("pointerdown", event => {
  if (activePicker && !activePicker.contains(event.target)) closePicker();
});
document.addEventListener("focusin", event => {
  if (activePicker && !activePicker.contains(event.target)) closePicker();
});

bindClick("theme-toggle", () => native("theme", document.documentElement.dataset.theme === "light" ? "dark" : "light"));
bindClick("settings-open", () => {
  const settings = byId("settings");
  byId("settings-notice").hidden = true;
  if (!settings.open) settings.showModal();
});
bindClick("refresh", () => send("refresh"));
bindClick("add", () => {
  byId("add-form").reset();
  byId("add-error").hidden = true;
  if (!addDialog.open) addDialog.showModal();
});
bindClick("back", () => {
  document.body.dataset.peek = "false";
  scheduleRows();
});
bindClick("favorite", () => forServer("favorite"));
bindClick("play", () => forServer("prepareJoin"));
bindClick("discord", () => forServer("discord"));
bindClick("website", () => forServer("website"));
bindClick("browse-folder", () => send("browseFolder"));
bindClick("clients-open", () => send("showClients"));
bindClick("client-import", () => native("importClient", ""));
bindClick("download-r3", () => native("downloadClient", "R3"));
bindClick("download-r5", () => native("downloadClient", "R5"));
bindClick("download-dl", () => native("downloadClient", "DL"));
bindClick("client-pause", () => send("pauseClient"));
byId("manifest-form").addEventListener("submit", event => {
  event.preventDefault();
  native("saveManifest", byId("manifest-url").value.trim());
});
bindClick("elevate", () => {
  byId("elevate-dialog").close();
  send("elevate");
});
byId("folder").addEventListener("input", checkFolder);
byId("splash-branding").addEventListener("change", event => {
  native("splashBranding", event.target.checked ? "on" : "off");
});
for (const [id, action] of [["chat-enabled", "chatEnabled"], ["chat-timestamps", "chatTimestamps"],
  ["chat-typing-background", "chatTypingBackground"]]) {
  byId(id).addEventListener("change", event => native(action, event.target.checked ? "on" : "off"));
}
byId("settings-form").addEventListener("submit", event => {
  event.preventDefault();
  clearTimeout(folderTimer);
  send("save", { nickname: byId("nickname").value.trim(), folder: byId("folder").value });
});
byId("add-form").addEventListener("submit", event => {
  event.preventDefault();
  native("add", byId("add-address").value.trim());
});
byId("join-form").addEventListener("submit", event => {
  event.preventDefault();
  if (!state.join || state.busy || state.join.id !== selected()) return;
  byId("join-error").hidden = true;
  const nickname = byId("join-name").value.trim();
  if (!/^[A-Za-z0-9\[\]()$@._=]{3,24}$/.test(nickname)) {
    byId("join-error").hidden = false;
    setText("join-error", "Use 3–24 characters: letters, numbers or []()$@._=.");
    byId("join-name").focus();
    return;
  }
  forServer("join", { nickname, password: state.join.locked ? byId("join-secret").value : "" });
});
joinDialog.addEventListener("close", () => {
  closePicker();
  byId("join-secret").value = "";
  state.join = null;
});
search.addEventListener("input", () => {
  scroll.scrollTop = 0;
  updateList();
});
scroll.addEventListener("scroll", scheduleRows, { passive: true });
scroll.addEventListener("click", event => {
  const row = event.target.closest("[data-server]");
  if (row) {
    select(row.dataset.server, true);
    scroll.focus({ preventScroll: true });
  }
});
scroll.addEventListener("dblclick", event => {
  if (event.target.closest("[data-server]")) forServer("prepareJoin");
});
scroll.addEventListener("keydown", event => {
  if (event.key === "Enter") {
    forServer("prepareJoin");
    return;
  }
  const index = state.filtered.findIndex(row => row.id === selected());
  const page = Math.max(1, Math.floor(scroll.clientHeight / rowHeight));
  const navigation = { ArrowDown: index + 1, ArrowUp: index - 1, Home: 0,
    End: state.filtered.length - 1, PageDown: index + page, PageUp: index - page };
  if (!(event.key in navigation) || !state.filtered.length) return;
  event.preventDefault();
  const next = Math.min(state.filtered.length - 1, Math.max(0, navigation[event.key]));
  select(state.filtered[next].id);
  const y = next * rowHeight;
  if (y < scroll.scrollTop) scroll.scrollTop = y;
  else if (y + rowHeight > scroll.scrollTop + scroll.clientHeight)
    scroll.scrollTop = y + rowHeight - scroll.clientHeight;
});
window.addEventListener("resize", scheduleRows);
document.addEventListener("contextmenu", event => event.preventDefault());
document.addEventListener("dragstart", event => event.preventDefault());
document.addEventListener("keydown", event => {
  const key = event.key.toLowerCase();
  const control = event.ctrlKey || event.metaKey;
  if (key === "f5" || key === "f12" || (event.altKey && (key === "arrowleft" || key === "arrowright")) ||
      (control && ["r", "p", "f", "+", "=", "-", "0"].includes(key)))
    event.preventDefault();
}, true);
document.addEventListener("wheel", event => {
  if (event.ctrlKey || event.metaKey) event.preventDefault();
}, { passive: false });

const tooltip = byId("tooltip");
let tipTarget = null;
let tipTimer = 0;

function hideTip() {
  tipTarget = null;
  clearTimeout(tipTimer);
  tooltip.classList.remove("open");
}

document.addEventListener("pointerover", event => {
  const element = event.target.closest("[data-tip], [data-clip]");
  if (!element || element === tipTarget) return;
  hideTip();
  tipTarget = element;
  const x = event.clientX;
  const y = event.clientY;
  tipTimer = setTimeout(() => {
    if (!element.isConnected) return;
    const value = element.dataset.tip || (element.scrollWidth > element.clientWidth ? element.dataset.clip : "");
    if (!value) return;
    tooltip.textContent = value;
    tooltip.classList.add("open");
    const width = tooltip.offsetWidth, height = tooltip.offsetHeight;
    tooltip.style.left = Math.max(6, Math.min(x + 10, innerWidth - width - 6)) + "px";
    tooltip.style.top = Math.max(6, y + 17 + height > innerHeight ? y - height - 6 : y + 17) + "px";
  }, 400);
});
document.addEventListener("pointerout", event => {
  if (tipTarget && !tipTarget.contains(event.relatedTarget)) hideTip();
});
document.addEventListener("pointerdown", hideTip);
window.addEventListener("blur", hideTip);
document.addEventListener("scroll", hideTip, true);

host?.addEventListener("message", event => receive(event.data));
send("ready");
