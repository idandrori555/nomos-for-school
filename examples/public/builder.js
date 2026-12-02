// Nomos Flow Builder — vanilla JS, no deps.
let blocks = [];
let selected = null;
let uidSeq = 1;
let activeTab = 'cpp';

const $ = (id) => document.getElementById(id);
const blocksEl = () => $('blocks');
const isEditing = () => { const a = document.activeElement; return a && (a.tagName === 'INPUT' || a.tagName === 'TEXTAREA' || a.tagName === 'SELECT'); };

function defaults(type) {
  if (type === 'log') return { message: '[{{method}}] {{path}}' };
  if (type === 'respond') return { status: '200', body: 'Hello {{params.name}}!' };
  if (type === 'json') return { json: '{"hello":"{{params.name}}"}' };
  if (type === 'file') return { path: 'public/index.html' };
  if (type === 'hash') return { text: '{{query.pass}}', as: 'hash' };
  if (type === 'auth') return { token: 'secret123', header: 'X-Auth-Token' };
  if (type === 'counter') return { name: 'visits', step: '1' };
  if (type === 'kvSet') return { key: 'greeting', value: 'Hello {{params.name}}!' };
  if (type === 'kvGet') return { key: 'greeting', as: 'greeting', default: 'hi' };
  if (type === 'redirect') return { url: '/hello/demo', status: '302' };
  if (type === 'echo') return {};
  if (type === 'requireQuery') return { key: 'name', expected: '' };
  if (type === 'requireHeader') return { key: 'X-Api-Key', expected: '' };
  if (type === 'delay') return { ms: '500' };
  if (type === 'time') return { as: 'now' };
  if (type === 'random') return { min: '1', max: '100', as: 'rand' };
  return {};
}
function isTerminal(t) { return t === 'respond' || t === 'json' || t === 'file' || t === 'redirect' || t === 'echo'; }
function summary(b) {
  if (b.type === 'log') return String(b.props.message || '').slice(0, 120);
  if (b.type === 'respond') return `${b.props.status || 200} · ${String(b.props.body || '').slice(0, 90)}`;
  if (b.type === 'json') return String(b.props.json || '').slice(0, 120);
  if (b.type === 'file') return String(b.props.path || '');
  if (b.type === 'hash') return `sha256(${(b.props.text || '').slice(0, 40)}) → {{${b.props.as || 'hash'}}}`;
  if (b.type === 'auth') return `require ${b.props.header || 'X-Auth-Token'} == ${(b.props.token || '').slice(0, 24)}`;
  if (b.type === 'counter') return `${b.props.name || 'visits'} += ${b.props.step || '1'}`;
  if (b.type === 'kvSet') return `${b.props.key || '?'} = ${String(b.props.value || '').slice(0, 50)}`;
  if (b.type === 'kvGet') return `${b.props.key || '?'} → {{${b.props.as || b.props.key || 'v'}}}`;
  if (b.type === 'redirect') return `→ ${b.props.url || '/'} (${b.props.status || 302})`;
  if (b.type === 'echo') return 'dump method/path/params/query';
  if (b.type === 'requireQuery') return `?${b.props.key || '?'} required`;
  if (b.type === 'requireHeader') return `${b.props.key || '?'} required`;
  if (b.type === 'delay') return `sleep ${b.props.ms || '0'}ms`;
  if (b.type === 'time') return `now → {{${b.props.as || 'now'}}}`;
  if (b.type === 'random') return `${b.props.min || 1}..${b.props.max || 100} → {{${b.props.as || 'rand'}}}`;
  return '';
}
function warn(b) {
  if (b.type === 'respond' && !/^\d{3}$/.test(String(b.props.status || ''))) return 'status should be a 3-digit code (e.g. 200)';
  if (b.type === 'json') { try { JSON.parse(interpolatePreview(String(b.props.json || ''))); } catch { return 'JSON is not valid — check quotes/braces'; } }
  if (b.type === 'file' && String(b.props.path || '').includes('..')) return '“..” is blocked (path traversal protection)';
  if (b.type === 'auth' && !String(b.props.token || '')) return 'token is empty — every request gets 401';
  if (b.type === 'counter' && !/^-?\d+$/.test(String(b.props.step || '1').trim())) return 'step should be an integer (e.g. 1)';
  if ((b.type === 'kvSet' || b.type === 'kvGet') && !String(b.props.key || '').trim()) return 'key is empty';
  if (b.type === 'redirect' && !String(b.props.url || '').trim()) return 'url is empty';
  if ((b.type === 'requireQuery' || b.type === 'requireHeader') && !String(b.props.key || '').trim()) return 'key is empty';
  if (b.type === 'delay' && !/^\d+$/.test(String(b.props.ms || '').trim())) return 'ms should be 0..10000';
  return '';
}
function interpolatePreview(s) { return s.replace(/{{[^}]+}}/g, 'x'); }

