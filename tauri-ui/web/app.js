const t = window.deskI18n.translate;
const $ = id => document.getElementById(id);
const invoke = (command, args) => window.__TAURI__.core.invoke(command, args);
const listen = (name, callback) => window.__TAURI__.event.listen(name, callback);
const form = $("connect");
const mode = () => form.elements.mode.value;

let ready = false;
let active = false;
let submitting = false;
let lastProfile;
let manual = false;
let selectedName = "";
let discoveryGeneration = 0;
let audioErrorRoute = "";
const errors = message => {
  audioErrorRoute = "";
  $("error").textContent = t(String(message ?? ""));
  $("error").hidden = !message;
  $("connectError").textContent = t(String(message ?? ""));
  $("connectError").hidden = !message;
};

const processLabels = {Starting:"Iniciando", Stopping:"Parando", RetryPending:"Aguardando nova tentativa", Stopped:"Parado"};
const connectionLabels = {Listening:"Aguardando clientes", Connected:"Conectado", Connecting:"Conectando", Disconnected:"Desconectado"};
const systems = {windows:"Windows", macos:"macOS", linux:"Linux", freebsd:"FreeBSD", unknown:"Sistema desconhecido"};

function setStatus(state, label) {
  $("status").dataset.connection = state;
  $("status").title = label;
  if ($("statusLabel").textContent !== label) $("statusLabel").textContent = label;
}

function openConnection(role) {
  if (!ready || active) return;
  form.elements.mode.value = role;
  manual = false;
  errors("");
  controls();
  drawDesk(lastProfile);
  $("connectionDialog").showModal();
  if (role === "client" && !$("discover").disabled) $("discover").click();
}
$("connectionDialog").addEventListener("close", () => {
  discoveryGeneration++;
  $("discover").disabled = false;
});
$("openConnect").onclick = () => openConnection("client");
$("share").onclick = () => openConnection("server");
$("openConnections").onclick = () => $("connections").showModal();
$("openDiagnostics").onclick = () => $("diagnosticDialog").showModal();
for (const button of document.querySelectorAll("[data-close]"))
  button.onclick = () => button.closest("dialog").close();
for (const button of document.querySelectorAll("[data-category]")) {
  button.onclick = () => {
    for (const item of document.querySelectorAll("[data-category]")) {
      const selected = item === button;
      $("category-" + item.dataset.category).hidden = !selected;
      item.setAttribute("aria-pressed", String(selected));
    }
  };
}
$("invitation").addEventListener("cancel", e => e.preventDefault());
function controls() {
  const client = mode() === "client";
  $("openConnect").hidden = active;
  $("openConnect").disabled = $("share").disabled = !ready || submitting;
  $("share").hidden = active;
  $("openConnections").hidden = !active;
  $("diagnostics").querySelector("button:not([type])").textContent = active ? t("Aplicar e reiniciar") : t("Aplicar");
  $("connectTitle").textContent = client ? t("Conectar a um servidor") : t("Iniciar servidor");
  $("networkList").hidden = manual;
  $("networkTab").setAttribute("aria-pressed", String(!manual));
  $("manual").setAttribute("aria-pressed", String(manual));
  $("serverPanel").hidden = client || !active;
  $("discoveryPanel").hidden = !client;
  $("hostLabel").hidden = !client;
  $("manualFields").hidden = active || (client && !manual);
  $("manual").disabled = active || submitting;
  $("manual").setAttribute("aria-expanded", String(manual && client && !active));
  const host = $("host").value.trim();
  $("destination").hidden = !client || !host || (manual && !active);
  $("destination").textContent = selectedName || host;
  if (client && active && lastProfile?.connection === "Connected")
    $("destination").textContent = t("Conectado a {name}", {name:selectedName || host});
  const connecting = client && active && lastProfile?.connection !== "Connected";
  $("stop").textContent = client ? (connecting ? t("Cancelar tentativa") : t("Desconectar")) : t("Parar servidor");
  $("host").required = client;
  for (const input of [...form.elements.mode, $("port"), $("host")]) input.disabled = active || submitting;
  $("start").hidden = active || (client && !manual && !host);
  $("start").disabled = !ready || submitting;
  $("start").textContent = client ? (!manual && host && host === lastProfile?.host ? t("Reconectar") : t("Conectar")) : t("Iniciar servidor");
  $("stop").hidden = !active;
  $("restart").hidden = !active;
  for (const button of document.querySelectorAll("[data-action]")) button.disabled = !ready;
  document.querySelector('[data-action="exportServer"]').disabled = !ready || !!lastProfile?.externalConfig;
  for (const button of $("servers").querySelectorAll("button")) button.disabled = active || submitting;
}
let drag, waitingId, waitingForMove, waitTimer, keyboardMoveName;
function finishMove(message) {
  clearTimeout(waitTimer);
  clearPreview();
  waitingId = null;
  waitingForMove = false;
  $("requestManager").disabled = false;
  $("moveStatus").textContent = t(message);
  if (keyboardMoveName) {
    const name = keyboardMoveName;
    keyboardMoveName = null;
    queueMicrotask(() => deskModel?.nodes.get(name)?.querySelector("button")?.focus());
  }
}
const desk = document.querySelector(".desk");
const map = $("screens");
const zoomIn = $("deskZoomIn"), zoomOut = $("deskZoomOut");
const zoomLabel = $("deskZoomLevel");
const precisePercent = new Intl.NumberFormat("pt-BR", {style:"percent", maximumFractionDigits:2});
const minZoom = .25, maxZoom = 2.5, zoomStep = 1.25;
let viewX = 0, viewY = 0, zoom = 1, fitZoom = 1, followFit = true;

function renderView() {
  map.style.transform = `translate(${viewX}px, ${viewY}px) scale(${zoom})`;
  const percent = zoom < .01 ? precisePercent.format(zoom) : Math.round(zoom * 100) + "%";
  if (zoomLabel.textContent !== percent) zoomLabel.textContent = percent;
  zoomIn.disabled = zoom >= maxZoom;
  zoomOut.disabled = zoom <= Math.min(minZoom, fitZoom);
}

function frameDesk() {
  const width = desk.clientWidth, height = desk.clientHeight;
  if (!width || !height || !map.offsetWidth || !map.offsetHeight) return;
  fitZoom = Math.min(1, Math.max(1, width - 56) / map.offsetWidth, Math.max(1, height - 56) / map.offsetHeight);
  if (!followFit) return;
  zoom = fitZoom;
  viewX = (width - map.offsetWidth * zoom) / 2;
  viewY = (height - map.offsetHeight * zoom) / 2;
  renderView();
}

function zoomDesk(factor, x = desk.clientWidth / 2, y = desk.clientHeight / 2) {
  const next = Math.max(Math.min(minZoom, fitZoom), Math.min(maxZoom, zoom * factor));
  if (next === zoom) return;
  followFit = false;
  viewX = x - (x - viewX) * next / zoom;
  viewY = y - (y - viewY) * next / zoom;
  zoom = next;
  renderView();
}

