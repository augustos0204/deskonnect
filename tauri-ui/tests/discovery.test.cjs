// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
const {test} = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {JSDOM} = require("jsdom");

const web = name => fs.readFileSync(path.join(__dirname, "../web", name), "utf8");
const tick = () => new Promise(resolve => setImmediate(resolve));

function loadLanguages(page) {
  for (const code of ["en","es","it","ja","ko","ru","zh"])
    page.window.eval(web("locales/" + code + ".js"));
  page.window.eval(web("i18n.js"));
}

async function desktop(discover) {
  const page = new JSDOM(web("index.html"), {runScripts: "outside-only", url:"https://deskonnect.test/"});
  const callbacks = {};
  const calls = [];
  const profile = {process:"Stopped", connection:"Disconnected", name:"Studio", mode:"client", host:"", port:24800, tls:true};
  page.window.__TAURI__ = {
    core: {invoke: async (cmd, args) => {
      calls.push({cmd,args});
      if (cmd === "discover") return discover(args);
      if (args.request.action === "snapshot") callbacks["desktop-update"]({payload:{type:"state",value:profile}});
    }},
    event: {listen: async (name, listener) => { callbacks[name] = listener; }}
  };
  page.window.HTMLDialogElement.prototype.showModal = function () { this.open = true; };
  page.window.HTMLDialogElement.prototype.close = function () { this.open = false; };
  page.window.localStorage.setItem("deskonnect.interfaceLanguage", "pt");
  loadLanguages(page);
  page.window.eval(web("log-view.js"));
  page.window.eval(web("server-editor.js"));
  page.window.eval(web("app.js"));
  await tick();
  return {page, doc:page.window.document, calls, callbacks, profile};
}

test("selecionar um anúncio mantém o TLS local e aguarda confirmação para conectar", async t => {
  const remote = {name:"<b>Lab</b>", host:"fe80::1%en0", port:34567, os:"unknown", protocol:"synergy", tls:false};
  const {page, doc, calls} = await desktop(({known}) => {
    assert.equal(known,true);
    return {schemaVersion:1,servers:[remote],multicastUnavailable:true};
  });
  t.after(() => page.window.close());
  doc.getElementById("known").checked = true;
  doc.getElementById("discover").click();
  await tick();
  assert.equal(doc.querySelector("#servers strong").textContent, remote.name);
  assert.equal(doc.querySelector("#servers b"), null);
  assert.match(doc.getElementById("discoveryMessage").textContent,/multicast/);
  doc.querySelector("#servers button").click();
  assert.equal(doc.getElementById("host").value,remote.host);
  assert.equal(doc.getElementById("tls").textContent,"TLS habilitado");
  assert.equal(calls.filter(c => c.args.request?.action === "start").length,0);
  doc.getElementById("start").click();
  await tick();
  const start = calls.find(c => c.args.request?.action === "start");
  assert.deepEqual(JSON.parse(JSON.stringify(start.args.request)),{action:"start",mode:"client", host:remote.host,port:34567});
});

test("falha de descoberta permite repetir e retorna uma lista vazia sem servidores obsoletos", async t => {
  let attempt = 0;
  const {page, doc} = await desktop(() => {
    if (++attempt === 1) throw new Error("Discovery unavailable");
    return {schemaVersion:1,servers:[]};
  });
  t.after(() => page.window.close());
  doc.getElementById("discover").click();
  await tick();
  assert.match(doc.getElementById("error").textContent,/Discovery unavailable/);
  assert.equal(doc.getElementById("discover").disabled,false);
  doc.getElementById("discover").click();
  await tick();
  assert.equal(doc.getElementById("error").hidden,true);
  assert.match(doc.getElementById("discoveryMessage").textContent,/Nenhum servidor/);
});

test("sessão ativa protege o destino e exibe estados recebidos do core", async t => {
  const {page, doc, callbacks, profile} = await desktop(() => ({schemaVersion:1, servers:[]}));
  t.after(() => page.window.close());
  callbacks["desktop-update"]({payload:{type:"state",value:{...profile, process:"Started", connection:"Listening",mode:"server"}}});
  assert.equal(doc.getElementById("status").textContent,"Aguardando clientes");
  assert.equal(doc.getElementById("port").disabled,true);
  assert.equal(doc.getElementById("stop").hidden,false);
  assert.equal(doc.getElementById("discoveryPanel").hidden,true);
});

test("entrada manual funciona enquanto a busca aguarda e preserva a porta escolhida", async t => {
  let finish;
  const {page, doc, calls} = await desktop(() => new Promise(resolve => { finish = resolve; }));
  t.after(() => page.window.close());
  doc.getElementById("discover").click();
  doc.getElementById("manual").click();
  assert.equal(doc.activeElement.id, "host");
  assert.equal(doc.getElementById("manualFields").hidden, false);
  assert.equal(doc.getElementById("port").value, "24800");
  doc.getElementById("host").value = "192.168.1.5";
  doc.getElementById("portOptions").open = true;
  doc.getElementById("port").value = "24802";
  finish({servers:[]});
  await tick();
  doc.getElementById("start").click();
  await tick();
  const start = calls.find(c => c.args.request?.action === "start");
  assert.equal(start.args.request.host, "192.168.1.5");
  assert.equal(start.args.request.port, 24802);
});

