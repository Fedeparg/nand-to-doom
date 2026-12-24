// The film, one frame at a time: film.seek(n) draws frame n and resolves when it is on the canvas. Nothing here
// knows what time it is; the same n gives the same picture. promo/render asks for the frames.
//
// Everything moves in one of two ways, by one curve: what is new comes out of an edge (`reveal`, the layers) or is drawn
// along its line (wires, gates), and what a scene ends with turns into what the next one starts with (`between`). A text
// does not move while it is there to be read, and leaves as it came.
//
// To look at it by hand: promo/render --serve, then index.html#SECONDS.

const FPS = 30, W = 1920, H = 1080;
const BG = "#14161a", PANEL = "#0b0c0e", TEXT = "#d8dce2", SOFT = "#b9bfc9", DIM = "#8b929d", LINE = "#2c3038", ACCENT = "#e0a63a", BOX = "#181b20", GREY = "#59606c";
const LEFT = 110;  // of the column of text; what is shown goes to the right of it, from RIGHT on
const RIGHT = 820;
const GATES = 103564, FLOPS = 6132, FILES = 162;

const canvas = document.getElementById("screen");
const c = canvas.getContext("2d", { alpha: false });

// ---- time ----
const clamp = (x, a = 0, b = 1) => Math.min(b, Math.max(a, x));
const ramp = (t, from, long) => clamp((t - from) / long);
const mix = (a, b, x) => a + (b - a) * x;
// The curve: cubic-bezier(.3, 0, .1, 1), a quick start and a long arrival.
function ease(x) {
  if (x <= 0 || x >= 1) return clamp(x);
  let low = 0, high = 1;
  for (let i = 0; i < 24; i++) {
    const u = (low + high) / 2;
    if (3 * (1 - u) ** 2 * u * 0.3 + 3 * (1 - u) * u * u * 0.1 + u ** 3 < x) low = u; else high = u;
  }
  return 3 * (1 - low) * low * low + low ** 3;
}
const soft = (t, from, long) => ease(ramp(t, from, long));
const RISE = 0.45, STEP = 0.09, CARRY = 0.7, LEAVE = 0.25; // seconds: a line's arrival, from one line to the next, from a shape to another, the end of the labels of a diagram
const GO = 0.2, AFTER = 0.04;                      // a line's end, and from one line to the next
const going = (s, i) => s.long - 0.28 + i * AFTER; // when line i of a scene's text leaves
const leaving = (t, s) => 1 - ramp(t, s.long - LEAVE, LEAVE);

// ---- drawing ----
function alpha(a, draw) {
  if (a <= 0) return;
  c.save();
  c.globalAlpha *= a;
  draw();
  c.restore();
}

function type({ size = 44, weight = 400, font = "Sans", spacing = 0 }) {
  c.font = `${weight} ${size}px ${font}`;
  c.letterSpacing = `${spacing}px`;
}
function text(string, x, y, style = {}) {
  type(style);
  c.fillStyle = style.color ?? TEXT;
  c.textAlign = style.align ?? "left";
  c.textBaseline = "alphabetic";
  c.fillText(string, x, y);
}
const TITLE = { size: 72, weight: 500, spacing: -1 };

// A line of text that rises out of its own base line and, from `out` on, goes on up out of its own height.
function reveal(t, at, string, x, y, style = {}, out = Infinity) {
  const come = soft(t, at, RISE), gone = 1 - ease(1 - ramp(t, out, GO)), size = style.size ?? 44;
  if (come <= 0 || gone >= 1) return;
  alpha(come * (1 - gone), () => {
    if (come < 1 || gone > 0) { c.beginPath(); c.rect(0, y - size * 1.1, W, size * 1.42); c.clip(); }
    text(string, x, y + (1 - come - gone) * size * 0.9, style);
  });
}
// The same with a number in the place of {…}, with all the digits of its last value, so that the rest stays where it is.
function counting(t, at, string, value, last, x, y, style, out) {
  const digits = thousands(10 ** String(last).length + Math.round(value)).replace(/^1,?/, "");
  const zeros = Math.min(digits.length - 1, digits.match(/^[0,]*/)[0].length);
  const parts = [[digits.slice(0, zeros), "#3a3f49"], [digits.slice(zeros) + string.replace(/\{\w+\}/, ""), style.color]];
  for (const [part, color] of parts) {
    reveal(t, at, part, x, y, { ...style, color }, out);
    type(style);
    x += c.measureText(part).width;
  }
}

// A title and at most one line under it, in the column at the left.
function column(t, s, count) {
  const { title, line } = s.text, at = 0.05;
  let y = 540 - (title.length * 84 + (line ? 76 : 0)) / 2 + 62;
  title.forEach((string, i) => {
    if (string.includes("{")) counting(t, at + i * STEP, string, count, GATES, LEFT, y, TITLE, going(s, i));
    else reveal(t, at + i * STEP, string, LEFT, y, TITLE, going(s, i));
    y += 84;
  });
  if (line) reveal(t, at + 0.3, line, LEFT, y + 4, { color: SOFT }, going(s, title.length));
}
// The same above a frame. `end`: when it leaves, if not with the scene.
function heading(t, s, x, { y = s.text.line ? 88 : 125, at = 0.05, end = s.long } = {}) {
  reveal(t, at, s.text.title, x, y, TITLE, end - 0.28);
  if (s.text.line) reveal(t, at + 0.2, s.text.line, x, y + 64, { color: SOFT }, end - 0.28 + AFTER);
}

