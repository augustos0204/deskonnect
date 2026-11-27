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
