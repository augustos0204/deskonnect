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
  $("clients").textContent = active && s.clients?.length ? "Clientes conectados: " + s.clients.join(", ") : "";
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
for (const radio of form.elements.mode) radio.addEventListener("change", controls);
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
      if (payload.type === "error") errors(payload.value);
    });
    await listen("desktop-closed", () => {
      ready = false;
      active = false;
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
