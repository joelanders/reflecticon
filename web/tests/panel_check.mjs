// node web/tests/panel_check.mjs [ID ...]: page/panel.mjs drawn in Node over a small DOM stand-in, no browser and
// no ROMs (a layout is static in the machine module). Fails when panel.mjs and core/panel.hpp have drifted apart:
//   - kit_web.cpp's export of panel.hpp's kinds and styles (layout.enums) lists one panel.mjs does not draw, or
//     panel.mjs names one the export lacks (panel.mjs's DRAWN);
//   - an element's kind or style is not one the export names for it;
//   - drawing gives an attribute that is not a number where one is due (NaN, undefined);
//   - style.css has no rule for a key style.
// Drawn: every machine module built in page/machines (the stub with `web/build.sh stub`; CI builds them all), or
// those named, and a layout made here with one element of every kind in every style the export names. Also run by
// node_check.mjs.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const page = path.join(here, '..', 'page');

// ---- the DOM, as much as panel.mjs uses; attribute values are checked as they are set ----
let bad = [];
const check = (what, v) => {
  if (typeof v === 'number' ? !Number.isFinite(v) : /NaN|undefined|Infinity|\[object/.test(String(v))) bad.push(`${what}=${v}`);
};
class Node {
  constructor(tag) {
    this.tagName = tag;
    this.attrs = {};
    this.children = [];
    this.parentNode = null;
    this.textContent = '';
    const classes = new Set();
    this.classList = {
      add: (c) => classes.add(c), remove: (c) => classes.delete(c), contains: (c) => classes.has(c),
      toggle: (c, on = !classes.has(c)) => (on ? classes.add(c) : classes.delete(c), on),
    };
    this.style = { setProperty: (k, v) => check(`${tag} style ${k}`, v) };
  }
  setAttribute(k, v) { check(`${this.tagName} ${k}`, v); this.attrs[k] = String(v); }
  getAttribute(k) { return this.attrs[k] ?? null; }
  append(...c) { for (const n of c) { n.parentNode = this; this.children.push(n); } }
  prepend(...c) { for (const n of c) n.parentNode = this; this.children.unshift(...c); }
  remove() { if (this.parentNode) this.parentNode.children = this.parentNode.children.filter((n) => n !== this); this.parentNode = null; }
  get isConnected() { return false; }
  closest() { return null; }
  querySelector(sel) {   // '#id' only
    for (const c of this.children) {
      if (sel === '#' + c.attrs.id) return c;
      const f = c.querySelector(sel);
      if (f) return f;
    }
    return null;
  }
  count() { return this.children.reduce((n, c) => n + 1 + c.count(), 0); }
  addEventListener() {}
  removeEventListener() {}
  setPointerCapture() {}
}
globalThis.document ??= {
  body: new Node('body'),
  createElementNS: (ns, tag) => new Node(tag),
  createElement: (tag) => Object.assign(new Node(tag), { getContext: () => null }),   // no canvas: legends keep their box
  getElementById(id) { return this.body.querySelector('#' + id); },
};
globalThis.addEventListener ??= () => {};
globalThis.removeEventListener ??= () => {};

const { Panel, panelDefs, driftFrom, DRAWN } = await import('../page/panel.mjs');
const css = fs.readFileSync(path.join(page, 'style.css'), 'utf8');

// draws one layout and lights it; returns the problems found
function drawn(name, layout, params) {
  bad = [];
  const out = [];
  let p;
  const warn = console.warn;
  console.warn = () => {};   // Panel warns of its problems in the browser; they are listed below
  try {
    p = new Panel(layout, params, {
      key() {}, param() {}, input() {},
      getParam: (id) => params.find((q) => q.id === id)?.def ?? 0,
      getInput: (id) => layout.inputs.find((q) => q.id === id)?.def ?? 0,
    });
    const W = layout.pixelW || 0, H = layout.pixelH || 0;
    p.update({
      valid: true, leds: Array(layout.leds + 2).fill(255), digits: Array(layout.digits + 1).fill(0xff),
      alpha: 'AB.8-'.repeat(layout.alpha + 1), pixels: Array.from({ length: W * H }, (_, i) => '01'[(i * 7 >> 2) & 1]).join(''),
      held: [], locked: [],
    });
    p.sync();
    p.update({ valid: false });
  } catch (ex) {
    out.push(`threw: ${ex.stack || ex}`);
  }
  console.warn = warn;
  if (p) out.push(...p.problems);
  for (const k of DRAWN.key) if (!css.includes(`.key.k-${k} `) && !css.includes(`.key.k-${k}.`)) out.push(`style.css: no rule for key style ${k}`);
  out.push(...[...new Set(bad)].slice(0, 10).map((b) => 'drawn with ' + b));
  console.log(`  ${out.length ? 'FAIL' : 'ok  '} panel: ${name} (${layout.elements.length} elements, ${p ? p.svg.count() : 0} SVG nodes)`);
  for (const m of out) console.log('       ' + m);
  return out.length;
}

// a layout with one element of every kind in each style the export names (each value, and each value with each bit)
function everyStyle(enums) {
  const elements = [];
  let x = 2;
  for (const k of enums.kinds) {
    const st = enums.styles[k] || {};
    const values = st.values ? Object.values(st.values) : [0], bits = [0, ...Object.values(st.bits || {})];
    const styles = st.colour ? [0, 0xff9ccc3c | 0, 0xff20242a | 0] : values.flatMap((v) => bits.map((b) => v | b));
    for (const style of styles) {
      elements.push({ k, x, y: 10, w: 14, h: 9, id: 0, param: '', text: k === 'path' ? 'M0 0h2v2z' : '1|9', colour: k === 'pixels' && style ? 0xffe0ffd0 : 0xff336699,
        colour2: k === 'led' ? 0xff22cc44 : 0, size: 0, style, count: 2, hotkey: 'a', font: 0, tracking: 0 });
      x += 16;
    }
  }
  return { width: x + 2, height: 30, face: 0xff141414, ink: 0xffd8d8d0, weight: 500, lettering: 0, keyLettering: 0, tracking: 0,
    leds: 2, digits: 1, alpha: 2, notes: '', pixelW: 10, pixelH: 4, enums, inputs: [], elements };
}

export async function checkPanels(ids = []) {
  const { Machine } = await import('../page/machine.mjs');
  const dir = path.join(page, 'machines');
  const built = fs.existsSync(dir) ? fs.readdirSync(dir).filter((f) => f.endsWith('.js')).map((f) => f.slice(0, -3)) : [];
  const want = ids.length ? ids : built;
  panelDefs();
  let fails = 0, enums = null;
  for (const id of want) {
    if (!built.includes(id)) { console.log(`  FAIL panel: ${id}: no page/machines/${id}.js (web/build.sh ${id})`); fails++; continue; }
    const create = (await import(pathToFileURL(path.join(dir, id + '.js')).href)).default;
    const m = await Machine.load(create);
    const L = JSON.parse(m.str(m.mod._kw_panel_layout()));   // the layout even when it has no elements: its enums
    enums ||= L.enums;
    if (!L.elements.length) {
      const d = driftFrom(L.enums);
      console.log(`  ${d.length ? 'FAIL' : 'ok  '} panel: ${id} (no hardware panel)`);
      for (const msg of d) console.log('       ' + msg);
      fails += d.length;
      continue;
    }
    fails += drawn(id, L, m.info.params) ? 1 : 0;
  }
  if (!enums) { console.log('  FAIL panel: no machine module to take the enums from (web/build.sh stub)'); return fails + 1; }
  fails += drawn('every kind in every style', everyStyle(enums), []) ? 1 : 0;
  return fails;
}

if (process.argv[1] && fileURLToPath(import.meta.url) === path.resolve(process.argv[1])) {
  console.log('panel.mjs against core/panel.hpp');
  process.exit((await checkPanels(process.argv.slice(2))) ? 1 : 0);
}