function addBlock(type, props, index) {
  const b = { uid: uidSeq++, type, props: props || defaults(type) };
  if (typeof index === 'number') blocks.splice(index, 0, b); else blocks.push(b);
  selected = b.uid;
  saveDraft(); render();
}
function move(uid, dir) {
  const i = blocks.findIndex((x) => x.uid === uid);
  const j = i + dir;
  if (i < 0 || j < 0 || j >= blocks.length) return;
  const [m] = blocks.splice(i, 1); blocks.splice(j, 0, m); saveDraft(); render();
}
function dup(uid) {
  const i = blocks.findIndex((x) => x.uid === uid);
  if (i < 0) return;
  blocks.splice(i + 1, 0, { uid: uidSeq++, type: blocks[i].type, props: { ...blocks[i].props } });
  saveDraft(); render();
}

function render() {
  const host = blocksEl();
  host.innerHTML = '';
  $('emptyHint').style.display = blocks.length ? 'none' : 'block';
  $('blockCount').textContent = blocks.length ? `· ${blocks.length} block${blocks.length > 1 ? 's' : ''}` : '';
  $('triggerSub').textContent = `${$('flowMethod').value} ${$('flowPath').value.trim() || '/'}`;
  blocks.forEach((b, idx) => {
    const wrap = document.createElement('div');
    wrap.className = 'block-wrap';
    const card = document.createElement('div');
    card.className = 'block' + (b.uid === selected ? ' sel' : '');
    card.dataset.type = b.type; card.dataset.uid = b.uid;
    const w = warn(b);
    card.innerHTML = `
      <div class="head">
        <span class="grip" title="drag to reorder">⠿</span>
        <span class="type">${b.type}</span>
        ${isTerminal(b.type) ? '<span class="badge term">ends flow</span>' : '<span class="badge">chain</span>'}
        <span class="spacer"></span>
        <button class="icon-btn" data-act="up" title="move up">↑</button>
        <button class="icon-btn" data-act="down" title="move down">↓</button>
        <button class="icon-btn" data-act="dup" title="duplicate">⧉</button>
        <button class="icon-btn danger" data-act="del" title="delete">✕</button>
      </div>
      <div class="summary"></div>${w ? `<div class="warn">⚠ ${w}</div>` : ''}`;
    card.querySelector('.summary').textContent = `${idx + 1}. ${summary(b)}`;
    card.draggable = true;
    card.addEventListener('click', (e) => {
      const act = e.target.closest('[data-act]')?.dataset.act;
      if (act === 'del') { blocks = blocks.filter((x) => x.uid !== b.uid); if (selected === b.uid) selected = null; saveDraft(); render(); return; }
      if (act === 'up') { move(b.uid, -1); return; }
      if (act === 'down') { move(b.uid, 1); return; }
      if (act === 'dup') { dup(b.uid); return; }
      selected = b.uid; render();
    });
    card.addEventListener('dragstart', (e) => { e.dataTransfer.setData('text/nomos-uid', String(b.uid)); e.dataTransfer.effectAllowed = 'move'; });
    card.addEventListener('dragover', (e) => { e.preventDefault(); card.classList.add('drop-before'); });
    card.addEventListener('dragleave', () => card.classList.remove('drop-before'));
    card.addEventListener('drop', (e) => {
      e.preventDefault(); e.stopPropagation(); card.classList.remove('drop-before');
      const t = e.dataTransfer.getData('text/nomos-type');
      if (t) { addBlock(t, null, idx); return; }
      const uid = Number(e.dataTransfer.getData('text/nomos-uid'));
      if (!uid || uid === b.uid) return;
      const from = blocks.findIndex((x) => x.uid === uid);
      const [mv] = blocks.splice(from, 1);
      blocks.splice(idx, 0, mv); saveDraft(); render();
    });
    wrap.appendChild(card);
    const wire = document.createElement('div'); wire.className = 'wire'; wrap.appendChild(wire);
    host.appendChild(wrap);
  });
  renderInspector(); renderPreviews();
}