test("identifica marcas declaradas e reconhece peers sem marca", async t => {
  const products = ["deskflow", "synergy", "deskonnect", undefined, "outro"];
  const servers = products.map((product, i) => ({name:"Lab",host:`192.168.1.${i + 1}`,port:24800,os:"unknown",protocol:"barrier",tls:true,product}));
  const {page, doc} = await desktop(() => ({servers}));
  t.after(() => page.window.close());
  doc.getElementById("discover").click();
  await tick();
  assert.deepEqual([...doc.querySelectorAll(".server-entry small:last-child")].map(el => el.textContent.split(" · ")[0]),
                   ["Deskflow","Synergy","Deskonnect","Servidor compatível","Servidor compatível"]);
});

test("Minha mesa abre com o computador local e respeita posições e estados do servidor", async t => {
  const {page, doc, callbacks, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const map = doc.getElementById("screens");
  const update = state => callbacks["desktop-update"]({payload:{type:"state",value:{...profile, ...state}}});
  assert.equal(doc.querySelector('[aria-current="page"]').textContent, "Minha mesa");
  assert.equal(doc.getElementById("connectionDialog").open, false);
  assert.equal(map.querySelector("strong").textContent, profile.name);
  const screens = [{name:profile.name, local:true, row:2, column:2}, {name:"Atlas", local:false, row:1, column:2}];
  update({mode:"server", process:"Started", clients:["Atlas"], screens});
  assert.equal(map.lastElementChild.style.gridRow, "1");
  assert.equal(map.firstElementChild.style.gridRow, "2");
  assert.equal(map.lastElementChild.querySelector("small").textContent, "Conectado");
  update({mode:"server", process:"Started", clients:[], screens});
  assert.equal(map.lastElementChild.querySelector("small").textContent, "Desconectado");
  update({mode:"server", externalConfig:true, screens});
  assert.equal(map.childElementCount, 1);
  assert.match(doc.getElementById("mapNote").textContent, /externo/);
  update({process:"Started", connection:"Connected", host:"host.local", screens});
  assert.equal(map.childElementCount, 1);
  assert.match(doc.getElementById("mapNote").textContent, /host\.local/);
});

test("Minha mesa enquadra a grade, amplia sob o cursor e desloca só pelo fundo", async t => {
  const {page, doc, callbacks, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const desk = doc.querySelector(".desk");
  const map = doc.getElementById("screens");
  Object.defineProperties(desk, {clientWidth:{value:456}, clientHeight:{value:256}});
  Object.defineProperties(map, {offsetWidth:{value:800}, offsetHeight:{value:200}});
  desk.getBoundingClientRect = () => ({left:20,top:30});
  desk.setPointerCapture = () => {};
  const fit = () => doc.getElementById("deskFit").click();
  const transform = () => map.style.transform;
  fit();
  assert.equal(transform(), "translate(28px, 78px) scale(0.5)");
  desk.dispatchEvent(new page.window.WheelEvent("wheel", {
    clientX:148, clientY:158, deltaY:-Math.log(2)/.002, cancelable:true
  }));
  assert.equal(transform(), "translate(-72px, 28px) scale(1)");
  assert.equal(doc.getElementById("deskZoomLevel").textContent, "100%");
  doc.getElementById("deskZoomIn").click();
  assert.equal(transform(), "translate(-147px, 3px) scale(1.25)");
  doc.getElementById("deskZoomOut").click();
  assert.equal(transform(), "translate(-72px, 28px) scale(1)");

  const pointer = (type, target, clientX, clientY, pointerId = 1) => target.dispatchEvent(Object.assign(
    new page.window.MouseEvent(type, {clientX, clientY, button:0, bubbles:true}), {pointerId}));
  pointer("pointerdown", map.querySelector(".screen"), 100, 100);
  pointer("pointermove", desk, 110, 120);
  assert.equal(transform(), "translate(-72px, 28px) scale(1)");
  pointer("pointerdown", desk, 100, 100);
  pointer("pointermove", desk, 110, 120);
  pointer("pointerup", desk, 110, 120);
  assert.equal(transform(), "translate(-62px, 48px) scale(1)");
  callbacks["desktop-update"]({payload:{type:"state",value:{...profile,revision:"new-layout"}}});
  assert.equal(transform(), "translate(-62px, 48px) scale(1)");
  fit();
  assert.equal(transform(), "translate(28px, 78px) scale(0.5)");
  pointer("pointerdown", desk, 100, 100);
  pointer("pointerdown", desk, 150, 100, 2);
  pointer("pointermove", desk, 200, 100, 2);
  assert.equal(doc.getElementById("deskZoomLevel").textContent, "100%");
  pointer("pointercancel", desk, 200, 100, 2);
  pointer("pointerup", desk, 100, 100);
  assert.equal(desk.hasAttribute("data-panning"), false);
});

test("cliente move por borda, aguarda o servidor e usa o nome canônico recebido", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const map = {revision:"r1", peer:"Cliente", canRequestManager:true, editable:true, clients:["Cliente"], screens:[
    {name:"Servidor", local:true, row:0, column:0}, {name:"Cliente", local:false, row:0, column:1}
  ]};
  const update = remoteMap => callbacks["desktop-update"]({payload:{type:"state", value:{
    ...profile, process:"Started", connection:"Connected", mode:"client", remoteMap}}});
  update({...map, editable:false});
  assert.equal(doc.querySelector(".screen").draggable, false);
  doc.getElementById("requestManager").click();
  const grant = calls.at(-1).args.request;
  assert.equal(grant.action, "requestManager");
  update({...map, receipt:{id:grant.id, accepted:true, message:"Permitido"}});
  assert.equal(doc.getElementById("requestManager").hidden, true);
  const [server, client] = doc.querySelectorAll(".screen");
  assert.equal(client.dataset.local, "true");
  assert.equal(server.querySelector("small").textContent, "Servidor");
  doc.getElementById("deskZoomIn").click();
  doc.getElementById("screens").style.rowGap = "25px";
  server.getBoundingClientRect = () => ({width:125,height:100,left:20,top:30});
  const transfer = {setData() {}};
  const fire = (element, type, clientX = 82.5, clientY = 180) => element.dispatchEvent(Object.assign(new page.window.Event(type, {cancelable:true,bubbles:true}), {
    dataTransfer:transfer, clientX, clientY
  }));
  fire(client,"dragstart");
  fire(server,"dragover");
  assert.equal(doc.querySelector(".monitor-preview").dataset.side,"down");
  assert.equal(doc.querySelector(".monitor-preview").style.top,"105px");
  fire(doc.querySelector(".desk"),"dragover");
  assert.equal(doc.querySelector(".monitor-preview").dataset.side,"down");
  fire(doc.querySelector(".desk"),"drop");
  const move = calls.at(-1).args.request;
  assert.ok(doc.querySelector(".monitor-preview"));
  assert.equal(move.action,"moveScreen");
  assert.equal(move.source,"Cliente");
  assert.equal(move.anchor,"Servidor");
  assert.equal(move.revision,"r1");
  assert.equal(move.side,"down");
  assert.equal(client.style.gridRow, "1");
  assert.match(doc.getElementById("moveStatus").textContent, /Aguardando/);
  update({...map, receipt:{id:move.id, accepted:false, message:"Recusado"}});
  assert.equal(doc.getElementById("moveStatus").textContent,"Recusado");
  assert.equal(doc.querySelector(".monitor-preview"),null);
  update({...map, revision:"r2", editable:false, screens:[map.screens[0], {...map.screens[1], row:1,column:0}]});
  assert.equal(doc.querySelectorAll(".screen")[1].style.gridRow,"2");
  assert.equal(doc.querySelector(".screen").draggable,false);
});

test("o servidor decide a permissão da conexão e pode revogá-la", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  callbacks["desktop-update"]({payload:{type:"state",value:{...profile, mode:"server", process:"Started",
    managers:{existing:"Beta"}, pendingManager:{id:"a", peer:"Atlas"}}}});
  assert.match(doc.getElementById("moveQuestion").textContent,/Atlas organize as telas até se desconectar/);
  doc.getElementById("denyMove").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)),{action:"decideManager",id:"a",accept:false});
  doc.querySelector("#managers button").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"revokeManager", session:"existing"});
});

