// Replays frames recorded by `wrenhollow record`: entity rows from frames.bin
// (little-endian int16, `fields` values per row) and per-frame stats, system
// timings and archetype layout from meta.json. Canvas 2D only.
"use strict";

const FONT = "Verdana, Geneva, sans-serif";
const KIND = ["Prey", "Predator", "Fin"];
const state = { meta: null, rows: null, frame: 0, playing: true, selected: null, last: 0 };

function $(id) { return document.getElementById(id); }

// Sizes a canvas to its CSS width at device resolution; returns a context in CSS pixels.
function fit(canvas, height) {
  const w = canvas.clientWidth;
  const dpr = Math.min(window.devicePixelRatio || 1, 2);
  canvas.style.height = height + "px";
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(height * dpr);
  const ctx = canvas.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w, h: height };
}

function row(frame, i) {
  const f = state.meta.fields, base = (state.meta.frames[frame].offset + i) * f;
  const r = state.rows;
  return {
    kind: r[base], index: r[base + 1], gen: r[base + 2],
    x: r[base + 3] / 10, y: r[base + 4] / 10, vx: r[base + 5] / 10, vy: r[base + 6] / 10,
    a: r[base + 7] / 10, b: r[base + 8], arch: r[base + 9], row: r[base + 10],
  };
}

function findSelected(frame) {
  if (!state.selected) return null;
  const fr = state.meta.frames[frame];
  for (let i = 0; i < fr.count; i++) {
    const r = row(frame, i);
    if (r.index === state.selected.index && r.gen === state.selected.gen && r.kind !== 2) return r;
  }
  return null;
}

function drawSim() {
  const canvas = $("sim");
  const m = state.meta;
  const { ctx, w, h } = fit(canvas, Math.round(canvas.clientWidth * m.height / m.width));
  const s = w / m.width;
  ctx.fillStyle = "#10161e";
  ctx.fillRect(0, 0, w, h);
  const fr = m.frames[state.frame];
  for (let i = 0; i < fr.count; i++) {
    const r = row(state.frame, i);
    const x = r.x * s, y = r.y * s;
    if (r.kind === 0) {
      const sp = Math.hypot(r.vx, r.vy) || 1;
      const dx = r.vx / sp, dy = r.vy / sp, L = Math.max(3, 5 * s), B = Math.max(1.4, 2.2 * s);
      const young = Math.min(1, r.a / 20);
      ctx.fillStyle = `rgb(${Math.round(120 + 60 * (1 - young))},${Math.round(200 + 40 * (1 - young))},230)`;
      ctx.beginPath();
      ctx.moveTo(x + dx * L, y + dy * L);
      ctx.lineTo(x - dx * L * 0.6 - dy * B, y - dy * L * 0.6 + dx * B);
      ctx.lineTo(x - dx * L * 0.6 + dy * B, y - dy * L * 0.6 - dx * B);
      ctx.fill();
    } else {
      ctx.fillStyle = r.kind === 1 ? "#f05a3c" : "#faaa46";
      ctx.beginPath();
      ctx.arc(x, y, Math.max(r.kind === 1 ? 3 : 1.2, (r.kind === 1 ? 5 : 2.2) * s), 0, Math.PI * 2);
      ctx.fill();
    }
  }
  const sel = findSelected(state.frame);
  if (sel) {
    ctx.strokeStyle = "#ffffff";
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.arc(sel.x * s, sel.y * s, 10, 0, Math.PI * 2);
    ctx.stroke();
  }
  $("frame-label").textContent = "frame " + fr.frame;
  $("stats").textContent = `prey ${fr.prey}, predators ${fr.predators}; so far ${fr.born} born, ${fr.eaten} eaten, ${fr.old} died of age, ${fr.starved} predators starved`;
}

function inspector() {
  const dl = $("inspector");
  const sel = findSelected(state.frame);
  const items = [];
  if (!state.selected) {
    items.push(["Entity", "Tap a boid or a predator in the replay."]);
  } else if (!sel) {
    items.push(["Entity", `${state.selected.index}v${state.selected.gen}`], ["State", "not alive in this frame"]);
  } else {
    const a = state.meta.frames[state.frame].arch[sel.arch];
    const chunk = Math.floor(sel.row / a.cap);
    items.push(["Entity", `index ${sel.index}, generation ${sel.gen}`]);
    items.push(["Archetype", `#${sel.arch}: ${a.sig.join(", ")}`]);
    items.push(["Storage", `row ${sel.row}: chunk ${chunk}, slot ${sel.row % a.cap} of ${a.cap}`]);
    items.push(["Position", `${sel.x.toFixed(1)}, ${sel.y.toFixed(1)}`]);
    items.push(["Velocity", `${sel.vx.toFixed(1)}, ${sel.vy.toFixed(1)}`]);
    if (sel.kind === 0) {
      items.push(["Prey", `age ${sel.a.toFixed(1)} s`]);
      items.push(["Steer", `${sel.b} neighbours`]);
    } else {
      items.push(["Predator", `energy ${sel.a.toFixed(1)}, ${sel.b} kills`]);
    }
  }
  dl.replaceChildren();
  for (const [k, v] of items) {
    const dt = document.createElement("dt");
    const dd = document.createElement("dd");
    dt.textContent = k;
    dd.textContent = v;
    dl.append(dt, dd);
  }
}