function renderInspector() {
  const box = $('insp');
  const b = blocks.find((x) => x.uid === selected);
  if (!b) { box.innerHTML = '<i class="muted">Select a block to edit its fields. Click a palette block to append it.</i>'; return; }
  const esc = escapeHtml;
  let html = `<div class="muted">Editing <b>${b.type}</b> ${isTerminal(b.type) ? '· terminal' : ''}</div>`;
  if (b.type === 'log') html += `<label>message</label><textarea id="f_message" placeholder="[{{method}}] {{path}}">${esc(b.props.message || '')}</textarea>`;
  if (b.type === 'respond') html += `<div class="row2"><div><label>status</label><input id="f_status" inputmode="numeric" value="${esc(b.props.status || '200')}"></div><div><label>&nbsp;</label><div class="muted" style="padding:9px 0">terminal · sends text</div></div></div><label>body — {{params.x}} {{query.y}} allowed</label><textarea id="f_body">${esc(b.props.body || '')}</textarea>`;
  if (b.type === 'json') html += `<label>json body</label><textarea id="f_json" spellcheck="false">${esc(b.props.json || '')}</textarea>`;
  if (b.type === 'file') html += `<label>file path (inside public/)</label><input id="f_path" spellcheck="false" value="${esc(b.props.path || '')}">`;
  if (b.type === 'hash') html += `<label>SHA-256 input</label><textarea id="f_text" spellcheck="false">${esc(b.props.text || '')}</textarea><label>Store hex as</label><input id="f_as" value="${esc(b.props.as || 'hash')}">`;
  if (b.type === 'auth') html += `<label>Expected token</label><input id="f_token" value="${esc(b.props.token || '')}"><label>Header name</label><input id="f_header" value="${esc(b.props.header || 'X-Auth-Token')}">`;
  if (b.type === 'counter') html += `<label>Counter name</label><input id="f_name" value="${esc(b.props.name || 'visits')}"><label>Step</label><input id="f_step" value="${esc(b.props.step || '1')}">`;
  if (b.type === 'kvSet') html += `<label>Key</label><input id="f_key" value="${esc(b.props.key || '')}"><label>Value</label><textarea id="f_value">${esc(b.props.value || '')}</textarea>`;
  if (b.type === 'kvGet') html += `<label>Key</label><input id="f_key" value="${esc(b.props.key || '')}"><label>Store as</label><input id="f_as" value="${esc(b.props.as || '')}"><label>Default</label><input id="f_default" value="${esc(b.props.default || '')}">`;
  if (b.type === 'redirect') html += `<label>URL</label><input id="f_url" value="${esc(b.props.url || '/')}"><label>Status</label><input id="f_status2" value="${esc(b.props.status || '302')}">`;
  if (b.type === 'echo') html += `<div class="muted">No config — dumps request as JSON.</div>`;
  if (b.type === 'requireQuery' || b.type === 'requireHeader') html += `<label>Key</label><input id="f_key" value="${esc(b.props.key || '')}"><label>Expected (empty = just required)</label><input id="f_expected" value="${esc(b.props.expected || '')}">`;
  if (b.type === 'delay') html += `<label>ms (0..10000)</label><input id="f_ms" value="${esc(b.props.ms || '500')}">`;
  if (b.type === 'time') html += `<label>Store as</label><input id="f_as" value="${esc(b.props.as || 'now')}">`;
  if (b.type === 'random') html += `<label>Min</label><input id="f_min" value="${esc(b.props.min || '1')}"><label>Max</label><input id="f_max" value="${esc(b.props.max || '100')}"><label>Store as</label><input id="f_as" value="${esc(b.props.as || 'rand')}">`;
  box.innerHTML = html;
  const bind = (id, key) => { const el = $(id); if (el) el.oninput = () => { b.props[key] = el.value; saveDraft(); renderPreviews(); refreshSummaries(); }; };
  bind('f_message', 'message'); bind('f_status', 'status'); bind('f_body', 'body'); bind('f_json', 'json'); bind('f_path', 'path');
  bind('f_text', 'text'); bind('f_as', 'as'); bind('f_token', 'token'); bind('f_header', 'header');
  bind('f_name', 'name'); bind('f_step', 'step'); bind('f_key', 'key'); bind('f_value', 'value'); bind('f_default', 'default');
  bind('f_url', 'url'); bind('f_status2', 'status'); bind('f_expected', 'expected'); bind('f_ms', 'ms');
  bind('f_min', 'min'); bind('f_max', 'max');
}