// A line drawn from its first point on, as far as `part`.
function wire(points, { part = 1, color = GREY, width = 4 } = {}) {
  if (part <= 0) return;
  let long = 0;
  points.forEach(([x, y], i) => { if (i) long += Math.hypot(x - points[i - 1][0], y - points[i - 1][1]); });
  c.beginPath();
  points.forEach(([x, y], i) => (i ? c.lineTo(x, y) : c.moveTo(x, y)));
  c.strokeStyle = color;
  c.lineWidth = width;
  c.lineJoin = "round";
  if (part < 1) c.setLineDash([long * part, long * 2]);
  c.stroke();
  c.setLineDash([]);
}

// ---- shapes that turn into others: { x, y, w, h, left, right } with the radii of the corners at each side ----
const between = (a, b, p) => Object.fromEntries(["x", "y", "w", "h", "left", "right"].map((k) => [k, mix(a[k] ?? 6, b[k] ?? 6, p)]));
function outline({ x, y, w, h, left = 6, right = 6 }) {
  c.beginPath();
  c.roundRect(x, y, w, h, [left, right, right, left]);
}
function plate(shape, { fill, stroke, width = 2, dash = [] }) {
  outline(shape);
  if (fill) { c.fillStyle = fill; c.fill(); }
  if (stroke) { c.strokeStyle = stroke; c.lineWidth = width; c.setLineDash(dash); c.stroke(); c.setLineDash([]); }
}
function blend(a, b, p) { // of two colours, #rrggbb
  const part = (s, i) => parseInt(s.slice(1 + 2 * i, 3 + 2 * i), 16);
  return `rgb(${[0, 1, 2].map((i) => Math.round(mix(part(a, i), part(b, i), p))).join()})`;
}

// Pictures that belong to one frame: only the last few are kept.
const kept = new Map();
async function picture(url) {
  if (!kept.has(url)) {
    const image = new Image();
    image.src = url;
    kept.set(url, image.decode().then(() => image, () => { kept.delete(url); throw new Error(`cannot load ${url}`); }));
    if (kept.size > 8) kept.delete(kept.keys().next().value);
  }
  return kept.get(url);
}
const number = (n, digits = 5) => String(n).padStart(digits, "0");
const thousands = (n) => String(Math.round(n)).replace(/\B(?=(\d{3})+$)/g, ",");

// ---- the footage: what promo/record filmed, inside a plain frame. Only the camera moves. ----
const VIEW = { x: LEFT, y: 190, w: 1700, h: 850 };
const DOOM = { x: 320, y: 215, w: 1280, h: 800 };   // 320 x 200 pixels, each of 5 x 5 in the footage: shown at 4 x 4, all of them equal

// What the camera sees, in the pixels of the footage; `r`: how many of them a CSS pixel has, `b`: the machine's screen.
const toward = (a, b, p) => { // the size changes by a constant factor, and the camera seems to go straight
  const w = Math.exp(mix(Math.log(a.w), Math.log(b.w), p)), along = a.w === b.w ? p : (a.w - w) / (a.w - b.w);
  return { x: mix(a.x, b.x, along), y: mix(a.y, b.y, along), w, h: w * mix(a.h / a.w, b.h / b.w, along) };
};
const CAMERA = {
  page: (t, b, r) => toward({ x: 0, y: 0, w: 1200 * r, h: 600 * r }, { x: b.x, y: b.y, w: b.w, h: b.w / 2 }, soft(t, 0.8, 1.7)),
  shell: (t, b, r) => ({ x: 122 * r, y: mix(65, 89, soft(t, ANSWER, 0.8)) * r, w: 1200 * r / 2.8, h: 600 * r / 2.8 }),
  story: (t, b, r) => toward({ x: b.x, y: b.y, w: b.w, h: b.w / 2 }, { x: b.x + 111 * r, y: b.y + 89 * r, w: 387 * r, h: 193.5 * r }, soft(t, 0.5, 1.4)),
  doom: (t, b) => b,
};
// The console in the shot of the shell, in CSS pixels: when the program answers, where the line of the command begins, and the cursor at the end.
const ANSWER = 1.6, COMMAND = 159.5, CURSOR = { x: 190, y: 213, w: 4.7, h: 15.5 };