function panDesk(dx, dy) {
  if (!dx && !dy) return;
  followFit = false;
  viewX += dx;
  viewY += dy;
  renderView();
}

function deskPoint(event) {
  const box = desk.getBoundingClientRect();
  return {x: event.clientX - box.left, y: event.clientY - box.top};
}

function fitDesk() {
  followFit = true;
  frameDesk();
}

zoomIn.addEventListener("click", () => zoomDesk(zoomStep));
zoomOut.addEventListener("click", () => zoomDesk(1 / zoomStep));
$("deskFit").addEventListener("click", fitDesk);
desk.addEventListener("wheel", event => {
  if (drag) return;
  event.preventDefault();
  const {x,y} = deskPoint(event);
  const units = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? desk.clientHeight : 1;
  zoomDesk(Math.exp(-event.deltaY * units * .002), x, y);
}, {passive:false});
desk.addEventListener("keydown", event => {
  if (event.target !== desk) return;
  if (event.key === "+" || event.key === "=") zoomDesk(zoomStep);
  else if (event.key === "-") zoomDesk(1 / zoomStep);
  else if (event.key === "Home") fitDesk();
  else if (event.key === "ArrowLeft") panDesk(48, 0);
  else if (event.key === "ArrowRight") panDesk(-48, 0);
  else if (event.key === "ArrowUp") panDesk(0, 48);
  else if (event.key === "ArrowDown") panDesk(0, -48);
  else return;
  event.preventDefault();
});

const deskPointers = new Map();
desk.addEventListener("pointerdown", event => {
  if (event.button !== 0 || event.target.closest(".screen") || drag || deskPointers.size >= 2) return;
  desk.setPointerCapture(event.pointerId);
  deskPointers.set(event.pointerId, deskPoint(event));
  desk.dataset.panning = "";
});
desk.addEventListener("pointermove", event => {
  const previous = deskPointers.get(event.pointerId);
  if (!previous) return;
  const next = deskPoint(event);
  const dx = next.x - previous.x, dy = next.y - previous.y;
  if (deskPointers.size === 2) {
    const [first, second] = deskPointers.values();
    const other = previous === first ? second : first;
    const distance = Math.hypot(previous.x - other.x, previous.y - other.y);
    if (distance > 0) {
      zoomDesk(Math.hypot(next.x - other.x, next.y - other.y) / distance,
        (previous.x + other.x) / 2, (previous.y + other.y) / 2);
    }
    panDesk(dx / 2, dy / 2);
  } else {
    panDesk(dx, dy);
  }
  deskPointers.set(event.pointerId, next);
});
for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) {
  desk.addEventListener(type, event => {
    deskPointers.delete(event.pointerId);
    if (!deskPointers.size) delete desk.dataset.panning;
  });
}
if (typeof ResizeObserver !== "undefined") {
  const resize = new ResizeObserver(frameDesk);
  resize.observe(desk);
  resize.observe(map);
}

const directions = [["left",-1,0], ["right",1,0], ["up",0,-1], ["down",0,1]];
const ghost = document.createElement("div");
ghost.className = "monitor-preview";
ghost.setAttribute("aria-hidden", "true");
let selectedSlot, deskModel, detailName;
function clearPreview() {
  ghost.remove();
  selectedSlot = null;
  $("screens").querySelector(".drag-source")?.classList.remove("drag-source");
  drag = null;
}

// Mirror the server's attachment, connectivity and whole-map bounds checks.
function validSlots(source, pieces, bounds) {
  const rest = pieces.filter(p => p.name !== source.name);
  const key = (x,y) => x + "," + y;
  const occupied = new Set(rest.map(p => key(p.column, p.row)));
  const slots = new Map();
  for (const anchor of rest) for (const [side,dx,dy] of directions) {
    const x = anchor.column + dx, y = anchor.row + dy, id = key(x,y);
    if (occupied.has(id) || slots.has(id) || (x === source.column && y === source.row)) continue;
    if (bounds && rest.some(p => Math.abs(x-p.column) >= bounds.columns || Math.abs(y-p.row) >= bounds.rows)) continue;
    const seen = new Set([id]), queue = [[x,y]];
    for (const [cx,cy] of queue) for (const [,sx,sy] of directions) {
      const nx = cx+sx, ny = cy+sy, next = key(nx,ny);
      if (occupied.has(next) && !seen.has(next)) { seen.add(next); queue.push([nx,ny]); }
    }
    if (seen.size === pieces.length) slots.set(id,{anchor:anchor.name, side, dx, dy});
  }
  return [...slots.values()];
}
function preview(event) {
  if (!drag || waitingId) return;
  const css = getComputedStyle(map);
  const gapX = parseFloat(css.columnGap) || 0, gapY = parseFloat(css.rowGap) || 0;
  let nearest, previous, distance = Infinity;
  for (const slot of drag.slots) {
    const anchor = deskModel.nodes.get(slot.anchor);
    const box = anchor.getBoundingClientRect();
    const ox = slot.dx * (box.width / zoom + gapX), oy = slot.dy * (box.height / zoom + gapY);
    const d = Math.hypot(event.clientX-box.left-box.width/2-ox*zoom, event.clientY-box.top-box.height/2-oy*zoom);
    if (slot === selectedSlot) previous = {slot,anchor,ox,oy,d};
    if (d < distance) { nearest = {slot,anchor,ox,oy}; distance = d; }
  }
  if (previous && previous.d <= distance + 5) nearest = previous;
  if (!nearest) return;
  event.preventDefault();
  const {slot,anchor,ox,oy} = nearest;
  ghost.style.left = (anchor.offsetLeft+ox) + "px";
  ghost.style.top = (anchor.offsetTop+oy) + "px";
  ghost.dataset.side = slot.side;
  if (!ghost.isConnected) map.append(ghost);
  selectedSlot = slot;
}
desk.addEventListener("dragover", preview);
desk.addEventListener("dragleave", event => {
  if (drag && !desk.contains(event.relatedTarget)) { ghost.remove(); selectedSlot = null; }
});
desk.addEventListener("drop", async event => {
  if (!drag || waitingId) return;
  preview(event);
  if (!selectedSlot) return;
  await moveScreen(drag.source, selectedSlot);
});
async function moveScreen(source, {anchor,side}) {
  if (waitingId) return;
  const request = {action:"moveScreen", id:crypto.randomUUID(), source, revision:deskModel.revision, anchor, side};
  drag = null;
  waitingId = request.id;
  waitingForMove = true;
  $("moveStatus").textContent = deskModel.remote ? t("Aguardando confirmação do servidor…") : t("Aplicando disposição…");
  waitTimer = setTimeout(() => finishMove(t("Confirmação não recebida. Confira a mesa antes de repetir.")), 65000);
  try { await invoke("control", {request}); } catch (error) { finishMove(String(error)); }
}
function enableMove(screen, piece) {
  screen.draggable = true;
  screen.addEventListener("dragstart", event => {
    if (waitingId || deskPointers.size || event.target.closest("button")) {
      event.preventDefault(); return;
    }
    drag = {source:piece.name, slots:validSlots(piece, deskModel.pieces, deskModel.bounds)};
    screen.classList.add("drag-source");
    event.dataTransfer.setData("text/plain", piece.name);
    event.dataTransfer.effectAllowed = "move";
  });
  screen.addEventListener("dragend", () => { if (!waitingForMove) clearPreview(); });
}