function refreshSummaries() {
  document.querySelectorAll('.block').forEach((card) => {
    const i = blocks.findIndex((x) => x.uid === Number(card.dataset.uid));
    const b = blocks[i];
    if (b) card.querySelector('.summary').textContent = `${i + 1}. ${summary(b)}`;
  });
}
function escapeHtml(s) { return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'); }

function flowJson() {
  return {
    id: $('flowId').value.trim() || 'flow1',
    trigger: { method: $('flowMethod').value, path: $('flowPath').value.trim() || '/' },
    blocks: blocks.map((b) => Object.assign({ type: b.type }, b.props)),
  };
}
function flowCpp(f) {
  const m = String(f.trigger.method).toLowerCase();
  const lines = [`app.${m}("${f.trigger.path}", [](const auto &req, auto &res) {`];
  f.blocks.forEach((b) => {
    if (b.type === 'log') lines.push(`  std::cout << "${cppStr(b.message || '')}" << std::endl;`);
    if (b.type === 'respond') lines.push(`  res.status(${b.status || 200}).body("${cppStr(b.body || '')}").send(); // ends flow`);
    if (b.type === 'json') lines.push(`  res.json(R"(${b.json || '{}'})").send(); // ends flow`);
    if (b.type === 'file') lines.push(`  res.file("${cppStr(b.path || '')}").send(); // ends flow`);
    if (b.type === 'hash') lines.push(`  auto ${b.as || 'hash'} = sha256("${cppStr(b.text || '')}");`);
    if (b.type === 'auth') lines.push(`  if (req.header_or("${cppStr(b.header || 'X-Auth-Token')}") != "${cppStr(b.token || '')}") return 401;`);
    if (b.type === 'counter') lines.push(`  auto n = kv.incr("${cppStr(b.name || 'visits')}", ${b.step || '1'});`);
    if (b.type === 'kvSet') lines.push(`  kv.set("${cppStr(b.key || '')}", "...");`);
    if (b.type === 'kvGet') lines.push(`  auto ${b.as || b.key || 'v'} = kv.get("${cppStr(b.key || '')}");`);
    if (b.type === 'redirect') lines.push(`  res.redirect("${cppStr(b.url || '/')}", ${b.status || 302});`);
    if (b.type === 'echo') lines.push(`  res.json(echoJson(req)).send();`);
    if (b.type === 'requireQuery') lines.push(`  if (!req.query_param("${cppStr(b.key || '')}").size()) return 400;`);
    if (b.type === 'requireHeader') lines.push(`  if (!req.header_or("${cppStr(b.key || '')}").size()) return 400;`);
    if (b.type === 'delay') lines.push(`  sleep(${b.ms || '0'}ms);`);
    if (b.type === 'time') lines.push(`  auto ${b.as || 'now'} = nowEpoch();`);
    if (b.type === 'random') lines.push(`  auto ${b.as || 'rand'} = rand(${b.min || 1}, ${b.max || 100});`);
  });
  lines.push('});');
  return lines.join('\n');
}
function cppStr(s) { return String(s).replace(/\\/g, '\\\\').replace(/"/g, '\\"').slice(0, 200); }
function renderPreviews() {
  const f = flowJson();
  $('jsonPrev').textContent = JSON.stringify(f, null, 2);
  $('cppPrev').textContent = flowCpp({ trigger: f.trigger, blocks: f.blocks });
  $('triggerSub').textContent = `${f.trigger.method} ${f.trigger.path}`;
}

function log(msg, cls) {
  const el = document.createElement('div');
  if (cls) el.className = cls;
  const t = document.createElement('time'); t.textContent = new Date().toLocaleTimeString();
  el.prepend(t); el.append(document.createTextNode(msg));
  $('log').prepend(el);
  while ($('log').children.length > 40) $('log').lastChild.remove();
}
function setStatus(t, mode) {
  $('status').textContent = t;
  $('statusDot').className = 'dot ' + (mode || 'idle');
}
let toastTimer = null;
function toast(msg) {
  const el = $('toast'); el.textContent = msg; el.classList.add('show');
  clearTimeout(toastTimer); toastTimer = setTimeout(() => el.classList.remove('show'), 2200);
}

async function saveFlow() {
  const f = flowJson();
  if (!f.trigger.path.startsWith('/')) { log('path must start with /', 'err'); toast('Path must start with /'); return; }
  if (!blocks.length) { toast('Add at least one block'); return; }
  setStatus('Deploying…', 'busy');
  try {
    const r = await fetch('/api/flows', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(f) });
    const t = await r.text();
    if (!r.ok) { log('deploy failed: ' + t, 'err'); setStatus('Deploy failed', 'err'); return; }
    log(`deployed ${f.trigger.method} ${f.trigger.path}`, 'ok');
    setStatus(`Live: ${f.trigger.method} ${f.trigger.path}`, 'ok');
    toast('Deployed ✓'); loadFlows();
  } catch (e) { log('deploy error: ' + e, 'err'); setStatus('Deploy error', 'err'); }
}

async function testFlow() {
  const raw = $('flowPath').value.trim() || '/';
  const p = raw.replace(/:[A-Za-z0-9_]+/g, 'demo').split('?')[0] || '/';
  const pane = $('testResult');
  switchTab('test');
  setStatus('GET ' + p + ' …', 'busy'); pane.className = 'test-result muted'; pane.textContent = 'GET ' + p + ' …';
  try {
    const r = await fetch(p);
    const t = await r.text();
    pane.className = 'test-result ' + (r.ok ? 'ok' : 'err');
    pane.textContent = `${r.status} ${p}\n\n${t.slice(0, 1200)}`;
    log(`${r.status} ${p} → ${t.slice(0, 120)}`, r.ok ? 'ok' : 'err');
    setStatus(`${r.status} from ${p}`, r.ok ? 'ok' : 'err');
  } catch (e) { pane.className = 'test-result err'; pane.textContent = 'request failed: ' + e; }
}

async function loadFlows() {
  try {
    const r = await fetch('/api/flows');
    if (!r.ok) { $('flowList').innerHTML = '<i class="muted">no flows yet</i>'; return; }
    const arr = await r.json();
    if (!Array.isArray(arr) || !arr.length) { $('flowList').innerHTML = '<i class="muted">no flows yet</i>'; return; }
    $('flowList').innerHTML = '';
    arr.forEach((f) => {
      const b = document.createElement('button');
      const label = `${f.trigger?.method || f.method || '?'} ${f.trigger?.path || f.path || '?'}  (${f.id})`;
      b.textContent = label;
      if (($('flowId').value || '') === f.id) b.classList.add('active');
      b.onclick = () => {
        $('flowId').value = f.id || 'flow1';
        $('flowMethod').value = (f.trigger?.method || f.method || 'GET').toUpperCase();
        $('flowPath').value = f.trigger?.path || f.path || '/';
        blocks = (f.blocks || []).map((x) => ({ uid: uidSeq++, type: x.type || 'log', props: stripType(x) }));
        selected = null; saveDraft(); render();
        setStatus('Loaded ' + label, 'ok');
      };
      $('flowList').appendChild(b);
    });
  } catch { $('flowList').innerHTML = '<i class="muted">offline</i>'; }
}
function stripType(o) { const c = { ...o }; delete c.type; Object.keys(c).forEach((k) => c[k] = String(c[k])); return c; }

function switchTab(name) {
  activeTab = name;
  document.querySelectorAll('.tab').forEach((t) => t.classList.toggle('active', t.dataset.tab === name));
  $('cppPrev').classList.toggle('hidden', name !== 'cpp');
  $('jsonPrev').classList.toggle('hidden', name !== 'json');
  $('testPane').classList.toggle('hidden', name !== 'test');
}
function saveDraft() {
  try { localStorage.setItem('nomos-draft', JSON.stringify({ id: $('flowId').value, method: $('flowMethod').value, path: $('flowPath').value, blocks: blocks.map((b) => ({ type: b.type, props: b.props })) })); } catch { }
}
function loadDraft() {
  try {
    const d = JSON.parse(localStorage.getItem('nomos-draft') || 'null');
    if (!d) return false;
    if (d.id) $('flowId').value = d.id;
    if (d.method) $('flowMethod').value = d.method;
    if (d.path) $('flowPath').value = d.path;
    if (Array.isArray(d.blocks) && d.blocks.length) blocks = d.blocks.map((x) => ({ uid: uidSeq++, type: x.type, props: x.props || {} }));
    return blocks.length > 0;
  } catch { return false; }
}

// palette: click + drag
document.querySelectorAll('.pal-item').forEach((el) => {
  el.addEventListener('dragstart', (e) => e.dataTransfer.setData('text/nomos-type', el.dataset.type));
  el.addEventListener('click', () => { addBlock(el.dataset.type); toast(el.dataset.type + ' added'); });
});
blocksEl().addEventListener('dragover', (e) => e.preventDefault());
blocksEl().addEventListener('drop', (e) => {
  e.preventDefault();
  const t = e.dataTransfer.getData('text/nomos-type');
  if (t) addBlock(t);
});
document.querySelectorAll('.tab').forEach((t) => t.onclick = () => switchTab(t.dataset.tab));
$('btnCopy').onclick = async () => {
  const txt = activeTab === 'cpp' ? $('cppPrev').textContent : activeTab === 'json' ? $('jsonPrev').textContent : $('testResult').textContent;
  try { await navigator.clipboard.writeText(txt); toast('Copied ✓'); } catch { toast('Copy blocked by browser'); }
};
['flowId', 'flowMethod', 'flowPath'].forEach((id) => $(id).addEventListener('input', () => { saveDraft(); renderPreviews(); }));
$('btnSave').onclick = saveFlow;
$('btnTest').onclick = testFlow;
$('btnRefresh').onclick = loadFlows;
$('btnSeed').onclick = () => addBlock('respond');
$('btnClear').onclick = () => { if (!blocks.length || confirm('Remove all blocks?')) { blocks = []; selected = null; saveDraft(); render(); } };
document.addEventListener('keydown', (e) => {
  if ((e.key === 'Delete' || e.key === 'Backspace') && !isEditing() && selected) {
    blocks = blocks.filter((x) => x.uid !== selected); selected = null; saveDraft(); render();
  }
});

if (!loadDraft()) {
  blocks = [
    { uid: uidSeq++, type: 'log', props: { message: '[{{method}}] {{path}}' } },
    { uid: uidSeq++, type: 'respond', props: { status: '200', body: 'Hello {{params.name}}! Built without typing C++.' } },
  ];
}
render();
loadFlows();