// Draws it, and returns how a place of the page, in CSS pixels, is found on the canvas.
async function footageIn(shape, id, t, a, { smooth = id !== "doom", from = 0.5 } = {}) {
  const [part, name, first] = scenes[id].shots[0];
  const shot = footage[part].shots.find((x) => x.name === name);
  const n = clamp(Math.round((first + t) * FPS), 0, shot.frames - 1);
  const image = await picture(`footage/${part}/${number(shot.first + n)}.png`);
  const r = image.width / 1200;
  const [x, y, w, h] = shot.screen[n].slice(0, 4).map((v) => v * r);
  const see = CAMERA[id](t, { x, y, w, h }, r);
  // While the frame has another shape than the camera's picture, the picture fills it and what is left over is cut; `from`: 0, at the right only.
  const sw = Math.min(see.w, see.h * shape.w / shape.h), sh = sw * shape.h / shape.w;
  const [sx, sy] = [see.x + (see.w - sw) * from, see.y + (see.h - sh) / 2];
  alpha(a, () => {
    outline(shape);
    c.clip();
    c.imageSmoothingEnabled = smooth;
    c.imageSmoothingQuality = "high";
    c.drawImage(image, sx, sy, sw, sh, shape.x, shape.y, shape.w, shape.h);
  });
  const k = shape.w / sw * r;
  return ({ x, y, w = 0, h = 0 }) => ({ x: shape.x + (x - sx / r) * k, y: shape.y + (y - sy / r) * k, w: w * k, h: h * k });
}
// The console, and from the program's answer on a veil over all that is above the command: a light on the rest.
async function consoleIn(shape, t, a) {
  const place = await footageIn(shape, "shell", t, a, { from: 0 });
  alpha(a * 0.6 * soft(t, ANSWER, 0.35), () => {
    outline(shape);
    c.clip();
    c.fillStyle = PANEL;
    c.fillRect(shape.x, shape.y, shape.w, place({ x: 0, y: COMMAND }).y - shape.y);
  });
  return place;
}
const FRAME = { stroke: "#3a3f49" };

// ---- the scenes: (t: seconds since the scene began, s: its entry in story.json) ----
const draw = {};

// The pictures of the GIF, one every 40,000 cycles. Not at a constant pace: quickly where little changes, slowly where the walls,
// the floor and the ceiling cover the title picture. In the 26th the first beam is across its figure.
const CAPTURE = { x: 600, y: 60, w: 1280, h: 800 };
const PACE = [[0, 26], [1.2, 38], [1.8, 58], [5, 78], [9.6, 101]];
async function captureIn(shape, t) {
  const i = clamp(PACE.findIndex(([at]) => at > t), 1, PACE.length - 1), next = t >= PACE.at(-1)[0] ? PACE.length - 1 : i;
  const [[t0, n0], [t1, n1]] = [PACE[next - 1], PACE[next]];
  const image = await picture(`media/circuit/${number(Math.min(circuit.frames - 1, Math.round(mix(n0, n1, ramp(t, t0, t1 - t0)))))}.png`);
  c.save();
  outline(shape);
  c.clip();
  c.imageSmoothingEnabled = false;
  c.drawImage(image, shape.x, shape.y, shape.w, shape.h);
  c.restore();
}
draw.opening = async (t, s) => {
  await captureIn(CAPTURE, t);
  plate(CAPTURE, FRAME);
  s.text.title.forEach((line, i) => reveal(t, -1, line, LEFT, 336 + i * 86, TITLE, going(s, i)));
  s.text.authors.forEach((line, i) => reveal(t, -1, line, LEFT, 606 + i * 58, { color: ACCENT }, going(s, i)));
  alpha(leaving(t, s), () => {
    text(s.text.caption, CAPTURE.x, 926);
    text(s.text.note, CAPTURE.x, 984, { color: SOFT });
  });
};

draw.page = async (t, s) => {
  const shape = between(CAPTURE, VIEW, soft(t, 0, CARRY));
  plate(shape, { fill: PANEL });
  if (t < 0.25) { c.save(); c.globalAlpha = 1 - ramp(t, 0, 0.25); await captureIn(shape, 99); c.restore(); }
  await footageIn(shape, "page", t, ramp(t, 0.08, 0.3));
  plate(shape, FRAME);
  heading(t, s, VIEW.x, { at: 0.25 }); // when the frame has left its place
};

// A NAND gate with its left side at x, its axis at y; size 1 is 40 x 24 with the bubble, as in web/about.html.
const body = (x, y, k) => ({ x, y: y - 12 * k, w: 26 * k, h: 24 * k, left: 0, right: 12 * k });
const pen = (k) => k * mix(2.3, 0.9, clamp((k - 2) / 12));
function bubble(x, y, k, lit = 0) {
  c.beginPath();
  c.arc(x + 29 * k, y, 3 * k, 0, 2 * Math.PI);
  c.fillStyle = blend(BOX, ACCENT, lit);
  c.fill();
  c.strokeStyle = ACCENT; c.lineWidth = pen(k);
  c.stroke();
}
function nand(x, y, k, { lit = 0, part = 1, bubble: shown = part } = {}) {
  if (part <= 0) return;
  alpha(clamp(part * 2), () => plate(body(x, y, k), { fill: BOX }));
  plate(body(x, y, k), { stroke: ACCENT, width: pen(k), dash: part < 1 ? [90 * k * part, 200 * k] : [] });
  alpha(shown, () => bubble(x, y, k, lit));
}