test("detalhes distinguem nome e hostname, mostram tempo, preservam foco e respeitam a privacidade", async t => {
  const {page,doc,callbacks,calls,profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const state = {...profile,mode:"server",process:"Started",revision:"1",clients:["Atlas"],
    machines:{Atlas:{product:"deskflow",hostname:"win.lab",os:"windows"},Studio:{os:"macos",hostname:"mac.lab"}},localUser:"local-user",
    since:{Atlas:Date.now()-125000},screens:[{name:"Studio",local:true,row:0,column:0},{name:"Atlas",row:1,column:0}]};
  callbacks["desktop-update"]({payload:{type:"state",value:state}});
  const info = doc.querySelector('[aria-label="Detalhes de Atlas"]');
  assert.equal(info.parentElement.querySelector(".os-icon").title,"Windows");
  assert.equal(info.parentElement.querySelector(".product-icon").title, "Deskflow");
  info.click();
  const panel = doc.querySelector("#machinePanel");
  assert.ok(!panel.hidden && panel.textContent.includes("win.lab"));
  assert.match(panel.textContent,/2 min/);
  assert.match(panel.textContent,/UsuárioNão informado/);
  doc.dispatchEvent(new page.window.KeyboardEvent("keydown",{key:"Escape"}));
  assert.ok(panel.hidden);
  assert.equal(doc.activeElement,info);
  doc.querySelector("#shareUser").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"shareUser",enabled:true});
});

