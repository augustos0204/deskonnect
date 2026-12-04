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

test("cliente move por borda, aguarda o servidor e usa o nome canônico recebido", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  const map = {revision:"r1", peer:"Cliente", editable:true, clients:["Cliente"], screens:[
    {name:"Servidor", local:true, row:0, column:0}, {name:"Cliente", local:false, row:0, column:1}
  ]};
  const update = remoteMap => callbacks["desktop-update"]({payload:{type:"state", value:{
    ...profile, process:"Started", connection:"Connected", mode:"client", remoteMap}}});
  update(map);
  const [server, client] = doc.querySelectorAll(".screen");
  assert.equal(client.dataset.local, "true");
  assert.equal(server.querySelector("small").textContent, "Servidor");
  server.getBoundingClientRect = () => ({width:100,height:80,left:0,top:0});
  const transfer = {setData() {}};
  const fire = (element, type) => element.dispatchEvent(Object.assign(new page.window.Event(type, {cancelable:true}), {
    dataTransfer:transfer, clientX:50, clientY:79
  }));
  fire(client,"dragstart");
  fire(server,"dragover");
  assert.equal(server.dataset.edge,"down");
  fire(server,"drop");
  const move = calls.at(-1).args.request;
  assert.equal(move.action,"moveScreen");
  assert.equal(move.source,"Cliente");
  assert.equal(move.anchor,"Servidor");
  assert.equal(move.revision,"r1");
  assert.equal(move.side,"down");
  assert.equal(client.style.gridRow, "1");
  assert.match(doc.getElementById("moveStatus").textContent, /Aguardando/);
  update({...map, receipt:{id:move.id, accepted:false, message:"Recusado"}});
  assert.equal(doc.getElementById("moveStatus").textContent,"Recusado");
  update({...map, revision:"r2", editable:false, screens:[map.screens[0], {...map.screens[1], row:1,column:0}]});
  assert.equal(doc.querySelectorAll(".screen")[1].style.gridRow,"2");
  assert.equal(doc.querySelector(".screen").draggable,false);
});

test("o servidor exibe autor e movimento antes de autorizar ou recusar", async t => {
  const {page, doc, callbacks, calls, profile} = await desktop(() => ({servers:[]}));
  t.after(() => page.window.close());
  callbacks["desktop-update"]({payload:{type:"state",value:{...profile, mode:"server", process:"Started",
    pendingMove:{id:"a", peer:"Atlas",source:"Atlas", anchor:"Mac",side:"left"}}}});
  assert.match(doc.getElementById("moveQuestion").textContent,/Atlas quer mover Atlas à esquerda de Mac/);
  doc.getElementById("denyMove").click();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).args.request)),{action:"decideMove",id:"a",accept:false});
});
