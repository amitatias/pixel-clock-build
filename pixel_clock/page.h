// ===== Control page =====
const char PAGE[] = R"rawliteral(
<!DOCTYPE html><html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#1a1626">
<meta name="mobile-web-app-capable" content="yes">
<title>Pixel Clock</title>
<link href="https://fonts.googleapis.com/css2?family=Silkscreen&display=swap" rel="stylesheet">
<style>
:root{--bg:#1a1626;--card:#2e283f;--accent:#fb2e86;--text:#fffcf3;--muted:#9a90b0}
body.night{--bg:#0a0000;--card:#1e0000;--accent:#ff2020;--text:#ff4040;--muted:#a01010}
*{box-sizing:border-box}
body{margin:0;padding:24px 16px;background:var(--bg);color:var(--text);font-family:system-ui,sans-serif;transition:background .3s,color .3s}
h1{font-family:'Silkscreen',monospace;font-size:28px;margin:0 0 4px;letter-spacing:1px}
.sub{color:var(--muted);font-size:13px;margin-bottom:20px}
.card{background:var(--card);border-radius:16px;padding:16px;margin-bottom:14px}
.label{font-family:'Silkscreen',monospace;font-size:13px;color:var(--muted);margin-bottom:10px;display:flex;justify-content:space-between}
input[type=range]{width:100%;accent-color:var(--accent)}
input[type=checkbox]{width:24px;height:24px;accent-color:var(--accent)}
.row{display:flex;justify-content:space-between;align-items:center;padding:6px 0}
.msg{display:flex;gap:8px}
.msg input{flex:1;min-width:0;background:var(--bg);color:var(--text);border:none;border-radius:10px;padding:12px;font-size:16px}
.send{background:var(--accent);color:#fff;border:none;border-radius:10px;padding:0 18px;font-size:16px;font-weight:600}
#status{text-align:center;color:var(--muted);font-size:12px;min-height:16px;margin-top:6px}
</style></head><body>
<h1>PIXEL CLOCK</h1>
<div class="sub">Make Tech Cool Again</div>

<div class="card">
  <div class="label"><span>SCREEN</span></div>
  <div class="msg">
    <button class="send" id="kleft" style="flex:1">&#9664;</button>
    <button class="send" id="kvolt" style="flex:1">&#9679;</button>
    <button class="send" id="kright" style="flex:1">&#9654;</button>
  </div>
</div>

<div class="card">
  <div class="label"><span>BRIGHTNESS</span><span id="bval">-</span></div>
  <input type="range" id="bright" min="1" max="255">
</div>


<div class="card">
  <div class="row"><span>Night mode <small>(auto 22:00–07:00)</small></span><input type="checkbox" id="night"></div>
  <div class="row"><span>Animations</span><input type="checkbox" id="anim"></div>
</div>

<div class="card">
  <div class="label"><span>MESSAGE</span></div>
  <form class="msg" id="msgForm">
    <input id="msg" maxlength="40" placeholder="English only..." autocomplete="off">
    <button class="send">Send</button>
  </form>
</div>

<div class="card">
  <div class="label"><span>SYSTEM</span></div>
  <button class="send" id="restart" style="width:100%;padding:12px 0;background:transparent;border:2px solid var(--accent);color:var(--accent)">Restart clock</button>
</div>
<div id="status"></div>

<script>
const $ = id => document.getElementById(id);

async function api(path) {
  try { const r = await fetch(path); $('status').textContent = await r.text(); }
  catch (e) { $('status').textContent = 'Clock not reachable'; }
}

function setNightUI(on) { document.body.classList.toggle('night', on); }

async function load() {
  const s = await (await fetch('/state')).json();
  $('bright').value = s.brightness;
  $('bval').textContent = s.brightness;
  $('night').checked = s.night;
  setNightUI(s.night);
  $('anim').checked = s.anim;
}

let timer;
$('bright').oninput = e => {
  const v = e.target.value;
  $('bval').textContent = v;
  clearTimeout(timer);
  timer = setTimeout(() => api('/brightness?value=' + v), 80);
};

$('night').onchange = e => {
  setNightUI(e.target.checked);
  api('/night?on=' + (e.target.checked ? 1 : 0));
};

$('anim').onchange = e => {
  api('/anim?on=' + (e.target.checked ? 1 : 0));
};

$('kleft').onclick = () => api('/key?k=left');
$('kvolt').onclick = () => api('/key?k=volt');
$('kright').onclick = () => api('/key?k=right');

$('msgForm').onsubmit = e => {
  e.preventDefault();
  const t = $('msg').value.trim();
  if (!t) return;
  api('/notify?text=' + encodeURIComponent(t));
  $('msg').value = '';
};

$('restart').onclick = async () => {
  if (!confirm('Restart the clock?')) return;
  $('restart').disabled = true;
  try { await fetch('/restart', { method: 'POST' }); } catch (e) {}
  $('status').textContent = 'Restarting... page will reload when the clock is back';
  // Wait for boot (WiFi + time), then poll /state until the clock answers.
  setTimeout(function poll() {
    fetch('/state').then(() => location.reload())
                   .catch(() => setTimeout(poll, 2000));
  }, 8000);
};

load();
</script>
</body></html>
)rawliteral";