const glyphs = {
  windows:'<path fill="currentColor" d="M2 4l9-1v8H2zm11-1.3L22 1v10h-9zM2 13h9v8l-9-1zm11 0h9v10l-9-1.6z"/>',
  macos:'<path fill="currentColor" stroke="none" d="M16.9 1c.2 1.4-.4 2.8-1.3 3.8-.9 1-2.1 1.6-3.4 1.5-.1-1.3.5-2.7 1.4-3.6.8-.9 2.1-1.6 3.3-1.7zM20.5 8.4c-1.4.9-2.3 2.2-2.3 3.8 0 2 1.2 3.5 3 4.3-.5 1.6-1.3 3-2.3 4.4-.9 1.2-1.8 2.2-3.2 2.2-1.3 0-1.9-.8-3.5-.8s-2.3.8-3.5.8c-1.3 0-2.3-1.2-3.2-2.5-1.9-2.6-3.4-6.9-2.1-10.2.8-2.2 2.6-3.7 4.9-3.8 1.5-.1 2.8.9 3.8.9 1 0 2.5-1.1 4.3-1 1.6.1 3 .7 4.1 1.9z"/>',
  linux:'<path d="M5 18c0-4 3-6 3-10a4 4 0 018 0c0 4 3 6 3 10M4 20l4-3 2 4zm16 0l-4-3-2 4zM10 10l2 2 2-2z"/><path d="M10 7v1m4-1v1"/>',
  freebsd:'<path d="M4 3l6 3a8 8 0 015 0l6-4-1 8a8 8 0 11-15 1z"/>',
  unknown:'<rect x="2" y="4" width="20" height="14" rx="2"/><path d="M12 18v3m-4 0h8"/>'
};
const products = {deskflow:"Deskflow", synergy:"Synergy", deskonnect:"Deskonnect"};
function productIcon(value) {
  const key = Object.hasOwn(products, value) ? value : "unknown";
  const icon = document.createElement("span");
  icon.className = "product-icon";
  icon.dataset.product = key;
  icon.title = products[key] || t("Aplicativo não identificado");
  icon.setAttribute("role", "img");
  icon.setAttribute("aria-label", icon.title);
  return icon;
}
function osIcon(os) {
  const icon = document.createElement("span");
  icon.className = "os-icon";
  const known = Object.hasOwn(glyphs,os) ? os : "unknown";
  icon.dataset.os = known;
  icon.title = t(systems[known]);
  icon.innerHTML = '<svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="1.6" fill="none" aria-hidden="true">' + glyphs[known] + '</svg>';
  return icon;
}
function renderDetails() {
  const piece = deskModel?.pieces.find(p => p.name === detailName);
  $("machinePanel").hidden = !piece;
  if (!piece) { detailName = null; return; }
  const slots = deskModel.editable ? validSlots(piece, deskModel.pieces, deskModel.bounds) : [];
  const positions = $("movePosition");
  const labels = {left:"À esquerda de {name}", right:"À direita de {name}", up:"Acima de {name}", down:"Abaixo de {name}"};
  const signature = JSON.stringify([document.documentElement.lang, slots]);
  if (positions.dataset.slots !== signature) {
    positions.replaceChildren(...slots.map(slot => new Option(t(labels[slot.side], {name:slot.anchor}), JSON.stringify(slot))));
    positions.dataset.slots = signature;
  }
  $("moveMachine").hidden = !slots.length;
  const info = deskModel.info(piece);
  $("machineName").textContent = piece.name;
  const isHost = piece.primary || (piece.local && !deskModel.remote && lastProfile.mode === "server");
  const serverTime = isHost ? deskModel.startedAt : deskModel.since[piece.name];
  const since = serverTime ? serverTime + (deskModel.remote?.clockOffset || 0) : piece.local && lastProfile.localConnectedAt;
  const facts = [[t("Aplicativo"), Object.hasOwn(products, info.product) ? products[info.product] : t("Não identificado")], [t("Sistema operacional"), Object.hasOwn(systems,info.os) ? t(systems[info.os]) : t(systems.unknown)],
    ["Hostname", info.hostname || t("Não informado")], [t("Usuário"), info.user || t("Não informado")]];
  if (since > 0) {
    const minutes = Math.max(0,Math.floor((Date.now()-since)/60000));
    facts.push([isHost ? t("Compartilhando há") : t("Conectado há"),
      minutes === 0 ? t("Menos de 1 min") : minutes + " min"]);
  }
  if (lastProfile.focus?.computer === piece.name) {
    const display = lastProfile.focus.monitor;
    facts.push([t("Monitor em foco"), display?.name || (display?.width ? display.width + " × " + display.height : t("Não informado"))]);
    facts.push([t("Bordas"), lastProfile.focus.locked ? t("Travadas") : t("Livres")]);
  }
  const dl = $("machineFacts");
  dl.replaceChildren();
  for (const [key,value] of facts) {
    const dt = document.createElement("dt"), dd = document.createElement("dd");
    dt.textContent = key; dd.textContent = value; dl.append(dt,dd);
  }
}
setInterval(() => { if (detailName) renderDetails(); }, 15000);
function closeDetails() {
  const button = deskModel?.nodes.get(detailName)?.querySelector("button");
  detailName = null; renderDetails(); button?.focus();
}
$("moveMachine").addEventListener("submit", event => {
  event.preventDefault();
  if (!deskModel?.editable || waitingId || !$("movePosition").value) return;
  const name = detailName;
  closeDetails();
  moveScreen(name, JSON.parse($("movePosition").value));
  keyboardMoveName = name;
});
$("closeMachine").addEventListener("click", closeDetails);
document.addEventListener("keydown", event => { if (event.key === "Escape" && detailName) closeDetails(); });
$("shareUser").addEventListener("change", event => send({action:"shareUser", enabled:event.target.checked}));
for (const [id, accept] of [["acceptMove",true], ["denyMove",false]]) {
  $(id).addEventListener("click", () => {
    if (lastProfile?.pendingManager?.id) send({action:"decideManager", id:lastProfile.pendingManager.id, accept});
  });
}
$("requestManager").addEventListener("click", async () => {
  if (waitingId) return;
  waitingId = crypto.randomUUID();
  $("requestManager").disabled = true;
  $("moveStatus").textContent = t("Aguardando permissão do servidor…");
  waitTimer = setTimeout(() => finishMove(t("Pedido expirado. Tente novamente.")), 65000);
  try { await invoke("control", {request:{action:"requestManager", id:waitingId}}); }
  catch (error) { finishMove(String(error)); }
});
const inputSymbols = {
  mouse:'<rect x="6" y="2" width="12" height="20" rx="6"/><path d="M12 5v4"/>',
  keyboard:'<rect x="2" y="5" width="20" height="14" rx="3"/><path d="M5 9h1m3 0h1m3 0h1m3 0h1M5 12h1m3 0h1m3 0h1m3 0h1M8 15h8"/>',
  microphone:'<rect x="9" y="2" width="6" height="13" rx="3"/><path d="M5 11a7 7 0 0 0 14 0m-7 7v4m-4 0h8"/>',
  speaker:'<path d="M3 9h4l6-5v16l-6-5H3zm13-1a6 6 0 0 1 0 8m3-11a10 10 0 0 1 0 14"/>',
  permission:'<path d="M12 2l8 3v6c0 5-3 8-8 11-5-3-8-6-8-11V5z"/><path d="m8 11 3 3 5-6"/>'
};
function refreshAudioDialog(s, initial = false) {
  const dialog = $("audioDialog");
  if (!dialog.open && !initial) return;
  if (!s.audio?.supported || s.process !== "Started") { if (dialog.open) dialog.close(); return; }
  $("audioInstallHint").hidden = !!s.audio.virtual;
  const update = s.audio.halUpdate;
  const setup = $("audioSetup");
  setup.hidden = !s.audio.macSetup || (!!s.audio.virtual && !update?.to);
  setup.textContent = update?.to
    ? t("Atualizar áudio de {from} para {to} (reinicia o áudio do Mac)", update)
    : t("Instalar componente de áudio (reinicia o áudio do Mac)");
  const kind = dialog.dataset.kind;
  const select = $("audioDevice");
  const options = [["", t("Desligado")]];
  if (s.audio?.virtual && s.remoteMap?.audioOffers?.[kind]) options.push(["remote", t(kind === "speaker" ? "Enviar o som para o servidor" : "Usar dispositivo do servidor")]);
  for (const source of Object.values(s.remoteMap?.audioSources || {})) {
    if (s.audio?.virtual && source.peer !== s.remoteMap.peer && source.offers?.[kind])
      options.push(["peer:" + source.offers[kind], t(kind === "speaker" ? "Enviar o som para {name}" : "Usar de {name}", {name:source.peer})]);
  }
  if (kind === "speaker") options.push(["default", t("Ouvir neste computador")]);
  else for (const d of s.audio?.devices || []) if (d.kind === kind) options.push([d.id, d.name]);
  const key = JSON.stringify(options);
  if (initial || key !== select.dataset.options) {
    const previous = initial ? s.audio?.selected?.[kind] : select.value;
    select.replaceChildren(...options.map(([id, label]) => new Option(label, id)));
    select.value = options.some(([id]) => id === previous) ? previous : "";
    select.dataset.options = key;
  }
  updateAudioRouteHint();
  if (!setup.hidden && !audioProbeTimer) audioProbeTimer = setInterval(() => send({action:"audioDevices"}), 2000);
  if (setup.hidden) stopAudioProbe();
}
function updateAudioRouteHint() {
  const device = $("audioDevice").value;
  const hint = $("audioRouteHint");
  hint.hidden = $("audioDialog").dataset.kind !== "speaker" || !device;
  hint.textContent = hint.hidden ? "" : t(device === "default"
    ? "O som recebido será reproduzido na saída padrão deste computador."
    : "Após a aprovação no servidor, selecione Deskonnect Speaker como saída de som no sistema ou no aplicativo que deseja transmitir.");
}
$("audioDevice").addEventListener("change", updateAudioRouteHint);
let audioProbeTimer;
function stopAudioProbe() {
  clearInterval(audioProbeTimer);
  audioProbeTimer = undefined;
}
$("audioSetup").onclick = () => send({action:"audioSetup"});
$("audioDialog").addEventListener("close", stopAudioProbe);
$("audioApply").onclick = () => {
  send({action:"audioSelect", kind:$("audioDialog").dataset.kind, device:$("audioDevice").value});
  $("audioDialog").close();
};
function drawInputButtons(screen, piece, s, server, remote) {
  const entry = server && !piece.local && Object.entries(s.inputOffers || {}).find(([,v]) => v.peer === piece.name);
  const [session, offer] = entry || [];
  const ownServer = server && piece.local && s.process === "Started";
  const ownClient = !server && piece.local && remote?.inputSupported;
  const approved = offer ? s.inputGrants?.[session] === offer.offer : !!s.inputOffer && remote?.inputGranted === s.inputOffer;
  const audio = s.audio;
  const audioOwn = audio?.supported && piece.local && (ownServer || remote?.audioOffers);
  const remoteAudio = server && !piece.local && Object.entries(audio?.peers || {}).find(([, v]) => v.peer === piece.name);
  let group = screen.querySelector(".input-bubbles");
  if (!ownServer && !ownClient && !offer && !audioOwn && !remoteAudio) { group?.remove(); return; }
  if (!group) {
    group = document.createElement("div"); group.className = "input-bubbles";
    group.addEventListener("pointerdown", () => { screen.draggable = false; });
    group.addEventListener("pointerleave", () => { screen.draggable = !!deskModel.editable && deskModel.pieces.length > 1; });
    screen.append(group);
  }
  function button(key, label, pressed, status, request) {
    let node = group.querySelector('[data-input="' + key + '"]');
    if (!node) {
      node = document.createElement("button"); node.type = "button"; node.dataset.input = key;
      node.innerHTML = '<svg viewBox="0 0 24 24" aria-hidden="true">' + inputSymbols[key] + '</svg>';
      group.append(node);
    }
    node.title = label; node.setAttribute("aria-label", label);
    node.setAttribute("aria-pressed", String(pressed)); node.dataset.status = status;
    node.disabled = !request; node.onclick = typeof request === "function" ? request : request ? () => send(request) : null;
  }
  for (const [kind, name] of [["speaker", t("Alto-falante")], ["microphone", t("Microfone")]]) {
    const req = remoteAudio?.[1]?.requests?.[kind];
    if (!audioOwn && !req) { group.querySelector('[data-input="' + kind + '"]')?.remove(); continue; }
    if (audioOwn) {
      const selected = !!audio.selected?.[kind];
      button(kind, kind === "speaker" && audio.speakerRecovering ? [name, t("Aguardando nova tentativa")].join(" · ") : name, selected, audio.active?.[kind] ? "active" : selected ? "pending" : "idle", () => {
        $("audioDialog").dataset.kind = kind;
        $("audioTitle").textContent = name;
        refreshAudioDialog(s, true);
        $("audioDialog").showModal();
        send({action:"audioDevices"});
      });
    } else {
      const session = remoteAudio[0];
      const routes = (audio.routes || []).filter(r => r.kind === kind);
      const route = routes.find(r => r.session === session || r.source === session);
      const granted = !!route;
      const allowed = granted || (req.offer ? audio.virtual && !routes.some(r => r.usesLocalVirtual) : req.source || kind === "speaker" || audio.selected?.[kind]);
      const source = req.source && Object.values(audio.peers).find(p => p.requests?.[kind]?.id === req.source);
      const label = source ? t("De {source} para {target}", {source:source.peer, target:piece.name}) : req.offer ? t("Receber de {name}", {name:piece.name}) : t("Compartilhar com {name}", {name:piece.name});
      button(kind, [name, label, route?.reconnecting && t("Aguardando nova tentativa"),
        t(granted ? "Revogar" : "Permitir")].filter(Boolean).join(" · "), granted,
        route?.active ? "active" : "pending",
        allowed ? {action:"audioApprove", kind, session, id:req.id, enabled:!granted} : null);
    }
  }
  if (!offer) group.querySelector('[data-input="permission"]')?.remove();
  if (offer) {
    button("permission", t(approved ? "Revogar mouse e teclado de {name}" : "Permitir mouse e teclado de {name}", {name:piece.name}),
      approved, approved ? "permission" : "pending",
      {action:"grantInput", session, offer:offer.offer, enabled:!approved});
  }
  for (const [key, device, name] of [["mouse",1,t("Mouse")],["keyboard",2,t("Teclado")]]) {
    if (!offer && !ownClient && !ownServer) { group.querySelector('[data-input="' + key + '"]')?.remove(); continue; }
    const offered = !!((offer ? offer.devices ?? 3 : s.offeredDevices ?? (s.inputOffer ? 3 : 0)) & device);
    const selected = !!((ownServer ? s.localDevices ?? 3 : offer ? s.inputMasks?.[session] ?? 3 : remote?.activeDevices ?? 3) & device);
    const on = selected && (ownServer || approved && offered);
    const status = on ? "active" : offered && !approved && !ownServer ? "pending" : ownServer || offered ? "paused" : "idle";
    const request = ownServer ? {action:"inputDevice", local:true, device, enabled:!on} :
      ownClient ? {action:"offerInput", device, enabled:!offered} :
      offered && approved ? {action:"inputDevice", session, offer:offer.offer, device, enabled:!on} : null;
    const state = {active:"Habilitado para transmitir",pending:"Aguardando aprovação",paused:"Pausado",idle:"Não oferecido"}[status];
    const actionLabel = ownClient ? (offered ? "Retirar oferta" : "Oferecer") : on ? "Pausar" : "Ativar";
    const label = [name, t(state), ...(request ? [t(actionLabel)] : [])].join(" · ");
    button(key, label, ownClient ? offered : on, status, request);
  }
}
function drawDesk(s) {
  refreshAudioDialog(s);
  const server = s.mode === "server" && mode() === "server";
  const remote = !server && s.mode === "client" && s.connection === "Connected" &&
    s.remoteMap?.revision && Array.isArray(s.remoteMap.screens) ? s.remoteMap : null;
  const pieces = remote ? remote.screens.filter(p => p && typeof p.name === "string" &&
    Number.isInteger(p.row) && Number.isInteger(p.column) && p.row >= 0 && p.column >= 0 && p.row < 1024 && p.column < 1024)
    .map(p => ({...p, primary:p.local, local:p.name === remote.peer})) :
    server && !s.externalConfig ? [...(s.screens || [])] : [];
  if (waitingId && remote?.receipt?.id === waitingId) finishMove(remote.receipt.message);
  if (!server && s.connection !== "Connected" && waitingId) finishMove(t("Conexão encerrada."));
  if (waitingForMove && remote && !remote.editable) finishMove(t("Permissão encerrada. Confira o mapa atualizado."));
  const pending = server && s.pendingManager?.id ? s.pendingManager : null;
  $("approval").hidden = !pending;
  if (pending) $("moveQuestion").textContent = t("Permitir que {name} organize as telas até se desconectar?", {name:pending.peer});
  const editable = server ? !s.externalConfig && s.revision : remote?.canRequestManager && remote.editable;
  $("requestManager").hidden = !remote?.canRequestManager || !!editable;
  const managers = $("managers");
  managers.replaceChildren();
  if (server) for (const [session, peer] of Object.entries(s.managers || {})) {
    const revoke = document.createElement("button");
    revoke.type = "button";
    revoke.textContent = t("Revogar permissão de {name}", {name:peer});
    revoke.addEventListener("click", () => send({action:"revokeManager", session}));
    managers.append(revoke);
  }
  if (!pieces.some(piece => piece.local)) {
    const column = pieces.reduce((right, piece) => Math.max(right, piece.column + 1), 0);
    pieces.push({name:s.name, local:true, column, row:0});
  }
  if (server && s.externalConfig) {
    for (const name of s.clients || []) if (!pieces.some(p => p.name === name))
      pieces.push({name, local:false, column:pieces.length, row:0});
  }
  const left = Math.min(...pieces.map(piece => piece.column));
  const top = Math.min(...pieces.map(piece => piece.row));
  const clients = remote ? (Array.isArray(remote.clients) ? remote.clients : []) : s.clients || [];
  const revision = remote?.revision || s.revision;
  const info = piece => {
    const local = s.machines?.[s.name] || {};
    if (piece.local) return {...local, product:"deskonnect", user:s.localUser};
    return (remote || s).machines?.[piece.name] || {};
  };
  const signature = JSON.stringify([document.documentElement.lang,pieces,revision,!!editable,!!remote]);
  const sameCards = deskModel?.signature === signature;
  const nodes = sameCards ? deskModel.nodes : new Map();
  const oldRects = new Map();
  let focusedMachine;
  if (!sameCards) {
    for (const [name,node] of deskModel?.nodes || []) {
      oldRects.set(name,{left:node.offsetLeft,top:node.offsetTop});
      if (node.contains(document.activeElement)) focusedMachine = name;
    }
    clearPreview();
    map.replaceChildren();
  }
  deskModel = {signature, nodes, pieces, revision, remote, editable, info, bounds:(remote || s).bounds,
    since:(remote || s).since || {}, startedAt:(remote || s).startedAt};
  $("shareUser").checked = !!s.shareUser;
  for (const piece of pieces) {
    const label = piece.primary ? t("Servidor") : piece.local ? t("Este computador") :
      clients.includes(piece.name) ? t("Conectado") : t("Desconectado");
    const number = s.focus?.numbers?.[piece.name];
    const displayName = number ? number + " · " + piece.name : piece.name;
    const focused = s.focus?.computer === piece.name;
    if (sameCards) {
      const node = nodes.get(piece.name);
      drawInputButtons(node, piece, s, server, remote);
      node.dataset.focused = String(focused);
      node.querySelector("strong").textContent = displayName;
      node.querySelector("small").textContent = label;
      const badge = node.querySelector(".product-icon");
      if (badge.dataset.product !== (info(piece).product || "unknown")) badge.replaceWith(productIcon(info(piece).product));
      const icon = node.querySelector(".os-icon");
      if (icon.dataset.os !== (info(piece).os || "unknown")) icon.replaceWith(osIcon(info(piece).os));
      continue;
    }
    const screen = document.createElement("div");
    screen.className = "screen";
    screen.dataset.local = String(piece.local);
    screen.style.gridColumn = String(piece.column - left + 1);
    screen.style.gridRow = String(piece.row - top + 1);
    const name = document.createElement("strong");
    screen.dataset.focused = String(focused);
    name.title = piece.name;
    name.textContent = displayName;
    const state = document.createElement("small");
    state.textContent = label;
    const details = document.createElement("button");
    details.type = "button"; details.className = "machine-info"; details.textContent = "ⓘ";
    details.setAttribute("aria-label",t("Detalhes de {name}", {name:piece.name}));
    details.setAttribute("aria-controls","machinePanel");
    details.addEventListener("pointerdown", () => { screen.draggable = false; });
    details.addEventListener("pointerleave", () => { screen.draggable = !!editable && pieces.length > 1; });
    details.addEventListener("click", () => {
      screen.draggable = !!editable && pieces.length > 1;
      detailName = piece.name; renderDetails(); $("machineName").focus();
    });
    if (editable && pieces.length > 1) enableMove(screen, piece);
    screen.append(osIcon(info(piece).os), productIcon(info(piece).product), details, name, state);
    drawInputButtons(screen, piece, s, server, remote);
    map.append(screen); nodes.set(piece.name,screen);
  }
  if (oldRects.size && !window.matchMedia?.("(prefers-reduced-motion: reduce)").matches) {
    for (const [name,node] of nodes) {
      const old = oldRects.get(name);
      if (old && (old.left !== node.offsetLeft || old.top !== node.offsetTop))
        node.animate?.([{transform:`translate(${old.left-node.offsetLeft}px,${old.top-node.offsetTop}px)`},{transform:"none"}],
          {duration:180,easing:"ease-out"});
    }
  }
  if (focusedMachine) nodes.get(focusedMachine)?.querySelector(".machine-info")?.focus();
  if (!sameCards) frameDesk();
  renderDetails();
  const note = $("mapNote");
  const unplaced = clients.filter(name => !pieces.some(piece => piece.name === name));
  note.textContent = server && s.externalConfig ? t("Disposição definida por arquivo externo.") : "";
  if (server && unplaced.length) note.textContent += " " + t("Clientes conectados: {name}", {name:unplaced.join(", ")});
  if (editable && pieces.length > 1) note.textContent = t("Arraste um monitor ou escolha a nova posição nos detalhes da tela.");
  if (remote && !editable) note.textContent = remote.external ? t("Disposição definida por arquivo externo.") :
    remote.canRequestManager ? t("Mesa em leitura. Solicite permissão para organizar as telas.") :
    t("Mesa em leitura. A edição exige um servidor atualizado e autenticação dos certificados dos clientes.");
  if (!remote && !server && s.mode === "client" && active && s.connection === "Connected")
    note.textContent = t("Conectado a {name}. A disposição é definida no servidor.", {name:s.host});
  note.hidden = !note.textContent;
}
for (const [button, accept] of [["allowInvite", true], ["denyInvite", false]]) {
  $(button).addEventListener("click", () => {
    const id = lastProfile?.invitation?.id;
    if (id) send({action:"decideInvitation", id, accept});
  });
}
const inputOptions = $("inputOptions");
let inputDirty = false;
function fillInput(values) {
  for (const field of inputOptions.querySelectorAll("input[name]")) {
    if (field.type === "checkbox") field.checked = values?.[field.name] === true;
    else field.value = values?.[field.name] ?? "";
  }
}
inputOptions.addEventListener("input", () => { inputDirty = true; });
inputOptions.addEventListener("reset", event => {
  event.preventDefault(); inputDirty = false; fillInput(lastProfile?.clientOptions);
});
$("defaultInput").addEventListener("click", () => { inputDirty = true; fillInput(lastProfile?.clientDefaults); });
$("clearHistory").addEventListener("click", () => send({action:"clearHistory"}));
inputOptions.addEventListener("submit", async event => {
  event.preventDefault();
  if (!lastProfile?.writable || !inputOptions.reportValidity()) return;
  const options = {};
  for (const field of inputOptions.querySelectorAll("input[name]"))
    options[field.name] = field.type === "checkbox" ? field.checked : field.valueAsNumber;
  inputDirty = false;
  await send({action:"saveClientOptions", options});
});
for (const button of document.querySelectorAll("[data-daemon]")) {
  button.addEventListener("click", () => send({action:"daemonDecision",choice:button.dataset.daemon}));
}
function settingsForm(id, saveAction, resetId) {
  const form = $(id), message = $(id + "Message");
  let original, dirty = false, pending = false;
  function update(state) {
    if (!state?.[id]) return;
    form.querySelector("fieldset").disabled = !state.writable || pending;
    if (id === "network") $("regenerateCertificate").disabled = dirty || pending || state.process !== "Stopped";
    if (dirty || pending) return;
    original = state[id];
    if (id === "application") {
      $("windowsServiceOptions").hidden = !Object.hasOwn(original, "service");
      const language = form.elements.namedItem("language");
      language.replaceChildren(...Object.entries(state.languages).map(([code,name]) => new Option(name,code)));
    }
    for (const [key,value] of Object.entries(original)) {
      if (id === "network" && key === "keySize") {
        if (!$("nextKeySize").dataset.selected) $("nextKeySize").value = value;
        continue;
      }
      const field = form.elements.namedItem(key);
      if (field.type === "checkbox") field.checked = value;
      else field.value = value;
    }
  }
  function result(saved, text) {
    pending = false;
    if (saved) dirty = false;
    update(lastProfile);
    message.textContent = t(text);
  }
  async function submit(action, options) {
    if (pending || !lastProfile?.writable || !original) return;
    pending = true;
    update(lastProfile);
    try { await invoke("control", {request:{action,original,...options}}); }
    catch (e) { result(false, String(e)); }
  }
  form.oninput = event => {
    if (event.target.id === "nextKeySize") { event.target.dataset.selected = "true"; return; }
    dirty = true; message.textContent = ""; update(lastProfile); };
  $(resetId).onclick = () => { dirty = false; update(lastProfile); message.textContent = ""; };
  form.onsubmit = event => {
    event.preventDefault();
    const options = {...original};
    for (const field of form.querySelectorAll("[name]"))
      if (Object.hasOwn(original,field.name)) options[field.name] = field.type === "checkbox" ? field.checked :
        typeof original?.[field.name] === "number" ? Number(field.value) : field.value;
    submit(saveAction, {options});
  };
  return {update, result, submit, offline() { pending = false; form.querySelector("fieldset").disabled = true; }};
}
const diagnostics = settingsForm("diagnostics","saveDiagnostics","resetDiagnostics");
const configSource = settingsForm("configSource","saveSource","resetSource");
const application = settingsForm("application","saveApplication","resetApplication");
const network = settingsForm("network","saveNetwork","resetNetwork");
$("regenerateCertificate").onclick = () => {
  if (window.confirm(t("Substituir a identidade TLS deste computador? Os pares precisarão confiar na nova impressão digital.")))
    network.submit("regenerateCertificate", {bits:Number($("nextKeySize").value)});
};
function updateProfileControls(s) {
  const select = $("profileComputer");
  const names = [...new Set([s.name, ...(s.screens || []).map(screen => screen.name)].filter(Boolean))];
  const selected = select.value;
  if (JSON.stringify(names) !== select.dataset.names) {
    select.replaceChildren(...names.map(name => new Option(name, name)));
    if (names.includes(selected)) select.value = selected;
    select.dataset.names = JSON.stringify(names);
  }
  $("profileControls").disabled = !s.writable || s.process !== "Stopped";
  select.disabled = $("profileName").disabled = !!s.externalConfig;
  $("renameComputer").disabled = !!s.externalConfig || !select.value || !$("profileName").value.trim();
  $("removeComputer").disabled = !!s.externalConfig || !select.value || select.value === s.name;
}
$("profileComputer").onchange = $("profileName").oninput = () => lastProfile && updateProfileControls(lastProfile);
for (const action of ["renameComputer", "removeComputer", "resetProfile"]) {
  $(action).onclick = () => {
    const s = lastProfile;
    if (!s || $("profileControls").disabled || $(action).disabled) return;
    const request = {action, revision:s.revision, editor:s.editorRevision};
    if (action !== "resetProfile") request.name = $("profileComputer").value;
    if (action === "renameComputer") request.replacement = $("profileName").value.trim();
    else if (!window.confirm(action === "resetProfile" ? t("Apagar o mapa, os atalhos, o histórico e as preferências deste perfil?") :
      t("Remover {name} e as ações que só têm esse computador como destino?", {name:request.name}))) return;
    $("profileMessage").textContent = "";
    send(request);
  };
}
function applyState(s) {
  window.deskI18n.setLanguage(s.application?.language, true);
  updateProfileControls(s);
  configSource.update(s);
  application.update(s);
  diagnostics.update(s);
  network.update(s);
  window.serverEditorUI?.update(s);
  $("layoutsNotice").hidden = !s.missingLayouts;
  $("missingLayouts").textContent = s.missingLayouts || "";
  $("ignoreLayouts").disabled = !s.writable;
  $("daemonNotice").hidden = !s.daemonOffline;
  inputOptions.querySelector("fieldset").disabled = !s.writable;
  $("clearHistory").disabled = !s.hasHistory;
  if (!inputDirty) fillInput(s.clientOptions);
  $("fingerprint").textContent = s.fingerprint || t("Certificado local indisponível.");
  const invitation = s.invitation;
  $("invitation").hidden = !invitation?.id;
  if (!invitation?.id && $("invitation").open) $("invitation").close();
  if (invitation?.id) {
    const certificate = invitation.kind === "certificate";
    $("inviteTitle").textContent = certificate ? t("Confiar neste certificado?") : t("Adicionar computador à mesa?");
    $("inviteContext").textContent = certificate ?
      t("Compare esta impressão SHA-256 com a exibida no outro computador antes de aceitar.") :
      t("Um computador pediu acesso. A inclusão reinicia o compartilhamento.");
    $("inviteIdentity").textContent = invitation.identity;
    $("allowInvite").textContent = certificate ? t("Confiar") : t("Adicionar computador");
    if (!$("invitation").open) $("invitation").showModal();

  }
  ready = true;
  active = s.process !== "Stopped";
  if (!lastProfile || active || lastProfile.mode !== s.mode) form.elements.mode.value = s.mode;
  if (!lastProfile || active || lastProfile.host !== s.host) {
    if ($("host").value !== s.host) selectedName = "";
    $("host").value = s.host;
  }
  if (!lastProfile || active || lastProfile.port !== s.port) $("port").value = s.port;
  lastProfile = s;
  if (active && $("connectionDialog").open) $("connectionDialog").close();
  if (!active && $("connections").open) $("connections").close();
  const remotePrimary = s.remoteMap?.screens?.find(piece => piece?.local);
  const remoteProduct = s.remoteMap?.machines?.[remotePrimary?.name]?.product || s.serverProduct;
  const peers = s.mode === "server" ? (s.clients || []) : s.host ? [s.host] : [];
  $("peers").replaceChildren(...(peers.length ? peers : [t("Nenhum computador conectado.")]).map(name => {
    const row = document.createElement("li");
    row.textContent = name;
    if (peers.length && (s.mode === "server" || s.connection === "Connected"))
      row.prepend(productIcon(s.mode === "server" ? s.machines?.[name]?.product : remoteProduct));
    return row;
  }));
  $("openConnections").textContent = s.mode === "server" ? t("Conexões ({count})", {count:peers.length}) : t("Sessão");

  drawDesk(s);
  $("device").textContent = s.name;
  $("tls").textContent = s.tls ? t("TLS habilitado") : t("TLS desabilitado");
  let label = s.process === "Stopped" && s.mode === "client"
    ? t("Desconectado") : t(processLabels[s.process] ?? connectionLabels[s.connection] ?? s.process);
  const sharing = s.process === "Started" && s.mode === "server" && s.connection === "Listening" && peers.length > 0;
  if (sharing) label = peers.length === 1 ? t("Compartilhando com {name}", {name:peers[0]}) : t("Compartilhando com {count} computadores", {count:peers.length});
  setStatus(sharing ? "Connected" : s.process === "Started" ? s.connection : s.process, label);
  controls();
}
$("dismissLayouts").addEventListener("click", () => send({action:"dismissLayouts",remember:false}));
$("ignoreLayouts").addEventListener("click", () => send({action:"dismissLayouts",remember:true}));
const activityChannel = window.BroadcastChannel ? new BroadcastChannel("deskonnect-activity") : null;
const logView = createLogView(errors);
function clearLogs() {
  logView.replace([]);
  activityChannel?.postMessage({lines:[]});
}
if (activityChannel) activityChannel.onmessage = ({data}) => {
  if (data === "snapshot") activityChannel.postMessage({lines:logView.snapshot()});
  if (data === "clear") clearLogs();
};
$("openActivity").addEventListener("click", () => invoke("open_activity").catch(errors));
$("helpTopic").addEventListener("change", async event => {
  const topic = event.target.value;
  $("helpText").textContent = "";
  if (!topic) return;
  try {
    const text = await invoke("help_topic", {topic});
    if ($("helpTopic").value === topic) $("helpText").textContent = text;
  } catch (error) { errors(error); }
});
function appendLog(line) {
  activityChannel?.postMessage({line});
  logView.append(line);
}
async function send(request) {
  try {
    await invoke("control", {request});
  } catch (error) {
    errors(error);
  }
}