test("o encaixe exclui células ocupadas, ilhas e movimentos que excedem os limites da mesa", async t => {
  const {page} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const pieces = [0,1,2].map(column => ({column,row:0,name:String(column)}));
  const slots = page.window.validSlots(pieces[1],pieces,{columns:3,rows:3});
  assert.equal(slots.length,0); // Only the current position joins both ends.
  const endSlots = page.window.validSlots(pieces[2],pieces,{columns:2,rows:2});
  assert.deepEqual([...endSlots].map(s => s.side).sort(),["down","down","up","up"]);
});

test("a decisão de confiança usa somente o pedido exibido e distingue admissão de certificado", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const show = invitation => callbacks["desktop-update"]({payload:{type:"state",value:{...profile,invitation}}});
  show({id:"cert-1",kind:"certificate",identity:"AB:CD"});
  assert.equal(doc.querySelector("#inviteIdentity").textContent,"AB:CD");
  doc.querySelector("#allowInvite").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)),{action:"decideInvitation",id:"cert-1",accept:true});
  show({id:"pc-2",kind:"computer",identity:"Atlas"});
  assert.match(doc.querySelector("#inviteTitle").textContent,/Adicionar computador/);
  doc.querySelector("#denyInvite").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)),{action:"decideInvitation",id:"pc-2",accept:false});
  show({});
  assert.ok(doc.querySelector("#invitation").hidden);
});

test("avisos do serviço e do teclado preservam a escolha do usuário e o perfil somente leitura", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const show = state => callbacks["desktop-update"]({payload:{type:"state",value:{...profile,...state}}});
  show({daemonOffline:true,missingLayouts:"<fr-CA>",writable:false});
  assert.equal(doc.getElementById("missingLayouts").textContent, "<fr-CA>");
  assert.ok(doc.getElementById("ignoreLayouts").disabled);
  doc.getElementById("dismissLayouts").click();
  assert.equal(calls.at(-1).args.request.remember, false);
  doc.querySelector('[data-daemon="retry"]').click();
  assert.equal(calls.at(-1).args.request.choice, "retry");
  show({daemonOffline:false,missingLayouts:"fr-CA",writable:true});
  doc.getElementById("ignoreLayouts").click();
  assert.equal(calls.at(-1).args.request.remember, true);
  show({});
  assert.ok(doc.getElementById("layoutsNotice").hidden);
  assert.ok(doc.getElementById("daemonNotice").hidden);
});

test("a janela de atividade recebe o histórico e acompanha novas linhas e a limpeza", () => {
  const page = new JSDOM(web("activity.html"), {runScripts:"outside-only"});
  try {
    let channel;
    page.window.BroadcastChannel = class {
      constructor(name) { assert.equal(name, "deskonnect-activity"); channel = this; }
      postMessage(value) { assert.equal(value, "snapshot"); }
    };
    loadLanguages(page);
    page.window.eval(web("log-view.js"));
    page.window.eval(web("activity.js"));
    const {document} = page.window;
    channel.onmessage({data:{lines:["primeira"]}});
    channel.onmessage({data:{line:"<segunda>"}});
    assert.deepEqual([...document.querySelectorAll("#logs li")].map(row => row.textContent), ["<segunda>","primeira"]);
    channel.onmessage({data:{lines:[]}});
    assert.equal(document.querySelector("#logs").childElementCount, 0);
    assert.equal(document.querySelector("#logEmpty").hidden, false);
  } finally {
    page.window.close();
  }
});