// The one gate, large: 14 times its size, at the centre of the right half.
const BIG = { x: 1130, y: 540, k: 14 };
const INPUTS = [[0, 0], [0, 1], [1, 0], [1, 1]];

draw.gate = async (t, s) => {
  const { x, y, k } = BIG;
  // A change of the inputs runs along their wires, and only then the output answers.
  const n = clamp(Math.floor((t - 1.2) / 0.9), 0, 3), since = t - 1.2 - 0.9 * n;
  const now = INPUTS[n], was = INPUTS[Math.max(0, n - 1)];
  const result = ([a, b]) => (a && b ? 0 : 1);
  const signal = (points, before, after, from, drawn) => {
    wire(points, { part: drawn, color: before ? ACCENT : GREY, width: 7 });
    if (before !== after) wire(points, { part: ramp(since, from, 0.18), color: after ? ACCENT : GREY, width: 7 });
  };
  const bit = (value, bx, by) => text(value, bx, by + 26, { size: 76, font: "Mono", color: value ? ACCENT : DIM, align: "center" });
  const wires = leaving(t, s);
  alpha(wires, () => { // drawn from the gate outwards, once it has arrived; each digit when its wire is there
    [-84, 84].forEach((dy, i) => {
      const drawn = soft(t, 0.55, 0.35);
      if (drawn < 1) wire([[x, y + dy], [x - 190, y + dy]], { part: drawn, width: 7 });
      else signal([[x - 190, y + dy], [x, y + dy]], was[i], now[i], 0, 1);
      alpha(ramp(t, 0.8, 0.2), () => bit(now[i], x - 240, y + dy));
    });
    const answered = since > 0.3 ? now : was;
    signal([[x + 32 * k, y], [x + 32 * k + 130, y]], result(was), result(now), 0.2, soft(t, 0.75, 0.3));
    alpha(ramp(t, 0.95, 0.2), () => bit(result(answered), x + 32 * k + 180, y));
  });
  const p = soft(t, 0, CARRY);
  if (p < 1) {
    const shape = between({ ...VIEW }, body(x, y, k), p);
    plate(shape, { fill: BOX });
    await footageIn(shape, "page", scenes.page.long + t, 1 - ramp(t, 0, 0.3));
    plate(shape, { stroke: blend("#3a3f49", ACCENT, p), width: mix(2, pen(k), p) });
  } else nand(x, y, k, { lit: wires * mix(result(was), result(now), ramp(since, 0.18, 0.1)), bubble: 0 });
  alpha(ramp(t, 0.6, 0.2), () => bubble(x, y, k, wires * mix(result(was), result(now), ramp(since, 0.18, 0.1))));
  column(t, s);
};

// Four gates as an exclusive or; coordinates as in web/about.html, of a drawing of 400 x 150. The last number: when each one comes.
const XOR = [[110, 75, 0], [210, 35, 1.24], [210, 115, 1.24], [310, 75, 1.76]];
const XOR_WIRES = [[[[34, 29], [210, 29]], 0.65], [[[70, 29], [70, 69], [110, 69]], 0.78], [[[34, 121], [210, 121]], 0.65], [[[70, 121], [70, 81], [110, 81]], 0.78],
  [[[142, 75], [175, 75]], 0.98], [[[175, 75], [175, 41], [210, 41]], 1.1], [[[175, 75], [175, 109], [210, 109]], 1.1],
  [[[242, 35], [280, 35], [280, 69], [310, 69]], 1.56], [[[242, 115], [280, 115], [280, 81], [310, 81]], 1.56], [[[342, 75], [366, 75]], 2.08]];
const CIRCUIT = { x: 900, y: 470, k: 2.15 };

function xor(ox, oy, k, t = 99, { pulse = 0 } = {}) {
  const wires = (color, still) => XOR_WIRES.forEach(([points, at]) => wire(points.map(([x, y]) => [ox + x * k, oy + y * k]), { part: still ? 1 : soft(t, at, 0.45), width: 2.1 * k, color }));
  wires(GREY);
  for (const [x, y, at] of [[70, 29, 0.78], [70, 121, 0.78], [175, 75, 1.1]]) alpha(ramp(t, at, 0.1), () => { c.beginPath(); c.arc(ox + x * k, oy + y * k, 3.6 * k, 0, 7); c.fillStyle = GREY; c.fill(); });
  if (pulse > 0 && pulse < 1) for (const [long, strong] of [[70, 0.35], [45, 0.5], [25, 1]]) alpha(strong, () => { // from the inputs to the output, brighter at its head
    const head = mix(34, 366 + 70, pulse);
    c.beginPath();
    c.rect(ox + (head - long) * k, oy, long * k, 150 * k);
    c.clip();
    wires(ACCENT, true);
  });
  const label = { size: 20.5 * k, font: "Mono" };
  alpha(soft(t, 0.5, 0.4), () => { text("a", ox + 18 * k, oy + 35 * k, label); text("b", ox + 18 * k, oy + 127 * k, label); });
  alpha(soft(t, 2.2, 0.4), () => text("s", ox + 373 * k, oy + 82 * k, label));
  for (const [x, y, at] of XOR.slice(1)) nand(ox + x * k, oy + y * k, k, { part: soft(t, at, 0.5) });
}