function showServers(servers) {
  $("servers").replaceChildren();
  for (const server of servers) {
    const row = document.createElement("li");
    row.className = "server-entry";
    const description = document.createElement("div");
    const name = document.createElement("strong");
    const address = document.createElement("small");
    const details = document.createElement("small");
    name.textContent = server.name || server.host;
    address.textContent = server.host.includes(":") ? `[${server.host}]:${server.port}` : `${server.host}:${server.port}`;
    const product = Object.hasOwn(products, server.product) ? products[server.product] : t("Servidor compatível");
    details.textContent = [product, t(systems[server.os] ?? systems.unknown), server.protocol, server.tls ? "TLS" : t("TCP sem TLS")].join(" · ");
    name.prepend(productIcon(server.product));
    description.append(name, address, details);
    const select = document.createElement("button");
    select.type = "button";
    select.textContent = t("Selecionar");
    select.setAttribute("aria-label", t("Selecionar {name}", {name:name.textContent}));
    select.disabled = active || submitting;
    select.addEventListener("click", () => {
      // Announced TLS and identity are informational. Only the user-selected endpoint is copied.
      $("host").value = server.host;
      $("port").value = server.port;
      for (const item of $("servers").children) item.removeAttribute("data-selected");
      row.dataset.selected = "true";
      selectedName = name.textContent;
      manual = false;
      controls();
      $("start").focus();
    });
    row.append(description, select);
    $("servers").append(row);
  }
}

