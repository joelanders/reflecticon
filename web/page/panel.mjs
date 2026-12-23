// The hardware panel on the page: an SVG drawn from the machine's kit::PanelLayout (millimetres;
// kw_panel_layout) and lit from its PanelState (kw_panel), the same data the JUCE editor draws.
// Keys are momentary (pointer down/up; shift-click latches one for chords; computer keys from the
// layout's hotkeys), knobs drag up/down, faders drag along their slot, switches click, encoders turn
// (drag or scroll; each detent is a key press) and push (click). Callbacks:
//   key(id, down)          a panel key
//   param(paramId, value)  a knob or switch bound to a parameter (plain value)
//   input(id, value)       a knob or switch that is a panel input
//   getParam(paramId)      the parameter's plain value now; getInput(id) likewise
// The caller passes the parameter table (for ranges).

const NS = 'http://www.w3.org/2000/svg';
// The kinds and styles this file draws, by the names kit_web.cpp exports from core/panel.hpp (the layout's `enums`;
// the code below reads the values from there, never as numbers). driftFrom() lists any the export and this
// disagree on; tests/node_check.mjs fails on it, and on any element whose kind or style is not in the export.
export const DRAWN = {
  kinds: ['frame', 'window', 'text', 'key', 'led', 'digit', 'alpha', 'pot', 'switch', 'hole', 'path', 'fader', 'pixels', 'encoder'],
  frame: ['FrameOutline', 'FramePlate', 'FrameInset', 'FrameBlock'],
  window: ['WindowRound', 'WindowGlassPrint'],
  text: ['Centre', 'Left', 'Right'],
  key: ['DarkSquare', 'KeypadCream', 'LightSquare', 'ColourSquare', 'Printed', 'DarkRound', 'AmsFunction', 'KeyboardCap', 'SquareDisc', 'SlopedFront', 'StadiumDish', 'DarkPad'],
  led: ['LedRound', 'LedBar', 'LedClear', 'LedHidden', 'LedHiddenBar', 'LedClearBar', 'LedTriangle', 'LedLegend'],
  digit: ['Seven', 'Sign'],
  alpha: ['AlphaDots'],
  pot: ['DialTop', 'Dial300', 'PotSpun', 'PotWideCap', 'PotSkirted', 'PotNoPointer'],
  switch: ['SwitchDownOn', 'SwitchUpOn', 'SlideLeftOn', 'SlideRightOn', 'ThrowRightOn', 'ThrowLeftOn'],
  hole: ['HoleSlot', 'HoleScrew', 'HolePhillips'],
  path: [], fader: ['FaderRidged', 'FaderWedge'], pixels: [],
  encoder: ['EncoderPush', 'EncoderDimple', 'EncoderSpun', 'EncoderFlat', 'EncoderKnurled', 'EncoderSmooth', 'EncoderSpinner'],
};
// what the export (layout.enums) and DRAWN disagree on, as messages; [] = none
export function driftFrom(enums) {
  const out = [];
  if (!enums) return ['the layout has no enums (a module older than this page)'];
  const diff = (what, ours, theirs) => {
    for (const n of theirs) if (!ours.includes(n)) out.push(`${what}: ${n} is in panel.hpp but panel.mjs does not draw it`);
    for (const n of ours) if (!theirs.includes(n)) out.push(`${what}: panel.mjs draws ${n}, which panel.hpp does not have`);
  };
  diff('kind', DRAWN.kinds, enums.kinds);
  for (const k of enums.kinds) {
    const st = enums.styles[k] || {};
    diff(k + ' style', DRAWN[k] || [], [...Object.keys(st.values || {}), ...Object.keys(st.bits || {})]);
  }
  return out;
}
// whether an element's style is one the export names for its kind (styles[e.k]: values within mask, plus bits)
export function styleKnown(enums, e) {
  const st = enums.styles[e.k];
  if (!st) return false;
  if (st.colour) return true;
  const mask = st.mask ?? (st.values ? -1 : 0), bits = Object.values(st.bits || {}).reduce((a, b) => a | b, 0);
  const v = e.style & mask, rest = e.style & ~mask;
  return (st.values ? Object.values(st.values).includes(v) : v === 0) && (rest & ~bits) === 0;
}
// the lettering's faces (kit::LegendFace): CSS family and cap height / em, as kit_panel.cpp's kCuts
const FACES = [["'Kit Geometric'", 0.700], ["'Kit Grotesque'", 0.729], ["'Kit Extended'", 0.686], ["'Kit Condensed'", 0.718]];

const ALPHA14 = [
  0x0000, 0x0006, 0x0202, 0x12CE, 0x12ED, 0x0C24, 0x2359, 0x0400, 0x2400, 0x0900, 0x3FC0, 0x12C0, 0x0800, 0x00C0, 0x0000, 0x0C00,
  0x0C3F, 0x0006, 0x00DB, 0x008F, 0x00E6, 0x2069, 0x00FD, 0x0007, 0x00FF, 0x00EF, 0x1200, 0x0A00, 0x2400, 0x00C8, 0x0900, 0x1083,
  0x02BB, 0x00F7, 0x128F, 0x0039, 0x120F, 0x00F9, 0x0071, 0x00BD, 0x00F6, 0x1209, 0x001E, 0x2470, 0x0038, 0x0536, 0x2136, 0x003F,
  0x00F3, 0x203F, 0x20F3, 0x00ED, 0x1201, 0x003E, 0x0C30, 0x2836, 0x2D00, 0x1500, 0x0C09, 0x0039, 0x2100, 0x000F, 0x0C03, 0x0008];
const SEG14 = [[1.3, 1, 8.7, 1], [9, 1.4, 9, 6.6], [9, 7.4, 9, 12.6], [1.3, 13, 8.7, 13], [1, 7.4, 1, 12.6], [1, 1.4, 1, 6.6],
  [1.4, 7, 4.6, 7], [5.4, 7, 8.6, 7], [1.6, 1.8, 4.5, 6.3], [5, 1.5, 5, 6.5], [8.4, 1.8, 5.5, 6.3], [4.5, 7.7, 1.6, 12.2],
  [5, 7.5, 5, 12.5], [5.5, 7.7, 8.4, 12.2]];

const hex = (argb, fb) => '#' + ((argb || fb) & 0xffffff).toString(16).padStart(6, '0');
// JUCE's Colour::brighter / darker / getPerceivedBrightness on an ARGB number, for parts the editor shades that way
const rgb = (argb) => [(argb >> 16) & 255, (argb >> 8) & 255, argb & 255];
const hex3 = (c) => '#' + c.map((v) => Math.trunc(v).toString(16).padStart(2, '0')).join('');
const brighter = (argb, k) => hex3(rgb(argb).map((v) => 255 - (255 - v) / (1 + k)));
const darker = (argb, k) => hex3(rgb(argb).map((v) => v / (1 + k)));
const perceived = (argb) => Math.hypot(...rgb(argb).map((v, i) => v / 255 * Math.sqrt([0.241, 0.691, 0.068][i])));
// n radial strokes from radius r0 to r1 round (cx, cy), as one path (a knob's flutes, an encoder's grip)
function spokes(cx, cy, r0, r1, n) {
  let d = '';
  for (let i = 0; i < n; i++) {
    const s = Math.sin(i * 2 * Math.PI / n), c = -Math.cos(i * 2 * Math.PI / n);
    d += `M${(cx + s * r0).toFixed(3)} ${(cy + c * r0).toFixed(3)}L${(cx + s * r1).toFixed(3)} ${(cy + c * r1).toFixed(3)}`;
  }
  return d;
}
// puts SVG text `t` (font attributes f, as Panel.font gives them) with its ink's middle at (cx, cy), as the
// plugin draws a SquareDisc legend: the font's line box would set a '*' high. Measured on a canvas now and
// again once the face has loaded.
let inkCtx = null;
function inkCentre(t, cx, cy, f) {
  const font = `${f['font-weight']} 100px ${f['font-family']}`, k = +f['font-size'] / 100;
  const place = () => {
    inkCtx ||= document.createElement('canvas').getContext('2d');
    if (!inkCtx) return;
    inkCtx.font = font;
    inkCtx.textAlign = 'center';
    inkCtx.textBaseline = 'alphabetic';
    if ('letterSpacing' in inkCtx) inkCtx.letterSpacing = f['letter-spacing'] ? `${parseFloat(f['letter-spacing']) * 100}px` : '0px';
    const m = inkCtx.measureText(t.textContent);
    if (!(m.actualBoundingBoxAscent + m.actualBoundingBoxDescent > 0)) return;
    t.setAttribute('x', cx - (m.actualBoundingBoxRight - m.actualBoundingBoxLeft) / 2 * k);
    t.setAttribute('y', cy + (m.actualBoundingBoxAscent - m.actualBoundingBoxDescent) / 2 * k);
    t.setAttribute('dominant-baseline', 'alphabetic');
  };
  place();
  document.fonts?.load(font).then(place, () => {});
}