const CODE = { x: 1010, y: 210, w: 640, h: 150 };
draw.language = (t, s) => {
  const move = soft(t, 0, CARRY);
  const { x, y, k } = CIRCUIT;
  xor(x, y, k, t, { pulse: ramp(t, 2.9, 0.9) });
  nand(mix(BIG.x, x + XOR[0][0] * k, move), mix(BIG.y, y + XOR[0][1] * k, move), mix(BIG.k, k, move));
  alpha(leaving(t, s), () => {
    alpha(soft(t, 0.1, 0.35), () => plate(CODE, { fill: PANEL, stroke: LINE }));
    const style = { size: 72, font: "Mono" };
    type(style);
    let left = CODE.x + (CODE.w - c.measureText(s.text.code).width) / 2;
    for (const part of s.text.code.split(/(a \^ b)/)) { // what the circuit is, in amber
      reveal(t, 0.25, part, left, CODE.y + 99, { ...style, color: part === "a ^ b" ? ACCENT : SOFT });
      type(style);
      left += c.measureText(part).width;
    }
  });
  column(t, s);
};

// One dot for each gate and each flip-flop, 3 pixels from one to the next; the flip-flops, spread evenly among the gates.
const FIELD = { x: 838, y: 55, across: 340, pitch: 3 };
let field = null;
function dots() {
  if (field) return field;
  const all = GATES + FLOPS, down = Math.ceil(all / FIELD.across);
  const sheet = new OffscreenCanvas(FIELD.across * FIELD.pitch, down * FIELD.pitch);
  field = { down, order: new Float32Array(all), flop: new Uint8Array(all), sheet, on: sheet.getContext("2d") };
  const noise = (i) => Math.abs(Math.sin(i * 12.9898) * 43758.5453) % 1;
  for (let i = 0; i < FLOPS; i++) { // one in each of as many equal stretches, somewhere in it
    const [from, to] = [i, i + 1].map((v) => Math.floor((v * all) / FLOPS));
    field.flop[from + Math.floor(noise(i + 0.5) * (to - from))] = 1;
  }
  // They appear from the middle outwards.
  const [mx, my] = [FIELD.across / 2, down / 2];
  const far = Math.hypot(mx, my);
  for (let i = 0; i < all; i++) field.order[i] = clamp((Math.hypot(i % FIELD.across - mx, Math.floor(i / FIELD.across) - my) / far) * 0.85 + noise(i) * 0.15);
  return field;
}
const fieldShape = () => ({ x: FIELD.x, y: FIELD.y, w: dots().sheet.width, h: dots().sheet.height, left: 0, right: 0 });

function drawDots(part) { // on the sheet, the dots whose turn is before `part`; returns how many of them are gates
  const { order, flop, sheet, on } = dots();
  const image = on.createImageData(sheet.width, sheet.height);
  const pixels = new Uint32Array(image.data.buffer);
  const wide = image.width;
  let gates = 0;
  for (let i = 0; i < order.length; i++) {
    const late = part - order[i];
    if (late <= 0) continue;
    if (!flop[i]) gates++;
    const at = Math.floor(i / FIELD.across) * FIELD.pitch * wide + (i % FIELD.across) * FIELD.pitch;
    const bright = 1 + 0.8 * clamp(1 - late / 0.06);        // a dot is brighter while it is new
    const shade = flop[i] ? 1 : 0.7 + 0.3 * (((i * 7919) % 97) / 97);
    const [r, g, b] = (flop[i] ? [240, 178, 62] : [96, 103, 115]).map((v) => Math.min(255, v * bright * shade));
    const color = 0xff000000 | (b << 16) | (g << 8) | r;
    pixels[at] = pixels[at + 1] = pixels[at + wide] = pixels[at + wide + 1] = color;
    if (flop[i]) pixels[at + 2] = pixels[at + wide + 2] = pixels[at + 2 * wide] = pixels[at + 2 * wide + 1] = pixels[at + 2 * wide + 2] = color; // few: a little larger
  }
  on.putImageData(image, 0, 0);
  return gates;
}