$("networkTab").onclick = () => { manual = false; controls(); };
$("manual").addEventListener("click", () => {
  manual = true;
  controls();
  if (manual) $("host").focus();
});
$("host").addEventListener("input", () => { selectedName = ""; });
$("discover").addEventListener("click", async () => {
  const generation = ++discoveryGeneration;
  const refresh = $("discover");
  refresh.disabled = true;
  errors("");
  showServers([]);
  $("discoveryMessage").textContent = t("Buscando servidores na rede…");
  try {
    const result = await invoke("discover", {known:$("known").checked});
    if (generation !== discoveryGeneration) return;
    showServers(result.servers);
    let resultText = t("Nenhum servidor encontrado. Você também pode informar o endereço do servidor.");
    if (result.servers.length === 1) resultText = t("1 servidor encontrado.");
    if (result.servers.length > 1) resultText = t("{count} servidores encontrados.", {count:result.servers.length});
    $("discoveryMessage").textContent = result.multicastUnavailable
      ? t("A descoberta multicast está indisponível nesta rede.") + " " + resultText : resultText;
  } catch (error) {
    if (generation !== discoveryGeneration) return;
    $("discoveryMessage").textContent = t("A busca não foi concluída.");
    errors(error);
  } finally {
    if (generation === discoveryGeneration) refresh.disabled = false;
  }
});
form.addEventListener("submit", async event => {
  event.preventDefault();
  if (!ready || active || submitting || !form.reportValidity()) return;
  submitting = true;
  errors("");
  controls();
  await send({action:"start", mode:mode(), host:$("host").value.trim(), port:Number($("port").value)});
  submitting = false;
  controls();
});
for (const radio of form.elements.mode) radio.addEventListener("change", () => { controls(); if (lastProfile) drawDesk(lastProfile); });
for (const button of document.querySelectorAll("[data-action]")) {
  button.addEventListener("click", () => { errors(""); send({action:button.dataset.action}); });
}
const pages = [...document.querySelectorAll("[data-page]")];
for (const button of pages) {
  button.addEventListener("click", () => {
    if (!window.serverEditorUI.leave()) return;
    document.querySelector("main").scrollTop = 0;
    for (const tab of pages) {
      const selected = button === tab;
      $(tab.dataset.page).hidden = !selected;
      if (selected) tab.setAttribute("aria-current", "page");
      else tab.removeAttribute("aria-current");
    }
  });
}
$("clearLogs").addEventListener("click", clearLogs);