function el(tag, attrs, parent) {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  if (parent) parent.append(e);
  return e;
}

export class Panel {
  constructor(layout, params, cb) {
    this.L = layout;
    this.params = params;
    this.cb = cb;
    this.down = new Set();
    this.latched = new Set();
    this.kbd = new Map();   // KeyboardEvent.code -> key id
    this.leds = [];         // [{e: element, id}]
    this.digits = [];       // [{segs: [paths], id}]
    this.alphas = [];       // [{cells: [[lines]], id, count}]
    this.keys = new Map();  // key id -> group
    this.knobs = [];        // [{g, e, get, set}]
    this.switches = [];
    this.pixels = [];       // [{dots, glow, shadow, e}] Pixels displays
    // the style values by name, per kind (S.key.SquareDisc, S.pot.PotSpun), and what does not match (problems)
    if (!layout.enums) throw new Error('panel: the layout has no enums (a machine module older than this page)');
    this.S = {};
    for (const [k, st] of Object.entries(layout.enums?.styles || {})) this.S[k] = { ...st.values, ...st.bits, mask: st.mask };
    this.problems = driftFrom(layout.enums);
    this.svg = el('svg', { viewBox: `0 0 ${layout.width} ${layout.height}`, class: 'hwpanel', role: 'group', 'aria-label': 'front panel' });
    this.defs = el('defs', {}, this.svg);   // gradients made for this layout's colours (grad)
    this.draw();
    for (const p of this.problems) console.warn('panel: ' + p);
    this.onKeyDown = (ev) => this.keyboard(ev, true);
    this.onKeyUp = (ev) => this.keyboard(ev, false);
    addEventListener('keydown', this.onKeyDown);
    addEventListener('keyup', this.onKeyUp);
    addEventListener('blur', () => this.releaseAll());
  }

  destroy() {
    this.releaseAll();
    removeEventListener('keydown', this.onKeyDown);
    removeEventListener('keyup', this.onKeyUp);
    this.svg.remove();
  }

  press(id, down) {
    if (down === this.down.has(id)) return;
    if (down) this.down.add(id); else this.down.delete(id);
    this.cb.key(id, down);
    this.keys.get(id)?.classList.toggle('down', down);
  }
  releaseAll() {
    for (const id of [...this.down]) this.press(id, false);
    this.latched.clear();
    this.kbd.clear();
    for (const g of this.keys.values()) g.classList.remove('latched');
  }

  keyboard(ev, down) {
    if (!this.svg.isConnected || this.svg.closest('[hidden]')) return;
    const t = ev.target;
    if (t && (t.tagName === 'INPUT' || t.tagName === 'SELECT' || t.tagName === 'TEXTAREA')) return;
    if (!down) {
      const id = this.kbd.get(ev.code);
      if (id === undefined) return;
      this.kbd.delete(ev.code);
      if (![...this.kbd.values()].includes(id)) this.press(id, false);
      ev.preventDefault();
      return;
    }
    if (ev.metaKey || ev.ctrlKey || ev.altKey) return;
    if (this.kbd.has(ev.code)) { ev.preventDefault(); return; }   // auto-repeat
    const k = ev.key.length === 1 ? ev.key.toLowerCase() : ev.key;
    for (const e of this.L.elements) {
      if (e.k !== 'key' || !e.hotkey) continue;
      const hit = e.hotkey === 'UP' ? k === 'ArrowUp' : e.hotkey === 'DOWN' ? k === 'ArrowDown'
        : [...e.hotkey].some((c) => (c === '\r' ? k === 'Enter' : c === k));
      if (!hit) continue;
      this.kbd.set(ev.code, e.id);
      this.press(e.id, true);
      ev.preventDefault();
      return;
    }
  }

  // the lettering, in the faces the plugins carry (shared/fonts, loaded by style.css): code = face * 1000 + weight
  // (kit::lettering), 0 = the layout's printed legends' (key: its key caps'); cap = cap height in mm; tracking = an
  // element's extra letter spacing (em), added to the layout's
  font(cap, code = 0, key = false, tracking = 0) {
    const L = this.L;
    if (!code) code = key ? (L.keyLettering || (L.lettering || 0) * 1000 + 500) : (L.lettering || 0) * 1000 + (L.weight || 500);
    const [family, capRatio] = FACES[Math.min(3, Math.floor(code / 1000))];
    const f = { 'font-size': (cap / capRatio).toFixed(2), 'white-space': 'pre', 'font-family': family, 'font-weight': code % 1000 };
    if ((L.tracking || 0) + tracking) f['letter-spacing'] = `${(L.tracking || 0) + tracking}em`;
    return f;
  }

  // a linear gradient from c0 to c1 over the shape's box, top to bottom (diag: top left to bottom right), as a fill
  grad(c0, c1, diag = false) {
    const id = `kitG${diag ? 'd' : 'v'}${c0.slice(1)}${c1.slice(1)}`;
    if (!this.defs.querySelector('#' + id)) {
      const g = el('linearGradient', { id, x1: 0, y1: 0, x2: diag ? 1 : 0, y2: 1 }, this.defs);
      el('stop', { offset: '0%', 'stop-color': c0 }, g);
      el('stop', { offset: '100%', 'stop-color': c1 }, g);
    }
    return `url(#${id})`;
  }

  // a spun-aluminium cap of radius R at (cx, cy), as the editor's drawSpunCap: the shade by angle in wedges, bright in a
  // bow tie from upper right to lower left, softer across; its chamfered edge lit. Drawn once into defs, then used.
  spunCap(parent, cx, cy, R) {
    if (!this.defs.querySelector('#kitSpun')) {
      const sym = el('symbol', { id: 'kitSpun', viewBox: '-1 -1 2 2' }, this.defs), n = 48, step = 2 * Math.PI / n, q = Math.PI / 4;
      const P = (a) => `${Math.sin(a).toFixed(4)} ${(-Math.cos(a)).toFixed(4)}`;
      for (let i = 0; i < n; i++) {
        const a = step * (i + 0.5);
        const b = 0.95 * Math.abs(Math.cos(a - q)) ** 6 + 0.3 * Math.abs(Math.cos(a + q)) ** 6, v = (0.40 + 0.56 * Math.min(1, b)) * 255;
        el('path', { d: `M0 0L${P(step * i)}A1 1 0 0 1 ${P(step * (i + 1.15))}Z`, fill: `rgb(${v | 0},${(v * 0.99) | 0},${(v * 0.97) | 0})` }, sym);
      }
      const rim = el('linearGradient', { id: 'kitSpunRim', x1: 0, y1: 0, x2: 1, y2: 1 }, this.defs);
      el('stop', { offset: '15%', 'stop-color': 'rgba(255,255,255,0.8)' }, rim);
      el('stop', { offset: '85%', 'stop-color': 'rgba(255,255,255,0.25)' }, rim);
      el('circle', { r: 0.964, fill: 'none', stroke: 'url(#kitSpunRim)', 'stroke-width': 0.06 }, sym);
      el('circle', { r: 0.992, fill: 'none', stroke: 'rgba(0,0,0,0.55)', 'stroke-width': 0.016 }, sym);
    }
    el('use', { href: '#kitSpun', x: cx - R, y: cy - R, width: 2 * R, height: 2 * R }, parent);
  }