draw.chip = (t, s) => {
  const away = soft(t, 0, 0.9);
  const gates = drawDots(1.001 * ramp(t, 0.3, 3.1) ** 1.15);
  c.drawImage(dots().sheet, FIELD.x, FIELD.y);
  const { x, y, k } = CIRCUIT, small = k * (1 - away);
  const { w, h } = fieldShape();
  if (away < 0.99) alpha(1 - ramp(away, 0.75, 0.24), () => {
    const [ox, oy] = [mix(x, FIELD.x + w / 2, away), mix(y, FIELD.y + h / 2, away)];
    xor(ox, oy, small);
    nand(ox + XOR[0][0] * small, oy + XOR[0][1] * small, small);
  });
  const around = soft(t, 3.4, 0.5);
  if (around > 0) {
    const { x, y, w, h } = PACKAGE;
    c.save();
    plate({ ...PACKAGE, left: 6, right: 6 }, { stroke: ACCENT, width: 4, dash: around < 1 ? [2 * (w + h) * around, 2 * (w + h)] : [] });
    c.restore();
    alpha(soft(t, 3.75, 0.3), () => pins(PACKAGE, soft(t, 3.75, 0.3)));
  }
  column(t, s, gates);
};
// The outline that makes a chip of the field of dots.
const PACKAGE = { x: FIELD.x - 12, y: FIELD.y - 12, w: FIELD.across * FIELD.pitch + 23, h: 992 };
function pins({ x, y, w, h }, part) {
  c.strokeStyle = ACCENT;
  c.lineWidth = 6;
  c.beginPath();
  for (let i = 0; i < 8; i++) for (const [from, to] of [[x - 2, -16], [x + w + 2, 16]]) { const at = y + h * (i + 0.5) / 8; c.moveTo(from, at); c.lineTo(from + to * part, at); }
  c.stroke();
}

const PANELS = [0, 1].map((i) => ({ x: RIGHT + i * 550, y: 240, w: 460, h: 560 }));
draw.lockstep = (t, s) => {
  const p = soft(t, 0, CARRY), apart = soft(t, 0.3, 0.55);
  const [one, two] = PANELS, row = 76;
  const left = between(PACKAGE, one, p);
  const right = { ...two, x: mix(one.x, two.x, apart) };
  if (apart > 0) plate(right, { fill: PANEL, stroke: "#3a3f49" });
  plate(left, { fill: PANEL });
  alpha(1 - ramp(t, 0.1, 0.35), () => { // the panel closes over the dots, which stay where they are
    outline(left);
    c.clip();
    c.drawImage(fullField(), FIELD.x, FIELD.y);
  });
  plate(left, { stroke: blend(ACCENT, "#3a3f49", p), width: mix(4, 2, p) });
  alpha(1 - ramp(t, 0, 0.15), () => pins(left, 1));
  const labels = leaving(t, s), style = { size: 40, font: "Mono" };
  alpha(labels, () => {
    reveal(t, 0.35, s.text.left, one.x, one.y - 28, {});
    reveal(t, 0.7, s.text.right, two.x, two.y - 28, {});
    reveal(t, 1.1, s.text.note, one.x, one.y + one.h + 76, { color: ACCENT });
  });
  c.save();
  c.beginPath();
  c.rect(one.x, one.y + 4, two.x + two.w - one.x, one.h - 8);
  c.clip();
  const seen = Math.max(0, t - 0.75) * 4.6, up = Math.max(0, seen - 7) * row;
  trace.forEach(([pc, instruction], i) => {
    const age = seen - i, y = one.y + 64 + i * row - up;
    if (age <= 0) return;
    alpha(clamp(age * 3) * labels, () => { for (const { x } of PANELS) { text(pc.slice(3), x + 42, y, { ...style, color: DIM }); text(instruction, x + 196, y, style); } });
    alpha(clamp(age * 3 - 0.6) * labels, () => text("=", (one.x + one.w + two.x) / 2, y + 4, { size: 56, font: "Mono", color: ACCENT, align: "center" }));
  });
  c.restore();
  column(t, s);
};
let whole = null;
function fullField() { // all the dots, whatever was drawn before
  if (!whole) {
    drawDots(1.1);
    whole = new OffscreenCanvas(dots().sheet.width, dots().sheet.height);
    whole.getContext("2d").drawImage(dots().sheet, 0, 0);
  }
  return whole;
}

const LAYER = (i) => ({ x: RIGHT, y: 846 - i * 118, w: 990, h: 100, left: 8, right: 8 });
const comes = (i) => 0.8 + (i - 1) * 1.065;       // the language model, on a chord
function layer([name, fact], i, last, warm = 0, words = 1) {
  const box = LAYER(i), guest = i === last;
  plate(box, { fill: guest ? blend(BG, "#20252d", warm) : i ? "#20252d" : "#2a303a", stroke: guest ? ACCENT : blend(GREY, ACCENT, warm), width: 3, dash: guest ? [12, 9] : [] });
  alpha(words, () => {
    text(name, box.x + 36, box.y + 66, { size: 46, weight: 500, color: guest ? ACCENT : TEXT });
    if (fact) text(fact, box.x + box.w - 36, box.y + 65, { color: SOFT, align: "right" });
  });
}
draw.software = (t, s) => {
  const { layers } = s.text, last = layers.length - 1;
  const p = soft(t, 0, CARRY), base = LAYER(0);
  if (p < 1) PANELS.forEach((panel, i) => plate(between(panel, { ...base, x: base.x + i * base.w / 2, w: base.w / 2 }, p), { fill: blend(PANEL, "#2a303a", p), stroke: blend("#3a3f49", GREY, p) }));
  // At the end a light goes up the pile: all of it stands on the chip.
  const light = (i) => { const x = ramp(t, 7.5 + i * 0.12, 0.45); return Math.sin(Math.PI * x) ** 2; };
  alpha(ramp(t, CARRY - 0.25, 0.25), () => layer(layers[0], 0, last, light(0)));
  layers.forEach((entry, i) => {
    const come = i ? soft(t, comes(i), 0.55) : 0;
    if (come <= 0) return;
    c.save(); // out of the upper edge of the box below
    c.beginPath();
    c.rect(0, 0, W, LAYER(i - 1).y - 2);
    c.clip();
    c.translate(0, (1 - come) * 118);
    layer(entry, i, last, i === last ? light(i) : Math.max(1 - ramp(t, comes(i) + 0.4, 0.8), light(i)));
    c.restore();
  });
  column(t, s);
};

