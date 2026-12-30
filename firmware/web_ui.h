#pragma once
// Single-page web dashboard, served from flash at "/".

static const char INDEX_HTML[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 Portal</title>
<style>
:root{--bg:#0e1116;--card:#171b22;--line:#262c36;--text:#e6e9ef;--mute:#8b93a1;--acc:#4f8cff;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--r:12px}
*{box-sizing:border-box}
body{margin:0;font:15px/1.45 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;background:var(--bg);color:var(--text)}
header{display:flex;align-items:center;gap:12px;flex-wrap:wrap;padding:16px 20px;border-bottom:1px solid var(--line)}
header h1{font-size:18px;margin:0;font-weight:600}
.pill{font-size:12px;padding:3px 10px;border-radius:99px;background:var(--line);color:var(--mute)}
.pill.ok{background:#1b3a24;color:#7ee2a0}.pill.warn{background:#3d2f10;color:#f0c35a}.pill.bad{background:#46191a;color:#ff9a94}
nav{display:flex;gap:4px;padding:8px 16px;overflow-x:auto;border-bottom:1px solid var(--line)}
nav button{background:none;border:0;color:var(--mute);padding:8px 14px;border-radius:8px;font:inherit;cursor:pointer;white-space:nowrap}
nav button.on{background:var(--card);color:var(--text)}
main{max-width:1000px;margin:0 auto;padding:20px}
.grid{display:grid;gap:16px;grid-template-columns:repeat(auto-fit,minmax(280px,1fr))}
.card{background:var(--card);border:1px solid var(--line);border-radius:var(--r);padding:18px}
.card h2{font-size:13px;text-transform:uppercase;letter-spacing:.06em;color:var(--mute);margin:0 0 12px;font-weight:600}
.row{display:flex;justify-content:space-between;gap:12px;padding:5px 0;border-bottom:1px solid var(--line)}
.row:last-child{border:0}.row span:first-child{color:var(--mute)}.row span:last-child{text-align:right;word-break:break-all}
.bar{height:6px;background:var(--line);border-radius:3px;overflow:hidden;margin:4px 0 10px}.bar i{display:block;height:100%;background:var(--acc)}
label{display:block;font-size:13px;color:var(--mute);margin:10px 0 4px}
input,select{width:100%;padding:10px 12px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--text);font:inherit}
input[type=color]{padding:2px;height:44px}
.btn{display:inline-block;padding:9px 16px;border-radius:8px;border:1px solid var(--line);background:var(--line);color:var(--text);font:inherit;cursor:pointer;margin:10px 6px 0 0}
.btn.pri{background:var(--acc);border-color:var(--acc);color:#fff}.btn.bad{background:none;border-color:var(--bad);color:var(--bad)}
.btn:disabled{opacity:.5;cursor:default}
.list{max-height:320px;overflow:auto;margin-top:10px}
.item{display:flex;justify-content:space-between;gap:10px;padding:9px 10px;border-radius:8px;cursor:pointer}
.item:hover{background:var(--line)}.item small{color:var(--mute)}
.pins{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:10px}
.pin{background:var(--bg);border:1px solid var(--line);border-radius:10px;padding:10px}
.pin b{display:block}.pin small{color:var(--mute)}.pin .btn{padding:5px 9px;margin:6px 4px 0 0;font-size:13px}
.dot{display:inline-block;width:9px;height:9px;border-radius:50%;background:var(--line);margin-right:6px}.dot.hi{background:var(--ok)}
.swatches{display:flex;gap:8px;flex-wrap:wrap;margin-top:10px}.sw{width:30px;height:30px;border-radius:50%;border:2px solid var(--line);cursor:pointer}
pre{background:var(--bg);border:1px solid var(--line);border-radius:8px;padding:12px;height:340px;overflow:auto;margin:0 0 10px;white-space:pre-wrap;font:13px/1.5 ui-monospace,Menlo,monospace}
.banner{background:#3d2f10;border:1px solid #6b5216;color:#f0c35a;border-radius:var(--r);padding:12px 16px;margin-bottom:16px}
.muted{color:var(--mute);font-size:13px}
#toast{position:fixed;left:50%;bottom:20px;transform:translateX(-50%);background:var(--card);border:1px solid var(--line);padding:12px 18px;border-radius:10px;display:none;max-width:90vw;z-index:9}
#overlay{position:fixed;inset:0;background:rgba(0,0,0,.75);display:none;align-items:center;justify-content:center;text-align:center;padding:20px;z-index:8}
.hide{display:none}
</style></head><body>
<header><h1 id="h-name">ESP32</h1><span class="pill" id="p-wifi">Wi-Fi</span><span class="pill" id="p-ble">BLE</span><span class="pill" id="p-fw"></span></header>
<nav id="nav"><button data-t="overview" class="on">Overview</button><button data-t="wifi">Wi-Fi</button><button data-t="ble">Bluetooth</button><button data-t="gpio">GPIO</button><button data-t="system">System</button><button data-t="console">Console</button></nav>
<main>
<div id="banner" class="banner hide"></div>

<section id="t-overview"><div class="grid">
 <div class="card"><h2>Network</h2><div id="o-net"></div></div>
 <div class="card"><h2>Chip</h2><div id="o-chip"></div></div>
 <div class="card"><h2>Memory</h2><div id="o-mem"></div></div>
 <div class="card"><h2>RGB LED</h2>
  <input type="color" id="led-color" value="#4f8cff">
  <div class="swatches" id="swatches"></div>
  <button class="btn pri" onclick="ledColor()">Set color</button><button class="btn" onclick="led('off')">Off</button><button class="btn" onclick="led('auto')">Status mode</button>
  <p class="muted" id="led-state"></p></div>
 <div class="card"><h2>OLED screen</h2>
  <input id="oled-text" maxlength="84" placeholder="Type a message" onkeydown="if(event.key=='Enter')oledSend()">
  <button class="btn pri" onclick="oledSend()">Show</button><button class="btn" onclick="oledCmd('oled clear')">Clear</button>
  <label>Brightness</label><input id="oled-bright" type="range" min="1" max="100" style="width:100%" onchange="oledCmd('oled brightness '+this.value)">
  <label>Letter style</label><select id="oled-font" onchange="oledCmd('oled font '+this.value)"><option value="bold">Bold</option><option value="sans">Thin</option><option value="serif">Book (serif)</option><option value="mono">Typewriter</option></select>
  <label>Letter size</label><select id="oled-size" onchange="oledCmd('oled size '+this.value)"><option value="big">Big</option><option value="small">Small</option></select>
  <button class="btn" onclick="oledCmd('oled invert '+(S.oled.invert?'off':'on'))">Swap dark and light</button>
  <button class="btn" onclick="oledCmd('oled eyes '+(S.oled.eyes?'off':'on'))">Cute eyes on / off</button>
  <p class="muted" id="oled-state"></p></div>
</div></section>

<section id="t-wifi" class="hide"><div class="grid">
 <div class="card"><h2>Connection</h2><div id="w-status"></div>
  <button class="btn bad" onclick="forgetWifi()">Forget all Wi-Fi</button>
  <p class="muted">The board remembers 4 networks and joins one that is in range. To forget one: <code>wifi forget "name"</code> in the Console tab.</p></div>
 <div class="card"><h2>Join a network</h2>
  <button class="btn" id="w-scan" onclick="wifiScan()">Scan networks</button>
  <div class="list" id="w-list"></div>
  <label>Network name (SSID)</label><input id="w-ssid" autocomplete="off">
  <label>Wi-Fi password</label><input id="w-pass" type="password">
  <div id="w-admin-box" class="hide"><label>Portal password (protects this dashboard, 8+ chars, user "admin")</label><input id="w-admin" type="password"></div>
  <button class="btn pri" onclick="wifiConnect()">Save &amp; connect</button></div>
</div></section>

<section id="t-ble" class="hide"><div class="grid">
 <div class="card"><h2>Bluetooth LE</h2><div id="b-status"></div>
  <button class="btn" id="b-toggle" onclick="bleToggle()">Toggle</button>
  <p class="muted">Connect from a phone with <b>nRF Connect</b> or any "BLE UART / serial terminal" app. Find the device by its name, open the UART service and send commands like <code>help</code>, <code>status</code>, <code>led #ff0000</code>.</p></div>
 <div class="card"><h2>Media remote</h2>
  <p class="muted">Pair once in your phone's <b>Settings → Bluetooth</b> (tap <b>esp32s3</b>). Then these buttons, or the board's <b>BOOT</b> button (1 click play/pause, 2 next, 3 previous), control Spotify or any music app.</p>
  <button class="btn" onclick="media('prev')">⏮ Prev</button><button class="btn pri" onclick="media('play')">⏯ Play/Pause</button><button class="btn" onclick="media('next')">⏭ Next</button><br>
  <button class="btn" onclick="media('voldown')">🔉 Vol −</button><button class="btn" onclick="media('volup')">🔊 Vol +</button><button class="btn" onclick="media('mute')">🔇 Mute</button></div>
 <div class="card"><h2>Nearby devices</h2><button class="btn" id="b-scan" onclick="bleScan()">Scan (5 s)</button><div class="list" id="b-list"></div></div>
</div></section>

<section id="t-gpio" class="hide"><div class="card"><h2>Safe GPIO pins</h2>
 <p class="muted">Only pins that are safe to use on this board are listed. Flash/PSRAM, USB and boot pins are hidden. Pins are 3.3 V, max ~20 mA.</p>
 <div class="pins" id="pins"></div></div></section>

<section id="t-system" class="hide"><div class="grid">
 <div class="card"><h2>Device</h2>
  <label>Device name (address becomes http://NAME.local)</label><input id="s-name">
  <label>New portal password (leave empty to keep)</label><input id="s-admin" type="password">
  <button class="btn pri" onclick="saveSettings()">Save</button></div>
 <div class="card"><h2>Voice assistant</h2>
  <p class="muted" id="v-state"></p>
  <label>Server address</label><input id="v-host" placeholder="203.0.113.5" autocapitalize="off" autocomplete="off">
  <label>Secret key</label><input id="v-key" type="password" autocomplete="off">
  <button class="btn pri" onclick="voiceSave()">Save</button><button class="btn" onclick="voiceOff()">Turn off</button></div>
 <div class="card"><h2>Firmware update (OTA)</h2>
  <p class="muted">Upload a <code>.bin</code> built with <code>make build</code>. Current: <span id="s-fw"></span></p>
  <input type="file" id="s-file" accept=".bin">
  <div class="bar"><i id="s-prog" style="width:0"></i></div>
  <button class="btn pri" id="s-up" onclick="ota()">Upload &amp; install</button></div>
 <div class="card"><h2>Power</h2>
  <button class="btn" onclick="post('/api/restart')">Restart</button>
  <button class="btn bad" onclick="factory()">Factory reset</button>
  <p class="muted">Factory reset erases Wi-Fi, password and name. You can also hold the BOOT button for 5 seconds (with the voice assistant on: tap it twice, then hold 5 seconds).</p></div>
</div></section>

<section id="t-console" class="hide"><div class="card"><h2>Console</h2>
 <pre id="c-out">Type "help" and press Enter.
</pre>
 <input id="c-in" placeholder="command" autocomplete="off" autocapitalize="off"></div></section>
</main>
<div id="toast"></div><div id="overlay"><div id="overlay-msg"></div></div>
<script>
const $=id=>document.getElementById(id);
let S={},tab='overview';
const esc=s=>String(s??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const kb=n=>(n/1024).toFixed(0)+' KB', mb=n=>(n/1048576).toFixed(1)+' MB';
const row=(k,v)=>`<div class="row"><span>${k}</span><span>${v}</span></div>`;
function toast(m,ms=3500){const t=$('toast');t.textContent=m;t.style.display='block';clearTimeout(t._h);t._h=setTimeout(()=>t.style.display='none',ms)}
async function api(path,data){
  const o=data?{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(data)}:{};
  const r=await fetch(path,o);const ct=r.headers.get('content-type')||'';
  return ct.includes('json')?r.json():r.text();
}
async function post(path,data){
  try{const r=await api(path,data||{});toast(r.message||'Done');if(r.restart)waitRestart(r.message);return r}
  catch(e){toast('Request failed: '+e)}
}
function waitRestart(msg){
  $('overlay-msg').innerHTML=esc(msg||'Restarting...')+'<p class="muted">This page reloads when the device is back.</p>';
  $('overlay').style.display='flex';
  setTimeout(function poll(){fetch('/api/status',{cache:'no-store'}).then(r=>{if(r.ok)location.reload();else setTimeout(poll,2000)}).catch(()=>setTimeout(poll,2000))},5000);
}
function show(t){tab=t;document.querySelectorAll('nav button').forEach(b=>b.classList.toggle('on',b.dataset.t==t));
  document.querySelectorAll('main section').forEach(s=>s.classList.toggle('hide',s.id!='t-'+t));
  if(t=='gpio')loadPins();if(t=='console')$('c-in').focus()}
$('nav').onclick=e=>{if(e.target.dataset.t)show(e.target.dataset.t)};
function fmtUp(s){const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);return (d?d+'d ':'')+(h?h+'h ':'')+m+'m '+(s%60)+'s'}
function bars(rssi){return rssi>=-55?'▂▄▆█':rssi>=-67?'▂▄▆':rssi>=-75?'▂▄':'▂'}

async function refresh(){
  try{S=await api('/api/status')}catch(e){$('p-wifi').className='pill bad';$('p-wifi').textContent='offline';return}
  const w=S.wifi,b=S.ble;
  $('h-name').textContent=S.name;document.title=S.name+' · ESP32 Portal';
  $('p-wifi').className='pill '+(w.connected?'ok':w.ap?'warn':'bad');
  $('p-wifi').textContent=w.connected?'Wi-Fi '+w.ssid:w.ap?'Setup mode':'Wi-Fi offline';
  $('p-ble').className='pill '+(b.connected?'ok':b.running?'':'bad');
  $('p-ble').textContent=b.connected?'BLE connected':b.running?'BLE on':'BLE off';
  $('p-fw').textContent='v'+S.fw;
  let ban='';
  if(w.ap&&!w.connected)ban=w.saved?`Can't reach saved Wi-Fi (${esc(w.saved)}). Check it, or pick another network in the Wi-Fi tab.`:'Setup mode: open the <b>Wi-Fi</b> tab, pick your home network and save.';
  else if(!S.auth)ban='No portal password set. Anyone on your network can control this device. Set one in <b>System</b>.';
  $('banner').innerHTML=ban;$('banner').classList.toggle('hide',!ban);
  $('w-admin-box').classList.toggle('hide',S.auth);
  $('o-net').innerHTML=(w.connected?row('Wi-Fi',esc(w.ssid))+row('IP',w.ip)+row('Address','<a style="color:var(--acc)" href="http://'+esc(w.host)+'">'+esc(w.host)+'</a>')+row('Signal',w.rssi+' dBm '+bars(w.rssi)):row('Wi-Fi','not connected'))
    +(w.ap?row('Setup AP',esc(w.apSsid))+row('AP IP',w.apIp)+row('AP clients',w.apClients):'')+row('MAC',w.mac);
  $('o-chip').innerHTML=row('Model',S.chip+' rev '+S.rev)+row('CPU',S.cores+' cores @ '+S.mhz+' MHz')+row('Temperature',S.temp+' °C')+row('Uptime',fmtUp(S.uptime))+row('Last reset',S.reset)+row('Build',S.build);
  const pct=(u,t)=>t?Math.round(100*u/t):0;
  $('o-mem').innerHTML=`<div class="row"><span>RAM</span><span>${kb(S.heap-S.heapFree)} / ${kb(S.heap)}</span></div><div class="bar"><i style="width:${pct(S.heap-S.heapFree,S.heap)}%"></i></div>`
    +`<div class="row"><span>PSRAM</span><span>${mb(S.psram-S.psramFree)} / ${mb(S.psram)}</span></div><div class="bar"><i style="width:${pct(S.psram-S.psramFree,S.psram)}%"></i></div>`
    +`<div class="row"><span>App</span><span>${mb(S.sketch)} / ${mb(S.sketchMax)}</span></div><div class="bar"><i style="width:${pct(S.sketch,S.sketchMax)}%"></i></div>`+row('Flash',mb(S.flash));
  $('led-state').textContent=S.led.auto?'Status mode: blue blink = setup, green blink = online.':`Fixed color rgb(${S.led.r}, ${S.led.g}, ${S.led.b})`;
  $('w-status').innerHTML=row('Status',w.connected?'connected':w.ap?'setup mode':'connecting...')+row('Saved networks',esc(w.saved)||'—')+(w.connected?row('IP',w.ip)+row('Channel',w.channel)+row('Signal',w.rssi+' dBm'):'')+row('Hostname',esc(w.host));
  $('b-status').innerHTML=row('State',b.connected?'client connected':b.running?'advertising':'off')+row('Name',esc(b.name));
  $('b-toggle').textContent=b.enabled?'Turn Bluetooth off':'Turn Bluetooth on';
  $('s-fw').textContent='v'+S.fw+' ('+S.build+')';
  if(document.activeElement!==$('oled-bright'))$('oled-bright').value=S.oled.brightness;
  if(document.activeElement!==$('oled-font'))$('oled-font').value=S.oled.font;
  if(document.activeElement!==$('oled-size'))$('oled-size').value=S.oled.big?'big':'small';
  $('oled-state').textContent=(S.oled.connected?'Screen connected. ':'Screen not found: check wires (SDA=8, SCL=9). ')+(S.oled.text?'Showing: "'+S.oled.text+'"':'Showing: name + IP');
  $('v-state').textContent=S.voice.host?'Server '+S.voice.status:'Off. Enter your server to turn it on.';
  if(document.activeElement!=$('s-name'))$('s-name').value=S.name;
}

['#ff0000','#ff8800','#ffee00','#00ff44','#00ccff','#4f8cff','#aa44ff','#ffffff'].forEach(c=>{const d=document.createElement('div');d.className='sw';d.style.background=c;d.onclick=()=>{$('led-color').value=c;ledColor()};$('swatches').appendChild(d)});
function ledColor(){const h=$('led-color').value,s=v=>Math.round(parseInt(h.substr(v,2),16)/4);post('/api/led',{r:s(1),g:s(3),b:s(5)}).then(refresh)}
function led(m){post('/api/led',{mode:m}).then(refresh)}
async function oledCmd(c){const r=await api('/api/cmd',{c});toast(r.trim());refresh()}
function oledSend(){const t=$('oled-text').value.trim();if(t)oledCmd('oled '+t)}

async function wifiScan(){
  $('w-scan').disabled=true;$('w-list').innerHTML='<p class="muted">Scanning...</p>';
  await api('/api/wifi/scan?start=1');
  for(let i=0;i<20;i++){await new Promise(r=>setTimeout(r,1000));const r=await api('/api/wifi/scan');if(r.status=='done'){
    const seen={};const nets=r.networks.filter(n=>n.ssid&&!seen[n.ssid]&&(seen[n.ssid]=1)).sort((a,b)=>b.rssi-a.rssi);
    $('w-list').innerHTML=nets.map(n=>`<div class="item" data-s="${esc(n.ssid)}"><span>${esc(n.ssid)}</span><small>${bars(n.rssi)} ${n.rssi} dBm · ${n.auth}</small></div>`).join('')||'<p class="muted">No networks found</p>';
    break}}
  $('w-scan').disabled=false;
}
$('w-list').onclick=e=>{const it=e.target.closest('.item');if(it){$('w-ssid').value=it.dataset.s;$('w-pass').focus()}};
function wifiConnect(){post('/api/wifi/connect',{ssid:$('w-ssid').value,pass:$('w-pass').value,admin:$('w-admin').value})}
function forgetWifi(){if(confirm('Forget all saved Wi-Fi networks and restart into setup mode?'))post('/api/wifi/forget')}

async function bleScan(){
  $('b-scan').disabled=true;$('b-list').innerHTML='<p class="muted">Scanning...</p>';
  const s=await api('/api/ble/scan?start=1');
  if(s.status=='off'){$('b-list').innerHTML='<p class="muted">Bluetooth is off.</p>';$('b-scan').disabled=false;return}
  let r;for(let i=0;i<12;i++){await new Promise(x=>setTimeout(x,1000));r=await api('/api/ble/scan');if(r.status!='scanning')break}
  const d=(r.devices||[]).sort((a,b)=>b.rssi-a.rssi);
  $('b-list').innerHTML=d.map(x=>`<div class="item"><span>${esc(x.name)||'<span class="muted">(no name)</span>'}<br><small>${x.address}</small></span><small>${x.rssi} dBm</small></div>`).join('')||'<p class="muted">No devices found</p>';
  $('b-scan').disabled=false;
}
async function media(k){const r=await api('/api/cmd',{c:'media '+k});toast(r.trim())}
function bleToggle(){post('/api/settings',{ble:S.ble.enabled?'0':'1'})}

async function loadPins(){
  const p=await api('/api/gpio');
  $('pins').innerHTML=p.map(x=>`<div class="pin"><b><span class="dot ${x.value==1?'hi':''}"></span>GPIO ${x.pin}</b><small>${x.mode=='out'?'output':x.mode=='in'?'input':'unused'}${x.value>=0?' · '+(x.value?'HIGH':'LOW'):''}</small><br>
   <button class="btn" onclick="pin(${x.pin},'high')">High</button><button class="btn" onclick="pin(${x.pin},'low')">Low</button><button class="btn" onclick="pin(${x.pin},'read')">Read</button></div>`).join('');
}
async function pin(p,a){const r=await api('/api/gpio',{pin:p,action:a});toast(r.message);loadPins()}

function voiceSave(){const h=$('v-host').value.trim(),k=$('v-key').value.trim();if(h&&k)oledCmd('voice '+h+' '+k);else toast('Enter address and key')}
function voiceOff(){oledCmd('voice off')}
function saveSettings(){post('/api/settings',{name:$('s-name').value,admin:$('s-admin').value}).then(()=>{$('s-admin').value=''})}
function factory(){if(confirm('Erase all settings (Wi-Fi, password, name) and restart?'))post('/api/factory-reset')}
function ota(){
  const f=$('s-file').files[0];if(!f)return toast('Choose a .bin file first');
  const fd=new FormData();fd.append('firmware',f,f.name);
  const x=new XMLHttpRequest();x.open('POST','/update');
  x.upload.onprogress=e=>{if(e.lengthComputable)$('s-prog').style.width=(100*e.loaded/e.total)+'%'};
  x.onload=()=>{let r={};try{r=JSON.parse(x.responseText)}catch(e){}toast(r.message||('HTTP '+x.status));$('s-up').disabled=false;if(r.restart)waitRestart(r.message)};
  x.onerror=()=>{toast('Upload failed');$('s-up').disabled=false};
  $('s-up').disabled=true;x.send(fd);
}

const hist=[];let hi=0;
$('c-in').onkeydown=async e=>{
  if(e.key=='ArrowUp'&&hi>0){$('c-in').value=hist[--hi];return}
  if(e.key=='ArrowDown'){$('c-in').value=hist[++hi]||'';hi=Math.min(hi,hist.length);return}
  if(e.key!='Enter')return;const c=$('c-in').value.trim();if(!c)return;
  hist.push(c);hi=hist.length;$('c-in').value='';
  const o=$('c-out');o.textContent+='> '+c+'\n';
  try{o.textContent+=await api('/api/cmd',{c})}catch(err){o.textContent+='error: '+err+'\n'}
  o.scrollTop=o.scrollHeight;
};

refresh().then(()=>{if(S.wifi&&S.wifi.ap&&!S.wifi.connected)show('wifi')});
setInterval(()=>{if(!document.hidden)refresh()},3000);
</script></body></html>)HTML";
