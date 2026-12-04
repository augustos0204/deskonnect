// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
const {test} = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {JSDOM} = require("jsdom");

const web = name => fs.readFileSync(path.join(__dirname, "../web", name), "utf8");
const tick = () => new Promise(resolve => setImmediate(resolve));

async function desktop(discover) {
  const page = new JSDOM(web("index.html"), {runScripts: "outside-only"});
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
  const products = ["deskflow", "deskonnect", undefined, "outro"];
  const servers = products.map((product, i) => ({name:"Lab",host:`192.168.1.${i + 1}`,port:24800,os:"unknown",protocol:"barrier",tls:true,product}));
  const {page, doc} = await desktop(() => ({servers}));
  t.after(() => page.window.close());
  doc.getElementById("discover").click();
  await tick();
  assert.deepEqual([...doc.querySelectorAll(".server-entry small:last-child")].map(el => el.textContent.split(" · ")[0]),
                   ["Deskflow","Deskonnect","Servidor compatível","Servidor compatível"]);
});

test("Minha mesa abre com o computador local e respeita posições e estados do servidor", async t => {
  const {page, doc, callbacks, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const map = doc.getElementById("screens");
  const update = state => callbacks["desktop-update"]({payload:{type:"state",value:{...profile, ...state}}});
  assert.equal(doc.querySelector('[aria-current="page"]').textContent, "Minha mesa");
  assert.equal(doc.getElementById("discoveryPanel").open, false);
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
    machines:{Atlas:{hostname:"win.lab",os:"windows"},Studio:{os:"macos",hostname:"mac.lab"}},localUser:"local-user",
    since:{Atlas:Date.now()-125000},screens:[{name:"Studio",local:true,row:0,column:0},{name:"Atlas",row:1,column:0}]};
  callbacks["desktop-update"]({payload:{type:"state",value:state}});
  const info = doc.querySelector('[aria-label="Detalhes de Atlas"]');
  assert.equal(info.parentElement.querySelector(".os-icon").title,"Windows");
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
