// MAGNETIC GUI test (Playwright + Chromium). Loads ui/index.html the way the plugin does (with a stand-in for the
// JUCE WebView bridge that records every message the GUI sends), then:
//  - moves every knob and switches every toggle, checking each sends exactly its own parameter to the engine;
//  - clicks every other button and checks it has an effect;
//  - tests START/STOP, tempo typing, DAW tempo lock, the SEQ window, panel dragging;
//  - checks layout (no overlapping or clipped controls, readable labels) at several window sizes, with screenshots;
//  - checks the browser prototype (Web Audio) loads without errors.
// Writes gui-messages.json (replayed by magnetic_plugin_tests) and a markdown report.
//   node tests/gui/gui_test.js <out-dir> [index.ascii.html written by magnetic_plugin_tests]
const fs = require('fs'), path = require('path'), http = require('http');
const { chromium } = require('playwright');

const ROOT = path.join(__dirname, '..', '..', 'ui');
const OUT = path.resolve(process.argv[2] || 'gui-test-out');
const ASCII = process.argv[3] ? path.resolve(process.argv[3]) : '';
fs.mkdirSync(OUT, { recursive: true });
const STATE = JSON.parse(fs.readFileSync(path.join(ROOT, 'default_state.json'), 'utf8'));
const TYPES = { '.html': 'text/html', '.css': 'text/css', '.png': 'image/png', '.jpg': 'image/jpeg', '.woff2': 'font/woff2', '.json': 'application/json' };