// Breaks `words` into lines no wider than `max` at the current font.
function wrap(ctx, words, max) {
  const lines = [];
  let cur = "";
  for (const wd of words) {
    const next = cur ? cur + " + " + wd : wd;
    if (cur && ctx.measureText(next).width > max) {
      lines.push(cur);
      cur = wd;
    } else {
      cur = next;
    }
  }
  if (cur) lines.push(cur);
  return lines;
}

function drawArch() {
  const canvas = $("arch");
  const fr = state.meta.frames[state.frame];
  const sel = findSelected(state.frame);
  const w = canvas.clientWidth, pad = 10, box = 22, tall = 36, gap = 4, lineH = 16, pitch = tall + gap;
  const probe = canvas.getContext("2d");
  probe.font = `12px ${FONT}`;
  const perRow = Math.max(1, Math.floor((w - 2 * pad + gap) / (box + gap)));
  const layout = [];
  let y = pad;
  fr.arch.forEach((a, i) => {
    const label = `#${i} ` + (a.sig.length ? "" : "(empty)");
    const lines = wrap(probe, a.sig.length ? a.sig : [], w - 2 * pad - probe.measureText(label).width);
    const n = Math.max(1, lines.length);
    const rows = Math.max(1, Math.ceil(a.chunks.length / perRow));
    layout.push({ a, i, y, lines, label });
    y += n * lineH + 4 + (a.chunks.length ? rows * pitch + 18 : lineH) + 14;
  });
  const { ctx } = fit(canvas, y);
  ctx.font = `12px ${FONT}`;
  ctx.textBaseline = "top";
  for (const { a, i, y: y0, lines, label } of layout) {
    ctx.fillStyle = "#dce3ea";
    ctx.fillText(label, pad, y0);
    const lx = pad + ctx.measureText(label).width;
    lines.forEach((ln, k) => ctx.fillText(ln, lx, y0 + k * lineH));
    const top = y0 + Math.max(1, lines.length) * lineH + 4;
    const rows = a.chunks.reduce((s, c) => s + c, 0);
    if (!a.chunks.length) {
      ctx.fillStyle = "#7d8a97";
      ctx.fillText("no chunks allocated", pad, top);
    }
    a.chunks.forEach((count, c) => {
      const bx = pad + (c % perRow) * (box + gap);
      const by = top + Math.floor(c / perRow) * pitch;
      ctx.fillStyle = "#1c2733";
      ctx.fillRect(bx, by, box, tall);
      const fill = tall * count / a.cap;
      ctx.fillStyle = a.sig.includes("Predator") ? "#f05a3c" : a.sig.includes("Fin") ? "#faaa46" : "#78c8e6";
      ctx.fillRect(bx, by + tall - fill, box, fill);
      if (sel && sel.arch === i && Math.floor(sel.row / a.cap) === c) {
        ctx.strokeStyle = "#ffffff";
        ctx.lineWidth = 2;
        ctx.strokeRect(bx - 1, by - 1, box + 2, tall + 2);
      }
    });
    if (a.chunks.length) {
      ctx.fillStyle = "#a9b6c3";
      ctx.fillText(`${rows} rows, ${a.cap} per chunk`, pad, top + Math.ceil(a.chunks.length / perRow) * pitch + 2);
    }
  }
}