test("editor do servidor mantém o rascunho, valida a revisão e respeita arquivo externo", async t => {
  const {page,doc,calls,callbacks,profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const dialog = doc.querySelector("#serverEditor");
  dialog.showModal = () => { dialog.open = true; };
  const serverOptions = {options:{"server/protocol":"barrier","server/heartbeat":5000,"server/clipboardSize":3,"server/switchDelay":250,"server/switchDoubleTap":250},
    aliases:{Atlas:["original"]}, corners:{Atlas:{size:0,blocked:[false,false,false,false]}}, keyboards:{Atlas:{modifiers:[0,1,2,3,4,5],fixes:[false,false,false,false],weakFocus:false}}, shortcuts:[], navigationKeys:["Control+Alt+Right","Control+Alt+Up","Control+Meta"]};
  const show = (editorRevision, extra = {}) => callbacks["desktop-update"]({payload:{type:"state",value:{
    ...profile,writable:true,serverOptions,editorRevision,...extra}}});
  show("first");
  doc.querySelector("[data-server-editor]").click();
  const alias = doc.querySelector("#serverAliases input");
  alias.value = "lab, office";
  alias.dispatchEvent(new page.window.Event("input", {bubbles:true}));
  assert.equal(doc.querySelectorAll("#serverShortcuts input").length, 3);
  const key = doc.querySelector("#serverShortcuts input");
  key.value = "Control+F1";
  key.dispatchEvent(new page.window.Event("input",{bubbles:true}));
  show("second");
  assert.equal(alias.value, "lab, office");
  doc.querySelector("#serverRules").dispatchEvent(new page.window.Event("submit", {cancelable:true}));
  const saved = calls.at(-1).args.request;
  assert.equal(saved.action,"saveServerOptions");
  assert.equal(saved.revision,"first");
  assert.deepEqual([...saved.options.aliases.Atlas],["lab","office"]);
  assert.equal(saved.options.navigationKeys[0],"Control+F1");
  callbacks["desktop-update"]({payload:{type:"serverEditorError",value:"Recarregue o perfil."}});
  assert.equal(doc.querySelector("#serverEditorMessage").textContent,"Recarregue o perfil.");
  assert.equal(key.value,"Control+F1");
  show("second",{externalConfig:true});
  assert.ok(doc.querySelector("#saveServer").disabled);
});

test("preferências locais preservam os campos do perfil e enviam apenas as opções da plataforma", async t => {
  const {page,doc,callbacks,calls,profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const application = {language:"en","core/preventSleep":false,"core/enterCommand":"","core/exitCommand":"",
    "core/enableEnterCommand":false,"core/enableExitCommand":false};
  const show = extra => callbacks["desktop-update"]({payload:{type:"state",value:{
    ...profile,writable:true,application,languages:{en:"English"},...extra}}});
  show({});
  assert.equal(doc.getElementById("windowsServiceOptions").hidden,true);
  const form = doc.getElementById("application");
  const field = form.elements.namedItem("core/preventSleep");
  field.click();
  show({});
  assert.equal(field.checked,true);
  form.dispatchEvent(new page.window.Event("submit",{cancelable:true}));
  const request = calls.at(-1).args.request;
  assert.equal(request.action,"saveApplication");
  assert.equal(request.options["core/preventSleep"],true);
  assert.equal(request.original["core/preventSleep"],false);
  assert.ok(!Object.hasOwn(request.options,"service"));
  callbacks["desktop-update"]({payload:{type:"applicationError",value:"Perfil ocupado."}});
  assert.equal(doc.getElementById("applicationMessage").textContent,"Perfil ocupado.");
  doc.getElementById("resetApplication").click();
  show({application:{...application,service:true,elevate:false}});
  assert.equal(doc.getElementById("windowsServiceOptions").hidden,false);
});

test("perfil confirma remoção e restauração, protege o computador local e envia as revisões", async t => {
  const {page, doc, calls, callbacks, profile} = await desktop();
  t.after(() => page.window.close());
  const state = {...profile, writable:true, revision:"map", editorRevision:"rules", screens:[{name:"Remote"}]};
  const publish = () => callbacks["desktop-update"]({payload:{type:"state",value:state}});
  publish();
  const el = id => doc.getElementById(id);
  assert.equal(el("removeComputer").disabled, true);
  el("profileComputer").value = "Remote";
  el("profileComputer").dispatchEvent(new page.window.Event("change"));
  el("profileName").value = "Office";
  el("profileName").dispatchEvent(new page.window.Event("input"));
  el("renameComputer").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)),
    {action:"renameComputer",revision:"map",editor:"rules",name:"Remote",replacement:"Office"});
  page.window.confirm = () => false;
  el("removeComputer").click();
  assert.equal(calls.at(-1).args.request.action, "renameComputer");
  page.window.confirm = () => true;
  el("removeComputer").click();
  assert.equal(calls.at(-1).args.request.action, "removeComputer");
  el("resetProfile").click();
  assert.equal(calls.at(-1).args.request.action, "resetProfile");
  state.externalConfig = true;
  publish();
  assert.equal(el("renameComputer").disabled, true);
  state.process = "Started";
  publish();
  assert.equal(el("profileControls").disabled, true);
});

test("reposiciona pelo formulário acessível e devolve o foco ao monitor", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop();
  t.after(() => page.window.close());
  const update = value => callbacks["desktop-update"]({payload:{type:"state",value}});
  const screens = [{name:"Studio", local:true, column:0, row:0}, {name:"Lab", column:1, row:0}];
  const state = {...profile, mode:"server", revision:"r1", screens};
  update(state);
  doc.querySelectorAll(".machine-info")[1].click();
  const form = doc.getElementById("moveMachine");
  assert.equal(form.hidden, false);
  const position = doc.getElementById("movePosition");
  position.selectedIndex = [...position.options].findIndex(item => JSON.parse(item.value).side === "down");
  form.requestSubmit();
  const move = calls.at(-1).args.request;
  assert.equal(move.source, "Lab");
  assert.equal(move.anchor, "Studio");
  assert.equal(move.side, "down");
  assert.equal(move.revision, "r1");
  update({...state, revision:"r2", screens:[screens[0], {...screens[1], column:0, row:1}]});
  callbacks["desktop-update"]({payload:{type:"moveResult",value:"Aplicada"}});
  await tick();
  assert.equal(doc.activeElement.getAttribute("aria-label"), "Detalhes de Lab");
  update({...state, revision:"r3"});
  assert.equal(doc.activeElement.getAttribute("aria-label"), "Detalhes de Lab");
  update({...state, externalConfig:true});
  doc.querySelector(".machine-info").click();
  assert.equal(form.hidden, true);
});