  // a dot-matrix LCD (Pixels): its glass (`style`, ARGB; 0 = green backlit) in a dark cutout, the dots set in
  // PanelState.pixels (layout pixelW x pixelH) as the editor's paintPixels draws them: `colour` darker than the
  // glass is a positive LCD's dot with a faint shadow below right; brighter, a negative LCD's, glowing into the glass
  pixelsAt(parent, e) {
    const glass = e.style || 0xff9ccc3c, dot = e.colour || 0xff1a2410;
    el('rect', { x: e.x - 0.6, y: e.y - 0.6, width: e.w + 1.2, height: e.h + 1.2, rx: 0.75, fill: '#111111' }, parent);
    el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.15, fill: this.grad(brighter(glass, 0.12), darker(glass, 0.18)) }, parent);
    const lit = perceived(dot) > perceived(glass), g = el('g', {}, parent), c = hex(dot);
    const far = lit ? el('path', { fill: c, 'fill-opacity': 0.09 }, g) : null;
    const near = el('path', lit ? { fill: c, 'fill-opacity': 0.16 } : { fill: '#000', 'fill-opacity': 0.14 }, g);
    const dots = el('path', { fill: c, 'fill-opacity': lit ? 1 : 0.9 }, g);
    this.pixels.push({ e, lit, far, near, dots, shown: null });
  }

  draw() {
    const L = this.L, s = this.svg, ink = hex(L.ink), S = this.S;
    el('rect', { x: 0, y: 0, width: L.width, height: L.height, rx: 0.8, fill: hex(L.face) }, s);
    const ledInKey = new Set();
    for (const e of L.elements) {
      if (e.k !== 'key') continue;
      for (const l of L.elements) {
        const cx = l.x + l.w / 2, cy = l.y + l.h / 2;
        if (l.k === 'led' && cx > e.x && cx < e.x + e.w && cy > e.y && cy < e.y + e.h) ledInKey.add(l);
      }
    }
    for (const e of L.elements) {
      if (!this.S[e.k] || !styleKnown(L.enums, e)) this.problems.push(`element ${e.k} style ${e.style} is not in panel.hpp's enums`);
      switch (e.k) {
        case 'hole':
          if (e.style === S.hole.HoleSlot) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: e.size > 0 ? Math.min(e.size, e.h / 2) : e.h / 2, fill: '#050505', stroke: '#3a3a3a', 'stroke-width': 0.2 }, s);
          else {   // a screw: HolePhillips has a cross, its colour the head's
            const cx = e.x + e.w / 2, cy = e.y + e.h / 2, r = e.w / 2;
            el('circle', { cx, cy, r, fill: e.colour ? hex(e.colour) : '#2a2a2a', stroke: '#111', 'stroke-width': 0.3 }, s);
            if (e.style === S.hole.HolePhillips) el('path', { d: `M${cx - 0.6 * r},${cy}H${cx + 0.6 * r}M${cx},${cy - 0.6 * r}V${cy + 0.6 * r}`, stroke: '#060606', 'stroke-width': Math.max(0.25, 0.22 * r) }, s);
          }
          break;
        case 'frame':
          if (e.style === S.frame.FrameInset) {   // a plate set into the face: its shadowed rim, then the plate
            const rgb = parseInt(hex(e.colour, 0xb0b0b0).slice(1), 16), dim = (c) => Math.round(((rgb >> c) & 255) * 0.75);
            el('rect', { x: e.x - 0.4, y: e.y - 0.4, width: e.w + 0.8, height: e.h + 0.8, rx: (e.size || 0.5) + 0.3, fill: `rgb(${dim(16)},${dim(8)},${dim(0)})` }, s);
          }
          if (e.style === S.frame.FrameBlock) {   // a block standing proud of the face: its shadow at the foot, its top edge in the light
            const rx = e.size || 0.5;
            el('rect', { x: e.x + 0.5, y: e.y + 1.2, width: e.w, height: e.h, rx, fill: 'rgba(0,0,0,0.55)' }, s);
            el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx, fill: hex(e.colour, 0xb0b0b0) }, s);
            el('rect', { x: e.x + 0.4, y: e.y + 0.4, width: e.w - 0.8, height: e.h - 0.8, rx, fill: 'none', stroke: 'rgba(255,255,255,0.12)', 'stroke-width': 0.8 }, s);
            break;
          }
          if (e.style === S.frame.FramePlate || e.style === S.frame.FrameInset) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: e.style === S.frame.FrameInset ? (e.size || 0.5) : 0.5, fill: hex(e.colour, 0xb0b0b0) }, s);
          else el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.4, fill: 'none', stroke: ink, 'stroke-width': 0.32 }, s);
          break;
        case 'path': el('path', { d: e.text, fill: hex(e.colour, L.ink) }, s); break;
        // a display window: colour = its tint (the wall darker, the glass shaded down, as the plugin draws it); WindowRound =
        // round ends. Print listed after it is drawn over it, as the editor's flat finish does: WindowGlassPrint's print on
        // the glass. (The plugin's baked finish hides print on a window without WindowGlassPrint.)
        case 'window': {
          const rad = (e.style & S.window.WindowRound) ? e.h / 2 : 0;
          el('rect', { x: e.x - 0.6, y: e.y - 0.6, width: e.w + 1.2, height: e.h + 1.2, rx: rad ? rad + 0.6 : 0.4, fill: e.colour ? darker(e.colour, 0.8) : '#070303' }, s);
          el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: rad, fill: e.colour ? this.grad(hex(e.colour), darker(e.colour, 0.55)) : '#1e0707' }, s);
          break;
        }
        case 'text': {
          const anchor = e.style === S.text.Left ? 'start' : e.style === S.text.Right ? 'end' : 'middle';
          const t = el('text', { x: e.x, y: e.y, fill: hex(e.colour, L.ink), 'text-anchor': anchor, 'dominant-baseline': 'central', ...this.font(e.size || 2.1, e.font, false, e.tracking || 0) }, s);
          t.textContent = e.text;
          break;
        }
        case 'led':   // a two-colour LED (colour2) is lit in its second colour by leds[id + 1]
          if (!ledInKey.has(e)) this.leds.push({ e: this.led(s, e), id: e.id, c2: e.colour2 ? [hex(e.colour, 0xff2a1a), hex(e.colour2, 0x3fbf4a)] : null });
          break;
        case 'digit': this.digit(s, e); break;
        case 'alpha': this.alpha(s, e); break;
        case 'key': this.key(s, e, L.elements.filter((l) => ledInKey.has(l) && l.x + l.w / 2 > e.x && l.x + l.w / 2 < e.x + e.w && l.y + l.h / 2 > e.y && l.y + l.h / 2 < e.y + e.h)); break;
        case 'pot': this.pot(s, e); break;
        case 'switch': this.toggle(s, e); break;
        case 'fader': this.fader(s, e); break;
        case 'encoder': this.encoder(s, e); break;
        case 'pixels': this.pixelsAt(s, e); break;
        default: this.problems.push(`element kind ${e.k} is not drawn`);
      }
    }
  }

  led(parent, e) {
    const S = this.S.led;
    if (e.style === S.LedLegend) {   // a legend lit from behind: unseen until it lights
      const g = el('g', { class: 'led hidden', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      const t = el('text', { x: e.x + e.w / 2, y: e.y + e.h / 2, 'text-anchor': 'middle', 'dominant-baseline': 'central', class: 'lens', ...this.font(e.size || 2.1, e.font, false, e.tracking || 0) }, g);
      t.textContent = e.text;
      return g;
    }
    if (e.style === S.LedTriangle) {   // a triangular lens, its tip toward e.size degrees clockwise from up
      const a = (e.size || 0) * Math.PI / 180, sa = Math.sin(a), ca = Math.cos(a), cx = e.x + e.w / 2, cy = e.y + e.h / 2;
      const along = Math.abs(ca) * e.h / 2 + Math.abs(sa) * e.w / 2, across = Math.abs(ca) * e.w / 2 + Math.abs(sa) * e.h / 2;
      const at = (u, v) => `${(cx + u * ca + v * sa).toFixed(3)},${(cy + u * sa - v * ca).toFixed(3)}`;
      const g = el('g', { class: 'led', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      el('polygon', { points: `${at(0, along)} ${at(-across, -along)} ${at(across, -along)}`, class: 'lens' }, g);
      return g;
    }
    if (e.style === S.LedHiddenBar) {   // a bar behind a window: unseen until it lights (the QRS meters)
      const g = el('g', { class: 'led hidden', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      el('rect', { x: e.x - e.h * 0.6, y: e.y - e.h * 0.6, width: e.w + e.h * 1.2, height: e.h * 2.2, rx: e.h * 0.6, class: 'glow' }, g);
      el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.25, class: 'lens' }, g);
      return g;
    }
    if (e.style === S.LedBar || e.style === S.LedClearBar) {   // a bar: its lens fills the rectangle
      el('rect', { x: e.x - 0.25, y: e.y - 0.25, width: e.w + 0.5, height: e.h + 0.5, rx: 0.25, fill: '#080808' }, parent);
      const g = el('g', { class: e.style === S.LedClearBar ? 'led clear' : 'led', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
      el('rect', { x: e.x - e.h * 0.6, y: e.y - e.h * 0.6, width: e.w + e.h * 1.2, height: e.h * 2.2, rx: e.h * 0.6, class: 'glow' }, g);
      el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.25, class: 'lens' }, g);
      return g;
    }
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, r = e.w / 2;
    const hidden = e.style === S.LedHidden;   // behind the panel: nothing shows until it lights (the SP2016's OVERFLOW)
    if (!hidden) el('circle', { cx, cy, r: r + 0.35, fill: '#080808' }, parent);
    const g = el('g', { class: e.style === S.LedClear ? 'led clear' : hidden ? 'led hidden' : 'led', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    el('circle', { cx, cy, r: r * 1.9, class: 'glow' }, g);
    el('circle', { cx, cy, r, class: 'lens' }, g);
    el('circle', { cx: cx - r * 0.25, cy: cy - r * 0.25, r: r * 0.35, class: 'hi' }, g);
    return g;
  }

  digit(parent, e) {
    const sx = e.w / 12, sy = e.h / 18, t = 1.55, gp = 0.28, slant = 0.12;
    const P = (x, y) => `${(e.x + (x + (18 - y) * slant) * sx).toFixed(3)},${(e.y + y * sy).toFixed(3)}`;
    const h = (x0, x1, y) => `M${P(x0, y)} L${P(x0 + t / 2, y - t / 2)} L${P(x1 - t / 2, y - t / 2)} L${P(x1, y)} L${P(x1 - t / 2, y + t / 2)} L${P(x0 + t / 2, y + t / 2)}Z`;
    const v = (x, y0, y1) => `M${P(x, y0)} L${P(x + t / 2, y0 + t / 2)} L${P(x + t / 2, y1 - t / 2)} L${P(x, y1)} L${P(x - t / 2, y1 - t / 2)} L${P(x - t / 2, y0 + t / 2)}Z`;
    const g = el('g', { class: 'digit', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    let paths;   // [bit, d]
    if (e.style === this.S.digit.Sign) paths = [[6, h(0.6, 9.4, 9)], [1, v(5, 3.2, 9 - gp)], [1, v(5, 9 + gp, 14.8)]];
    else {
      const c = P(10.9, 17).split(',').map(Number);
      paths = [[0, h(1 + gp, 9 - gp, 1)], [1, v(9, 1 + gp, 9 - gp)], [2, v(9, 9 + gp, 17 - gp)], [3, h(1 + gp, 9 - gp, 17)],
        [4, v(1, 9 + gp, 17 - gp)], [5, v(1, 1 + gp, 9 - gp)], [6, h(1 + gp, 9 - gp, 9)],
        [7, `M${c[0] - 0.85 * sx},${c[1]} a${0.85 * sx},${0.85 * sx} 0 1,0 ${1.7 * sx},0 a${0.85 * sx},${0.85 * sx} 0 1,0 ${-1.7 * sx},0`]];
    }
    this.digits.push({ id: e.id, segs: paths.map(([bit, d]) => ({ bit, p: el('path', { d }, g) })) });
  }

  alpha(parent, e) {
    const n = Math.max(1, e.count), cw = e.w / n, cells = [];
    const g = el('g', { class: 'alpha', style: `--c:${hex(e.colour, 0xff2a1a)}` }, parent);
    for (let i = 0; i < n; i++) {
      const x0 = e.x + cw * i + cw * 0.12, w = cw * 0.76, sx = w / 10, sy = e.h / 14;
      const P = (x, y) => [x0 + (x + (14 - y) * 0.1) * sx, e.y + y * sy];
      const segs = SEG14.map(([a, b, c, d]) => {
        const [x1, y1] = P(a, b), [x2, y2] = P(c, d);
        return el('line', { x1, y1, x2, y2, 'stroke-width': Math.max(0.25, sx * 1.05), 'stroke-linecap': 'round' }, g);
      });
      if (e.style & this.S.alpha.AlphaDots) {   // a decimal point, lit by a '.' after the cell's character
        const [cx, cy] = P(10.6, 13);
        segs.dp = el('line', { x1: cx, y1: cy, x2: cx, y2: cy, 'stroke-width': Math.max(0.3, sx * 1.4), 'stroke-linecap': 'round' }, g);
      }
      cells.push(segs);
    }
    this.alphas.push({ id: Math.max(0, e.id), cells, dots: (e.style & this.S.alpha.AlphaDots) !== 0 });
  }

  key(parent, e, leds) {
    const S = this.S.key, style = Object.keys(S).find((n) => S[n] === e.style) || 'DarkSquare';
    const g = el('g', { class: `key k-${style}`, tabindex: -1 }, parent);   // style.css: .k-<KeyStyle>
    if (e.style === S.ColourSquare) g.style.setProperty('--cap', hex(e.colour, 0xdcdcd8));
    if (e.style === S.SquareDisc) g.style.setProperty('--cap', hex(e.colour2, 0x5c5e64)), g.style.setProperty('--ink', hex(e.colour, 0xe9e3c9));
    if (e.style === S.DarkRound && e.colour) g.style.setProperty('--ink', hex(e.colour));
    if (e.style === S.SlopedFront || e.style === S.StadiumDish) g.style.setProperty('--cap', hex(e.colour2, e.style === S.SlopedFront ? 0x9c9a92 : 0x3b3c40)), g.style.setProperty('--ink', hex(e.colour, 0x151515));
    if (e.style === S.KeypadCream && e.colour2) g.style.setProperty('--cap', hex(e.colour2));
    const printed = e.style === S.Printed;   // a flat membrane key: the layout's artwork under it is its face
    const rx = e.style === S.DarkRound ? (e.h - 0.5) * 0.45 : 0.5;   // DarkRound: round ends (the DP Pro)
    if (!printed) el('rect', { x: e.x + 0.25, y: e.y + 0.65, width: e.w - 0.5, height: e.h - 0.5, rx, class: 'shadow' }, g);
    const body = el('g', { class: 'body' }, g);
    if (printed) el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx, class: 'cap' }, body);
    else el('rect', { x: e.x + 0.25, y: e.y + 0.25, width: e.w - 0.5, height: e.h - 0.5, rx, class: 'cap' }, body);
    if (e.style === S.DarkRound) {   // the glossy cap's upper edge catches the light, as the plugin draws it
      const h = e.h - 0.5;
      el('rect', { x: e.x + 0.25 + h * 0.3, y: e.y + 0.25 + h * 0.1, width: e.w - 0.5 - h * 0.6, height: h * 0.2, rx: h * 0.1, class: 'gloss' }, body);
    }
    if (e.style === S.DarkSquare) el('rect', { x: e.x + 0.25, y: e.y + 0.25, width: e.w - 0.5, height: (e.h - 0.5) * 0.42, rx: 0.5, class: 'slope' }, body);
    if (e.style === S.AmsFunction) {   // AmsFunction: the upper face sloping back, its chamfers narrowing to the top edge
      const x0 = e.x + 0.25, x1 = e.x + e.w - 0.25, y0 = e.y + 0.25, yc = y0 + (e.h - 0.5) * 0.42, y1 = e.y + e.h - 0.25;
      el('path', { d: `M${x0},${y0}H${x1}L${x1 - 0.9},${yc}H${x0 + 0.9}Z`, class: 'slope' }, body);
      el('rect', { x: x1 - 0.9, y: yc, width: 0.9, height: y1 - yc, class: 'chamfer' }, body);
    }
    if (e.style === S.SlopedFront)   // SlopedFront: the front below the crease, sloping away in shade
      el('rect', { x: e.x + 0.25, y: e.y + 0.25 + (e.h - 0.5) * 0.45, width: e.w - 0.5, height: (e.h - 0.5) * 0.55, rx: 0.5, class: 'front' }, body);
    if (e.style === S.StadiumDish) {   // StadiumDish: the dish, in shade at its upper edge
      const dw = 0.8 * (e.w - 0.5), dh = 0.5 * (e.h - 0.5);
      el('rect', { x: e.x + e.w / 2 - dw / 2, y: e.y + e.h / 2 - dh / 2, width: dw, height: dh, rx: dh / 2, fill: this.grad(darker(e.colour2 || 0xff3b3c40, 0.35), brighter(e.colour2 || 0xff3b3c40, 0.12)) }, body);
    }
    if (e.style === S.DarkPad) {   // DarkPad: a raised round pad, a stadium on an oblong cap, its rounded edge lit along the top
      const m = Math.min(e.w, e.h) - 0.5, rd = 0.35 * m, w = e.w - 0.5 - m + 2 * rd, h = e.h - 0.5 - m + 2 * rd;
      const x = e.x + (e.w - w) / 2, y = e.y + (e.h - h) / 2, q = 0.45, ra = rd - q, sx = ra * Math.sin(0.85), cy = ra * Math.cos(0.85);
      el('rect', { x, y: y + 0.4, width: w, height: h, rx: rd, fill: 'rgba(0,0,0,0.45)' }, body);
      el('rect', { x, y, width: w, height: h, rx: rd, class: 'pad' }, body);
      el('path', { d: `M${x + rd - sx},${y + rd - cy}A${ra},${ra} 0 0 1 ${x + rd},${y + q}H${x + w - rd}A${ra},${ra} 0 0 1 ${x + w - rd + sx},${y + rd - cy}`, fill: 'none', stroke: 'rgba(255,255,255,0.35)', 'stroke-width': 0.4 }, body);
    }
    if (e.style === S.KeyboardCap)   // KeyboardCap: the dished top on the tapered skirt, a little toward the front
      el('rect', { x: e.x + 3.25, y: e.y + 3.85, width: e.w - 6.5, height: e.h - 6.2, rx: 0.8, class: 'top' }, body);
    if (e.style === S.SquareDisc) {   // SquareDisc: a raised disc, its shadow on the square, its rounded edge lit above and in shade below
      const c2 = e.colour2 || 0xff5c5e64, m = Math.min(e.w, e.h), cx = e.x + e.w / 2, cy = e.y + e.h / 2;
      el('circle', { cx, cy: cy + 0.35, r: 0.385 * m, class: 'disc-shadow' }, body);
      el('circle', { cx, cy, r: 0.385 * m, fill: this.grad(brighter(c2, 0.3), darker(c2, 0.4)) }, body);
      el('circle', { cx, cy, r: 0.33 * m, class: 'disc-top' }, body);
    }
    if (e.text) {
      const f = this.font(e.size > 0 ? e.size : e.h * (e.style === S.KeypadCream ? 0.58 : 0.35), e.font, true);
      const t = el('text', { x: e.x + e.w / 2, y: e.y + e.h / 2 + 0.2, 'text-anchor': 'middle', 'dominant-baseline': 'central', class: 'legend', ...f }, body);
      if (printed) t.style.fill = hex(e.colour, 0x1a1a1a);
      t.textContent = e.text;
      if (e.style === S.SquareDisc) inkCentre(t, e.x + e.w / 2, e.y + e.h / 2, f);
    }
    for (const l of leds) this.leds.push({ e: this.led(body, l), id: l.id, c2: l.colour2 ? [hex(l.colour, 0xff2a1a), hex(l.colour2, 0x3fbf4a)] : null });
    if (e.hotkey) el('title', {}, g).textContent = 'key: ' + e.hotkey.replace('\r', 'Return');
    g.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      if (ev.shiftKey || this.latched.has(e.id)) {
        const on = !this.latched.has(e.id);
        if (on) this.latched.add(e.id); else this.latched.delete(e.id);
        g.classList.toggle('latched', on);
        this.press(e.id, on);
        return;
      }
      g.setPointerCapture(ev.pointerId);
      this.press(e.id, true);
      const up = () => { g.removeEventListener('pointerup', up); g.removeEventListener('pointercancel', up); this.press(e.id, false); };
      g.addEventListener('pointerup', up);
      g.addEventListener('pointercancel', up);
    });
    this.keys.set(e.id, g);
  }

  range(e) {
    if (e.param) {
      const p = this.params.find((q) => q.id === e.param);
      return p ? { min: p.min, max: p.max, def: p.def, name: p.name } : null;
    }
    const i = this.L.inputs.find((q) => q.id === e.id);
    return i ? { min: i.min, max: i.max, def: i.def, name: i.name } : null;
  }
  value(e) { return e.param ? this.cb.getParam(e.param) : this.cb.getInput(e.id); }
  setValue(e, v) { if (e.param) this.cb.param(e.param, v); else this.cb.input(e.id, v); }

  pot(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, r = e.w / 2, rg = this.range(e), S = this.S.pot;
    // the travel for its DialStyle (read through DialMask, as the editor's dialStart / dialSpan), [start, span] in
    // degrees clockwise from 12 o'clock: DialTop 0 at 12 o'clock to 9 at 9 o'clock, 30 degrees a numeral (the AMS
    // knobs); Dial300 the usual pot, 7 to 5 o'clock
    const dial = e.style & S.mask, [a0, span] = dial === S.Dial300 ? [-150, 300] : [0, 270], cap = e.size || 2.2;   // size: numeral cap height
    const legend = (deg, R, s) => {
      const a = deg * Math.PI / 180;
      const t = el('text', { x: cx + Math.sin(a) * R, y: cy - Math.cos(a) * R, fill: hex(this.L.ink), 'text-anchor': 'middle', 'dominant-baseline': 'central', ...this.font(cap, e.font, false, e.tracking || 0) }, parent);
      t.textContent = s;
      return t;
    };
    const bar = e.text.indexOf('|');
    if (bar >= 0) {   // "low|high": a label at each end of the travel, moved outward by 0.3 of (its width + 1 mm)
      [e.text.slice(0, bar), e.text.slice(bar + 1)].forEach((s, i) => {
        const t = legend(a0 + span * i, r + 0.6 * cap + 1, s);
        t.setAttribute('dx', i ? 0.3 : -0.3);
        t.style.transformBox = 'fill-box';   // so the percentage is of the text's own width
        t.style.transform = `translateX(${i ? 30 : -30}%)`;
      });
    } else {   // one numeral per character, spread evenly over the travel
      const n = e.text.length;
      const gap = dial === S.DialTop ? 0.5 : 0.75;   // the AMS numerals (DialTop) hug the skirt, as the editor's paintDial
      for (let i = 0; n >= 2 && i < n; i++) legend(a0 + span * i / (n - 1), r + gap * cap + 0.8, e.text[i]);
    }
    const g = el('g', { class: 'knob' }, parent);
    const turns = [];   // the parts that go round with the knob
    // in the plugin's order: PotSkirted, then PotSpun, then a coloured cap, else the chrome knob
    if (e.style & S.PotSpun && !(e.style & S.PotSkirted)) {   // PotSpun, the DP/4's knobs, as the editor's KnobLook: a spun-
      // aluminium cap (0.9 of the width) on a black knurled skirt, a white line from its centre
      el('circle', { cx, cy: cy + r * 0.08, r, fill: 'rgba(0,0,0,0.45)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#2a2a2a', '#080808') }, g);
      turns.push(el('path', { d: spokes(cx, cy, r * 0.91, r * 0.99, 60), stroke: 'rgba(80,80,80,0.6)', 'stroke-width': Math.max(0.08, r * 0.02) }, g));
      this.spunCap(g, cx, cy, r * 0.9);
      turns.push(el('line', { x1: cx, y1: cy, x2: cx, y2: cy - r * 0.86, stroke: 'rgba(0,0,0,0.3)', 'stroke-width': Math.max(0.3, r * 0.15) }, g));
      turns.push(el('line', { x1: cx, y1: cy, x2: cx, y2: cy - r * 0.86, stroke: '#f8f8f4', 'stroke-width': Math.max(0.2, r * 0.09) }, g));
    } else if (e.colour && !(e.style & S.PotSkirted)) {   // a matte coloured cap on a finely fluted black body, as the JUCE
      // editor's KnobLook draws it; PotWideCap: the cap nearly the knob's width on a thin rim (0.88 of it, as the baked
      // panel draws it; else 0.76)
      const capR = e.style & S.PotWideCap ? 0.88 : 0.76;
      el('circle', { cx, cy: cy + r * 0.08, r, fill: 'rgba(0,0,0,0.35)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#262626', '#0c0c0c') }, g);
      turns.push(el('path', { d: spokes(cx, cy, r * 0.9, r * 0.98, 48), stroke: 'rgba(58,58,58,0.5)', 'stroke-width': Math.max(0.1, r * 0.02) }, g));
      el('circle', { cx, cy, r: r * capR, fill: this.grad(brighter(e.colour, 0.06), darker(e.colour, 0.12)), stroke: 'rgba(0,0,0,0.35)', 'stroke-width': Math.max(0.1, r * 0.024) }, g);
      if (!(e.style & S.PotNoPointer)) turns.push(el('line', { x1: cx, y1: cy - r * 0.1, x2: cx, y2: cy - r * (capR - 0.04), stroke: perceived(e.colour) > 0.6 ? '#2a2a2a' : '#f4f4f0', 'stroke-width': Math.max(0.3, r * 0.09), 'stroke-linecap': 'round' }, g));
    } else if (e.style & S.PotSkirted) {   // PotSkirted, the AMS knob, as the JUCE editor's KnobLook: a light turned skirt with the
      // index line engraved from its edge 0.2 of the way in, a knurled body 0.76 of the width, a chamfered spun top
      el('circle', { cx, cy: cy + r * 0.08, r, fill: 'rgba(0,0,0,0.4)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#e4e4e0', '#8a8b8c', true) }, g);
      turns.push(el('line', { x1: cx, y1: cy - r * 0.8, x2: cx, y2: cy - r * 0.99, stroke: '#1a1a1a', 'stroke-width': Math.max(0.15, r * 0.028) }, g));
      el('circle', { cx, cy, r: r * 0.785, fill: 'none', stroke: 'rgba(0,0,0,0.35)', 'stroke-width': r * 0.05 }, g);
      el('circle', { cx, cy, r: r * 0.76, fill: this.grad('#f6f6f4', '#9c9d9e', true) }, g);
      turns.push(el('path', { d: spokes(cx, cy, r * 0.744, r * 0.76, 96), stroke: 'rgba(90,91,92,0.7)', 'stroke-width': Math.max(0.05, r * 0.016) }, g));
      el('circle', { cx, cy, r: r * 0.695, fill: this.grad('#d4d4d0', '#8e8f91', true), stroke: 'rgba(0,0,0,0.25)', 'stroke-width': Math.max(0.05, r * 0.012) }, g);
    } else {   // the chrome knob
      el('circle', { cx, cy: cy + r * 0.1, r, fill: 'rgba(0,0,0,0.45)' }, g);
      el('circle', { cx, cy, r, fill: 'url(#kitKnobSkirt)', stroke: '#555', 'stroke-width': 0.15 }, g);
      el('circle', { cx, cy, r: r * 0.66, fill: 'url(#kitKnobCap)', stroke: '#58595a', 'stroke-width': 0.2 }, g);
      turns.push(el('line', { x1: cx, y1: cy - r * 0.16, x2: cx, y2: cy - r * 0.66, stroke: '#202020', 'stroke-width': Math.max(0.3, r * 0.08), 'stroke-linecap': 'round' }, g));
    }
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      if (!rg) return;
      const f = (this.value(e) - rg.min) / (rg.max - rg.min || 1);
      for (const t of turns) t.setAttribute('transform', `rotate(${a0 + span * Math.min(1, Math.max(0, f))} ${cx} ${cy})`);
    };
    g.addEventListener('pointerdown', (ev) => {
      if (!rg) return;
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const y0 = ev.clientY, v0 = this.value(e);
      const move = (m) => {
        const v = Math.min(rg.max, Math.max(rg.min, v0 + (y0 - m.clientY) / 220 * (rg.max - rg.min) * (m.shiftKey ? 0.2 : 1)));
        this.setValue(e, v);
        show();
      };
      const up = () => { g.removeEventListener('pointermove', move); g.removeEventListener('pointerup', up); };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
    });
    g.addEventListener('dblclick', () => { if (rg) { this.setValue(e, rg.def); show(); } });
    this.knobs.push(show);
    show();
  }

  // an endless encoder, as the JUCE editor's EncoderKnob: one detent (8 px of drag up or down, a wheel's notch)
  // is a press of key id (counter-clockwise) or id + 1; a click without turning pushes it (key id + 2) if
  // style has EncoderPush (1). EncoderDimple (2): a smooth dome with a finger dimple, no pointer. colour = its cap
  encoder(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2, d = Math.min(e.w, e.h) / 1.1, r = d / 2;   // room for the shadow
    const S = this.S.encoder, col = e.colour || 0xff1c1c1c, push = (e.style & S.EncoderPush) !== 0;
    const g = el('g', { class: 'encoder' }, parent);
    el('title', {}, g).textContent = e.text + (push ? ': drag or scroll to turn, click to push' : ': drag or scroll to turn');
    let pos = 0, show;   // detents turned; drawn as 24 a turn
    if (e.style & S.EncoderSmooth) {   // EncoderSmooth: a plain cylinder, nothing on it showing the turn
      el('circle', { cx, cy: cy + d * 0.035, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad(brighter(col, 0.15), darker(col, 0.25)) }, g);
      show = () => {};
    } else if (e.style & S.EncoderSpinner) {   // EncoderSpinner: a flat black cap in a bright turned rim, a dished spinner post going round on it
      el('circle', { cx, cy: cy + d * 0.035, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#f4f4f0', '#a8a8a4') }, g);
      el('circle', { cx, cy, r: r - d * 0.035, fill: this.grad(brighter(col, 0.15), darker(col, 0.3)) }, g);
      const sp = el('g', {}, g);
      el('circle', { cx: d * 0.01, cy: d * 0.03, r: d * 0.135, fill: 'rgba(0,0,0,0.6)' }, sp);
      el('circle', { cx: 0, cy: 0, r: d * 0.135, fill: this.grad(darker(col, 0.5), brighter(col, 0.5)) }, sp);
      el('ellipse', { cx: 0, cy: d * 0.08, rx: d * 0.03, ry: d * 0.0175, fill: 'rgba(255,255,255,0.35)' }, sp);
      show = () => {   // at rest at one o'clock
        const a = pos * Math.PI / 12 + 0.47;
        sp.setAttribute('transform', `translate(${cx + Math.sin(a) * d * 0.295} ${cy - Math.cos(a) * d * 0.295})`);
      };
    } else if (e.style & S.EncoderKnurled) {   // EncoderKnurled: a polished top in a knurled aluminium band
      el('circle', { cx, cy: cy + d * 0.035, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#c8c8c4', '#6c6c68') }, g);
      const t = el('g', {}, g);
      el('path', { d: spokes(cx, cy, d * 0.41, d * 0.497, 110), stroke: 'rgba(40,40,38,0.5)', 'stroke-width': Math.max(0.08, d * 0.006) }, t);
      el('circle', { cx, cy, r: r * 0.81, fill: this.grad('#eeeeec', '#9c9d9e', true), stroke: 'rgba(255,255,255,0.35)', 'stroke-width': Math.max(0.1, d * 0.01) }, g);
      show = () => t.setAttribute('transform', `rotate(${pos * 15} ${cx} ${cy})`);
    } else if (e.style & S.EncoderSpun) {   // a spun-aluminium cap on a dark knurled skirt; the knurling shows the turn
      el('circle', { cx, cy: cy + d * 0.035, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#2e2e2e', '#0a0a0a') }, g);
      const t = el('g', {}, g);
      el('path', { d: spokes(cx, cy, d * 0.47, d * 0.497, 120), stroke: 'rgba(88,88,88,0.6)', 'stroke-width': Math.max(0.06, d * 0.006) }, t);
      this.spunCap(g, cx, cy, r - d * 0.028);
      show = () => t.setAttribute('transform', `rotate(${pos * 15} ${cx} ${cy})`);
    } else if (e.style & S.EncoderFlat) {   // a smooth flat cap (colour) on a ribbed skirt; the ribs show the turn
      el('circle', { cx, cy: cy + d * 0.035, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad('#2c2a2c', '#121112') }, g);
      const t = el('g', {}, g);
      el('path', { d: spokes(cx, cy, d * 0.39, d * 0.495, 20), stroke: 'rgba(0,0,0,0.55)', 'stroke-width': Math.max(0.12, d * 0.02) }, t);
      el('path', { d: spokes(cx, cy, d * 0.39, d * 0.495, 20), transform: `rotate(${0.05 * 180 / Math.PI} ${cx} ${cy})`, stroke: 'rgba(255,255,255,0.06)', 'stroke-width': Math.max(0.1, d * 0.012) }, t);
      const tr = r - d * 0.11;
      el('circle', { cx, cy: cy + d * 0.012, r: tr + d * 0.012, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r: tr, fill: this.grad(brighter(col, 0.1), darker(col, 0.2), true), stroke: 'rgba(255,255,255,0.1)', 'stroke-width': Math.max(0.1, d * 0.01) }, g);
      show = () => t.setAttribute('transform', `rotate(${pos * 15} ${cx} ${cy})`);
    } else if (e.style & S.EncoderDimple) {
      el('circle', { cx, cy: cy + d * 0.03, r, fill: 'rgba(0,0,0,0.5)' }, g);
      el('circle', { cx, cy, r, fill: this.grad(brighter(col, 0.7), darker(col, 0.6), true) }, g);
      el('circle', { cx, cy, r: r - d * 0.045, fill: this.grad(brighter(col, 0.15), darker(col, 0.45)) }, g);
      const dim = el('circle', { r: d * 0.19, fill: this.grad(darker(col, 0.8), brighter(col, 0.4)), stroke: 'rgba(255,255,255,0.07)', 'stroke-width': Math.max(0.12, d * 0.008) }, g);
      show = () => {   // the dimple at rest left of centre, a little low
        const a = pos * Math.PI / 12 - Math.PI * 0.58;
        dim.setAttribute('cx', cx + Math.sin(a) * d * 0.21);
        dim.setAttribute('cy', cy - Math.cos(a) * d * 0.21);
      };
    } else {
      el('circle', { cx, cy: cy + d * 0.05, r, fill: 'rgba(0,0,0,0.45)' }, g);
      el('circle', { cx, cy, r, fill: this.grad(brighter(col, 0.25), darker(col, 0.5)) }, g);
      const t = el('g', {}, g);
      el('path', { d: spokes(cx, cy, d * 0.43, d * 0.49, 36), stroke: 'rgba(0,0,0,0.35)', 'stroke-width': Math.max(0.12, d * 0.015) }, t);
      el('line', { x1: cx, y1: cy - d * 0.18, x2: cx, y2: cy - d * 0.38, stroke: '#e8e8e4', 'stroke-width': Math.max(0.2, d * 0.05) }, t);
      show = () => t.setAttribute('transform', `rotate(${pos * 15} ${cx} ${cy})`);
    }
    show();
    const tap = (id) => { this.press(id, true); this.press(id, false); };
    const turn = (n) => {
      for (let i = 0; i < Math.abs(n); i++) tap(e.id + (n > 0 ? 1 : 0));
      pos += n;
      show();
    };
    g.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const x0 = ev.clientX, y0 = ev.clientY;
      let done = 0, turned = false;
      const move = (m) => {
        const px = y0 - m.clientY - done * 8;
        if (Math.abs(px) < 8) return;
        const n = Math.trunc(px / 8);
        done += n;
        turned = true;
        turn(n);
      };
      const up = (u) => {
        g.removeEventListener('pointermove', move);
        g.removeEventListener('pointerup', up);
        g.removeEventListener('pointercancel', up);
        if (u.type === 'pointerup' && push && !turned && Math.hypot(u.clientX - x0, u.clientY - y0) < 4) tap(e.id + 2);
      };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
      g.addEventListener('pointercancel', up);
    });
    // a mouse wheel's notch (a line step, or a big pixel step) is one detent; a trackpad's small steps
    // turn by their pixels at the drag's rate
    let wheel = 0;
    g.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const dy = -ev.deltaY;   // up = clockwise
      if (!dy) return;
      if (ev.deltaMode !== 0 || Math.abs(dy) >= 50) { turn(dy > 0 ? 1 : -1); return; }
      wheel += dy / 8;
      const n = Math.trunc(wheel);
      wheel -= n;
      if (n) turn(n);
    }, { passive: false });
  }

  // a slide pot: vertical when h > w (top = max), else horizontal (right = max); the cap is the
  // short side by 0.75 of it, and its centre stops half a cap from each end (as the JUCE editor draws it)
  fader(parent, e) {
    const vert = e.h > e.w, sh = vert ? e.w : e.h, cap = e.size > 0 ? e.size : sh * 0.75, rg = this.range(e);
    const len = (vert ? e.h : e.w) - cap, slot = Math.max(0.25, sh * 0.09);
    const g = el('g', { class: 'fader' }, parent);
    if (vert) el('rect', { x: e.x + e.w / 2 - slot / 2, y: e.y + cap * 0.3, width: slot, height: e.h - cap * 0.6, rx: slot / 2, fill: '#050505' }, g);
    else el('rect', { x: e.x + cap * 0.3, y: e.y + e.h / 2 - slot / 2, width: e.w - cap * 0.6, height: slot, rx: slot / 2, fill: '#050505' }, g);
    const knob = el('g', {}, g);
    const cw = vert ? e.w : cap, ch = vert ? cap : e.h;
    el('rect', { x: 0, y: sh * 0.06, width: cw, height: ch, rx: sh * 0.06, fill: 'rgba(0,0,0,0.45)' }, knob);
    if (e.style === this.S.fader.FaderWedge) {   // a wedge cap in its colour: flat over its upper 0.4, its front sloping away in shade
      const col = e.colour || 0xffa8a8a2;
      el('rect', { x: 0, y: 0, width: cw, height: ch, rx: sh * 0.06, fill: hex(col), stroke: darker(col, 0.6), 'stroke-width': Math.max(0.1, sh * 0.015) }, knob);
      if (vert) el('rect', { x: 0, y: ch * 0.4, width: cw, height: ch * 0.6, fill: 'rgba(0,0,0,0.25)' }, knob);
      else el('rect', { x: cw * 0.4, y: 0, width: cw * 0.6, height: ch, fill: 'rgba(0,0,0,0.25)' }, knob);
    } else el('rect', { x: 0, y: 0, width: cw, height: ch, rx: sh * 0.06, fill: 'url(#kitFaderCap)', stroke: '#4a4a4a', 'stroke-width': Math.max(0.1, sh * 0.015) }, knob);
    for (let i = -2; i <= 2 && e.style !== this.S.fader.FaderWedge; i++) {
      const t = i * cap * 0.12;
      if (vert) el('line', { x1: 0.2, y1: ch / 2 + t, x2: cw - 0.2, y2: ch / 2 + t, stroke: '#050505', 'stroke-width': Math.max(0.1, cap * 0.03) }, knob);
      else el('line', { x1: cw / 2 + t, y1: 0.2, x2: cw / 2 + t, y2: ch - 0.2, stroke: '#050505', 'stroke-width': Math.max(0.1, cap * 0.03) }, knob);
    }
    if (rg) el('title', {}, g).textContent = rg.name;
    const frac = () => rg ? Math.min(1, Math.max(0, (this.value(e) - rg.min) / (rg.max - rg.min || 1))) : 0;
    const show = () => {
      const f = frac();
      if (vert) knob.setAttribute('transform', `translate(${e.x} ${e.y + (1 - f) * len})`);
      else knob.setAttribute('transform', `translate(${e.x + f * len} ${e.y})`);
    };
    g.addEventListener('pointerdown', (ev) => {
      if (!rg) return;
      ev.preventDefault();
      g.setPointerCapture(ev.pointerId);
      const box = this.svg.getBoundingClientRect(), px = box.width / this.L.width;   // screen px per mm
      const p0 = vert ? ev.clientY : ev.clientX, f0 = frac();
      const move = (m) => {
        const d = ((vert ? p0 - m.clientY : m.clientX - p0) / px) / (len || 1) * (m.shiftKey ? 0.2 : 1);
        this.setValue(e, rg.min + Math.min(1, Math.max(0, f0 + d)) * (rg.max - rg.min));
        show();
      };
      const up = () => { g.removeEventListener('pointermove', move); g.removeEventListener('pointerup', up); };
      g.addEventListener('pointermove', move);
      g.addEventListener('pointerup', up);
    });
    g.addEventListener('dblclick', () => { if (rg) { this.setValue(e, rg.def); show(); } });
    this.knobs.push(show);
    show();
  }

  toggle(parent, e) {
    const cx = e.x + e.w / 2, cy = e.y + e.h / 2;
    const g = el('g', { class: 'switch' + (e.param || e.id >= 0 ? ' live' : '') }, parent);
    const S = this.S.switch;
    if (e.style === S.SlideLeftOn || e.style === S.SlideRightOn) { this.slide(g, e); return; }
    // sized from the element, as the JUCE editor draws it; a sideways one (styles 4, 5) is the upright one
    // turned a quarter clockwise, so its up is right
    const side = e.style === S.ThrowRightOn || e.style === S.ThrowLeftOn, across = side ? e.h : e.w, along = side ? e.w : e.h;
    const t = side ? el('g', { transform: `rotate(90 ${cx} ${cy})` }, g) : g;
    const len = along * 0.4, wid = across * 0.24;
    el('circle', { cx, cy, r: across * 0.3, fill: 'url(#kitNut)' }, t);
    el('circle', { cx, cy, r: across * 0.185, fill: '#3a3a38' }, t);
    const lever = el('rect', { x: cx - wid / 2, width: wid, height: len, rx: wid * 0.45, fill: 'url(#kitLever)' }, t);
    const tip = el('circle', { cx, r: wid * 0.625, fill: '#f8f8f6' }, t);
    const rg = this.range(e);
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      const upOn = e.style === S.SwitchUpOn || e.style === S.ThrowRightOn;
      const on = (e.param || e.id >= 0) ? this.value(e) > 0.5 : upOn;
      const upPos = on === upOn;
      lever.setAttribute('y', upPos ? cy - len * 0.95 : cy - len * 0.05);
      tip.setAttribute('cy', upPos ? cy - len * 0.95 + wid / 2 : cy + len * 0.95 - wid / 2);
    };
    g.addEventListener('click', () => {
      if (!(e.param || e.id >= 0)) return;
      this.setValue(e, this.value(e) > 0.5 ? 0 : 1);
      show();
    });
    this.switches.push(show);
    show();
  }

  // a horizontal slide switch (SlideLeftOn / SlideRightOn), as the JUCE editor draws it
  slide(g, e) {
    el('rect', { x: e.x, y: e.y, width: e.w, height: e.h, rx: 0.3, fill: '#050505', stroke: '#34363a', 'stroke-width': 0.12 }, g);
    const sw = e.w * 0.52, kh = e.h * 0.9;
    const knob = el('g', {}, g);
    el('rect', { x: 0, y: e.y + (e.h - kh) / 2, width: sw, height: kh, rx: 0.25, fill: '#2c2d30' }, knob);
    for (let i = 1; i < 7; i++)
      el('rect', { x: sw * i / 7 - 0.06, y: e.y + e.h * 0.2, width: 0.12, height: e.h * 0.6, fill: '#0a0a0b' }, knob);
    const rg = this.range(e);
    if (rg) el('title', {}, g).textContent = rg.name;
    const show = () => {
      const on = (e.param || e.id >= 0) ? this.value(e) > 0.5 : false;
      const left = on === (e.style === this.S.switch.SlideLeftOn);
      knob.setAttribute('transform', `translate(${left ? e.x : e.x + e.w - sw} 0)`);
    };
    g.addEventListener('click', () => {
      if (!(e.param || e.id >= 0)) return;
      this.setValue(e, this.value(e) > 0.5 ? 0 : 1);
      show();
    });
    this.switches.push(show);
    show();
  }

  // a parameter or input changed elsewhere (easy mode, adopt, presets)
  sync() { for (const f of this.knobs) f(); for (const f of this.switches) f(); }

  update(st) {
    const valid = !!st.valid;
    const level = (id) => (valid && id >= 0 && st.leds && id < st.leds.length ? st.leds[id] / 255 : 0);
    for (const { e, id, c2 } of this.leds) {
      let lv = level(id);
      if (c2 && id >= 0) {   // the brighter of its two colours shows
        const lv2 = level(id + 1);
        e.style.setProperty('--c', lv2 > lv ? c2[1] : c2[0]);
        lv = Math.max(lv, lv2);
      }
      e.style.setProperty('--lv', lv);
      e.classList.toggle('on', lv > 0);
    }
    for (const d of this.digits) {
      const v = valid && st.digits ? st.digits[d.id] || 0 : 0;
      for (const s of d.segs) s.p.classList.toggle('on', !!(v >> s.bit & 1));
    }
    for (const a of this.alphas) {
      const txt = valid && st.alpha ? st.alpha : '';
      let at = a.id;
      a.cells.forEach((cell) => {
        let ch = at < txt.length ? txt.charCodeAt(at++) : 32, dp = false;
        if (a.dots && ch === 46) { ch = 32; dp = true; }
        else if (a.dots && txt.charCodeAt(at) === 46) { dp = true; at++; }
        if (ch >= 97 && ch <= 122) ch -= 32;
        const bits = ch >= 32 && ch < 96 ? ALPHA14[ch - 32] : 0;
        cell.forEach((ln, k) => ln.classList.toggle('on', !!(bits >> k & 1)));
        if (cell.dp) cell.dp.classList.toggle('on', dp);
      });
    }
    const W = this.L.pixelW, H = this.L.pixelH;
    for (const p of this.pixels) {
      const px = valid && W > 0 && H > 0 && st.pixels && st.pixels.length >= W * H ? st.pixels : '';
      if (px === p.shown) continue;   // redrawn only when a dot changes
      p.shown = px;
      const e = p.e, fill = e.size > 0 ? e.size : 0.84, dx = e.w / Math.max(1, W), dy = e.h / Math.max(1, H), w = dx * fill, h = dy * fill;
      const ox = e.x + dx * (1 - fill) / 2, oy = e.y + dy * (1 - fill) / 2;
      let d = '', dn = '', df = '';
      const rect = (x, y, rw, rh) => `M${x.toFixed(3)} ${y.toFixed(3)}h${rw.toFixed(3)}v${rh.toFixed(3)}h${(-rw).toFixed(3)}z`;
      for (let y = 0; px && y < H; y++)
        for (let x = 0; x < W; x++) {
          if (px.charCodeAt(y * W + x) !== 49) continue;   // '1'
          const X = ox + x * dx, Y = oy + y * dy;
          d += rect(X, Y, w, h);
          if (p.lit) {
            dn += rect(X - dx * 0.3, Y - dy * 0.3, w + dx * 0.6, h + dy * 0.6);
            df += rect(X - dx * 0.8, Y - dy * 0.8, w + dx * 1.6, h + dy * 1.6);
          } else dn += rect(X + dx * 0.2, Y + dy * 0.2, w, h);
        }
      p.dots.setAttribute('d', d);
      p.near.setAttribute('d', dn);
      if (p.far) p.far.setAttribute('d', df);
    }
    const held = new Set(st.held || []);
    for (const [id, g] of this.keys) g.classList.toggle('driver', held.has(id));
    const locked = new Set(st.locked || []);
    for (const [id, g] of this.keys) g.classList.toggle('locked', locked.has(id));
  }
}