async function initialize() {
  controls();
  try {
    await listen("desktop-update", ({payload}) => {
      if (payload.type === "profileError") $("profileMessage").textContent = t(payload.value);
      if (payload.type === "profileSaved") { $("profileMessage").textContent = t("Perfil atualizado."); $("profileName").value = ""; if (lastProfile) updateProfileControls(lastProfile); }
      if (payload.type === "sourceSaved") configSource.result(true, t("Origem salva."));
      if (payload.type === "sourceError") configSource.result(false, payload.value);
      if (payload.type === "applicationSaved") application.result(true, t("Preferências salvas."));
      if (payload.type === "applicationError") application.result(false, payload.value);
      if (payload.type === "networkSaved") network.result(true, t("Preferências de rede e TLS salvas."));
      if (payload.type === "networkError") network.result(false, payload.value);
      if (payload.type === "diagnosticSaved") diagnostics.result(true, t("Diagnóstico salvo."));
      if (payload.type === "diagnosticError") diagnostics.result(false, payload.value);
      if (payload.type === "serverEditorError") window.serverEditorUI.result(false, payload.value);
      if (payload.type === "serverEditorSaved") window.serverEditorUI.result(true);
      if (payload.type === "state") applyState(payload.value);
      if (payload.type === "log") appendLog(payload.value);
      if (payload.type === "moveResult") finishMove(payload.value);
      if (payload.type === "audioError") {
        errors(payload.value.message);
        audioErrorRoute = payload.value.route;
        appendLog(t(payload.value.message));
      }
      if (payload.type === "audioActive" && audioErrorRoute === payload.value) errors("");
      if (payload.type === "error") {
        if (waitingId) finishMove("");
        errors(payload.value);
      }
    });
    await listen("server-export-result", ({payload}) => {
      if (payload.Err) errors(payload.Err);
      else $("exportPath").textContent = payload.Ok;
    });
    await listen("desktop-closed", () => {
      for (const dialog of document.querySelectorAll("dialog[open]:not(#serverEditor)")) dialog.close();
      $("invitation").hidden = true;
      $("profileControls").disabled = true;
      window.serverEditorUI?.offline();
      configSource.offline();
      application.offline();
      diagnostics.offline();
      network.offline();
      ready = false;
      active = false;
      finishMove("");
      detailName = null; deskModel = null; renderDetails();
      $("screens").replaceChildren();
      $("mapNote").hidden = true;
      controls();
      setStatus("Disconnected", t("Controles desconectados"));
      errors(t("Os controles do Deskonnect foram encerrados. Feche outra interface aberta e reabra esta janela."));
    });
    await send({action:"snapshot"});
  } catch (error) {
    errors(error);
  }
}
initialize();