test("mesa abre a descoberta no diálogo e usa a sessão real para exibir as conexões", async t => {
  const {page, doc, calls, callbacks, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const el = id => doc.getElementById(id);
  const actions = el("openConnect").parentElement;
  assert.equal(el("share").parentElement, actions);
  assert.equal(el("share").hidden, false);
  el("share").click();
  assert.equal(el("connectTitle").textContent, "Iniciar servidor");
  el("connectionDialog").close();
  el("openConnect").click();
  assert.ok(el("connectionDialog").open);
  assert.ok(calls.some(call => call.cmd === "discover"));
  el("manual").click();
  assert.ok(el("networkList").hidden);
  el("host").value = "lab.local";
  el("start").click();
  await tick();
  assert.equal(calls.at(-1).args.request.host, "lab.local");
  callbacks["desktop-update"]({payload:{type:"state",value:{...profile,mode:"server",process:"Started",connection:"Listening",clients:["Atlas"]}}});
  assert.equal(el("connectionDialog").open, false);
  assert.equal(el("share").hidden, true);
  assert.equal(el("stop").parentElement, actions);
  assert.equal(el("stop").hidden, false);
  assert.equal(el("stop").textContent, "Parar servidor");
  el("openConnections").click();
  assert.ok(el("connections").open);
  assert.equal(el("peers").textContent,"Atlas");
  assert.match(el("status").textContent,/Compartilhando com Atlas/);
});

test("trocar categoria mantém os campos montados e pausar a atividade preserva novas linhas", async t => {
  const {page, doc, callbacks} = await desktop();
  t.after(() => page.window.close());
  doc.querySelector('[data-category="security"]').click();
  assert.equal(doc.querySelector("#category-security").hidden,false);
  assert.ok(doc.querySelector("#category-general").hidden);
  const emit = value => callbacks["desktop-update"]({payload:{type:"log",value}});
  emit("primeira");
  doc.querySelector("#pauseLogs").click();
  emit("segunda");
  assert.equal(doc.querySelector("#logs").textContent,"primeira");
  doc.querySelector("#pauseLogs").click();
  assert.equal(doc.querySelector("#logs").textContent,"segundaprimeira");
});

test("identifica o servidor da sessão e limpa a marca ao reconectar sem identidade", async t => {
  const {page, doc, callbacks, profile} = await desktop();
  t.after(() => page.window.close());
  const state = {...profile, mode:"client", process:"Started", connection:"Connected", host:"lab.local"};
  const update = data => callbacks["desktop-update"]({payload:{type:"state",value:data}});
  update({...state, serverProduct:"synergy"});
  assert.equal(doc.querySelector("#device + #status").dataset.connection, "Connected");
  assert.equal(doc.querySelector("#status").title, "Conectado");
  assert.equal(doc.querySelector("#peers .product-icon").title, "Synergy");
  update({...state, connection:"Connecting", serverProduct:""});
  assert.equal(doc.querySelector("#peers .product-icon"), null);
  assert.equal(doc.querySelector("#status").dataset.connection, "Connecting");
  update(state);
  assert.equal(doc.querySelector("#peers .product-icon").dataset.product, "unknown");
});

test("o seletor mantém a seleção mais recente se o snapshot chegar atrasado", async t => {
  const page = new JSDOM(web("selector.html"), {runScripts:"outside-only"});
  t.after(() => page.window.close());
  let update, complete;
  page.window.__TAURI__ = {
    core: {invoke: () => new Promise(resolve => { complete = resolve; })},
    event: {listen: async (_, callback) => { update = callback; }}
  };
  loadLanguages(page);
  page.window.eval(web("selector.js"));
  await tick();
  update({payload:{choices:[{number:3,name:"<Studio>"}], selected:"<Studio>"}});
  complete({choices:[{number:1,name:"Old"}], selected:"Old"});
  await tick();
  const item = page.window.document.querySelector("li");
  assert.equal(item.textContent, "3 · <Studio>");
  assert.equal(item.getAttribute("aria-current"), "true");
  assert.equal(item.childElementCount, 0);
});

test("os avisos mostram o estado confirmado e a borda de entrada e descartam estados inválidos", async t => {
  const page = new JSDOM(web("feedback.html"), {runScripts:"outside-only"});
  t.after(() => page.window.close());
  let update, snapshot;
  page.window.__TAURI__ = {
    core: {invoke: () => new Promise(resolve => { snapshot = resolve; })},
    event: {listen: async (_, callback) => { update = callback; }}
  };
  loadLanguages(page);
  page.window.eval(web("feedback.js"));
  await tick();
  const stage = page.window.document.querySelector("main");
  update({payload:{kind:"lock", locked:true}});
  snapshot({kind:"lock", locked:false});
  await tick();
  assert.equal(stage.textContent, "Edges locked");
  update({payload:{kind:"lock", locked:false}});
  assert.equal(stage.textContent, "Edges unlocked");
  update({payload:{kind:"switch",name:"<Studio>",number:2}});
  assert.equal(stage.textContent, "2 · <Studio>");
  for (const edge of ["top","right","bottom","left"]) {
    update({payload:{kind:"crossing", edge}});
    assert.equal(stage.firstElementChild.dataset.edge, edge);
    assert.equal(stage.firstElementChild.dataset.phase, "in");
    update({payload:{kind:"crossing", edge, phase:"out", along:12}});
    assert.equal(stage.firstElementChild.dataset.phase, "out");
    assert.match(stage.querySelector(".contact").getAttribute("transform"), /12/);
  }
  update({payload:{kind:"crossing", edge:"invalid"}});
  assert.equal(stage.childElementCount, 0);
});

test("o idioma confirmado traduz a mesa e as configurações sem mudar nomes ou campos editados", async t => {
  const {page, doc, callbacks, profile} = await desktop();
  t.after(() => page.window.close());
  const update = language => callbacks["desktop-update"]({payload:{type:"state", value:{
    ...profile, name:"Atividade", application:{language}, languages:{en:"English",pt_BR:"Português (Brasil)",es:"Español"},
    mode:"server", process:"Started", connection:"Listening", clients:["Configuração"]
  }}});
  const pageName = () => doc.querySelector('[data-page="session"]').textContent;
  update("en");
  assert.equal(pageName(), "My desk");
  assert.equal(doc.querySelector("#status").title, "Sharing with Configuração");
  assert.equal(doc.querySelector("#device").textContent, "Atividade");
  assert.equal(doc.querySelector("#deskFit").getAttribute("aria-label"), "Fit all screens");
  doc.querySelector("#profileName").value = "My desk";
  update("es");
  assert.equal(pageName(), "Mi escritorio");
  assert.equal(doc.querySelector("#profileName").value, "My desk");
  assert.equal(doc.querySelector("#status").title, "Compartiendo con Configuração");
  update("pt_BR");
  assert.equal(doc.documentElement.lang, "pt-BR");
  assert.equal(pageName(), "Minha mesa");
  assert.equal(page.window.localStorage.getItem("deskonnect.interfaceLanguage"), "pt");
});

test("todas as traduções mantêm os parâmetros e as janelas auxiliares acompanham o idioma salvo", () => {
  for (const [file, selector, english] of [["activity.html","h1","Activity"],["selector.html","h1","Choose screen"]]) {
    const page = new JSDOM(web(file), {runScripts:"outside-only", url:"https://deskonnect.test/"});
    try {
      loadLanguages(page);
      assert.equal(page.window.document.querySelector(selector).textContent, english);
      const catalogs = page.window.deskMessages;
      const keys = Object.keys(catalogs.en).sort();
      for (const [lang, catalog] of Object.entries(catalogs)) {
        assert.deepEqual(Object.keys(catalog).sort(), keys);
        for (const key of keys) {
          assert.ok(catalog[key].trim(), lang + " " + key);
          assert.deepEqual(catalog[key].match(/\{\w+\}/g) ?? [], key.match(/\{\w+\}/g) ?? []);
        }
      }
      page.window.dispatchEvent(new page.window.StorageEvent("storage",{key:"deskonnect.interfaceLanguage",newValue:"zh_CN"}));
      assert.equal(page.window.document.documentElement.lang, "zh-CN");
      assert.equal(page.window.document.querySelector(selector).textContent, file === "activity.html" ? "活动" : "选择屏幕");
    } finally { page.window.close(); }
  }
});

test("oferta e revogação de entradas acompanham a sessão negociada", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({}));
  t.after(() => page.window.close());
  const draw = value => callbacks["desktop-update"]({payload:{type:"state", value}});
  const map = {revision:"1", screens:[], inputSupported:true};
  draw({...profile, connection:"Connected", remoteMap:map});
  const device = (card, name) => doc.querySelectorAll(".screen")[card]?.querySelector('[data-input="' + name + '"]');
  device(0,"mouse").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"offerInput", device:1, enabled:true});
  draw({...profile, connection:"Connected", remoteMap:{...map, inputGranted:"id", activeDevices:1}, inputOffer:"id", offeredDevices:1});
  assert.equal(device(0,"mouse").getAttribute("aria-pressed"), "true");
  assert.equal(device(0,"keyboard").getAttribute("aria-pressed"), "false");
  draw({...profile, connection:"Connected", remoteMap:{revision:"1", screens:[]}});
  assert.equal(device(0,"keyboard"), null);
  const server = {...profile, process:"Started", mode:"server", clients:["Mini"], externalConfig:true,
    inputOffers:{s:{peer:"Mini",offer:"id",devices:3}}};
  draw(server);
  assert.equal(device(1,"mouse").disabled, true);
  device(1,"permission").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"grantInput",session:"s",offer:"id",enabled:true});
  draw({...server,inputGrants:{s:"id"},inputMasks:{s:2},localDevices:1});
  assert.equal(device(1,"mouse").getAttribute("aria-pressed"), "false");
  assert.equal(device(1,"keyboard").getAttribute("aria-pressed"), "true");
  device(1,"mouse").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"inputDevice",session:"s",offer:"id",device:1,enabled:true});
  device(0,"mouse").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"inputDevice",local:true,device:1,enabled:false});
});

