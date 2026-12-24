// The film, one frame at a time: film.seek(n) draws frame n and resolves when it is on the canvas. Nothing here
// knows what time it is; the same n gives the same picture. promo/render asks for the frames.
//
// To look at it by hand: promo/render --serve, then index.html#SECONDS.

const FPS = 30, W = 1920, H = 1080;
const BG = "#14161a", PANEL = "#0b0c0e", TEXT = "#d8dce2", DIM = "#8b929d", LINE = "#2c3038", ACCENT = "#e0a63a", BOX = "#181b20", GOOD = "#6cc38a";
const LEFT = 110; // of the column of text; what is shown goes to the right of it
const GATES = 103564, FLOPS = 6132;

const canvas = document.getElementById("screen");
const c = canvas.getContext("2d", { alpha: false });

// ---- time ----
const clamp = (x, a = 0, b = 1) => Math.min(b, Math.max(a, x));
const ramp = (t, from, long) => clamp((t - from) / long);
const ease = (x) => x * x * (3 - 2 * x);
const soft = (t, from, long) => ease(ramp(t, from, long));
const mix = (a, b, x) => a + (b - a) * x;

// ---- drawing ----
function alpha(a, draw) {
  if (a <= 0) return;
  c.save();
  c.globalAlpha *= a;
  draw();
  c.restore();
}

function text(string, x, y, { size = 32, weight = 400, font = "Sans", color = TEXT, align = "left", spacing = 0 } = {}) {
  c.font = `${weight} ${size}px ${font}`;
  c.letterSpacing = `${spacing}px`;
  c.fillStyle = color;
  c.textAlign = align;
  c.textBaseline = "alphabetic";
  c.fillText(string, x, y);
}

// A title and the lines under it, in the column at the left, from the moment `at`; `later`: from a line of the title to the next.
function column(t, title, lines, { at = 0.2, later = 0, out = Infinity, note = "", size = 60 } = {}) {
  const height = title.length * size * 1.15 + 34 + lines.length * 46 + (note ? 66 : 0);
  let line = 540 - height / 2 + size * 0.8;
  const gone = 1 - soft(t, out - 0.45, 0.45);
  title.forEach((s, i) => alpha(soft(t, at + i * later, 0.7) * gone, () => text(s, LEFT, line + i * size * 1.15, { size, weight: 500, spacing: -1 })));
  line += title.length * size * 1.15 + 12;
  lines.forEach((s, i) => alpha(soft(t, at + 0.7, 0.7) * gone, () => text(s, LEFT, line + i * 46, { size: 34, color: "#b9bfc9" })));
  line += lines.length * 46 + 34;
  if (note) alpha(soft(t, at + 1.6, 0.7) * gone, () => text(note, LEFT, line, { size: 26, color: DIM }));
}