const rows = []; let pass = 0, fail = 0;
function check(ok, area, name, detail = '') {
  ok ? pass++ : fail++;
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${area.padEnd(10)} ${name}${detail ? '  -- ' + detail : ''}`);
  rows.push(`| ${area} | ${name} | ${String(detail).replace(/\|/g, '/')} | ${ok ? 'PASS' : '**FAIL**'} |`);
}

// the JUCE bridge as the plugin's WebBrowserComponent provides it
const MOCK = state => `
  window.__sent = []; window.__listeners = [];
  window.__JUCE__ = { initialisationData: { magnetic: [ { state: ${JSON.stringify(state)}, store: {}, version: 'test' } ] },
    backend: { emitEvent: (n, o) => window.__sent.push(JSON.parse(JSON.stringify(o))), addEventListener: (n, f) => window.__listeners.push(f) } };
  window.__toUi = m => window.__listeners.forEach(f => f(m));`;

(async () => {
  const server = http.createServer((req, res) => {
    let u = decodeURIComponent(req.url.split('?')[0]).replace(/^\/$/, '/index.html'), type;
    // /cp1252/... serves a page decoded as windows-1252, as WebKitGTK does with the plugin's pages on Linux
    if (u.startsWith('/cp1252/')) { u = u.slice(7); type = 'text/html; charset=windows-1252'; }
    const f = u === '/index.ascii.html' && ASCII ? ASCII : path.join(ROOT, u);
    if (!(f === ASCII || f.startsWith(ROOT)) || !fs.existsSync(f)) { res.writeHead(404); res.end(); return; }
    res.writeHead(200, { 'content-type': type || TYPES[path.extname(f)] || 'application/octet-stream' }); fs.createReadStream(f).pipe(res);
  }).listen(0);
  const URL = `http://127.0.0.1:${server.address().port}/index.html`;
  const browser = await chromium.launch();
  const errors = [];
  const open = async (w, h, host = true) => {
    const p = await browser.newPage({ viewport: { width: w, height: h }, deviceScaleFactor: 1 });
    p.on('pageerror', e => errors.push(e.message));
    p.on('console', m => { if (m.type() === 'error') errors.push(m.text()); });
    if (host) await p.addInitScript(MOCK(STATE));
    await p.goto(URL); await p.waitForTimeout(500);
    return p;
  };
  const sent = p => p.evaluate(() => window.__sent.splice(0));
  const params = msgs => msgs.filter(m => m.t === 'p');

  //== plugin mode: every control =====================================================================
  const p = await open(1920, 1000);
  await sent(p);
  const log = { params: [], viaState: [] };
  check((await p.$$('.kn')).length > 0, 'setup', 'GUI loaded in plugin mode (JUCE bridge present)', `${(await p.$$('.kn')).length} knobs on the main panel`);

  async function moveKnob(el) {
    await el.focus();
    await p.keyboard.press('ArrowUp'); await p.waitForTimeout(5);
    let m = params(await sent(p));
    if (!m.length) { await p.keyboard.press('ArrowDown'); await p.waitForTimeout(5); m = params(await sent(p)); }
    return m;
  }
  async function knobsIn(scope, label, filter = () => true) {
    const res = { ok: 0, bad: [] };
    for (const el of await p.$$(scope + ' [data-k]')) {
      const k = await el.getAttribute('data-k');
      if (!filter(k) || !(await el.isVisible())) continue;
      const m = await moveKnob(el);
      const name = await p.evaluate(k => { try { return ctxName(k) + ' · ' + lab(k); } catch (e) { return k; } }, k);
      const how = (await el.getAttribute('class')).includes('num') ? 'tempo display: drag, wheel, or double-click and type' : 'knob: drag, wheel, arrow keys';
      if (m.length === 1 && Number.isFinite(m[0].v)) { res.ok++; log.params.push({ id: m[0].id, v: m[0].v, k, name, how }); }
      else res.bad.push(`${k}:${m.length}`);
    }
    check(res.bad.length === 0 && res.ok > 0, 'controls', `${label}: every control sends exactly one parameter change`, `${res.ok} controls` + (res.bad.length ? ', bad: ' + res.bad.join(' ') : ''));
  }
  await knobsIn('#mid', 'main panel knobs and tempo');
  // SYNTH engines: knobs show the selected engine's own parameters
  for (let e = 0; e < 6; e++) {
    await p.click(`[data-eng="${e}"]`); await p.waitForTimeout(150);
    const st = (await sent(p)).filter(m => m.t === 'state').pop();
    check(st && st.s.ch[5].eng === e, 'controls', `SYNTH engine button ${e + 1} selects engine ${e + 1} (sent with the state)`, st ? `eng=${st.s.ch[5].eng}` : 'no state');
    if (st) log.viaState.push({ id: 'c5_eng', v: e, s: st.s, name: 'SYNTH · ENGINE', how: '6 engine buttons (EM BASS … EXPERIM.)' });
    await knobsIn('[data-ch="5"] .kgrid', `SYNTH engine ${e + 1} knobs`);
  }
  // toggles (mute, solo, limiter, fx on)
  {
    let ok = 0; const bad = [];
    for (const el of await p.$$('#mid [data-t]')) {
      if (!(await el.isVisible())) continue;
      const t = await el.getAttribute('data-t');
      await el.click(); await p.waitForTimeout(5);
      const m1 = params(await sent(p));
      await el.click(); await p.waitForTimeout(5);
      const m2 = params(await sent(p));
      const name = await el.evaluate((e, t) => { try { return ctxName(t) + ' · ' + (lab(t) || e.textContent.trim()); } catch (x) { return t; } }, t);
      const how = 'button: click toggles (lit = on)';
      if (m1.length === 1 && m2.length === 1 && m1[0].id === m2[0].id && m1[0].v !== m2[0].v) { ok++; log.params.push({ id: m1[0].id, v: m1[0].v, k: t, name, how }, { id: m2[0].id, v: m2[0].v, k: t, name, how }); }
      else bad.push(t);
    }
    check(bad.length === 0, 'controls', 'switches (M, S, LIMITER, effect ON) toggle their parameter on and off', `${ok} switches` + (bad.length ? ', bad: ' + bad : ''));
  }
  // FX window
  await p.click('#fxb'); await p.waitForTimeout(100);
  check(await p.isVisible('#fxw'), 'panels', 'FX button opens the effects window');
  await knobsIn('#fxw', 'effects window knobs');
  {
    let ok = 0; const bad = [];
    for (const el of await p.$$('#fxw [data-t]')) {
      const t = await el.getAttribute('data-t');
      await el.click(); await p.waitForTimeout(5); const a = params(await sent(p));
      await el.click(); await p.waitForTimeout(5); const b = params(await sent(p));
      const name = await el.evaluate((e, t) => { try { return ctxName(t) + ' · ' + (lab(t) || e.textContent.trim()); } catch (x) { return t; } }, t);
      const how = 'button: click toggles (lit = on)';
      if (a.length === 1 && b.length === 1 && a[0].v !== b[0].v) { ok++; log.params.push({ id: a[0].id, v: a[0].v, k: t, name, how }, { id: b[0].id, v: b[0].v, k: t, name, how }); } else bad.push(t);
    }
    check(bad.length === 0 && ok > 0, 'controls', 'effects window switches (ON, SYNC TO BPM, PING-PONG)', `${ok} switches` + (bad.length ? ', bad: ' + bad : ''));
  }
  for (const [mode, want] of [['chain', 'chain'], ['par', 'par']]) {
    await p.click(`[data-route="${mode}"]`); await p.waitForTimeout(150);
    const st = (await sent(p)).filter(m => m.t === 'state').pop();
    check(st && st.s.route.mode === want, 'controls', `ROUTING ${mode === 'par' ? 'PARALLEL' : 'CHAIN'} reaches the engine (state)`, st ? st.s.route.mode : 'no state');
    if (st) log.viaState.push({ id: 'route_chain', v: want === 'chain' ? 1 : 0, s: st.s, name: 'EFFECTS · ROUTING', how: 'PARALLEL / CHAIN buttons' });
  }
  {
    await p.click('[data-fxp="rev:1"]'); await p.waitForTimeout(150);
    const st = (await sent(p)).filter(m => m.t === 'state').pop();
    check(st && st.s.fx.rev.pre === 1 && Math.abs(st.s.fx.rev.decay - 4.2) < 1e-9, 'controls', 'effect preset button (Large Hall) loads its settings into the engine', st ? `decay ${st.s.fx.rev.decay}` : '');
  }
  await p.click('#fxc'); await p.waitForTimeout(50);
  check(!(await p.isVisible('#fxw')), 'panels', 'CLOSE closes the effects window');

  //== transport and tempo ==============================================================================
  await sent(p);
  await p.click('#play'); await p.waitForTimeout(20);
  let tr = (await sent(p)).filter(m => m.t === 'transport');
  check(tr.length === 1 && tr[0].play === 1, 'transport', 'START sends play to the engine', JSON.stringify(tr));
  await p.evaluate(() => window.__toUi({ t: 'st', playing: 1, tick: 4, bpm: 124, host: 0, ht: 0, fl: 1, sc: [], pk: [0, 0, 0, 0, 0, 0], mL: 0, mR: 0 }));
  await p.waitForTimeout(50);
  check(await p.$eval('#play', e => e.classList.contains('on')), 'transport', 'START lights up while the engine reports playing');
  await p.click('#stop'); await p.waitForTimeout(20);
  tr = (await sent(p)).filter(m => m.t === 'transport');
  check(tr.length === 1 && tr[0].play === 0, 'transport', 'STOP sends stop to the engine', JSON.stringify(tr));
  await p.evaluate(() => window.__toUi({ t: 'st', playing: 0, tick: -1, bpm: 124, host: 0, ht: 0, fl: 0, sc: [], pk: [0, 0, 0, 0, 0, 0], mL: 0, mR: 0 }));
  await p.waitForTimeout(50);
  check(!(await p.$eval('#play', e => e.classList.contains('on'))), 'transport', 'START light goes off when stopped');
  await p.focus('#lk'); await p.keyboard.press('Space'); await p.waitForTimeout(20);
  tr = (await sent(p)).filter(m => m.t === 'transport');
  check(tr.length === 1 && tr[0].play === 1, 'transport', 'space bar starts playback', JSON.stringify(tr));

  const num = '.num[data-k="m.bpm"]';
  async function typeTempo(text, key = 'Enter') {
    await p.dblclick(num); await p.waitForTimeout(30);
    const inp = await p.$(num + ' input');
    if (!inp) return { input: false };
    await inp.fill(text); await p.keyboard.press(key); await p.waitForTimeout(30);
    return { input: true, still: !!(await p.$(num + ' input')), bad: await p.$eval(num, e => !!e.querySelector('input.bad')),
      shown: await p.$eval(num + ' .v', e => e.textContent), lcd: await p.$eval('#lk', e => e.textContent), msgs: params(await sent(p)) };
  }
  await sent(p);
  let r = await typeTempo('133');
  check(r.input && !r.still && r.shown === '133' && r.msgs.length === 1 && r.msgs[0].id === 'm_bpm' && r.msgs[0].v === 133, 'tempo',
    'double-click the tempo, type 133, Enter: display and engine get 133 BPM', `shown ${r.shown}, sent ${JSON.stringify(r.msgs)}`);
  r = await typeTempo('97.6');
  check(r.shown === '98' && r.msgs.length === 1 && r.msgs[0].v === 98, 'tempo', 'decimal input is rounded to whole BPM (97.6 -> 98)', `shown ${r.shown}`);
  r = await typeTempo('999');
  check(r.shown === '240' && r.msgs[0] && r.msgs[0].v === 240 && /LIMITED/.test(r.lcd), 'tempo', 'out of range (999) is limited to 240 BPM and the display says so', `shown ${r.shown}, LCD "${r.lcd}"`);
  r = await typeTempo('12');
  check(r.shown === '40' && r.msgs[0] && r.msgs[0].v === 40, 'tempo', 'below range (12) is limited to 40 BPM', `shown ${r.shown}`);
  r = await typeTempo('abc');
  check(r.still && r.bad && r.msgs.length === 0 && /NOT A NUMBER/.test(r.lcd), 'tempo', 'text that is not a number is refused (field stays open, marked red)', `LCD "${r.lcd}"`);
  await p.keyboard.press('Escape'); await p.waitForTimeout(30);
  check(!(await p.$(num + ' input')) && (await p.$eval(num + ' .v', e => e.textContent)) === '40', 'tempo', 'Esc cancels editing and keeps the tempo');
  r = await typeTempo('120', 'Escape');
  check(r.shown === '40' && r.msgs.length === 0, 'tempo', 'typing then Esc changes nothing', `shown ${r.shown}`);
  await p.focus(num); await p.keyboard.press('Enter'); await p.waitForTimeout(30);
  check(!!(await p.$(num + ' input')), 'tempo', 'Enter on the focused tempo display opens the field (keyboard access)');
  await p.keyboard.press('Escape');
  await p.evaluate(() => window.__toUi({ t: 'st', playing: 1, tick: 0, bpm: 101.5, host: 1, ht: 1, fl: 0, sc: [], pk: [0, 0, 0, 0, 0, 0], mL: 0, mR: 0 }));
  await p.waitForTimeout(60);
  const dawShown = await p.$eval(num, e => e.querySelector('.v').textContent + ' ' + e.querySelector('.u').textContent);
  await p.dblclick(num); await p.waitForTimeout(30);
  check(dawShown === '101.5 DAW' && !(await p.$(num + ' input')) && /FOLLOWS THE DAW/.test(await p.$eval('#lk', e => e.textContent)), 'tempo',
    'DAW sync: display shows the DAW tempo, editing is locked with an explanation', dawShown);
  await p.evaluate(() => window.__toUi({ t: 'st', playing: 0, tick: -1, bpm: 40, host: 0, ht: 0, fl: 0, sc: [], pk: [0, 0, 0, 0, 0, 0], mL: 0, mR: 0 }));
  await p.waitForTimeout(60);
  check((await p.$eval(num, e => e.querySelector('.u').textContent)) === 'BPM', 'tempo', 'without DAW tempo the display returns to the own tempo');
  await p.evaluate(async () => { for (let i = 0; i < 4; i++) { document.getElementById('tap').click(); await new Promise(r => setTimeout(r, 500)); } });
  const tap = params(await sent(p)).filter(m => m.id === 'm_bpm').pop();
  check(tap && Math.abs(tap.v - 120) <= 5, 'tempo', 'TAP sets the tempo from the tap interval (4 taps 500 ms apart = 120 BPM)', tap ? tap.v + ' BPM' : 'none');

  //== sequencer window ================================================================================
  check(!(await p.isVisible('#sqw')), 'seq', 'sequencer is hidden by default');
  await p.click('#seqb'); await p.waitForTimeout(100);
  check(await p.isVisible('#sqw') && await p.$eval('#seqb', e => e.classList.contains('on')), 'seq', 'SEQ opens the sequencer window and lights up');
  const box1 = await p.$eval('#sqw', e => e.getBoundingClientRect().height);
  check(box1 < 340, 'seq', 'sequencer window is compact', `${Math.round(box1)} px of 1000`);
  await sent(p);
  const cell = '#cl2 .cell[data-j="1"]';
  const was = await p.$eval(cell, e => e.classList.contains('on'));
  await p.click(cell); await p.waitForTimeout(160);
  let st = (await sent(p)).filter(m => m.t === 'state').pop();
  check(st && st.s.seq[2].st[1].on === (was ? 0 : 1), 'seq', 'clicking a step changes the pattern the engine plays', st ? `HI-HAT step 2 on=${st.s.seq[2].st[1].on}` : 'no state');
  for (const m of ['vel', 'pitch', 'gate', 'step']) { await p.click(`[data-mode="${m}"]`); }
  await p.click('[data-steps="32"]'); await p.waitForTimeout(160);
  st = (await sent(p)).filter(m => m.t === 'state').pop();
  check(st && st.s.steps === 32 && (await p.$$('#cl0 .cell')).length === 32, 'seq', 'STEPS 32 extends the pattern', st ? `steps ${st.s.steps}` : '');
  await p.click('[data-steps="16"]');
  await p.click('#sqc'); await p.waitForTimeout(60);
  check(!(await p.isVisible('#sqw')) && !(await p.$eval('#seqb', e => e.classList.contains('on'))), 'seq', 'CLOSE hides the sequencer window');
  await p.click('#seqb'); await p.waitForTimeout(60);
  check(await p.$eval(cell, e => e.classList.contains('on')) === !was, 'seq', 'pattern is kept while the window is closed');
  {
    const h = await p.$('#sqw .flh h2'); const b = await h.boundingBox();
    await p.mouse.move(b.x + b.width / 2, b.y + b.height / 2); await p.mouse.down(); await p.mouse.move(b.x + b.width / 2, b.y + b.height / 2 - 200, { steps: 5 }); await p.mouse.up();
    const b2 = await h.boundingBox();
    check(Math.abs((b.y - b2.y) - 200) < 3, 'seq', 'sequencer window can be dragged by its title bar', `moved ${Math.round(b.y - b2.y)} px`);
  }
  await p.click('#seqb'); await p.waitForTimeout(50);
  check(!(await p.isVisible('#sqw')), 'seq', 'SEQ button closes it again');

  //== every remaining button does something =========================================================
  {
    await p.click('#seqb'); await p.click('#fxb'); await p.waitForTimeout(80);
    const ids = await p.$$eval('#rack button', bs => bs.filter(b => b.offsetParent).map((b, i) => { b.dataset.qa = 'b' + i; return 'b' + i; }));
    const silent = [];
    for (const id of ids) {
      const sel = `[data-qa="${id}"]`;
      if (!(await p.isVisible(sel))) continue;
      const desc = await p.$eval(sel, b => (b.id || Object.keys(b.dataset).filter(k => k !== 'qa').map(k => k + '=' + b.dataset[k]).join(',')) + ' "' + b.textContent.trim() + '"');
      const before = await p.evaluate(() => { window.__mut = 0; if (!window.__mo) { window.__mo = new MutationObserver(r => window.__mut += r.length); window.__mo.observe(document.getElementById('rack'), { subtree: true, childList: true, attributes: true, characterData: true }); } return document.getElementById('lk').textContent; });
      await sent(p);
      await p.click(sel, { timeout: 2000 }).catch(() => {});
      await p.waitForTimeout(160);
      const msgs = await sent(p), mut = await p.evaluate(() => window.__mut);
      if (!msgs.length && !mut) silent.push(desc);
      // undo side effects that would hide the rest: close dialogs, reopen panels
      await p.evaluate(() => { document.getElementById('dlg').hidden = true; });
      if (await p.isHidden('#sqw')) await p.click('#seqb');
      if (await p.isHidden('#fxw')) await p.click('#fxb');
      await p.keyboard.press('Escape');
    }
    check(silent.length === 0, 'controls', 'every visible button has an effect (engine message or visible change)', `${ids.length} buttons` + (silent.length ? '; no effect: ' + silent.join('; ') : ''));
  }

  //== layout at several window sizes ================================================================
  const sizes = [[1920, 1000], [1600, 834], [1366, 768], [1280, 720], [960, 500], [2560, 1440]];
  for (const [w, h] of sizes) {
    const q = await open(w, h);
    for (const view of ['main', 'panels']) {
      if (view === 'panels') { await q.click('#seqb'); await q.click('#fxb'); await q.waitForTimeout(80); }
      const res = await q.evaluate(() => {
        const vis = e => { const r = e.getBoundingClientRect(); const cs = getComputedStyle(e); return r.width > 0 && r.height > 0 && cs.visibility !== 'hidden' && e.offsetParent; };
        const groups = new Map();
        const ctrls = [...document.querySelectorAll('#rack .kn, #rack button, #rack .num, #rack .cell, #rack canvas.sc, #rack .mt')].filter(vis);
        const issues = [];
        for (const e of ctrls) {
          const box = e.closest('.fl, .st, .ms, .hd, .dbox'); if (!box) continue;
          if (!e.closest('.fl') && document.querySelector('.fl:not([hidden])')) { const f = [...document.querySelectorAll('.fl:not([hidden])')].some(f => { const a = f.getBoundingClientRect(), b = e.getBoundingClientRect(); return b.left < a.right && b.right > a.left && b.top < a.bottom && b.bottom > a.top; }); if (f) continue; }
          const g = groups.get(box) || []; g.push(e); groups.set(box, g);
          const r = e.getBoundingClientRect(), c = box.getBoundingClientRect();
          if (r.left < c.left - .5 || r.right > c.right + .5 || r.top < c.top - .5 || r.bottom > c.bottom + .5) issues.push('clipped: ' + (e.dataset.k || e.id || e.textContent.trim()));
        }
        for (const g of groups.values()) for (let i = 0; i < g.length; i++) for (let j = i + 1; j < g.length; j++) {
          if (g[i].contains(g[j]) || g[j].contains(g[i])) continue;
          const a = g[i].getBoundingClientRect(), b = g[j].getBoundingClientRect();
          const ox = Math.min(a.right, b.right) - Math.max(a.left, b.left), oy = Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top);
          if (ox > 1 && oy > 1) issues.push('overlap: ' + [g[i], g[j]].map(e => e.dataset.k || e.id || e.dataset.j || e.textContent.trim()).join(' / '));
        }
        const texts = [...document.querySelectorAll('#rack .kn span, #rack .b, #rack .lb, #rack .sec span, #rack .sh b, #rack .lh b, #rack .desc')].filter(vis);
        for (const e of texts) if (e.scrollWidth > e.clientWidth + 1 || e.scrollHeight > e.clientHeight + 2) issues.push('text cut: ' + e.textContent.trim().slice(0, 30));
        const rack = document.getElementById('rack').getBoundingClientRect();
        const fits = rack.right <= innerWidth + .5 && rack.bottom <= innerHeight + .5 && rack.left >= -.5 && rack.top >= -.5;
        const minLabel = Math.min(...[...document.querySelectorAll('#rack .kn span')].filter(vis).map(e => e.getBoundingClientRect().height));
        return { issues, fits, scale: rack.width / 1920, n: ctrls.length, minLabel };
      });
      check(res.issues.length === 0 && res.fits, 'layout', `${w}×${h} ${view === 'main' ? 'main view' : 'SEQ + FX open'}: no overlapping, clipped or cut-off controls; fits the window`,
        `${res.n} controls, scale ${res.scale.toFixed(2)}` + (res.issues.length ? '; ' + res.issues.slice(0, 6).join('; ') + (res.issues.length > 6 ? ` (+${res.issues.length - 6})` : '') : ''));
      await q.screenshot({ path: path.join(OUT, `gui-${w}x${h}-${view}.png`) });
    }
    await q.close();
  }
  {   // a 2x screenshot set for the documentation
    const q = await browser.newPage({ viewport: { width: 1920, height: 1000 }, deviceScaleFactor: 2 });
    await q.addInitScript(MOCK(STATE)); await q.goto(URL); await q.waitForTimeout(500);
    await q.screenshot({ path: path.join(OUT, 'gui-main@2x.png') });
    await q.click('#seqb'); await q.waitForTimeout(80); await q.screenshot({ path: path.join(OUT, 'gui-seq@2x.png') });
    await q.click('#seqb'); await q.click('#fxb'); await q.waitForTimeout(80); await q.screenshot({ path: path.join(OUT, 'gui-fx@2x.png') });
    await q.close();
  }

  //== no leftover development text ===================================================================
  {
    const txt = await p.evaluate(() => document.getElementById('rack').innerText);
    const bad = txt.split('\n').filter(l => /\b(debug|todo|fixme|lorem|placeholder|test|undefined|NaN|null)\b/i.test(l));
    check(bad.length === 0, 'cleanup', 'no debug, placeholder or broken text anywhere on the panel (main, SEQ, FX)', bad.length ? bad.slice(0, 5).join(' / ') : `${txt.split('\n').length} text lines checked`);
  }
  await p.close();

  //== browser prototype (Web Audio) =================================================================
  {
    const errsBefore = errors.length;
    const q = await open(1600, 834, false);
    await q.click('#play'); await q.waitForTimeout(400);
    const playing = await q.$eval('#play', e => e.classList.contains('on'));
    await q.click('#stop');
    check(playing && errors.length === errsBefore, 'prototype', 'browser version (Web Audio) starts and stops without errors');
    await q.close();
  }
  //== the page exactly as the plugin serves it ======================================================
  if (ASCII) {
    const textOf = async (url) => {
      const q = await browser.newPage({ viewport: { width: 1920, height: 1000 } });
      q.on('pageerror', e => errors.push(e.message)); await q.addInitScript(MOCK(STATE)); await q.goto(url); await q.waitForTimeout(400);
      await q.click('#seqb'); await q.click('#fxb'); await q.waitForTimeout(80);
      const t = await q.evaluate(() => document.getElementById('rack').innerText + [...document.querySelectorAll('[title]')].map(e => e.title).join('|'));
      await q.close(); return t;
    };
    const ref = await textOf(URL), raw = await textOf(URL.replace('/index.html', '/cp1252/index.html')), asc = await textOf(URL.replace('/index.html', '/cp1252/index.ascii.html'));
    check(raw !== ref, 'encoding', 'test is meaningful: the original page read as windows-1252 shows broken characters', raw === ref ? 'no difference' : (raw.match(/Â·|â\S\S/) || ['changed'])[0]);
    check(asc === ref, 'encoding', 'page as the plugin serves it (ASCII-escaped) shows exactly the original text even when read as windows-1252',
      asc === ref ? `${ref.length} characters identical` : 'differs');
  }
  check(errors.length === 0, 'setup', 'no JavaScript errors in any test', errors.slice(0, 3).join(' / '));

  fs.writeFileSync(path.join(OUT, 'gui-messages.json'), JSON.stringify(log));
  const md = `# MAGNETIC GUI tests\n\n${pass} passed, ${fail} failed (Playwright ${require('playwright/package.json').version}, Chromium ${browser.version()}, ${new Date().toISOString()})\n\n| Area | Test | Measured | Result |\n|---|---|---|---|\n${rows.join('\n')}\n`;
  fs.writeFileSync(path.join(OUT, 'gui-test-report.md'), md);
  console.log(`\nMAGNETIC GUI tests: ${pass} passed, ${fail} failed`);
  await browser.close(); server.close();
  process.exit(fail ? 1 : 0);
})().catch(e => { console.error(e); process.exit(2); });