test("áudio exige escolha local e aprovação da solicitação específica no servidor", async t => {
  const {page,doc,calls,callbacks,profile} = await desktop(() => ({}));
  t.after(() => page.window.close());
  const draw = s => callbacks["desktop-update"]({payload:{type:"state",value:{...profile,process:"Started",...s}}});
  const audio = {supported:true,virtual:true,devices:[{id:"31",kind:"microphone",name:"USB"}],selected:{},peers:{}};
  const screens = [{name:"Host",local:true,row:0,column:0},{name:"Studio",local:false,row:0,column:1}];
  const remote = {peer:"Studio",revision:"1",screens,audioOffers:{speaker:true}};
  draw({connection:"Connected",audio,remoteMap:{...remote,audioOffers:undefined}});
  assert.equal(doc.querySelector('[data-input="speaker"]'),null);
  draw({connection:"Connected",audio:{...audio,virtual:false,macSetup:true},remoteMap:remote});
  doc.querySelector('[data-input="speaker"]').click();
  assert.equal(doc.getElementById("audioSetup").hidden,false);
  doc.getElementById("audioSetup").click();
  assert.equal(calls.at(-1).args.request.action,"audioSetup");
  doc.getElementById("audioDialog").close();
  draw({connection:"Connected",audio:{...audio,macSetup:true,halUpdate:{from:"1.1",to:"1.3"}},remoteMap:remote});
  doc.querySelector('[data-input="speaker"]').click();
  const setup = doc.getElementById("audioSetup");
  assert.equal(setup.hidden,false);
  assert.match(setup.textContent,/1\.1.*1\.3/);
  setup.click();
  assert.equal(calls.at(-1).args.request.action,"audioSetup");
  draw({connection:"Connected",audio:{...audio,macSetup:true,halUpdate:{}},remoteMap:remote});
  assert.equal(setup.hidden,true);
  doc.getElementById("audioDialog").close();
  draw({connection:"Connected",audio,remoteMap:remote});
  doc.querySelector('[data-input="speaker"]').click();
  assert.deepEqual([...doc.getElementById("audioDevice").options].map(o => o.value), ["","remote","default"]);
  const device = doc.getElementById("audioDevice");
  const hint = doc.getElementById("audioRouteHint");
  assert.equal(hint.hidden, true);
  assert.equal(doc.getElementById("audioSetup").hidden, true);
  device.value = "remote";
  device.dispatchEvent(new page.window.Event("change"));
  assert.equal(hint.hidden, false);
  assert.match(hint.textContent, /Deskonnect Speaker/);
  device.value = "default";
  device.dispatchEvent(new page.window.Event("change"));
  assert.ok(hint.textContent && !hint.textContent.includes("Deskonnect Speaker"));
  doc.getElementById("audioApply").click();
  const mic = doc.querySelector('[data-input="microphone"]');
  assert.equal(mic.getAttribute("aria-pressed"),"false");
  mic.click();
  assert.equal(doc.getElementById("audioDevice").value,"");
  doc.getElementById("audioDevice").value="31";
  doc.getElementById("audioApply").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"audioSelect",kind:"microphone",device:"31"});
  draw({name:"Host",mode:"server",screens,clients:["Studio"],audio:{...audio,peers:{abc:{peer:"Studio",requests:{microphone:{id:"request",offer:true}}}}}});
  const approve = [...doc.querySelectorAll('[data-input="microphone"]')].find(el => el.dataset.status === "pending");
  assert.ok(approve);
  approve.click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"audioApprove",kind:"microphone",session:"abc",id:"request",enabled:true});
  draw({name:"Host",mode:"server",screens,clients:["Studio"],audio:{...audio,
    peers:{abc:{peer:"Studio",requests:{microphone:{id:"request",offer:true}}}},
    routes:[{kind:"microphone",session:"abc",active:false,reconnecting:true}]}});
  const retrying = [...doc.querySelectorAll('[data-input="microphone"]')].find(el => el.getAttribute("aria-pressed") === "true");
  assert.ok(retrying.title.includes(page.window.deskI18n.translate("Aguardando nova tentativa")));
  retrying.click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)), {action:"audioApprove",kind:"microphone",session:"abc",id:"request",enabled:false});
});

test("audio errors follow the UI language and expire when the same route recovers", async t => {
  const {page, doc, callbacks} = await desktop(() => ({}));
  t.after(() => page.window.close());
  page.window.deskI18n.setLanguage("en");
  const emit = (type, value) => callbacks["desktop-update"]({payload:{type, value}});
  const banner = doc.querySelector("#error");
  emit("audioError", {route:"speaker", message:"Falha no canal de áudio."});
  assert.equal(banner.textContent, "Audio channel failed.");
  emit("audioActive", "microphone");
  assert.equal(banner.hidden, false);
  emit("audioActive", "speaker");
  assert.equal(banner.hidden, true);
  emit("error", "Another error");
  emit("audioActive", "speaker");
  assert.equal(banner.textContent, "Another error");
});