function rounded(x, y, w, h, r, fill, stroke, width = 2, dash = []) {
  c.beginPath();
  c.roundRect(x, y, w, h, r);
  if (fill) { c.fillStyle = fill; c.fill(); }
  if (stroke) { c.strokeStyle = stroke; c.lineWidth = width; c.setLineDash(dash); c.stroke(); c.setLineDash([]); }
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

// ---- the scenes: (t: seconds since the scene began, s: its entry in story.json) ----
const draw = {};

// The pictures of the GIF, one every 40,000 cycles from cycle 722,760,000 on; frames.json says how many.
draw.opening = async (t, s) => {
  const n = Math.round(ramp(t, 0.6, 8) * (circuit.frames - 1));
  const image = await picture(`media/circuit/${number(n)}.png`);
  const [x, y, w, h] = [850, 190, 960, 600];
  const gone = 1 - soft(t, s.long - 0.6, 0.6);
  alpha(gone, () => {
    c.imageSmoothingEnabled = false;
    c.drawImage(image, x, y, w, h);
    c.strokeStyle = LINE; c.lineWidth = 2; c.strokeRect(x - 1, y - 1, w + 2, h + 2);
    text(s.text.caption, x, y + h + 50, { size: 28, color: TEXT });
    text(s.text.note.replace("{cycle}", thousands(circuit.first + n * circuit.every)), x, y + h + 92, { size: 24, font: "Mono", color: DIM, spacing: -0.5 });
    s.text.title.forEach((line, i) => text(line, LEFT, 350 + i * 86, { size: 76, weight: 500, spacing: -1.5 }));
    alpha(soft(t, 1.2, 0.8), () => s.text.lines.forEach((line, i) => text(line, LEFT, 512 + i * 56, { size: 42, color: "#b9bfc9" })));
    alpha(soft(t, 3.2, 0.8), () => s.text.authors.forEach((line, i) => text(line, LEFT, 660 + i * 56, { size: 42, color: ACCENT })));
  });
};

draw.parts = async (t, s) => {
  const image = await picture(`media/board/${number(Math.round(t * FPS))}.jpg`);
  alpha(soft(t, 0, 0.6) * (1 - soft(t, s.long - 0.6, 0.6)), () => {
    c.drawImage(image, 0, 0, W, H);
    const shade = c.createLinearGradient(0, 560, 0, H);
    shade.addColorStop(0, "rgba(20,22,26,0)");
    shade.addColorStop(1, "rgba(20,22,26,.92)");
    c.fillStyle = shade;
    c.fillRect(0, 0, W, H);
    alpha(soft(t, 0.4, 0.8), () => text(s.text.title, LEFT, 960, { size: 60, weight: 500, spacing: -1 }));
  });
};

// A NAND gate with its left side at x, its axis at y; size 1 is 40 x 24 with the bubble, as in web/about.html.
function nand(x, y, k, lit = 0) {
  c.save();
  c.translate(x, y);
  c.scale(k, k);
  c.beginPath();
  c.moveTo(0, -12);
  c.lineTo(14, -12);
  c.arc(14, 0, 12, -Math.PI / 2, Math.PI / 2);
  c.lineTo(0, 12);
  c.closePath();
  c.fillStyle = BOX;
  c.strokeStyle = ACCENT;
  c.lineWidth = mix(1.6, 0.9, clamp((k - 4) / 10));
  c.fill();
  c.stroke();
  c.beginPath();
  c.arc(29, 0, 3, 0, 2 * Math.PI);
  c.fillStyle = lit > 0 ? ACCENT : BOX;
  c.fill();
  c.stroke();
  c.restore();
}

function wire(points, on = 0, width = 4) {
  c.beginPath();
  points.forEach(([x, y], i) => (i ? c.lineTo(x, y) : c.moveTo(x, y)));
  c.strokeStyle = on ? ACCENT : "#59606c";
  c.lineWidth = width;
  c.lineJoin = "round";
  c.stroke();
}

// The one gate, large: 14 times its size, at the centre of the right half.
const BIG = { x: 1130, y: 540, k: 14 };
const INPUTS = [[0, 0], [0, 1], [1, 0], [1, 1]];

draw.gate = (t, s) => {
  const [a, b] = INPUTS[clamp(Math.floor((t - 0.9) / 0.95), 0, 3)];
  const out = a && b ? 0 : 1;
  const { x, y, k } = BIG;
  const wires = soft(t, 0.5, 0.7) * (1 - soft(t, s.long - 0.4, 0.4));
  alpha(wires, () => {
    for (const [bit, dy] of [[a, -84], [b, 84]]) {
      wire([[x - 190, y + dy], [x, y + dy]], bit, 7);
      text(bit, x - 240, y + dy + 24, { size: 72, font: "Mono", color: bit ? ACCENT : DIM, align: "center" });
    }
    wire([[x + 32 * k, y], [x + 32 * k + 130, y]], out, 7);
    text(out, x + 32 * k + 180, y + 24, { size: 72, font: "Mono", color: out ? ACCENT : DIM, align: "center" });
  });
  alpha(soft(t, 0.1, 0.8), () => nand(x, y, k, wires > 0.5 && out));
  column(t, s.text.title, s.text.lines, { out: s.long });
};

// Four gates as an exclusive or; coordinates as in web/about.html, of a drawing of 400 x 150.
const XOR = [[110, 75], [210, 35], [210, 115], [310, 75]];
const XOR_WIRES = [[[34, 29], [210, 29]], [[70, 29], [70, 69], [110, 69]], [[34, 121], [210, 121]], [[70, 121], [70, 81], [110, 81]], [[142, 75], [175, 75]],
  [[175, 41], [175, 109]], [[175, 41], [210, 41]], [[175, 109], [210, 109]], [[242, 35], [280, 35], [280, 69], [310, 69]], [[242, 115], [280, 115], [280, 81], [310, 81]], [[342, 75], [366, 75]]];

function xor(ox, oy, k, grown) {
  alpha(grown, () => {
    for (const w of XOR_WIRES) wire(w.map(([x, y]) => [ox + x * k, oy + y * k]), 0, 1.4 * k);
    for (const [x, y] of [[70, 29], [70, 121], [175, 75]]) { c.beginPath(); c.arc(ox + x * k, oy + y * k, 2.6 * k, 0, 7); c.fillStyle = "#59606c"; c.fill(); }
    const label = { size: 14 * k, font: "Mono" };
    text("a", ox + 20 * k, oy + 33 * k, label);
    text("b", ox + 20 * k, oy + 125 * k, label);
    text("a ^ b", ox + 372 * k, oy + 80 * k, label);
    for (const [x, y] of XOR.slice(1)) nand(ox + x * k, oy + y * k, k);
  });
}
const CIRCUIT = { x: 790, y: 545, k: 2.3 };

draw.language = (t, s) => {
  const move = soft(t, 0, 1.1);
  const { x, y, k } = CIRCUIT;
  xor(x, y, k, soft(t, 0.9, 0.8));
  nand(mix(BIG.x, x + XOR[0][0] * k, move), mix(BIG.y, y + XOR[0][1] * k, move), mix(BIG.k, k, move));
  alpha(soft(t, 0.8, 0.8) * (1 - soft(t, s.long - 0.4, 0.4)), () => {
    rounded(830, 175, 980, 300, 10, PANEL, LINE);
    s.text.code.forEach((line, i) => text(line, 866, 238 + i * 48, { size: 29, font: "Mono", color: "#b9bfc9" }));
    const wide = c.measureText("0").width;
    alpha(soft(t, 1.6, 0.5), () => text("a ^ b", 866 + 7 * wide, 238 + 2 * 48, { size: 29, font: "Mono", color: ACCENT }));
  });
  column(t, s.text.title, s.text.lines, { at: 0.5, out: s.long });
};

// One dot for each gate and each flip-flop: 366 in a row, 3 pixels from one to the next.
const FIELD = { x: 720, y: 91, across: 366, pitch: 3 };
let field = null;
function dots() {
  if (field) return field;
  const down = Math.ceil((GATES + FLOPS) / FIELD.across);
  field = { rows: down, order: new Float32Array(GATES + FLOPS), sheets: [] };
  // They appear from the middle outwards. A sheet holds those of one twentieth of the time.
  const [mx, my] = [FIELD.across / 2, down / 2];
  const far = Math.hypot(mx, my);
  for (let i = 0; i < GATES + FLOPS; i++) {
    const x = i % FIELD.across, y = Math.floor(i / FIELD.across);
    const noise = Math.abs(Math.sin(i * 12.9898) * 43758.5453) % 1;
    field.order[i] = clamp((Math.hypot(x - mx, y - my) / far) * 0.85 + noise * 0.15);
  }
  field.sorted = field.order.slice().sort();
  return field;
}

function drawDots(part) { // the dots whose turn is before `part`; returns how many
  const { order, sorted } = dots();
  const image = c.getImageData(FIELD.x, FIELD.y, FIELD.across * FIELD.pitch, field.rows * FIELD.pitch);
  const pixels = new Uint32Array(image.data.buffer);
  const wide = image.width;
  for (let i = 0; i < order.length; i++) {
    const late = part - order[i];
    if (late <= 0) continue;
    const at = Math.floor(i / FIELD.across) * FIELD.pitch * wide + (i % FIELD.across) * FIELD.pitch;
    const bright = 1 + 0.8 * clamp(1 - late / 0.06);        // a dot is brighter while it is new
    const shade = i < GATES ? 0.8 + 0.2 * (((i * 7919) % 97) / 97) : 1;
    const [r, g, b] = (i < GATES ? [108, 115, 127] : [224, 166, 58]).map((v) => Math.min(255, v * bright * shade));
    const color = 0xff000000 | (b << 16) | (g << 8) | r;
    pixels[at] = pixels[at + 1] = pixels[at + wide] = pixels[at + wide + 1] = color;
  }
  c.putImageData(image, FIELD.x, FIELD.y);
  let low = 0, high = sorted.length;
  while (low < high) { const m = (low + high) >> 1; if (sorted[m] < part) low = m + 1; else high = m; }
  return low;
}

draw.chip = (t, s) => {
  const away = soft(t, 0, 0.9);
  const part = mix(0, 1.001, ramp(t, 0.5, 2.3) ** 1.3);
  const seen = part > 0 ? drawDots(part) : 0;
  const { x, y, k } = CIRCUIT, small = k * (1 - away) ** 2;
  const [mx, my] = [FIELD.x + FIELD.across * 1.5, FIELD.y + dots().rows * 1.5];
  if (small > 0.02) {
    const [ox, oy] = [mix(x, mx, away) - 0, mix(y, my, away)];
    alpha(1 - soft(t, 0.5, 0.4), () => { xor(ox, oy, small, 1); nand(ox + XOR[0][0] * small, oy + XOR[0][1] * small, small); });
  }
  const over = soft(t, s.long - 0.45, 0.45); // the sheet of dots is put as it is, without alpha: cover it
  if (over > 0) alpha(over, () => { c.fillStyle = BG; c.fillRect(FIELD.x - 2, 0, W, H); });
  const gates = seen >= GATES + FLOPS ? GATES : Math.round((seen * GATES) / (GATES + FLOPS));
  column(t, s.text.title.map((line) => line.replace("{gates}", thousands(gates))), s.text.lines, { at: 0.4, later: 2.2, out: s.long, note: s.text.note });
};

draw.lockstep = (t, s) => {
  const gone = 1 - soft(t, s.long - 0.45, 0.45);
  const [x, y, w, h, row, gap] = [740, 210, 520, 640, 44, 64];
  const seen = ramp(t, 0.9, 3.3) * 26;
  alpha(soft(t, 0.3, 0.7) * gone, () => {
    [[x, s.text.left], [x + w + gap, s.text.right]].forEach(([left, name]) => {
      rounded(left, y, w, h, 10, PANEL, LINE);
      text(name, left + 4, y - 26, { size: 28, color: TEXT });
    });
    c.save();
    c.beginPath();
    c.rect(x, y + 6, 2 * w + gap, h - 12);
    c.clip();
    const up = Math.max(0, seen - 13) * row;
    trace.forEach(([pc, code, what = ""], i) => {
      const age = seen - i;
      if (age <= 0) return;
      const base = y + 48 + i * row - up;
      alpha(clamp(age * 2), () => {
        for (const left of [x, x + w + gap]) {
          text(pc.slice(3), left + 20, base, { size: 22, font: "Mono", color: DIM });
          text(code, left + 106, base, { size: 22, font: "Mono", color: TEXT });
          text(what, left + 232, base, { size: 22, font: "Mono", color: "#b9bfc9" });
        }
      });
      alpha(clamp((age - 0.6) * 2), () => text("=", x + w + gap / 2, base, { size: 30, font: "Mono", color: ACCENT, align: "center" }));
    });
    c.restore();
    alpha(soft(t, 1.4, 0.7), () => text(s.text.note, x + w + gap / 2, y + h + 58, { size: 30, color: ACCENT, align: "center" }));
  });
  column(t, s.text.title, s.text.lines, { out: s.long, size: 56 });
};

draw.software = (t, s) => {
  const [x, w, h, gap, floor] = [830, 980, 82, 14, 960];
  const gone = 1 - soft(t, s.long - 0.5, 0.5);
  s.text.layers.forEach(([name, fact], i) => {
    const at = i < 3 ? 0.2 + i * 0.25 : 1.3 + (i - 3) * 0.8;
    const come = soft(t, at, 0.7);
    const y = floor - (i + 1) * h - i * gap - (1 - come) * 26;
    const guest = i === s.text.layers.length - 1;
    alpha(come * gone, () => {
      rounded(x, y, w, h, 8, guest ? null : BOX, guest ? ACCENT : i < 3 ? "#59606c" : "#3a3f49", 2, guest ? [10, 8] : []);
      text(name, x + 32, y + 53, { size: 34, weight: 500, color: guest ? ACCENT : TEXT });
      text(fact, x + w - 32, y + 52, { size: 27, color: DIM, align: "right" });
    });
  });
  column(t, s.text.title, s.text.lines, { out: s.long });
};

draw.itself = (t, s) => {
  const gone = 1 - soft(t, s.long - 0.5, 0.5);
  const [x, y, cell, across, step] = [830, 330, 26, 9, 360];
  s.text.columns.forEach(([generation, how], g) => {
    const left = x + g * step;
    const begin = 0.3 + g * 1.15;
    alpha(soft(t, begin, 0.6) * gone, () => {
      text(`generation ${generation}`, left, y - 66, { size: 30, weight: 500 });
      text(how, left, y - 28, { size: 27, color: DIM });
    });
    if (g) alpha(soft(t, begin, 0.5) * gone, () => {
      const [from, to, at] = [left - step + across * cell + 26, left - 28, y + 9 * cell];
      wire([[from, at], [to - 4, at]], 0, 3);
      wire([[to - 16, at - 10], [to - 2, at], [to - 16, at + 10]], 0, 3);
    });
    for (let i = 0; i < 162; i++) {
      const come = clamp((t - begin - 0.2) / 0.9 * 1.15 - (i / 162));
      const same = clamp((t - 3.75) / 0.8 * 1.2 - (i / 162)) * 6;
      if (come <= 0) continue;
      alpha(clamp(come * 7) * gone, () => {
        const [cx, cy] = [left + (i % across) * cell, y + Math.floor(i / across) * cell];
        c.fillStyle = "#59606c";
        c.fillRect(cx, cy, cell - 6, cell - 6);
        alpha(clamp(same), () => { c.fillStyle = ACCENT; c.fillRect(cx, cy, cell - 6, cell - 6); });
      });
    }
  });
  alpha(soft(t, 3.9, 0.7) * gone, () => text(s.text.note, x, y + 18 * cell + 62, { size: 34, color: ACCENT }));
  column(t, s.text.title, s.text.lines, { out: s.long, size: 58 });
};

// ---- the footage: what promo/record filmed, inside a plain window. Only the camera moves. ----
const VIEW = { x: 200, y: 88, w: 1520, h: 855 };

function shotAt(t, s) {
  let begun = 0;
  for (const [part, name, from, long] of s.shots) {
    if (t < begun + long || [part, name].join() === s.shots.at(-1).slice(0, 2).join()) {
      const shot = footage[part].shots.find((x) => x.name === name);
      const n = clamp(Math.round((from + t - begun) * FPS), 0, shot.frames - 1);
      return { part, name, shot, t: t - begun, long, url: `footage/${part}/${number(shot.first + n)}.png` };
    }
    begun += long;
  }
}

// What part of the page the camera sees, in its pixels: [centre x, centre y, magnification]. 1: the whole page.
const WHOLE = [960, 540, 1];
const CAMERA = {
  boot: () => [WHOLE, WHOLE, 0],
  compile: (t) => [WHOLE, [160 + 960 / 1.45, 105 + 540 / 1.45, 1.45], soft(t, 0.2, 2.2)],
  start: () => [WHOLE, WHOLE, 0],
  windows: (t, r) => [WHOLE, [r.x + r.w / 2, r.y + r.h / 2 + 4, 1.28], soft(t, 0, 2.2)],
  story: (t, r) => [[r.x + r.w / 2, r.y + r.h / 2 + 4, 1.28], [r.x + 505, r.y + 330, 2.2], soft(t, 0.2, 3)],
};

function browser(open) {
  const { x, y, w, h } = VIEW;
  alpha(open, () => {
    rounded(x - 2, y - 46, w + 4, h + 48, 12, "#1c1f25", LINE, 2);
    for (let i = 0; i < 3; i++) { c.beginPath(); c.arc(x + 24 + i * 24, y - 23, 6, 0, 7); c.fillStyle = "#3a3f49"; c.fill(); }
  });
}

function caption(string, note, a, b = a) {
  alpha(a, () => text(string, VIEW.x, 1018, { size: 44, weight: 500, spacing: -0.5 }));
  alpha(b, () => text(note, VIEW.x + VIEW.w, 1016, { size: 26, color: DIM, align: "right" }));
}

async function film(t, s, open, close) {
  const at = shotAt(t, s);
  const image = await picture(at.url);
  const ratio = image.width / 1200;
  const [bx, by, bw, bh] = at.shot.screen;
  const [from, to, part] = CAMERA[at.name](at.t, { x: bx * ratio, y: by * ratio, w: bw * ratio, h: bh * ratio });
  const zoom = Math.exp(mix(Math.log(from[2]), Math.log(to[2]), part));
  const [w, h] = [image.width / zoom, image.height / zoom];
  // The centre goes with the magnification, so that the camera seems to move straight.
  const along = from[2] === to[2] ? part : (1 / from[2] - 1 / zoom) / (1 / from[2] - 1 / to[2]);
  const sx = clamp(mix(from[0], to[0], along) - w / 2, 0, image.width - w);
  const sy = clamp(mix(from[1], to[1], along) - h / 2, 0, image.height - h);
  browser(open * close);
  alpha(open * close, () => {
    c.imageSmoothingEnabled = true;
    c.imageSmoothingQuality = "high";
    c.drawImage(image, sx, sy, w, h, VIEW.x, VIEW.y, VIEW.w, VIEW.h);
  });
  return at;
}

draw.shell = async (t, s) => {
  const open = soft(t, 0, 0.6);
  await film(t, s, open, 1);
  const second = s.shots[0][3];
  caption(s.text.caption[0], s.text.note, soft(t, 0.2, 0.5) * (1 - soft(t, second - 0.2, 0.3)), soft(t, 0.4, 0.6));
  caption(s.text.caption[1], "", soft(t, second + 0.1, 0.4) * (1 - soft(t, s.long - 0.3, 0.3)));
};
draw.desktop = async (t, s) => {
  await film(t, s, 1, 1);
  caption(s.text.caption, s.text.note, soft(t, 0, 0.4) * (1 - soft(t, s.long - 0.3, 0.3)), 1 - soft(t, s.long - 0.3, 0.3));
};
draw.story = async (t, s) => {
  const close = 1 - soft(t, s.long - 0.5, 0.5);
  await film(t, s, 1, close);
  caption(s.text.caption, s.text.note, soft(t, 0, 0.4) * close);
};
draw.doom = async (t, s) => {
  const at = shotAt(t, s);
  const image = await picture(at.url);
  const close = 1 - soft(t, s.long - 0.7, 0.7);
  const r = image.width / 1200;
  const [bx, by, bw, bh] = at.shot.screen.slice(0, 4).map((v) => v * r);
  // 320 x 200 pixels, each of 5 x 5 in the footage: shown at 4 x 4 below a caption, and all of them equal.
  const [w, h] = [1280, 800], [x, y] = [320, 100];
  alpha(soft(t, 0, 0.4) * close, () => {
    c.imageSmoothingEnabled = false;
    c.drawImage(image, bx, by, bw, bh, x, y, w, h);
    c.strokeStyle = LINE; c.lineWidth = 2; c.strokeRect(x - 1, y - 1, w + 2, h + 2);
  });
  alpha(soft(t, 0.6, 0.6) * close, () => text(s.text.caption, W / 2, 978, { size: 50, weight: 500, align: "center", spacing: -0.5 }));
  alpha(soft(t, 1.6, 0.7) * close, () => text(s.text.note, W / 2, 1026, { size: 27, color: DIM, align: "center" }));
};

draw.end = (t, s) => {
  const a = (from) => soft(t, from, 0.8); // and it stays: the last frame has the addresses
  alpha(a(0.1), () => {
    c.save(); // the mark of the page
    c.translate(W / 2 - 60, 222);
    c.scale(7.5, 7.5);
    c.strokeStyle = ACCENT;
    c.lineWidth = 1.3;
    c.stroke(new Path2D("M2 3.5h5.5a4.5 4.5 0 0 1 0 9H2z"));
    c.stroke(new Path2D("M15 8a1.4 1.4 0 1 1-2.8 0a1.4 1.4 0 1 1 2.8 0"));
    c.restore();
    text(s.text.title, W / 2, 450, { size: 92, weight: 500, align: "center", spacing: -2 });
  });
  alpha(a(0.3), () => text(s.text.line, W / 2, 530, { size: 40, color: "#b9bfc9", align: "center" }));
  s.text.addresses.forEach(([what, address], i) => alpha(a(0.5 + i * 0.25), () => {
    text(what, W / 2, 678 + i * 130, { size: 28, color: DIM, align: "center" });
    text(address, W / 2, 728 + i * 130, { size: 46, font: "Mono", color: ACCENT, align: "center", spacing: -1 });
  }));
  alpha(a(1), () => text(s.text.note, W / 2, 1010, { size: 24, color: DIM, align: "center" }));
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