const GRID = { x: RIGHT, y: 260, cell: 28, size: 22, across: 9, down: 18, step: 377 };
const wide = GRID.across * GRID.cell - 6, high = GRID.down * GRID.cell - 6;
draw.itself = (t, s) => {
  const { x, y, cell, size, across, down, step } = GRID;
  // Of the pile, what the system builds of itself breaks into files; the others go.
  const pile = scenes.software.text.layers, first = 1, final = 4;
  const top = LAYER(final).y, tall = LAYER(first).y + LAYER(first).h - top;
  pile.forEach((entry, i) => {
    const part = i >= first && i <= final;
    alpha(1 - (part ? ramp(t, 0.1, 0.15) : ramp(t, 0, 0.25)), () => {
      if (i > final) c.translate(0, -25 * soft(t, 0, 0.35));
      layer(entry, i, pile.length - 1, 0, part ? 1 - ramp(t, 0, 0.08) : 1);
    });
  });
  const same = (i) => ramp(t, 1.5 + 0.8 * (i / FILES), 0.12);
  for (let g = 0; g < 3; g++) for (let i = 0; i < FILES; i++) {
    const [col, row] = [i % across, Math.floor(i / across)];
    const to = { x: x + g * step + col * cell, y: y + row * cell, w: size, h: size };
    let come;
    if (g === 0) { // the pile, cut in as many pieces
      const p = soft(t, 0.12 * (1 - row / down), CARRY);
      const from = { x: x + col * 110, y: top + row * (tall / down), w: 106, h: tall / down - 4 };
      Object.assign(to, between(from, to, p));
      come = ramp(t, 0.08, 0.12);
    } else {
      come = soft(t, [0, 0.5, 0.85][g] + 0.4 * (i / FILES), 0.25);
      Object.assign(to, { x: to.x + (1 - come) * size / 2, y: to.y + (1 - come) * size / 2, w: size * come, h: size * come });
    }
    if (come <= 0) continue;
    alpha(come, () => { c.fillStyle = blend(GREY, ACCENT, same(i)); c.fillRect(to.x, to.y, to.w, to.h); });
  }
  const labels = leaving(t, s);
  alpha(labels, () => {
    s.text.columns.forEach((how, g) => reveal(t, [0.4, 0.6, 0.9][g], how, x + g * step, y - 32, {}));
    const [from, to, at] = [x + step + wide + 28, x + 2 * step - 28, y + high / 2]; // the second builds the third
    wire([[from, at], [to, at]], { part: soft(t, 0.65, 0.35), width: 4 });
    wire([[to - 16, at - 14], [to, at], [to - 16, at + 14]], { part: soft(t, 0.85, 0.25), width: 4 });
    counting(t, 1.45, s.text.note, FILES * ramp(t, 1.5, 0.9), FILES, x, y + high + 88, { size: 48, color: ACCENT });
  });
  column(t, s);
};

draw.shell = async (t, s) => {
  const { x, y, cell, size, across, step } = GRID;
  const p = soft(t, 0, CARRY);
  const shape = between({ x: x + 2 * step - 6, y: y - 6, w: wide + 12, h: high + 12 }, VIEW, p);
  alpha(ramp(t, 0, 0.2), () => plate(shape, { fill: PANEL }));
  alpha(1 - ramp(t, 0, 0.15), () => {
    const [kx, ky] = [shape.w / (wide + 12), shape.h / (high + 12)];
    c.fillStyle = ACCENT;
    for (let g = 0; g < 3; g++) for (let i = 0; i < FILES; i++) {
      const [cx, cy] = [(i % across) * cell, Math.floor(i / across) * cell];
      if (g < 2) { if (x + g * step + cx + size < shape.x) c.fillRect(x + g * step + cx, y + cy, size, size); }
      else c.fillRect(shape.x + (cx + 6) * kx, shape.y + (cy + 6) * ky, size * kx, size * ky);
    }
  });
  await consoleIn(shape, t, ramp(t, 0.15, 0.2));
  alpha(ramp(t, 0, 0.2), () => plate(shape, FRAME));
  heading(t, s, VIEW.x);
};

