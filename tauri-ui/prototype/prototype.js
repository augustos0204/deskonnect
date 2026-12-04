// Standalone design prototype. All peers, permissions and session events are local fixtures.
const $ = id => document.getElementById(id);
const esc = value => String(value ?? '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const btn = (label, act, cls='', attr='') => `<button class="${cls}" data-act="${act}" ${attr}>${label}</button>`;
const field = (label,key,type='text',options) => {
  const value = draft[key] ?? '';
  const input = options ? `<select id="f-${key}" data-field="${key}">${options.map(x=>`<option ${x===value?'selected':''}>${esc(x)}</option>`).join('')}</select>` :
    `<input id="f-${key}" data-field="${key}" type="${type}" ${type==='checkbox'?(value?'checked':''):`value="${esc(value)}"`}>`;
  return `<div class="settingsline"><label for="f-${key}">${label}</label>${input}</div>`;
};
const defaults={privacy:false,sleep:false,tray:true,port:24800,tls:true,check:true,language:'Português',scale:1,retry:true,protocol:'Barrier',clipboard:true,delay:250,level:'Info',file:false,source:'Perfil interno',name:'Mac mini',shortcut:'Control+F2',action:'Ir para computador'};
let connectedAt=Date.now(), profilePeer='Atlas';
let prefs={...defaults},draft={...prefs},dirty=false, cat='Geral',tab='Compartilhamento',help='Primeira conexão',peer='Atlas',os='Windows',product='Deskonnect',role='server',phase='online',permission=false,requested=false,notice='',inspect='',zoom=1,xy=[1,0],timer,toastTimer,scanTimer,attempt=0,selected='',manual=false,savedOnly=false,scan='ready',dialogName='',opener,paused=false;
let logs=[{time:'09:41',text:'Atlas conectado com TLS.'},{time:'09:40',text:'Compartilhamento iniciado no Mac mini.'}],frozen=[];
const fixtures=[{name:'Atlas',host:'192.168.0.24',os:'Windows',product:'Deskonnect',saved:true},{name:'Studio',host:'192.168.0.32',os:'Linux',product:'Deskflow',saved:false}];
const nav={mesa:'Minha mesa',atividade:'Atividade',preferencias:'Configuração'};
const page=()=>location.hash.slice(1)||'mesa';
function toast(s){$('toast').textContent=s;clearTimeout(toastTimer);toastTimer=setTimeout(()=>$('toast').textContent='',2400)}
function log(text){logs.unshift({time:new Date().toLocaleTimeString('pt-BR',{hour:'2-digit',minute:'2-digit'}),text});syncLogs()}
let channel='BroadcastChannel' in window?new BroadcastChannel('deskonnect-glass-prototype'):null;
function syncLogs(){channel?.postMessage({logs})}
const standalone=new URLSearchParams(location.search).has('atividade');
if(channel)channel.onmessage=({data})=>{if(data==='snapshot'&&!standalone)syncLogs();else if(standalone&&data.logs){logs=data.logs;render()}else if(data==='clear'&&!standalone){logs=[];syncLogs();render()}};
function title(name,actions=''){return `<header class="heading"><h1>${name}</h1><div class="actions">${actions}</div></header>`}
const headings={regras:'Regras do servidor',ajuda:'Ajuda'};
function render(){
  const route=standalone?'atividade':page();
  document.title=(nav[route]||headings[route]||nav.mesa)+' · Deskonnect';
  $('nav').innerHTML=Object.entries(nav).map(([id,label])=>`<a href="#${id}" ${(route===id||id==='preferencias'&&headings[route])?'aria-current="page"':''}>${label}</a>`).join('');
  document.querySelector('.chrome').style.display=standalone?'none':'';
  document.querySelector('.identity').innerHTML='<span class="dot"></span>'+esc(prefs.name);
  $('app').innerHTML=route==='atividade'?activity():route==='preferencias'?settings():route==='regras'?rules():route==='ajuda'?guide():desk();
  if($('canvas'))placeScreens();
}
const active=()=>phase==='online';
function status(){if(phase==='trying')return 'Conectando a '+peer+'…';if(phase==='waiting')return 'Aguardando computadores';if(phase==='offline')return 'Desconectado';return role==='client'?'Conectado a '+peer:'Compartilhando com '+peer}
function desk(){
  let action=phase==='offline'?btn('Conectar a um servidor…','connect','primary'):btn(active()?'Conexões (1)':'Sessão','connections');
  let primary=phase==='offline'?btn('Compartilhar teclado e mouse','share'):btn(phase==='trying'?'Cancelar':role==='server'?'Parar servidor':'Desconectar','disconnect');
  const manager=active()&&role==='client'&&product==='Deskonnect'&&!permission?btn(requested?'Permissão solicitada':'Solicitar edição','manager','',requested?'disabled':''):'';
  return title('Minha mesa',action)+`<div class="desk"><div class="canvas" id="canvas" aria-label="Mapa de computadores"></div><div class="toolbar" aria-label="Zoom">${btn('−','less','','aria-label="Diminuir zoom"')}<output>${Math.round(zoom*100)}%</output>${btn('+','more','','aria-label="Aumentar zoom"')}${btn('Enquadrar','fit')}</div>${inspect?inspector():''}</div>
    <div class="foot"><div><div class="status">${phase==='trying'?'<span class="spin"></span>':phase==='online'?'<span class="dot"></span>':'○'} <strong>${esc(status())}</strong></div><p class="sub">${active()&&product==='Deskflow'&&role==='client'?'A disposição das telas é definida no servidor Deskflow.':active()?(role==='server'||permission?'Arraste um monitor para organizar sua mesa.':'O servidor controla a disposição das telas.'):'Selecione um monitor para ver os detalhes.'}</p></div><div class="actions">${manager}${primary}</div></div>
    <div class="foot"><small>Ambiente de demonstração</small>${btn('Simular evento…','simulate')}</div>${notice?'<p class="notice panel">'+esc(notice)+' '+btn('Dispensar','dismiss')+'</p>':''}`;
}
const osIcons = {"windows": "<path fill=\"currentColor\" d=\"M2 4l9-1v8H2zm11-1.3L22 1v10h-9zM2 13h9v8l-9-1zm11 0h9v10l-9-1.6z\"/>", "macos": "<path fill=\"currentColor\" stroke=\"none\" d=\"M16.9 1c.2 1.4-.4 2.8-1.3 3.8-.9 1-2.1 1.6-3.4 1.5-.1-1.3.5-2.7 1.4-3.6.8-.9 2.1-1.6 3.3-1.7zM20.5 8.4c-1.4.9-2.3 2.2-2.3 3.8 0 2 1.2 3.5 3 4.3-.5 1.6-1.3 3-2.3 4.4-.9 1.2-1.8 2.2-3.2 2.2-1.3 0-1.9-.8-3.5-.8s-2.3.8-3.5.8c-1.3 0-2.3-1.2-3.2-2.5-1.9-2.6-3.4-6.9-2.1-10.2.8-2.2 2.6-3.7 4.9-3.8 1.5-.1 2.8.9 3.8.9 1 0 2.5-1.1 4.3-1 1.6.1 3 .7 4.1 1.9z\"/>", "linux": "<path d=\"M5 18c0-4 3-6 3-10a4 4 0 018 0c0 4 3 6 3 10M4 20l4-3 2 4zm16 0l-4-3-2 4zM10 10l2 2 2-2z\"/><path d=\"M10 7v1m4-1v1\"/>"};
function platformIcon(name){return '<svg aria-hidden="true" viewBox="0 0 24 24">'+(osIcons[name.toLowerCase()]||'')+'</svg>'}
const positions={Direita:[1,0],Esquerda:[-1,0],Acima:[0,-1],Abaixo:[0,1]};
function placeScreens(){
  const canvas=$('canvas');if(!canvas)return;
  const pair=active()&&!(role==='client'&&product==='Deskflow');
  const w=Math.min(205,(canvas.clientWidth-32)/(pair&&xy[0]?2.3:1.25), (canvas.clientHeight-30)/(pair&&xy[1]?1.55:.8))*zoom,h=w*.59;
  function screen(id,label,x,y){const item=document.createElement('button');item.className='screen '+id;item.dataset.machine=id;item.draggable=pair&&(role==='server'||permission);item.setAttribute('aria-label','Detalhes de '+label);for(const [k,v] of Object.entries({w,h,x,y}))item.style.setProperty('--'+k,v+'px');item.innerHTML=`<span class="wall"><b aria-hidden="true">ⓘ</b><span>${platformIcon(id==='local'?'macos':os)}${esc(label)}</span></span>`;canvas.append(item)}
  canvas.replaceChildren();const dx=pair?xy[0]*(w+14)/2:0,dy=pair?xy[1]*(h+21)/2:0;
  screen('local',prefs.name,-dx,-dy);if(pair)screen('remote',peer,dx,dy);
}
function inspector(){const local=inspect==='local',name=local?prefs.name:peer;
  return `<aside class="inspector"><div class="modalhead"><h3>${esc(name)}</h3>${btn('×','hideInfo','x','aria-label="Fechar detalhes"')}</div><dl><dt>Sistema</dt><dd>${local?'macOS':esc(os)}</dd><dt>Hostname</dt><dd>${esc(name.toLowerCase().replaceAll(' ','-'))}.local</dd><dt>Usuário</dt><dd>${local&&prefs.privacy?'gabriel':'Privado'}</dd><dt>Sessão</dt><dd>${local?'Este computador':phase==='online'?'Ativa':'Inativa'}</dd>${!local&&active()?'<dt>Conectado há</dt><dd>'+Math.floor((Date.now()-connectedAt)/60000)+' min</dd>':''}</dl>${active()&&(role==='server'||permission)&&product!=='Deskflow'?`<label>Posição de ${esc(peer)} <select id="position">${Object.entries(positions).map(([n,v])=>`<option ${String(v)===String(xy)?'selected':''}>${n}</option>`).join('')}</select></label>`:''}</aside>`}
let dragging=null;
document.addEventListener('dragstart',e=>{const m=e.target.closest('.screen');if(!m)return;dragging=m.dataset.machine;e.dataTransfer.setData('text/plain',dragging)});
document.addEventListener('dragover',e=>{const cv=e.target.closest('#canvas');if(!dragging||!cv)return;e.preventDefault();const anchor=cv.querySelector(dragging==='local'?'.remote':'.local');const r=anchor.getBoundingClientRect(),dx=e.clientX-r.x-r.width/2,dy=e.clientY-r.y-r.height/2;const pos=Math.abs(dx)>Math.abs(dy)?[Math.sign(dx)||1,0]:[0,Math.sign(dy)||1];let ghost=cv.querySelector('.preview');if(!ghost){ghost=anchor.cloneNode(true);ghost.className='screen preview';ghost.removeAttribute('data-machine');ghost.tabIndex=-1;cv.append(ghost)}ghost.dataset.pos=pos.join(',');ghost.style.setProperty('--x',(parseFloat(anchor.style.getPropertyValue('--x'))+pos[0]*(r.width+14))+'px');ghost.style.setProperty('--y',(parseFloat(anchor.style.getPropertyValue('--y'))+pos[1]*(r.height+21))+'px')});
document.addEventListener('drop',e=>{const ghost=$('canvas')?.querySelector('.preview');if(!ghost)return;e.preventDefault();xy=ghost.dataset.pos.split(',').map(x=>Number(x)*(dragging==='local'?-1:1));dragging=null;render();log('Disposição atualizada.')});
document.addEventListener('dragend',()=>{dragging=null;document.querySelector('.preview')?.remove()});
function activity(){const lines=paused?frozen:logs;return title('Atividade',!standalone?btn('Destacar janela','detach'):'')+`<section class="panel"><div class="actions">${btn(paused?'Retomar':'Pausar','pause')}${btn('Copiar','copy','',lines.length?'':'disabled')}${btn('Limpar','clear','',logs.length?'':'disabled')}${standalone?'':btn('Diagnóstico…','diagnostics')}</div>${lines.length?'<ol class="logs">'+lines.map(l=>'<li><time>'+esc(l.time)+'</time>'+esc(l.text)+'</li>').join('')+'</ol>':'<p class="empty">Os registros aparecerão quando houver atividade na sessão.</p>'}</section>`}
const categories=['Geral','Rede e segurança','Entrada do cliente','Perfil e arquivos','Regras do servidor','Ajuda'];
function menu(items,current,attr){return '<div class="menu" aria-label="Categorias">'+items.map(k=>`<button class="${k===current?'current':''}" ${attr}="${esc(k)}">${k}</button>`).join('')+'</div>'}
function saves(){return '<div class="savebar">'+btn('Descartar','discard','',dirty?'':'disabled')+btn('Salvar','save','primary',dirty?'':'disabled')+'</div>'}
function settings(){let body='';
  if(cat==='Geral')body=field('Idioma','language','text',['Português','English'])+field('Compartilhar meu usuário no mapa','privacy','checkbox')+field('Impedir suspensão','sleep','checkbox')+field('Recolher à bandeja ao fechar','tray','checkbox')+'<details><summary>Comandos ao entrar ou sair da tela</summary>'+field('Ao entrar','enter')+field('Ao sair','exit')+'</details>';
  if(cat==='Rede e segurança')body=field('Porta TCP','port','number')+field('Interface local','address')+field('Criptografar conexão','tls','checkbox')+field('Exigir certificado do cliente','check','checkbox')+'<div class="settingsline">Identidade TLS '+btn('Ver certificado','identity')+'</div>';
  if(cat==='Entrada do cliente')body=field('Reconectar automaticamente','retry','checkbox')+field('Escala de rolagem','scale','number')+field('Inverter rolagem vertical','invert','checkbox')+field('Sincronizar idioma do teclado','sync','checkbox');
  if(cat==='Perfil e arquivos')body=field('Origem','source','text',['Perfil interno','Arquivo externo'])+(draft.source==='Arquivo externo'?field('Caminho do arquivo','filePath'):'')+field('Nome deste computador','name')+(profilePeer?'<div class="settingsline"><span>'+esc(profilePeer)+'</span>'+btn('Remover computador…','removePeer','danger',phase==='offline'?'':'disabled title="Encerre a sessão para remover"')+'</div>':'')+'<div class="settingsline">'+btn('Exportar perfil','export')+btn('Restaurar perfil…','restore','danger',phase==='offline'?'':'disabled title="Encerre a sessão para restaurar"')+'</div>';
  return title('Configuração')+`<div class="layout">${menu(categories,cat,'data-cat')}<section class="panel"><h2>${cat}</h2>${body}${saves()}</section></div>`;
}
const ruleTabs=['Compartilhamento','Por computador','Atalhos'];
function rules(){let body=tab===ruleTabs[0]?field('Protocolo','protocol','text',['Barrier','Synergy'])+field('Compartilhar área de transferência','clipboard','checkbox')+field('Espera na borda (ms)','delay','number'):tab===ruleTabs[1]?field('Computador','ruleMachine','text',[prefs.name,peer])+field('Aliases separados por vírgula','alias'+(draft.ruleMachine||prefs.name))+field('Bloquear troca nos cantos','corners'+(draft.ruleMachine||prefs.name),'checkbox')+field('Trocar Ctrl e Meta','mod'+(draft.ruleMachine||prefs.name),'checkbox'):field('Combinação','shortcut')+field('Ação','action','text',['Ir para computador','Próximo computador','Bloquear cursor'])+field('Destino','target','text',[peer,prefs.name]);
  return title('Regras do servidor',btn('Voltar','backSettings'))+`<div class="layout">${menu(ruleTabs,tab,'data-rule')}<section class="panel"><h2>${tab}</h2>${draft.source==='Arquivo externo'?'<p class="hint">Perfil interno em leitura. A origem ativa é um arquivo externo.</p>':''}<fieldset style="border:0;padding:0" ${draft.source==='Arquivo externo'?'disabled':''}>${body}</fieldset>${saves()}</section></div>`;
}
const guides={'Primeira conexão':'No computador com teclado e mouse, inicie o compartilhamento. No outro, escolha Conectar a um servidor e selecione o destino encontrado ou informe o endereço.','Organizar telas':'Arraste o monitor até a prévia da borda desejada. Pelo teclado, abra os detalhes do monitor e escolha uma posição. Um cliente Deskonnect pode solicitar permissão de edição para a sessão atual.','Segurança':'Compare a impressão digital com a exibida no servidor antes de confiar. As permissões de edição expiram quando a conexão termina.','Compatibilidade':'Servidores Deskflow podem compartilhar teclado e mouse. A organização das telas de um servidor Deskflow é feita no próprio servidor.'};
function guide(){return title('Ajuda',btn('Voltar','backSettings'))+`<div class="layout">${menu(Object.keys(guides),help,'data-guide')}<article class="panel"><h2>${help}</h2><p class="sub">${guides[help]}</p></article></div>`}
function modal(key,name,body,actions=''){
  const dialog=$('sheet');if(!dialog.open)opener=document.activeElement;
  dialogName=key;$('sheetBody').innerHTML=`<header class="modalhead"><h2 id="dialogTitle">${name}</h2>${btn('×','close','x','aria-label="Fechar"')}</header><div class="modalbody">${body}</div>${actions?'<footer class="modalfoot">'+actions+'</footer>':''}`;
  dialog.setAttribute('aria-labelledby','dialogTitle');if(!dialog.open)dialog.showModal()
}
function close(){if($('sheet').open)$('sheet').close()}
$('sheet').addEventListener('close',()=>{if($('sheet').open)return;dialogName='';clearTimeout(scanTimer);if(opener?.isConnected)opener.focus();else document.querySelector('main button')?.focus()});
function discovery(){
  const list=fixtures.filter(f=>!savedOnly||f.saved);
  const body='<div class="tabs">'+btn('Na rede','networkTab','',`aria-pressed="${!manual}"`)+btn('Endereço manual','manualTab','',`aria-pressed="${manual}"`)+'</div>'+
    (manual?`<div class="fields"><label>IP ou hostname<input id="host" placeholder="192.168.0.24" autocomplete="off"></label><label>Porta TCP<input type="number" id="port" min="1" max="65535" value="24800"></label></div>`:
    `<div class="settingsline"><label><input id="saved" type="checkbox" ${savedOnly?'checked':''}> Somente salvos</label>${btn('Buscar novamente','refresh')}</div>${scan==='loading'?'<p class="empty" role="status">Buscando servidores…</p>':list.map(f=>`<button class="pick ${selected===f.name?'selected':''}" aria-pressed="${selected===f.name}" data-peer="${f.name}"><strong>${f.name}</strong><small>${f.product} · ${f.os} · ${f.host}</small></button>`).join('')||'<p class="empty">Nenhum servidor salvo. Busque na rede ou informe o endereço.</p>'}`)+
    '<p class="hint" role="status" id="connectMessage"></p>';
  modal('connect','Conectar a um servidor',body,btn('Cancelar','close')+btn('Conectar','join','primary',!manual&&(!selected||scan==='loading')?'disabled':''));
}
function refresh(){clearTimeout(scanTimer);scan='loading';selected='';discovery();scanTimer=setTimeout(()=>{scan='ready';if(dialogName==='connect'&&!manual)discovery()},550)}
function disconnect(){attempt++;clearTimeout(timer);phase='offline';requested=false;permission=false;inspect='';notice='';log('Sessão encerrada.');close();render()}
function connect(){
  let dest=fixtures.find(f=>f.name===selected);
  if(manual){const host=$('host').value.trim(),port=Number($('port').value);if(!host||/\s/.test(host)||!Number.isInteger(port)||port<1||port>65535){$('connectMessage').textContent='Confira o endereço e informe uma porta de 1 a 65535.';return}dest={name:host,product:'Deskonnect',os:'Desconhecido'}}
  if(!dest)return;peer=dest.name;product=dest.product;os=dest.os;role='client';phase='trying';requested=permission=false;inspect='';close();render();log('Tentando conectar a '+peer+'.');
  const id=++attempt;timer=setTimeout(()=>{if(id!==attempt)return;modal('trust','Confiar neste servidor?',`<p>Compare a impressão digital com a exibida em ${esc(peer)}.</p><p class="hint wrap">SHA-256 · ${fingerprint}</p>`,btn('Recusar','reject')+btn('Confiar e conectar','trust','primary'))},850)
}
const fingerprint='52:C3:94:B7:02:59:19:3B:A4:CC:35:12:03:5A:7C:91:6D:E8:34:A6:AC:88:E2:1A:4F:E5:92:BE:B6:44:98:28';
function connections(){modal('connections','Conexões',`<p class="status">${esc(status())}</p>${active()?`<div class="settingsline"><div><strong>${esc(peer)}</strong><small style="display:block">${esc(product)} · ${esc(os)}</small></div>${role==='server'?btn(permission?'Revogar edição':'Permitir edição','togglePermit'):''}</div>`:'<p class="hint">Nenhum computador conectado.</p>'}`,btn('Alterar conexão…','switch')+btn(phase==='trying'?'Cancelar tentativa':'Encerrar sessão','disconnect','danger'))}
const confirmBox=(key,title,body,action,label)=>modal(key,title,'<p>'+body+'</p>',btn('Cancelar','close')+btn(label,action,'danger'));
function save(){if(!String(draft.name).trim()||!Number.isInteger(+draft.port)||+draft.port<1||+draft.port>65535){toast('Confira o nome do computador e a porta TCP.');return}prefs={...draft};dirty=false;render();log('Preferências salvas.');toast('Alterações salvas')}
function go(route){location.hash=route}
const acts={
  connect(){manual=false;savedOnly=false;refresh()},networkTab(){manual=false;refresh()},manualTab(){clearTimeout(scanTimer);manual=true;discovery();$('host').focus()},refresh,join:connect,close,
  trust(){connectedAt=Date.now();profilePeer=peer;phase='online';log('Conexão TLS estabelecida com '+peer+'.');close();render()},reject:disconnect,disconnect,
  share(){role='server';phase='waiting';peer='Atlas';product='Deskonnect';os='Windows';requested=permission=false;render();log('Servidor aguardando computadores.')},
  connections,switch(){disconnect();acts.connect()},manager(){requested=true;log('Permissão de edição solicitada.');render();toast('Pedido enviado ao servidor')},
  togglePermit(){permission=!permission;log(permission?'Permissão concedida para esta sessão.':'Permissão revogada.');connections();render()},
  local(){if(page()!=='mesa')go('mesa');inspect='local';render()},hideInfo(){const id=inspect;inspect='';render();document.querySelector('[data-machine="'+id+'"]')?.focus()},
  less(){zoom=Math.max(.6,+(zoom-.1).toFixed(1));render()},more(){zoom=Math.min(1.3,+(zoom+.1).toFixed(1));render()},fit(){zoom=1;render()},
  simulate(){modal('simulate','Simular evento',`<div class="fields">${btn('Pedido de admissão','admit','',''+(role==='server'&&phase==='waiting'?'':'disabled'))}${btn('Pedido de manager','permissionEvent','',active()&&role==='server'?'':'disabled')}${btn('Servidor concede edição','granted','',requested?'':'disabled')}${btn('Serviço Windows indisponível','service')}${btn('Idioma de teclado ausente','keyboard')}${btn('Falha de conexão','fail')}</div>`)},
  admit(){modal('admit','Adicionar Atlas à mesa?','<p>Atlas solicitou acesso ao teclado e mouse deste servidor.</p>',btn('Recusar','close')+btn('Adicionar computador','admitted','primary'))},
  admitted(){connectedAt=Date.now();profilePeer='Atlas';peer='Atlas';phase='online';close();render();log('Atlas admitido na mesa.')},
  permissionEvent(){modal('grant','Permitir que Atlas organize as telas?','<p>A autorização pode ser revogada em Conexões e expira ao desconectar.</p>',btn('Recusar','close')+btn('Permitir nesta sessão','granted','primary'))},
  granted(){permission=true;requested=false;close();render();log('Edição autorizada para esta sessão.')},
  service(){notice='O serviço do Windows está indisponível. Verifique o serviço Deskonnect em Serviços.';close();render()},
  keyboard(){notice='O outro computador usa um idioma de teclado ausente neste dispositivo.';close();render()},
  fail(){disconnect();notice='A conexão foi interrompida. Confira o endereço e tente conectar novamente.';render()},dismiss(){notice='';render()},
  detach(){window.open('?atividade=1','deskonnect-glass-activity','width=720,height=440')},pause(){if(!paused)frozen=[...logs];paused=!paused;render()},
  async copy(){try{await navigator.clipboard.writeText((paused?frozen:logs).map(l=>l.time+' '+l.text).join('\n'));toast('Atividade copiada')}catch{toast('O navegador bloqueou o acesso à área de transferência.')}},
  clear(){logs=[];frozen=[];if(standalone)channel?.postMessage('clear');else syncLogs();render()},
  diagnostics(){modal('diag','Diagnóstico','<div class="fields"><label>Nível<select id="level">'+['Info','Debug','Aviso','Erro'].map(l=>'<option '+(prefs.level===l?'selected':'')+'>'+l+'</option>').join('')+'</select></label><label><input type="checkbox" id="toFile" '+(prefs.file?'checked':'')+'> Gravar em arquivo</label></div>',btn('Cancelar','close')+btn(active()?'Aplicar e reiniciar':'Aplicar','applyDiag','primary'))},
  applyDiag(){prefs.level=$('level').value;prefs.file=$('toFile').checked;draft.level=prefs.level;draft.file=prefs.file;close();log(active()?'Diagnóstico aplicado. Reinício da sessão simulado.':'Diagnóstico atualizado.');render()},
  identity(){modal('identity','Identidade TLS','<p>Impressão digital demonstrativa</p><p class="hint wrap">'+fingerprint+'</p>',btn('Renovar certificado…','renew')+btn('Fechar','close'))},
  renew(){confirmBox('renew','Renovar identidade TLS?','Os pares precisarão autorizar a nova impressão digital.','renewed','Simular renovação')},
  renewed(){close();log('Renovação de certificado simulada.');toast('Renovação simulada')},
  removePeer(){confirmBox('remove','Remover '+esc(profilePeer)+'?', 'O computador será retirado deste perfil de demonstração.', 'removed','Remover computador')},
  removed(){profilePeer='';close();render();log('Computador removido do perfil.')},
  restore(){confirmBox('restore','Restaurar o perfil local?','Apaga as preferências e a disposição desta demonstração. Certificados e arquivos externos são preservados.','restored','Restaurar perfil')},
  restored(){profilePeer='';prefs={...defaults};draft={...prefs};dirty=false;xy=[1,0];close();render();toast('Perfil restaurado')},
  export(){const url=URL.createObjectURL(new Blob([JSON.stringify(prefs,null,2)],{type:'application/json'}));const a=document.createElement('a');a.href=url;a.download='deskonnect-perfil-demo.json';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000)},
  save,discard(){draft={...prefs};dirty=false;render()},backSettings(){go('preferencias')}
};
document.addEventListener('click',e=>{
 const target=e.target.closest('button');if(!target)return;
 if(target.dataset.act){const key=target.dataset.act;if(key==='close'&&dialogName==='trust'){disconnect();return}acts[key]?.();return}
 if(target.dataset.peer){selected=target.dataset.peer;discovery();document.querySelector('[data-peer="'+selected+'"]')?.focus()}
 if(target.dataset.machine){inspect=target.dataset.machine;render();document.querySelector('[data-act=hideInfo]')?.focus()}
 if(target.dataset.cat){const c=target.dataset.cat;if(c==='Ajuda')go('ajuda');else if(c==='Regras do servidor')go('regras');else{cat=c;render()}}
 if(target.dataset.rule){tab=target.dataset.rule;render()}if(target.dataset.guide){help=target.dataset.guide;render()}
});
document.addEventListener('input',e=>{const el=e.target;if(!el.dataset.field)return;draft[el.dataset.field]=el.type==='checkbox'?el.checked:el.value;dirty=true;document.querySelectorAll('.savebar button').forEach(b=>b.disabled=false);if(['source','ruleMachine'].includes(el.dataset.field))render()});
document.addEventListener('change',e=>{if(e.target.id==='position'){xy=positions[e.target.value];render();log('Posição atualizada.')}if(e.target.id==='saved'){savedOnly=e.target.checked;selected='';discovery()}});
$('sheet').addEventListener('cancel',e=>{if(dialogName==='trust'){e.preventDefault();disconnect()}});
window.addEventListener('hashchange',()=>{inspect='';render();window.scrollTo(0,0)});window.addEventListener('resize',placeScreens);
render();if(standalone)channel?.postMessage('snapshot');