// gradients shared by every panel (once per page)
export function panelDefs() {
  if (document.getElementById('kitPanelDefs')) return;
  const svg = el('svg', { id: 'kitPanelDefs', width: 0, height: 0, style: 'position:absolute' });
  const defs = el('defs', {}, svg);
  const rg = el('radialGradient', { id: 'kitKnobSkirt', cx: '35%', cy: '30%', r: '80%' }, defs);
  el('stop', { offset: '0%', 'stop-color': '#e6e6e2' }, rg);
  el('stop', { offset: '100%', 'stop-color': '#6c6d6e' }, rg);
  const cg = el('linearGradient', { id: 'kitKnobCap', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#f4f4f2' }, cg);
  el('stop', { offset: '100%', 'stop-color': '#9a9b9c' }, cg);
  const ng = el('linearGradient', { id: 'kitNut', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#c8c8c4' }, ng);
  el('stop', { offset: '100%', 'stop-color': '#5a5a58' }, ng);
  const fg = el('linearGradient', { id: 'kitFaderCap', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#3a3a3a' }, fg);
  el('stop', { offset: '100%', 'stop-color': '#101010' }, fg);
  const lg = el('linearGradient', { id: 'kitLever', x1: 0, y1: 0, x2: 1, y2: 0 }, defs);
  el('stop', { offset: '0%', 'stop-color': '#f0f0ee' }, lg);
  el('stop', { offset: '100%', 'stop-color': '#7a7a78' }, lg);
  document.body.prepend(svg);
}
