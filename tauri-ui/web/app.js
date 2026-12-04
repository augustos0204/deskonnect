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
const errors = message => {
  $("error").textContent = String(message ?? "");
  $("error").hidden = !message;
};

const processLabels = {Starting:"Iniciando", Stopping:"Parando", RetryPending:"Aguardando nova tentativa", Stopped:"Parado"};
const connectionLabels = {Listening:"Aguardando clientes", Connected:"Conectado", Connecting:"Conectando", Disconnected:"Desconectado"};
const systems = {windows:"Windows", macos:"macOS", linux:"Linux", freebsd:"FreeBSD", unknown:"Sistema desconhecido"};

function controls() {
  const client = mode() === "client";
  $("serverPanel").hidden = client;
  $("discoveryPanel").hidden = !client;
  $("hostLabel").hidden = !client;
  $("manualFields").hidden = active || (client && !manual);
  $("manual").disabled = active || submitting;
  $("manual").setAttribute("aria-expanded", String(manual && client && !active));
  const host = $("host").value.trim();
  $("destination").hidden = !client || !host || (manual && !active);
  $("destination").textContent = selectedName || host;
  if (client && active && lastProfile?.connection === "Connected")
    $("destination").textContent = "Conectado a " + (selectedName || host);
  $("stop").textContent = client ? "Desconectar" : "Parar servidor";
  $("host").required = client;
  for (const input of [...form.elements.mode, $("port"), $("host")]) input.disabled = active || submitting;
  $("start").hidden = active || (client && !manual && !host);
  $("start").disabled = !ready || submitting;
  $("start").textContent = client ? (!manual && host && host === lastProfile?.host ? "Reconectar" : "Conectar") : "Iniciar servidor";
  $("stop").hidden = !active;
  $("restart").hidden = !active;
  for (const button of document.querySelectorAll("[data-action]")) button.disabled = !ready;
  for (const button of $("servers").querySelectorAll("button")) button.disabled = active || submitting;
}
let drag, waitingId, waitingForMove, waitTimer;
function finishMove(message) {
  clearTimeout(waitTimer);
  clearPreview();
  waitingId = null;
  waitingForMove = false;
  $("requestManager").disabled = false;
  $("moveStatus").textContent = message;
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
  const request = {action:"moveScreen", id:crypto.randomUUID(), source:drag.source, revision:deskModel.revision,
    anchor:selectedSlot.anchor, side:selectedSlot.side};
  drag = null;
  waitingId = request.id;
  waitingForMove = true;
  $("moveStatus").textContent = deskModel.remote ? "Aguardando confirmação do servidor…" : "Aplicando disposição…";
  waitTimer = setTimeout(() => finishMove("Confirmação não recebida. Confira a mesa antes de repetir."), 65000);
  try { await invoke("control", {request}); } catch (error) { finishMove(String(error)); }
});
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
  macos:'<rect x="2" y="3" width="20" height="18" rx="4"/><path d="M13 3l-3 11h4v7M7 8v2m10-2v2M7 15q5 4 10 0"/>',
  linux:'<path d="M5 18c0-4 3-6 3-10a4 4 0 018 0c0 4 3 6 3 10M4 20l4-3 2 4zm16 0l-4-3-2 4zM10 10l2 2 2-2z"/><path d="M10 7v1m4-1v1"/>',
  freebsd:'<path d="M4 3l6 3a8 8 0 015 0l6-4-1 8a8 8 0 11-15 1z"/>',
  unknown:'<rect x="2" y="4" width="20" height="14" rx="2"/><path d="M12 18v3m-4 0h8"/>'
};
function osIcon(os) {
  const icon = document.createElement("span");
  icon.className = "os-icon";
  const known = Object.hasOwn(glyphs,os) ? os : "unknown";
  icon.dataset.os = known;
  icon.title = systems[known];
  icon.innerHTML = '<svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="1.6" fill="none" aria-hidden="true">' + glyphs[known] + '</svg>';
  return icon;
}
function renderDetails() {
  const piece = deskModel?.pieces.find(p => p.name === detailName);
  $("machinePanel").hidden = !piece;
  if (!piece) { detailName = null; return; }
  const info = deskModel.info(piece);
  $("machineName").textContent = piece.name;
  const isHost = piece.primary || (piece.local && !deskModel.remote && lastProfile.mode === "server");
  const serverTime = isHost ? deskModel.startedAt : deskModel.since[piece.name];
  const since = serverTime ? serverTime + (deskModel.remote?.clockOffset || 0) : piece.local && lastProfile.localConnectedAt;
  const facts = [["Sistema operacional", Object.hasOwn(systems,info.os) ? systems[info.os] : systems.unknown],
    ["Hostname", info.hostname || "Não informado"], ["Usuário", info.user || "Não informado"]];
  if (since > 0) {
    const minutes = Math.max(0,Math.floor((Date.now()-since)/60000));
    facts.push([isHost ? "Compartilhando há" : "Conectado há",
      minutes === 0 ? "Menos de 1 min" : minutes + " min"]);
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
  $("moveStatus").textContent = "Aguardando permissão do servidor…";
  waitTimer = setTimeout(() => finishMove("Pedido expirado. Tente novamente."), 65000);
  try { await invoke("control", {request:{action:"requestManager", id:waitingId}}); }
  catch (error) { finishMove(String(error)); }
});
function drawDesk(s) {
  const server = s.mode === "server" && mode() === "server";
  const remote = !server && s.mode === "client" && s.connection === "Connected" &&
    s.remoteMap?.revision && Array.isArray(s.remoteMap.screens) ? s.remoteMap : null;
  const pieces = remote ? remote.screens.filter(p => p && typeof p.name === "string" &&
    Number.isInteger(p.row) && Number.isInteger(p.column) && p.row >= 0 && p.column >= 0 && p.row < 1024 && p.column < 1024)
    .map(p => ({...p, primary:p.local, local:p.name === remote.peer})) :
    server && !s.externalConfig ? [...(s.screens || [])] : [];
  if (waitingId && remote?.receipt?.id === waitingId) finishMove(remote.receipt.message);
  if (!server && s.connection !== "Connected" && waitingId) finishMove("Conexão encerrada.");
  if (waitingForMove && remote && !remote.editable) finishMove("Permissão encerrada. Confira o mapa atualizado.");
  const pending = server && s.pendingManager?.id ? s.pendingManager : null;
  $("approval").hidden = !pending;
  if (pending) $("moveQuestion").textContent = "Permitir que " + pending.peer + " organize as telas até se desconectar?";
  const editable = server ? !s.externalConfig && s.revision : remote?.canRequestManager && remote.editable;
  $("requestManager").hidden = !remote?.canRequestManager || !!editable;
  const managers = $("managers");
  managers.replaceChildren();
  if (server) for (const [session, peer] of Object.entries(s.managers || {})) {
    const revoke = document.createElement("button");
    revoke.type = "button";
    revoke.textContent = "Revogar permissão de " + peer;
    revoke.addEventListener("click", () => send({action:"revokeManager", session}));
    managers.append(revoke);
  }
  if (!pieces.some(piece => piece.local)) {
    const column = pieces.reduce((right, piece) => Math.max(right, piece.column + 1), 0);
    pieces.push({name:s.name, local:true, column, row:0});
  }
  const left = Math.min(...pieces.map(piece => piece.column));
  const top = Math.min(...pieces.map(piece => piece.row));
  const clients = remote ? (Array.isArray(remote.clients) ? remote.clients : []) : s.clients || [];
  const revision = remote?.revision || s.revision;
  const info = piece => {
    const local = s.machines?.[s.name] || {};
    if (piece.local) return {...local, user:s.localUser};
    return (remote || s).machines?.[piece.name] || {};
  };
  const signature = JSON.stringify([pieces,revision,!!editable,!!remote]);
  const sameCards = deskModel?.signature === signature;
  const nodes = sameCards ? deskModel.nodes : new Map();
  const oldRects = new Map();
  if (!sameCards) {
    for (const [name,node] of deskModel?.nodes || []) oldRects.set(name,{left:node.offsetLeft,top:node.offsetTop});
    clearPreview();
    map.replaceChildren();
  }
  deskModel = {signature, nodes, pieces, revision, remote, info, bounds:(remote || s).bounds,
    since:(remote || s).since || {}, startedAt:(remote || s).startedAt};
  $("shareUser").checked = !!s.shareUser;
  for (const piece of pieces) {
    const label = piece.primary ? "Servidor" : piece.local ? "Este computador" :
      clients.includes(piece.name) ? "Conectado" : "Desconectado";
    if (sameCards) {
      const node = nodes.get(piece.name);
      node.querySelector("small").textContent = label;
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
    name.textContent = name.title = piece.name;
    const state = document.createElement("small");
    state.textContent = label;
    const details = document.createElement("button");
    details.type = "button"; details.className = "machine-info"; details.textContent = "ⓘ";
    details.setAttribute("aria-label","Detalhes de " + piece.name);
    details.setAttribute("aria-controls","machinePanel");
    details.addEventListener("pointerdown", () => { screen.draggable = false; });
    details.addEventListener("pointerleave", () => { screen.draggable = !!editable && pieces.length > 1; });
    details.addEventListener("click", () => {
      screen.draggable = !!editable && pieces.length > 1;
      detailName = piece.name; renderDetails(); $("machineName").focus();
    });
    if (editable && pieces.length > 1) enableMove(screen, piece);
    screen.append(osIcon(info(piece).os), details, name, state);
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
  if (!sameCards) frameDesk();
  renderDetails();
  const note = $("mapNote");
  const unplaced = clients.filter(name => !pieces.some(piece => piece.name === name));
  note.textContent = server && s.externalConfig ? "Disposição definida por arquivo externo." : "";
  if (server && unplaced.length) note.textContent += " Clientes conectados: " + unplaced.join(", ");
  if (editable && pieces.length > 1) note.textContent = "Arraste um monitor e solte na posição indicada pela prévia.";
  if (remote && !editable) note.textContent = remote.external ? "Disposição definida por arquivo externo." :
    remote.canRequestManager ? "Mesa em leitura. Solicite permissão para organizar as telas." :
    "Mesa em leitura. A edição exige um servidor atualizado e autenticação dos certificados dos clientes.";
  if (!remote && !server && s.mode === "client" && active && s.connection === "Connected")
    note.textContent = "Conectado a " + s.host + ". A disposição é definida no servidor.";
  note.hidden = !note.textContent;
}
function applyState(s) {
  ready = true;
  active = s.process !== "Stopped";
  if (!lastProfile || active || lastProfile.mode !== s.mode) form.elements.mode.value = s.mode;
  if (!lastProfile || active || lastProfile.host !== s.host) {
    if ($("host").value !== s.host) selectedName = "";
    $("host").value = s.host;
  }
  if (!lastProfile || active || lastProfile.port !== s.port) $("port").value = s.port;
  lastProfile = s;
  drawDesk(s);
  $("device").textContent = s.name;
  $("tls").textContent = s.tls ? "TLS habilitado" : "TLS desabilitado";
  $("status").textContent = s.process === "Stopped" && s.mode === "client"
    ? "Desconectado" : processLabels[s.process] ?? connectionLabels[s.connection] ?? s.process;
  $("status").dataset.live = String(s.process === "Started" && ["Listening","Connected"].includes(s.connection));
  controls();
}
function appendLog(line) {
  $("logEmpty").hidden = true;
  const entry = document.createElement("li");
  entry.textContent = line;
  const logs = $("logs");
  logs.prepend(entry);
  if (logs.childElementCount > 300) logs.lastElementChild.remove();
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
    const product = server.product === "deskonnect" ? "Deskonnect" : server.product === "deskflow" ? "Deskflow" : "Servidor compatível";
    details.textContent = [product, systems[server.os] ?? systems.unknown, server.protocol, server.tls ? "TLS" : "TCP sem TLS"].join(" · ");
    description.append(name, address, details);
    const select = document.createElement("button");
    select.type = "button";
    select.textContent = "Selecionar";
    select.setAttribute("aria-label", `Selecionar ${name.textContent}`);
    select.disabled = active || submitting;
    select.addEventListener("click", () => {
      // Announced TLS and identity are informational. Only the user-selected endpoint is copied.
      $("host").value = server.host;
      $("port").value = server.port;
      selectedName = name.textContent;
      manual = false;
      controls();
      $("start").focus();
    });
    row.append(description, select);
    $("servers").append(row);
  }
}

$("manual").addEventListener("click", () => {
  manual = !manual;
  controls();
  if (manual) $("host").focus();
});
$("host").addEventListener("input", () => { selectedName = ""; });
$("discover").addEventListener("click", async () => {
  const refresh = $("discover");
  refresh.disabled = true;
  errors("");
  showServers([]);
  $("discoveryMessage").textContent = "Buscando servidores na rede…";
  try {
    const result = await invoke("discover", {known:$("known").checked});
    showServers(result.servers);
    let resultText = "Nenhum servidor encontrado. Você também pode informar o endereço do servidor.";
    if (result.servers.length === 1) resultText = "1 servidor encontrado.";
    if (result.servers.length > 1) resultText = `${result.servers.length} servidores encontrados.`;
    $("discoveryMessage").textContent = result.multicastUnavailable
      ? "A descoberta multicast está indisponível nesta rede. " + resultText : resultText;
  } catch (error) {
    $("discoveryMessage").textContent = "A busca não foi concluída.";
    errors(error);
  } finally {
    refresh.disabled = false;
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
    for (const tab of pages) {
      const selected = button === tab;
      $(tab.dataset.page).hidden = !selected;
      if (selected) tab.setAttribute("aria-current", "page");
      else tab.removeAttribute("aria-current");
    }
  });
}
$("clearLogs").addEventListener("click", () => { $("logs").replaceChildren(); $("logEmpty").hidden = false; });

async function initialize() {
  controls();
  try {
    await listen("desktop-update", ({payload}) => {
      if (payload.type === "state") applyState(payload.value);
      if (payload.type === "log") appendLog(payload.value);
      if (payload.type === "moveResult") finishMove(payload.value);
      if (payload.type === "error") {
        if (waitingId) finishMove("");
        errors(payload.value);
      }
    });
    await listen("desktop-closed", () => {
      ready = false;
      active = false;
      finishMove("");
      detailName = null; deskModel = null; renderDetails();
      $("screens").replaceChildren();
      $("mapNote").hidden = true;
      controls();
      $("status").textContent = "Controles desconectados";
      errors("Os controles do Deskonnect foram encerrados. Feche outra interface aberta e reabra esta janela.");
    });
    await send({action:"snapshot"});
  } catch (error) {
    errors(error);
  }
}
initialize();
