'use strict';
const button = document.getElementById('recheck');
const summary = document.getElementById('summary');
const base = 'https://updates.tezzcorp.com/tezzos/v1/';
const channels = ['stable', 'beta', 'developer', 'canary'];
async function request(url, signal, type) {
  const r = await fetch(url, {signal, credentials:'omit', cache:'no-store', redirect:'error'});
  if (!r.ok || (r.headers.get('Content-Type') || '').split(';')[0] !== type)
    throw new Error('Unexpected response');
  return type === 'text/html' ? r.text() : r.json();
}
async function website(signal) {
  const html = await request('https://os.tezzcorp.com/', signal, 'text/html');
  return html.includes('name="tezzos-site" content="overview"');
}
async function feed(signal) {
  const index = await request(base + 'index.json', signal, 'application/json');
  if (index.schema !== 1 || index.product !== 'tezzos') return false;
  const checks = await Promise.all(channels.map(async channel => {
    const path = 'latest/' + channel + '.json';
    if (index.channels?.[channel] !== path) return false;
    const item = await request(base + path, signal, 'application/json');
    return item.schema === 1 && item.product === 'tezzos' && item.channel === channel &&
      item.architecture === 'x86_64' && typeof item.install_enabled === 'boolean' && 'release' in item;
  }));
  return checks.every(Boolean);
}
async function check(id, fn) {
  const tag = document.getElementById(id);
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), 10000);
  tag.dataset.state = 'pending';
  tag.textContent = 'Checking…';
  let ok = false;
  try { ok = await fn(controller.signal); }
  catch { ok = false; }
  finally { clearTimeout(timer); }
  tag.dataset.state = ok ? 'ok' : 'error';
  tag.textContent = ok ? 'Reachable' : 'Check failed';
  return ok;
}
async function refresh() {
  button.disabled = true;
  summary.textContent = 'Checking public services…';
  const results = await Promise.all([check('website', website), check('feed', feed)]);
  summary.textContent = results.filter(Boolean).length + ' of 2 checks passed at ' +
    new Date().toLocaleString() + ' (local time).';
  button.disabled = false;
}
button.hidden = false;
button.addEventListener('click', refresh);
refresh();