function drawDag() {
  const canvas = $("dag");
  const m = state.meta, sys = m.systems, n = sys.length;
  const fr = m.frames[state.frame];
  // Longest-path layering.
  const level = new Array(n).fill(0);
  for (let pass = 0; pass < n; pass++)
    sys.forEach((s, i) => s.succ.forEach((j) => { level[j] = Math.max(level[j], level[i] + 1); }));
  const layers = [];
  level.forEach((l, i) => { (layers[l] = layers[l] || []).push(i); });
  const w = canvas.clientWidth, rowH = 62, pad = 8;
  const { ctx } = fit(canvas, layers.length * rowH + pad);
  const pos = [];
  layers.forEach((ids, l) => {
    const cw = (w - 2 * pad) / ids.length;
    ids.forEach((id, k) => { pos[id] = { x: pad + k * cw + 3, y: pad + l * rowH, w: cw - 6, h: 44 }; });
  });
  ctx.strokeStyle = "#4a5a6b";
  ctx.lineWidth = 1;
  sys.forEach((s, i) => s.succ.forEach((j) => {
    const a = pos[i], b = pos[j];
    const x0 = a.x + a.w / 2, y0 = a.y + a.h, x1 = b.x + b.w / 2, y1 = b.y;
    ctx.beginPath();
    ctx.moveTo(x0, y0);
    ctx.bezierCurveTo(x0, y0 + 14, x1, y1 - 14, x1, y1);
    ctx.stroke();
    ctx.fillStyle = "#4a5a6b";
    ctx.beginPath();
    ctx.moveTo(x1, y1);
    ctx.lineTo(x1 - 4, y1 - 6);
    ctx.lineTo(x1 + 4, y1 - 6);
    ctx.fill();
  }));
  const maxT = Math.max(1, ...fr.timings);
  ctx.textBaseline = "top";
  sys.forEach((s, i) => {
    const p = pos[i];
    ctx.fillStyle = "#1c2733";
    ctx.fillRect(p.x, p.y, p.w, p.h);
    ctx.fillStyle = "#3d6f8f";
    ctx.fillRect(p.x, p.y + p.h - 5, p.w * fr.timings[i] / maxT, 5);
    const label = fitText(ctx, s.name, p.w - 8, 12);
    ctx.fillStyle = "#dce3ea";
    ctx.fillText(label, p.x + 4, p.y + 5);
    ctx.fillStyle = "#a9b6c3";
    ctx.fillText(fitText(ctx, `${fr.timings[i].toFixed(0)} us`, p.w - 8, 11), p.x + 4, p.y + 23);
  });
}

// Shrinks the font down to 9px, then truncates with an ellipsis.
function fitText(ctx, text, max, size) {
  for (let s = size; s >= 9; s--) {
    ctx.font = `${s}px ${FONT}`;
    if (ctx.measureText(text).width <= max) return text;
  }
  let t = text;
  while (t.length > 1 && ctx.measureText(t + "…").width > max) t = t.slice(0, -1);
  return t + "…";
}

function render() {
  drawSim();
  drawArch();
  drawDag();
  inspector();
  $("frame").value = String(state.frame);
}

function tick(ts) {
  if (state.playing && ts - state.last > 66) {
    state.last = ts;
    state.frame = (state.frame + 1) % state.meta.frames.length;
    render();
  }
  requestAnimationFrame(tick);
}

function pick(ev) {
  const canvas = $("sim");
  const rect = canvas.getBoundingClientRect();
  const s = rect.width / state.meta.width;
  const px = (ev.clientX - rect.left) / s, py = (ev.clientY - rect.top) / s;
  const fr = state.meta.frames[state.frame];
  let best = null, bestD = 30 * 30;
  for (let i = 0; i < fr.count; i++) {
    const r = row(state.frame, i);
    if (r.kind === 2) continue;
    const d = (r.x - px) ** 2 + (r.y - py) ** 2;
    if (d < bestD) { bestD = d; best = r; }
  }
  state.selected = best ? { index: best.index, gen: best.gen } : null;
  render();
}

async function main() {
  const [meta, bin] = await Promise.all([
    fetch("meta.json").then((r) => r.json()),
    fetch("frames.bin").then((r) => r.arrayBuffer()),
  ]);
  const dv = new DataView(bin);
  const rows = new Int16Array(bin.byteLength / 2);
  for (let i = 0; i < rows.length; i++) rows[i] = dv.getInt16(i * 2, true);
  state.meta = meta;
  state.rows = rows;
  $("frame").max = String(meta.frames.length - 1);
  $("meta-line").textContent = `${meta.frames.length} recorded frames (one every ${meta.stride} simulated frames), ${meta.threads} threads, final world hash ${meta.hash}.`;
  $("frame").addEventListener("input", (e) => { state.frame = Number(e.target.value); render(); });
  $("play").addEventListener("click", () => {
    state.playing = !state.playing;
    $("play").textContent = state.playing ? "Pause" : "Play";
    $("play").setAttribute("aria-label", state.playing ? "Pause" : "Play");
  });
  $("sim").addEventListener("click", pick);
  window.addEventListener("resize", render);
  // Start on a predator so the inspector shows something.
  for (let i = 0; i < meta.frames[0].count; i++) {
    const r = row(0, i);
    if (r.kind === 1) { state.selected = { index: r.index, gen: r.gen }; break; }
  }
  render();
  requestAnimationFrame(tick);
}

main().catch((e) => { $("stats").textContent = "Could not load the recording: " + e.message; });