draw.story = async (t, s) => { // out of the cursor of the console
  const place = await consoleIn(VIEW, scenes.shell.long - 1 / FPS, 1);
  const shape = between({ ...place(CURSOR), left: 0, right: 0 }, VIEW, soft(t, 0, CARRY));
  plate(shape, { fill: blend(ACCENT, PANEL, ramp(t, 0.03, 0.12)) });
  await footageIn(shape, "story", t, ramp(t, 0.08, 0.15));
  plate(VIEW, FRAME);
  if (t < CARRY) plate(shape, { stroke: blend(ACCENT, "#3a3f49", ramp(t, 0.3, 0.4)), width: 3 });
  heading(t, s, VIEW.x);
};

const FULL = { x: 0, y: -120, w: W, h: 1200, left: 0, right: 0 }; // six times the game's pixels; what is cut is at the top
draw.doom = async (t, s) => {
  const small = { ...DOOM, left: 0, right: 0 }, grown = soft(t, 2.25, 0.8);
  const shape = grown > 0 ? between(small, FULL, grown) : between(VIEW, small, soft(t, 0, 0.55));
  if (t < 0.22) await footageIn(shape, "story", scenes.story.long + t, 1);
  await footageIn(shape, "doom", t, ramp(t, 0, 0.2), { smooth: grown > 0 && grown < 1 });
  if (grown < 1) plate(shape, FRAME);
  heading(t, s, DOOM.x, { y: 105, end: 2.4 });
};

// The mark of the page, as in web/index.html, ten times its size.
const MARK = { x: W / 2 - 64, y: 112, w: 100, h: 90, left: 0, right: 45 };
draw.end = async (t, s) => {
  const x = ramp(t, 0, 0.9), p = x * x * x * (x * (6 * x - 15) + 10); // the longest way of all, so it also starts slowly
  const shape = between(FULL, MARK, p);
  if (t < 0.7) { plate(shape, { fill: BG }); await footageIn(shape, "doom", scenes.doom.long - 1 / FPS, 1 - ramp(t, 0.3, 0.4), { smooth: true }); }
  plate(shape, { stroke: blend("#3a3f49", ACCENT, p), width: mix(2, 13, p) });
  const chord = 5.06;
  alpha(soft(t, 0.8, 0.3), () => {
    c.beginPath(); c.arc(MARK.x + 116, MARK.y + 45, 14, 0, 7);
    c.fillStyle = blend(BG, ACCENT, soft(t, chord, 0.3)); c.fill();
    c.strokeStyle = ACCENT; c.lineWidth = 13; c.stroke();
  });
  const at = (from, string, y, style) => reveal(t, from, string, W / 2, y, { align: "center", ...style });
  const address = { size: 84, font: "Mono", color: ACCENT, spacing: -2 };
  at(0.7, s.text.title, 300, TITLE);
  at(0.85, s.text.try, 456, { color: SOFT });
  at(0.85, s.text.page, 556, address);
  at(1.05, s.text.source, 706, { color: SOFT });
  at(1.05, s.text.repository, 774, { size: 52, font: "Mono", spacing: -1 });
  at(1.25, s.text.credits, 985, { size: 28, color: DIM });
  type(address);
  const wide = c.measureText(s.text.page).width;
  wire([[(W - wide) / 2, 588], [(W + wide) / 2, 588]], { part: soft(t, chord, 0.6), color: ACCENT });
};

// ---- all of it ----
const json = async (url) => {
  const got = await fetch(url);
  if (!got.ok) throw new Error(`${url}: ${got.status}`);
  return got.json();
};
const story = await json("story.json");
const circuit = await json("media/circuit/frames.json");
const trace = (await (await fetch("trace.txt")).text()).split("\n").filter((l) => /^\d /.test(l)).map((l) => l.slice(2).split(" "));
const footage = {};
for (const part of new Set(story.scenes.flatMap((s) => (s.shots ?? []).map(([p]) => p)))) footage[part] = await json(`footage/${part}/shots.json`);
await Promise.all([document.fonts.load("500 40px Sans"), document.fonts.load("400 40px Sans"), document.fonts.load("40px Mono")]);
for (const s of story.scenes) s.long = s.end - s.start;
const scenes = Object.fromEntries(story.scenes.map((s) => [s.id, s]));

async function seek(n) {
  const t = n / FPS;
  const s = story.scenes.find((x) => t < x.end - 1e-6) ?? story.scenes.at(-1);
  c.globalAlpha = 1;
  c.fillStyle = BG;
  c.fillRect(0, 0, W, H);
  await draw[s.id](t - s.start, s);
  return n;
}
window.film = { seek, frames: Math.round(story.scenes.at(-1).end * FPS) };
const show = () => seek(Math.round(Number(location.hash.slice(1) || 0) * FPS));
addEventListener("hashchange", show);
await show();
