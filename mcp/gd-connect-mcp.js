#!/usr/bin/env node
// Connect MCP AI: Geometry Dash MCP bridge
// Claude starts this file; it passes Claude's tool calls to the Connect mod running inside GD
// (a local server on 127.0.0.1, or GD on your phone through Supabase). No packages needed, just Node.js 18+.

const http = require("http");
const readline = require("readline");

const PORT = Number(process.env.GD_CONNECT_PORT || 47390);
// Pair code from the Connect popup in GD (the AI button on the main menu): lets Claude reach GD on your phone
const CODE = (process.env.GD_CONNECT_CODE || "").trim().toUpperCase();
// Connect's Supabase project (only the publishable key: safe to share; the database only allows
// the functions in supabase/connect.sql, and each needs the pair code)
const SUPABASE_URL = (process.env.GD_CONNECT_SUPABASE_URL || "https://iquxydvgngzdgvuwjvve.supabase.co").replace(/\/+$/, "");
const SUPABASE_KEY = process.env.GD_CONNECT_SUPABASE_KEY || "sb_publishable_nQXmv-XW2atY0H74aNL4bQ_hxR6Kp12";
const SERVER_INFO = { name: "connect-mcp-ai", title: "Connect MCP AI (Geometry Dash)", version: "1.5.0" };

// The name shown on the AI cursor in GD's editor. Taken from the AI app that connects
// (Claude, Cursor, ChatGPT, Gemini, Copilot...), or set GD_CONNECT_AI_NAME to choose your own.
let AI_NAME = (process.env.GD_CONNECT_AI_NAME || "").trim();

function friendlyAIName(client) {
  const n = String(client || "").toLowerCase();
  const known = [
    [/claude/, "Claude"], [/cursor/, "Cursor"], [/chatgpt|openai/, "ChatGPT"], [/gemini/, "Gemini"],
    [/copilot|visual studio code|vscode/, "Copilot"], [/windsurf|codeium/, "Windsurf"], [/lm ?studio/, "LM Studio"],
    [/cline/, "Cline"], [/zed/, "Zed"], [/goose/, "Goose"], [/continue/, "Continue"], [/ollama/, "Ollama"],
  ];
  for (const [re, name] of known) if (re.test(n)) return name;
  if (!n) return "AI";
  return String(client).replace(/[-_]+/g, " ").replace(/\b\w/g, (c) => c.toUpperCase()).slice(0, 24);
}

// ---------------------------------------------------------------------------
// Talking to the mod
// ---------------------------------------------------------------------------

function callLocal(payload, path = "/cmd") {
  return new Promise((resolve) => {
    const body = Buffer.from(JSON.stringify(payload));
    const req = http.request(
      {
        host: "127.0.0.1",
        port: PORT,
        path,
        method: "POST",
        headers: { "Content-Type": "application/json", "Content-Length": body.length, "X-GD-Connect": "1" },
        timeout: 30000,
      },
      (res) => {
        const chunks = [];
        res.on("data", (c) => chunks.push(c));
        res.on("end", () => {
          const text = Buffer.concat(chunks).toString("utf8");
          try {
            resolve(JSON.parse(text));
          } catch {
            resolve({ ok: false, error: `Bad answer from GD: ${text.slice(0, 200)}` });
          }
        });
      }
    );
    req.on("timeout", () => req.destroy(new Error("timed out")));
    req.on("error", (e) =>
      resolve({
        ok: false,
        notRunning: e.code === "ECONNREFUSED",
        error:
          e.code === "ECONNREFUSED"
            ? `Geometry Dash isn't open on this PC (nothing on port ${PORT}).`
            : `Couldn't reach GD: ${e.message}`,
      })
    );
    req.end(body);
  });
}

// Through Supabase: leave the command under the pair code, wait for GD on the phone to answer
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function rpc(fn, body) {
  const res = await fetch(`${SUPABASE_URL}/rest/v1/rpc/${fn}`, {
    method: "POST",
    headers: { "Content-Type": "application/json", apikey: SUPABASE_KEY },
    body: JSON.stringify(body),
  });
  if (!res.ok) {
    const text = await res.text().catch(() => "");
    const err = new Error(
      res.status === 404 ? "Supabase isn't set up for Connect yet (run supabase/connect.sql)."
      : res.status === 401 || res.status === 403 ? "Supabase refused the key."
      : /bad pair code/.test(text) ? "That pair code isn't valid (it has 12 characters, like ABCD-EFGH-JKLM)."
      : `Supabase error ${res.status}: ${text.slice(0, 150)}`
    );
    throw err;
  }
  const text = await res.text();
  return text ? JSON.parse(text) : null;
}

async function callRemote(payload, code = CODE) {
  code = String(code || "").trim().toUpperCase();
  try {
    const id = await rpc("connect_send", { p_code: code, p_payload: JSON.stringify(payload) });
    const deadline = Date.now() + 30000;
    while (Date.now() < deadline) {
      await sleep(350);
      const answer = await rpc("connect_result", { p_code: code, p_id: id });
      if (typeof answer === "string") {
        try {
          return JSON.parse(answer);
        } catch {
          return { ok: false, error: "Bad answer from GD" };
        }
      }
    }
    // nobody picked it up: take it back so it doesn't run later by surprise
    rpc("connect_cancel", { p_code: code, p_id: id }).catch(() => {});
    return { ok: false, error: "GD on your phone didn't answer. Is GD open with Connect, and is the pair code right?" };
  } catch (e) {
    return { ok: false, error: e.message || String(e) };
  }
}

// GD on this PC first; if it isn't open there, GD on the phone (when a pair code is set)
async function callGD(payload) {
  payload = { _ai: AI_NAME || "AI", ...payload };
  const local = await callLocal(payload);
  if (!local.notRunning) return local;
  if (CODE.length >= 12) return callRemote(payload);
  return {
    ok: false,
    error: `${local.error} Open GD with the Connect mod. To use GD on your phone, set GD_CONNECT_CODE to the pair code from the Connect popup (AI button on GD's main menu).`,
  };
}

// ---------------------------------------------------------------------------
// Knowledge: what Claude needs to build and decorate well
// ---------------------------------------------------------------------------

const OBJECT_TYPES = {
  0: "solid", 2: "hazard", 3: "gravity portal (up)", 4: "gravity portal (down)", 5: "ship portal", 6: "cube portal",
  7: "decoration", 8: "yellow pad", 9: "pink pad", 10: "gravity pad", 11: "yellow orb", 12: "pink orb", 13: "gravity orb",
  14: "mirror portal", 15: "mirror portal (normal)", 16: "ball portal", 17: "normal size portal", 18: "mini portal",
  19: "ufo portal", 20: "trigger / modifier", 21: "breakable", 22: "secret coin", 23: "dual portal", 24: "solo portal",
  25: "slope", 26: "wave portal", 27: "robot portal", 28: "teleport portal", 29: "green orb", 30: "collectible",
  31: "user coin", 32: "drop orb", 33: "spider portal", 34: "red pad", 35: "red orb", 36: "custom orb", 37: "dash orb",
  38: "gravity dash orb", 39: "collision block", 40: "special", 41: "swing portal", 42: "gravity toggle portal",
  43: "spider orb", 44: "spider pad", 45: "enter effect", 46: "teleport orb", 47: "animated hazard",
};

const EASING = {
  none: 0, ease_in_out: 1, ease_in: 2, ease_out: 3, elastic_in_out: 4, elastic_in: 5, elastic_out: 6,
  bounce_in_out: 7, bounce_in: 8, bounce_out: 9, exponential_in_out: 10, exponential_in: 11, exponential_out: 12,
  sine_in_out: 13, sine_in: 14, sine_out: 15, back_in_out: 16, back_in: 17, back_out: 18,
};

const REFERENCE = `# Geometry Dash editor reference (Connect)

## Coordinates (level units, what every tool uses)
- 1 grid block = 30 units. Blocks sit at x = 15 + 30*n.
- Ground top is y = 0. First block row is centered at y = 15, the next at 45, 75...
- Normal speed (1x) moves the player about 311.6 units per second; triggers fire when the player passes their x.
- Ceiling of a normal ship/wave section is ~10 blocks up (y ~ 300).

## Object save keys (raw strings look like "1,1,2,15,3,15,57,5.6")
1 id | 2 x | 3 y | 4 flip x | 5 flip y | 6 rotation (degrees, clockwise) | 21 main color channel | 22 detail color channel
24 z layer | 25 z order | 32 scale | 128 scale x | 129 scale y | 35 opacity | 57 groups ("5.6.7", max 10)
20 editor layer | 61 editor layer 2 | 64 don't fade | 67 don't enter | 96 no glow | 103 high detail | 121 no touch
31 text (base64, object 914) | 34 group parent

## Trigger keys
Common: 51 target (group, or color channel) | 10 duration | 30 easing | 85 easing rate | 11 touch triggered |
62 spawn triggered | 87 multi trigger | 57 the trigger's own groups (for spawn triggers)
- Move 901: 28 move x, 29 move y (units), 58/59 lock to player x/y, 100 use target + 71 target group + 101 axes
- Rotate 1346: 68 degrees, 69 times 360, 71 center group (one object), 70 lock object rotation
- Alpha 1007: 35 opacity (0-1)
- Pulse 1006: 52 target type (0 color channel, 1 group), 7/8/9 rgb, 45 fade in, 46 hold, 47 fade out,
  48 use HSV, 86 exclusive, 65 main only, 66 detail only
- Color 899: 23 target channel, 7/8/9 rgb, 17 blending, 35 opacity, 10 duration
- Spawn 1268: 63 delay | Toggle 1049: 56 activate (1 on, 0 off) | Stop 1616 | Follow 1347: 71 follow group, 72/73 x/y mod
- Shake 1520: 75 strength, 84 interval | Animate 1585: 76 animation id | Follow player Y 1814: 90 speed, 91 delay, 92 offset
Easing: ${Object.entries(EASING).map(([k, v]) => `${v} ${k}`).join(", ")}

## Color channels
1-999 your own | 1000 BG | 1001 Ground | 1002 Line | 1003 3DL | 1004 Obj | 1005 P1 | 1006 P2 | 1007 Light BG |
1009 Ground 2 | 1010 Black | 1011 White | 1012 Lighter | 1013 MG | 1014 MG2
Tip: glow and light objects look best on their own channel with blending on (gd_editor_set_color blending: true).

## Objects checked on screen (more: gd_object_catalog, e.g. search "glow", "spike", "d_", or kind)
- 1 grid block (default look) | 94 plain black block (can't be recolored) | 83 block with neon outline
- 211 plain square that takes any color (main + detail): best for silhouettes and shapes; add 121 (no touch)
  so the player passes through, and scale it with 128/129 instead of stacking many
- 69-75 block outline pieces (edges/corners) | 8 spike | 35 yellow pad | 36 yellow orb | 12 cube portal | 13 ship portal | 914 text
- Glow: 1011 full glow block (bright at the bottom, fades up) | 503 thin glow strip | 1012 corner glow |
  504, 505 corner glows | 1269-1273 glow slopes / small glow triangles
- Light: 1886, 1888 big soft glow circles | 1887 small glow dot (stars, particles, windows)
- Lines (no hitbox): 506, 507, 508 outline lines (507 straight, along the top of its cell) | 502 dot grid
Rotate a glow to point it: rotation 90 = bright side on the left, -90 = right, flip_y = bright side on top.

## Draw layers (save key 24, or z_layer in the tools)
- back (-3): behind the gameplay. Background shapes MUST go here or they hide glows and lines.
- front (7): over the blocks. Outlines on blocks MUST go here or the blocks cover them.
- Inside a layer, z order (key 25) sorts: higher draws on top.

## Decorating well (the "tuff" look)
- Fast start: gd_deco preset (neon_city, inferno, ice, toxic, void), then refine by hand.
- Clean gameplay first: neon_blocks (black blocks, outer-edge outlines, top glow) beats default grid blocks.
- Less glow reads better: top edges and the floor line, not every side. Never glow around spikes.
- Pick one dark background and 1-2 accent colors per section; change them with color triggers at drops.
- Light the gameplay: glow on every exposed edge of solid blocks (gd_deco style edge_glow), outlines (outline).
- Build depth in layers: far background (big soft glows, skyline, z -9..-6), middle (structures, beams, z -5..-1),
  gameplay (z 0), foreground highlights (z 1+). Keep the area right around the player readable.
- Make it move: rotating rings, swaying beams, floating particles, pulses on the beat. Find the beat from existing
  pulse triggers (their x spacing) and keep new triggers on the same grid.
- Give every animated piece its own free group (gd_editor_groups) so it never clashes with the level's groups.
- Always check with gd_screenshot after a change, and fix what looks off.
`;

// ---------------------------------------------------------------------------
// Helpers for the composite tools
// ---------------------------------------------------------------------------

const r1 = (n) => Math.round(n * 10) / 10;
const fmt = (n) => (Number.isInteger(n) ? String(n) : String(r1(n)));

function obj(id, x, y, extra = {}) {
  let s = `1,${id},2,${fmt(x)},3,${fmt(y)}`;
  for (const [k, v] of Object.entries(extra)) {
    if (v === undefined || v === null || v === false) continue;
    s += `,${k},${v === true ? 1 : Array.isArray(v) ? v.join(".") : typeof v === "number" ? fmt(v) : v}`;
  }
  return s;
}

async function must(call, payload) {
  const a = await call(payload);
  if (!a.ok) throw new Error(a.error || "GD said no");
  return a.data;
}

async function addRaw(call, list) {
  const uids = [];
  for (let i = 0; i < list.length; i += 2500) {
    const d = await must(call, { cmd: "editor_add_objects", raw: list.slice(i, i + 2500).join(";") });
    uids.push(...(d.added || []));
  }
  return uids;
}

async function freeGroups(call, n, from = 1) {
  if (n <= 0) return [];
  const d = await must(call, { cmd: "editor_groups", free: n, free_from: from });
  return d.free;
}

async function setColor(call, channel, args) {
  if (!args.rgb) return;
  const [r, g, b] = args.rgb;
  await must(call, { cmd: "editor_set_color", channel, r, g, b, blending: args.blending ?? true, opacity: args.opacity ?? 1 });
}

// What an object is, from its sprite name. (GD's own type field reads 0 for objects made outside a
// running level, so the sprite name is the reliable signal.)
function kindFromFrame(frame = "") {
  const f = frame.toLowerCase();
  if (f.startsWith("edit_e") || f.includes("trigger")) return "trigger";
  if (/spike|pit_|sawblade|_saw|thorn|d_spikes/.test(f)) return "hazard";
  if (f.startsWith("portal_") || f.includes("portal")) return "portal";
  if (/^ring_|gravring|dashring|ring_0/.test(f)) return "orb";
  if (/^bump_|gravbump|jumppad/.test(f)) return "pad";
  if (f.startsWith("d_") || f.includes("glow") || f.includes("light_") || f.includes("particle")) return "decoration";
  if (/square|blockoutline|lightsquare|plank|block|brick|tile|pillar|slab/.test(f)) return "solid";
  return "other";
}

const Z_LAYERS = { back: -3, front: 7 }; // checked on screen: -3 draws behind gameplay, 7 in front of blocks
const zLayer = (v) => (v == null ? undefined : typeof v === "number" ? v : Z_LAYERS[v]);

// Solid grid-aligned blocks in an area, as a set of "col,row" cells
async function solidCells(call, area) {
  const d = await must(call, { cmd: "editor_get_objects", ...area, limit: 5000 });
  const ids = [...new Set(d.objects.map((o) => o.id))];
  const types = {};
  if (ids.length) {
    const cat = await must(call, { cmd: "object_catalog", ids, details: true, limit: 600 });
    for (const o of cat.objects) types[o.id] = o;
  }
  const cells = new Set();
  cells.objects = [];
  for (const o of d.objects) {
    const t = types[o.id];
    if (!t || kindFromFrame(t.frame) !== "solid") continue; // real blocks only, never spikes or deco
    if (o.groups?.length) continue; // moving blocks: leave them alone
    if (Math.abs(t.w - 30) > 1 || Math.abs(t.h - 30) > 1) continue;
    if (Math.abs(Math.abs(o.scale_x) - 1) > 0.01 || Math.abs(Math.abs(o.scale_y) - 1) > 0.01) continue;
    if (Math.round(o.rotation) % 90 !== 0) continue;
    const c = Math.round((o.x - 15) / 30);
    const r = Math.round((o.y - 15) / 30);
    if (Math.abs(15 + 30 * c - o.x) > 3 || Math.abs(15 + 30 * r - o.y) > 3) continue;
    cells.add(`${c},${r}`);
    cells.objects.push({ ...o, c, r });
  }
  return cells;
}

const cellXY = (c, r) => [15 + 30 * c, 15 + 30 * r];

// seeded random so a layout can be repeated
function rng(seed = 1) {
  let s = seed >>> 0 || 1;
  return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296);
}

// ---------------------------------------------------------------------------
// Deco layouts
// ---------------------------------------------------------------------------

const DECO_STYLES = {
  async edge_glow(call, a) {
    const cells = await solidCells(call, { x_min: a.x_min, x_max: a.x_max, y_min: a.y_min ?? -100, y_max: a.y_max ?? 3000 });
    const ch = a.color_channel ?? 950;
    await setColor(call, ch, { opacity: 0.6, ...a });
    const out = [];
    const z = a.z_order ?? -1;
    const has = (c, r) => cells.has(`${c},${r}`);
    for (const key of cells) {
      const [c, r] = key.split(",").map(Number);
      const extra = { 21: ch, 25: z, 32: a.scale };
      if (!has(c, r + 1)) out.push(obj(1011, ...cellXY(c, r + 1), extra));
      if (r > 0 && !has(c, r - 1)) out.push(obj(1011, ...cellXY(c, r - 1), { ...extra, 5: 1 }));
      if (a.sides) {
        if (!has(c + 1, r)) out.push(obj(1011, ...cellXY(c + 1, r), { ...extra, 6: 90 }));
        if (!has(c - 1, r)) out.push(obj(1011, ...cellXY(c - 1, r), { ...extra, 6: -90 }));
      }
    }
    const uids = await addRaw(call, out);
    return { style: "edge_glow", solid_blocks: cells.size, added: uids.length, color_channel: ch };
  },

  async outline(call, a) {
    const cells = await solidCells(call, { x_min: a.x_min, x_max: a.x_max, y_min: a.y_min ?? -100, y_max: a.y_max ?? 3000 });
    const ch = a.color_channel ?? 951;
    await setColor(call, ch, a);
    const id = a.object_id ?? 507;
    const out = [];
    const has = (c, r) => cells.has(`${c},${r}`);
    for (const key of cells) {
      const [c, r] = key.split(",").map(Number);
      const [x, y] = cellXY(c, r);
      const extra = { 21: ch, 25: a.z_order ?? 3, 24: zLayer(a.z_layer ?? "front") };
      if (!has(c, r + 1)) out.push(obj(id, x, y, extra));
      if (r > 0 && !has(c, r - 1)) out.push(obj(id, x, y, { ...extra, 6: 180 }));
      if (!has(c + 1, r)) out.push(obj(id, x, y, { ...extra, 6: 90 }));
      if (!has(c - 1, r)) out.push(obj(id, x, y, { ...extra, 6: -90 }));
    }
    const uids = await addRaw(call, out);
    return { style: "outline", solid_blocks: cells.size, added: uids.length, color_channel: ch };
  },

  async ground_glow(call, a) {
    const cells = await solidCells(call, { x_min: a.x_min, x_max: a.x_max, y_min: -100, y_max: 40 });
    const ch = a.color_channel ?? 952;
    await setColor(call, ch, a);
    const id = a.thin === false ? 1011 : 503;
    const out = [];
    const last = Math.floor((a.x_max - 15) / 30);
    for (let c = Math.ceil((a.x_min - 15) / 30); c <= last; ) {
      if (cells.has(`${c},0`)) { c++; continue; }
      let e = c;
      while (e <= last && !cells.has(`${e},0`)) e++;
      const n = e - c;
      out.push(obj(id, 15 + 30 * c + 15 * (n - 1), 15, { 21: ch, 25: a.z_order ?? -1, 128: n }));
      c = e;
    }
    const uids = await addRaw(call, out);
    return { style: "ground_glow", added: uids.length, color_channel: ch };
  },

  async particles(call, a) {
    const rand = rng(a.seed ?? 7);
    const ch = a.color_channel ?? 953;
    await setColor(call, ch, a);
    const n = Math.min(a.count ?? 80, 2000);
    const [g] = a.float ? await freeGroups(call, 1, a.group_from ?? 900) : [];
    const out = [];
    const y0 = a.y_min ?? 120, y1 = a.y_max ?? 420;
    for (let i = 0; i < n; i++) {
      const x = a.x_min + rand() * (a.x_max - a.x_min);
      const y = y0 + rand() * (y1 - y0);
      out.push(obj(1887, x, y, { 21: ch, 32: r1(0.3 + rand() * 0.7), 25: a.z_order ?? -8, 57: g }));
    }
    if (g) {
      // drift up slowly the whole time
      out.push(obj(901, Math.max(15, a.x_min - 300), 900, { 51: g, 28: 0, 29: a.float_distance ?? 240, 10: a.float_seconds ?? 20, 30: EASING.sine_in_out }));
    }
    const uids = await addRaw(call, out);
    return { style: "particles", added: uids.length, color_channel: ch, group: g ?? null };
  },

  async rings(call, a) {
    const ch = a.color_channel ?? 954;
    await setColor(call, ch, a);
    const count = a.count ?? Math.max(1, Math.round((a.x_max - a.x_min) / 800));
    const centers = a.centers ?? Array.from({ length: count }, (_, i) => [
      a.x_min + (i + 0.5) * ((a.x_max - a.x_min) / count),
      (a.y ?? 330) + (i % 2 ? 50 : -10),
    ]);
    const groups = await freeGroups(call, centers.length * 3 + 1, a.group_from ?? 900);
    const all = groups[groups.length - 1];
    const radius = a.radius ?? 75;
    const speed = a.degrees_per_second ?? 120;
    const tx = Math.max(15, a.x_min - 600);
    const out = [];
    centers.forEach(([cx, cy], i) => {
      const [go, gi, gc] = groups.slice(i * 3, i * 3 + 3);
      for (let k = 0; k < 12; k++) {
        const t = (2 * Math.PI * k) / 12;
        out.push(obj(1887, cx + radius * Math.cos(t), cy + radius * Math.sin(t), { 21: ch, 32: 0.7, 25: -5, 57: [go, all] }));
      }
      for (let k = 0; k < 8; k++) {
        const t = (2 * Math.PI * k) / 8 + 0.2;
        out.push(obj(1887, cx + radius * 0.53 * Math.cos(t), cy + radius * 0.53 * Math.sin(t), { 21: ch, 32: 0.45, 25: -5, 57: [gi, all] }));
      }
      out.push(obj(1888, cx, cy, { 21: ch, 32: 2.4, 25: -6, 57: [gc, all] }));
      const d = i % 2 ? -1 : 1;
      const secs = 120;
      out.push(obj(1346, tx, 900 + i * 30, { 51: go, 71: gc, 68: speed * secs * d, 10: secs }));
      out.push(obj(1346, tx + 30, 900 + i * 30, { 51: gi, 71: gc, 68: -speed * secs * d, 10: secs }));
    });
    const uids = await addRaw(call, out);
    return { style: "rings", added: uids.length, color_channel: ch, rings: centers.length, all_rings_group: all, groups };
  },

  async beams(call, a) {
    const ch = a.color_channel ?? 955;
    await setColor(call, ch, { opacity: 0.6, ...a });
    const [ga, gb] = await freeGroups(call, 2, a.group_from ?? 900);
    const spacing = a.spacing ?? 240;
    const top = a.y_max ?? 465;
    const out = [];
    let i = 0;
    for (let x = a.x_min; x <= a.x_max; x += spacing, i++) {
      for (let y = 15; y <= top; y += 30) out.push(obj(503, x, y, { 6: 90, 21: ch, 25: -9, 57: i % 2 ? gb : ga }));
    }
    const beat = a.beat ?? 180;
    const every = beat * (a.beats_per_move ?? 2);
    const amp = a.distance ?? 45;
    let k = 0;
    for (let x = a.beat_start ?? Math.max(15, a.x_min - 300); x <= a.x_max; x += every, k++) {
      const s = k % 2 ? -1 : 1;
      out.push(obj(901, x, 800, { 51: ga, 28: amp * s, 29: 0, 10: a.move_seconds ?? 0.6, 30: EASING.ease_in_out }));
      out.push(obj(901, x, 830, { 51: gb, 28: -amp * s, 29: 0, 10: a.move_seconds ?? 0.6, 30: EASING.ease_in_out }));
    }
    const uids = await addRaw(call, out);
    return { style: "beams", added: uids.length, color_channel: ch, groups: [ga, gb] };
  },

  async pulse_beat(call, a) {
    const beat = a.beat ?? 180;
    const every = beat * (a.beats_per_pulse ?? 1);
    const [r, g, b] = a.rgb ?? [255, 255, 255];
    const isGroup = a.target_group != null;
    const target = isGroup ? a.target_group : a.target_channel;
    if (target == null) throw new Error("Give target_group or target_channel");
    const out = [];
    for (let x = a.beat_start ?? a.x_min; x <= a.x_max; x += every) {
      out.push(obj(1006, x, 860, { 51: target, 52: isGroup ? 1 : 0, 7: r, 8: g, 9: b, 45: a.fade_in ?? 0, 46: a.hold ?? 0, 47: a.fade_out ?? 0.35 }));
    }
    const uids = await addRaw(call, out);
    return { style: "pulse_beat", added: uids.length };
  },

  async skyline(call, a) {
    // solid tower silhouettes on the back layer: one stretched square per tower, glowing roofline, a few windows
    const rand = rng(a.seed ?? 5);
    const ch = a.color_channel ?? 960;
    const roof = a.roof_channel ?? 961;
    const win = a.window_channel ?? 962;
    if (a.rgb) await setColor(call, ch, { blending: false, ...a });
    else await must(call, { cmd: "editor_set_color", channel: ch, r: 32, g: 11, b: 62 });
    await must(call, { cmd: "editor_set_color", channel: roof, r: a.roof_rgb?.[0] ?? 190, g: a.roof_rgb?.[1] ?? 90, b: a.roof_rgb?.[2] ?? 255, blending: true, opacity: 0.7 });
    await must(call, { cmd: "editor_set_color", channel: win, r: 255, g: 200, b: 120, blending: true, opacity: 0.8 });
    const out = [];
    const lay = zLayer(a.z_layer ?? "back");
    let x = a.x_min;
    while (x < a.x_max) {
      const w = 2 + Math.floor(rand() * 3);
      const h = (a.min_height ?? 3) + Math.floor(rand() * ((a.max_height ?? 8) - (a.min_height ?? 3) + 1));
      out.push(obj(211, x + 15 * w, 15 * h, { 21: ch, 22: ch, 25: -10, 24: lay, 121: 1, 128: w, 129: h }));
      out.push(obj(503, x + 15 * w, 30 * h + 15, { 21: roof, 25: -9, 24: lay, 128: w }));
      for (let r = 1; r < h; r += 2) for (let c = 0; c < w; c++) {
        if (rand() < (a.windows ?? 0.3)) out.push(obj(1887, x + 15 + 30 * c, 15 + 30 * r, { 21: win, 32: 0.3, 25: -9, 24: lay }));
      }
      x += 30 * w + [0, 30, 60][Math.floor(rand() * 3)];
    }
    const uids = await addRaw(call, out);
    return { style: "skyline", added: uids.length, color_channel: ch, roof_channel: roof, window_channel: win };
  },

  async neon_blocks(call, a) {
    // restyle the gameplay blocks: plain black blocks + bright outline on outer edges + soft glow on top
    const cells = await solidCells(call, { x_min: a.x_min, x_max: a.x_max, y_min: a.y_min ?? -100, y_max: a.y_max ?? 3000 });
    const lineCh = a.color_channel ?? 951;
    const glowCh = a.glow_channel ?? 950;
    await must(call, { cmd: "editor_set_color", channel: lineCh, r: a.rgb?.[0] ?? 0, g: a.rgb?.[1] ?? 235, b: a.rgb?.[2] ?? 255, blending: true, opacity: 1 });
    await must(call, { cmd: "editor_set_color", channel: glowCh, r: a.glow_rgb?.[0] ?? 255, g: a.glow_rgb?.[1] ?? 70, b: a.glow_rgb?.[2] ?? 190, blending: true, opacity: 0.55 });
    const replace = cells.objects.filter((o) => o.id !== 94);
    if (replace.length) {
      for (let i = 0; i < replace.length; i += 400) {
        await must(call, { cmd: "editor_edit_objects", uids: replace.slice(i, i + 400).map((o) => o.uid), set: { id: 94 } });
      }
    }
    const has = (c, r) => cells.has(`${c},${r}`);
    const out = [];
    const front = { 21: lineCh, 25: 3, 24: Z_LAYERS.front };
    for (const key of cells) {
      const [c, r] = key.split(",").map(Number);
      const [x, y] = cellXY(c, r);
      if (!has(c, r + 1)) { out.push(obj(507, x, y, front)); out.push(obj(1011, x, y + 30, { 21: glowCh, 25: -1 })); }
      if (r > 0 && !has(c, r - 1)) { out.push(obj(507, x, y, { ...front, 6: 180 })); out.push(obj(1011, x, y - 30, { 21: glowCh, 25: -1, 5: 1 })); }
      if (!has(c + 1, r)) out.push(obj(507, x, y, { ...front, 6: 90 }));
      if (!has(c - 1, r)) out.push(obj(507, x, y, { ...front, 6: -90 }));
    }
    const uids = await addRaw(call, out);
    return { style: "neon_blocks", restyled_blocks: replace.length, added: uids.length, line_channel: lineCh, glow_channel: glowCh };
  },

  async big_glows(call, a) {
    const rand = rng(a.seed ?? 3);
    const ch = a.color_channel ?? 957;
    await setColor(call, ch, { opacity: 0.6, ...a });
    const out = [];
    const n = a.count ?? Math.max(1, Math.round((a.x_max - a.x_min) / 220));
    for (let i = 0; i < n; i++) {
      const x = a.x_min + rand() * (a.x_max - a.x_min);
      const y = (a.y_min ?? 150) + rand() * ((a.y_max ?? 420) - (a.y_min ?? 150));
      out.push(obj(1888, x, y, { 21: ch, 32: r1(1.8 + rand() * 2.4), 25: -9 }));
    }
    const uids = await addRaw(call, out);
    return { style: "big_glows", added: uids.length, color_channel: ch };
  },
};

// Whole looks in one go: each runs several styles with one palette
const PALETTES = {
  neon_city: { bg: [14, 5, 32], ground: [10, 4, 24], line: [0, 235, 255], glow: [255, 70, 190], back: [32, 11, 62], roof: [190, 90, 255], light: [140, 60, 255], stars: [255, 170, 240] },
  inferno: { bg: [18, 2, 4], ground: [12, 0, 2], line: [255, 60, 40], glow: [255, 120, 0], back: [48, 6, 8], roof: [255, 40, 40], light: [200, 20, 20], stars: [255, 180, 120] },
  ice: { bg: [4, 12, 30], ground: [2, 8, 20], line: [170, 240, 255], glow: [0, 160, 255], back: [10, 30, 60], roof: [120, 220, 255], light: [40, 120, 255], stars: [220, 250, 255] },
  toxic: { bg: [4, 14, 6], ground: [2, 10, 4], line: [120, 255, 60], glow: [40, 255, 120], back: [10, 36, 14], roof: [140, 255, 80], light: [30, 200, 60], stars: [200, 255, 170] },
  void: { bg: [4, 4, 8], ground: [0, 0, 4], line: [255, 255, 255], glow: [160, 160, 255], back: [16, 16, 28], roof: [200, 200, 255], light: [90, 90, 160], stars: [255, 255, 255] },
};

async function decoPreset(call, a) {
  const p = PALETTES[a.preset] || PALETTES.neon_city;
  const set = (channel, [r, g, b], extra = {}) => must(call, { cmd: "editor_set_color", channel, r, g, b, ...extra });
  await set(1000, p.bg);
  await set(1001, p.ground);
  await set(1002, p.glow);
  const area = { x_min: a.x_min, x_max: a.x_max, seed: a.seed };
  const results = [];
  results.push(await DECO_STYLES.neon_blocks(call, { ...area, rgb: p.line, glow_rgb: p.glow }));
  results.push(await DECO_STYLES.ground_glow(call, { ...area, rgb: p.glow, opacity: 1 }));
  if (a.background !== false) results.push(await DECO_STYLES.skyline(call, { ...area, rgb: p.back, roof_rgb: p.roof }));
  results.push(await DECO_STYLES.big_glows(call, { ...area, rgb: p.light, opacity: 0.45, count: Math.max(4, Math.round((a.x_max - a.x_min) / 230)) }));
  results.push(await DECO_STYLES.particles(call, { ...area, rgb: p.stars, count: Math.round((a.x_max - a.x_min) / 70), float: true }));
  return { preset: a.preset || "neon_city", steps: results };
}

// ---------------------------------------------------------------------------
// Triggers made easy
// ---------------------------------------------------------------------------

const TRIGGER_IDS = { move: 901, rotate: 1346, alpha: 1007, pulse: 1006, color: 899, spawn: 1268, toggle: 1049, stop: 1616, follow: 1347, shake: 1520, animate: 1585, follow_player_y: 1814 };

function triggerString(t, i) {
  const id = TRIGGER_IDS[t.type];
  if (!id) throw new Error(`Unknown trigger type "${t.type}"`);
  const e = {};
  const easing = typeof t.easing === "string" ? EASING[t.easing] : t.easing;
  if (t.target_group != null) e[51] = t.target_group;
  if (t.duration != null) e[10] = t.duration;
  if (easing != null) e[30] = easing;
  switch (t.type) {
    case "move":
      e[28] = t.move_x ?? 0; e[29] = t.move_y ?? 0;
      if (t.lock_player_x) e[58] = 1;
      if (t.lock_player_y) e[59] = 1;
      if (t.target_pos_group != null) { e[100] = 1; e[71] = t.target_pos_group; }
      break;
    case "rotate":
      e[68] = t.degrees ?? 360; if (t.times360) e[69] = t.times360;
      if (t.center_group != null) e[71] = t.center_group;
      if (t.lock_rotation) e[70] = 1;
      break;
    case "alpha":
      e[35] = t.opacity ?? 0; break;
    case "pulse": {
      const [r, g, b] = t.rgb ?? [255, 255, 255];
      if (t.target_group == null && t.target_channel != null) e[51] = t.target_channel;
      e[52] = t.target_group != null ? 1 : 0;
      Object.assign(e, { 7: r, 8: g, 9: b, 45: t.fade_in ?? 0, 46: t.hold ?? 0, 47: t.fade_out ?? 0.3 });
      if (t.exclusive) e[86] = 1;
      break;
    }
    case "color": {
      const [r, g, b] = t.rgb ?? [255, 255, 255];
      Object.assign(e, { 23: t.target_channel ?? 1, 7: r, 8: g, 9: b, 10: t.duration ?? 0.5, 35: t.opacity ?? 1 });
      if (t.blending) e[17] = 1;
      break;
    }
    case "spawn": e[63] = t.delay ?? 0; break;
    case "toggle": e[56] = t.activate ? 1 : 0; break;
    case "follow": e[71] = t.follow_group; e[72] = t.x_mod ?? 1; e[73] = t.y_mod ?? 1; break;
    case "shake": e[75] = t.strength ?? 1; e[84] = t.interval ?? 0.05; break;
    case "animate": e[76] = t.animation_id ?? 0; break;
    case "follow_player_y": e[90] = t.speed ?? 1; e[91] = t.delay ?? 0; e[92] = t.offset ?? 0; break;
  }
  if (t.touch) e[11] = 1;
  if (t.spawn_triggered) e[62] = 1;
  if (t.multi) e[87] = 1;
  if (t.groups?.length) e[57] = t.groups;
  if (t.extra) Object.assign(e, t.extra);
  return obj(id, t.x ?? 15, t.y ?? 600 + 30 * (i % 10), e);
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

const objectFields = {
  id: { type: "number", description: "GD object ID (find any with gd_object_catalog)" },
  x: { type: "number", description: "X in level units (1 block = 30; blocks sit at 15 + 30*n)" },
  y: { type: "number", description: "Y in level units (ground top is 0; the first block row is centered at y = 15)" },
  rotation: { type: "number", description: "Rotation in degrees (clockwise)" },
  scale: { type: "number", description: "Uniform scale (1 = normal)" },
  scale_x: { type: "number" },
  scale_y: { type: "number" },
  flip_x: { type: "boolean" },
  flip_y: { type: "boolean" },
  groups: { type: "array", items: { type: "number" }, description: "Group IDs (replaces the object's groups)" },
  main_color: { type: "number", description: "Main color channel ID" },
  detail_color: { type: "number", description: "Detail color channel ID" },
  editor_layer: { type: "number" },
  z_order: { type: "number" },
  z_layer: { type: ["string", "number"], description: "back (behind gameplay) or front (over blocks), or a GD z layer number (save key 24)" },
  extra: {
    type: "object",
    description: "Any other GD object properties, as GD save keys to values (see gd_reference), e.g. {\"35\": \"0.5\"} for opacity",
    additionalProperties: { type: "string" },
  },
};

const area = {
  x_min: { type: "number", description: "Left edge of the area (level units)" },
  x_max: { type: "number", description: "Right edge" },
};

const tools = [
  {
    name: "gd_reference",
    description: "READ THIS FIRST when building or decorating: GD's coordinate system, every object/trigger save key, color channel IDs, easing values, glow and deco object IDs, and how to make decoration look good.",
    inputSchema: { type: "object", properties: {} },
    run: async () => REFERENCE,
  },
  {
    name: "gd_status",
    description: "See what Geometry Dash is showing right now: the screen (main menu, editor, playing...), the open level, object count, camera, and while playing the percent, attempts and player position.",
    inputSchema: { type: "object", properties: {} },
    cmd: "status",
  },
  {
    name: "gd_screenshot",
    description: "See GD's screen as a picture, on any screen (menus, editor, while playing). Only looks: it doesn't control the computer. Use it after every building or decoration change to check how it really looks. In the editor, move the view first with gd_editor_camera.",
    inputSchema: {
      type: "object",
      properties: {
        width: { type: "number", description: "Picture width in pixels (160-1600, default 800)" },
        hide_ui: { type: "boolean", description: "Hide the editor buttons (default true)" },
      },
    },
    run: async (args, call) => {
      const d = await must(call, { cmd: "screenshot", ...args });
      return { image: d.png_base64, text: `${d.width}x${d.height}` };
    },
  },
  {
    name: "gd_object_catalog",
    description: "Every object GD has, read from the game: ID, sprite frame name (tells what it is: 'glow', 'spike', 'd_' deco, 'edit_e' triggers...). With details: kind (solid, hazard, decoration, trigger...), size. Filter by search text, ID range, IDs or kind.",
    inputSchema: {
      type: "object",
      properties: {
        search: { type: "string", description: "Part of the sprite name, e.g. glow, spike, pulse, square, d_cloud" },
        from: { type: "number" }, to: { type: "number" },
        ids: { type: "array", items: { type: "number" } },
        kind: { type: "string", enum: ["solid", "hazard", "decoration", "trigger", "portal", "orb", "pad", "other"], description: "Only this kind (from the sprite name)" },
        details: { type: "boolean", description: "Add kind and size (slower; max 600)" },
        limit: { type: "number" },
      },
    },
    run: async (args, call) => {
      const { kind, ...rest } = args;
      const d = await must(call, { cmd: "object_catalog", ...rest, limit: kind ? 6000 : rest.limit });
      if (kind) d.objects = d.objects.filter((o) => kindFromFrame(o.frame) === kind).slice(0, args.limit || 300);
      for (const o of d.objects) { o.kind = kindFromFrame(o.frame); delete o.type; }
      return d;
    },
  },
  {
    name: "gd_menu",
    description: "Go back to Geometry Dash's main menu.",
    inputSchema: { type: "object", properties: {} },
    cmd: "menu",
  },
  {
    name: "gd_my_levels_list",
    description: "List the levels in My Levels (the player's own created levels) with their index and name.",
    inputSchema: { type: "object", properties: {} },
    cmd: "my_levels_list",
  },
  {
    name: "gd_my_level_new",
    description: "Create a new level in My Levels. Optionally fill it from a GD level string and open it in the editor or play it.",
    inputSchema: {
      type: "object",
      properties: {
        name: { type: "string", description: "Level name (max 20 characters)" },
        level_string: { type: "string", description: "Optional raw (uncompressed) GD level string to put in the level" },
        open: { type: "string", enum: ["edit", "play"], description: "Open it right away in the editor or play it" },
      },
    },
    cmd: "my_level_new",
  },
  {
    name: "gd_my_level_open",
    description: "Open one of the player's own levels (from gd_my_levels_list) in the editor or play it.",
    inputSchema: {
      type: "object",
      properties: {
        index: { type: "number", description: "Index from gd_my_levels_list" },
        name: { type: "string", description: "Or the exact level name" },
        mode: { type: "string", enum: ["edit", "play"], description: "Default: edit" },
      },
    },
    cmd: "my_level_open",
  },
  {
    name: "gd_online_level_open",
    description: "Find an online level by its ID and open its page. With play = true it also downloads and starts the level.",
    inputSchema: {
      type: "object",
      properties: { id: { type: "number", description: "Online level ID" }, play: { type: "boolean" } },
      required: ["id"],
    },
    cmd: "online_level_open",
  },
  {
    name: "gd_editor_get_objects",
    description: "Read objects in the open editor level. Filter by area, object ID or group. Each object has a uid used to edit or delete it (uids change when an object is edited).",
    inputSchema: {
      type: "object",
      properties: {
        x_min: { type: "number" }, x_max: { type: "number" }, y_min: { type: "number" }, y_max: { type: "number" },
        id: { type: "number", description: "Only this object ID" },
        group: { type: "number", description: "Only objects in this group" },
        limit: { type: "number", description: "Max objects to return (default 300, max 5000)" },
        offset: { type: "number", description: "Skip this many matches (for paging)" },
        full: { type: "boolean", description: "Also return each object's full GD save string (shows trigger settings)" },
      },
    },
    cmd: "editor_get_objects",
  },
  {
    name: "gd_editor_add_objects",
    description: "Place objects in the open editor level. Give a list of objects, and/or raw GD object strings (keys in gd_reference). Can be undone in GD.",
    inputSchema: {
      type: "object",
      properties: {
        objects: { type: "array", items: { type: "object", properties: objectFields, required: ["id"] } },
        raw: { type: "string", description: "Raw GD objects, e.g. \"1,1,2,45,3,15;1,8,2,75,3,15\"" },
      },
    },
    cmd: "editor_add_objects",
  },
  {
    name: "gd_editor_edit_objects",
    description: "Change objects in the open editor level: move (x, y or dx, dy), rotate, scale, flip, colors, z order, any save key, and groups (set all, or add_groups / remove_groups). Returns each object's new uid.",
    inputSchema: {
      type: "object",
      properties: {
        uids: { type: "array", items: { type: "number" } },
        set: {
          type: "object",
          properties: {
            ...objectFields,
            dx: { type: "number", description: "Move by this much on X" },
            dy: { type: "number", description: "Move by this much on Y" },
            add_groups: { type: "array", items: { type: "number" }, description: "Add these groups, keep the others" },
            remove_groups: { type: "array", items: { type: "number" }, description: "Remove these groups" },
          },
        },
      },
      required: ["uids", "set"],
    },
    cmd: "editor_edit_objects",
  },
  {
    name: "gd_editor_delete_objects",
    description: "Delete objects from the open editor level by uid, or everything with all = true.",
    inputSchema: {
      type: "object",
      properties: { uids: { type: "array", items: { type: "number" } }, all: { type: "boolean" } },
    },
    cmd: "editor_delete_objects",
  },
  {
    name: "gd_editor_selection",
    description: "Work with what is selected in the editor: get what the player selected (to edit exactly that), select objects for them (set / add), or clear.",
    inputSchema: {
      type: "object",
      properties: {
        action: { type: "string", enum: ["get", "set", "add", "clear"], description: "Default get" },
        uids: { type: "array", items: { type: "number" } },
        full: { type: "boolean" },
      },
    },
    cmd: "editor_selection",
  },
  {
    name: "gd_editor_groups",
    description: "Group IDs in the open level: which are used (object counts, and whether triggers target them) and free ones to use for new animated deco.",
    inputSchema: {
      type: "object",
      properties: {
        free: { type: "number", description: "How many free group IDs to suggest (default 10)" },
        free_from: { type: "number", description: "Start looking from this ID (e.g. 900 to keep your additions together)" },
      },
    },
    cmd: "editor_groups",
  },
  {
    name: "gd_editor_set_color",
    description: "Set a color channel in the open level (1-999, 1000 = BG, 1001 = Ground, 1002 = Line, 1009 = Ground 2, 1013/1014 = Middleground). Use blending for glows and lights.",
    inputSchema: {
      type: "object",
      properties: {
        channel: { type: "number" },
        r: { type: "number" }, g: { type: "number" }, b: { type: "number" },
        blending: { type: "boolean" },
        opacity: { type: "number", description: "0 to 1" },
      },
      required: ["channel", "r", "g", "b"],
    },
    cmd: "editor_set_color",
  },
  {
    name: "gd_editor_add_triggers",
    description: "Add triggers without knowing GD's save keys: move, rotate, alpha, pulse, color, spawn, toggle, stop, follow, shake, animate, follow_player_y. Triggers fire when the player passes their x (or when spawned/touched).",
    inputSchema: {
      type: "object",
      properties: {
        triggers: {
          type: "array",
          items: {
            type: "object",
            properties: {
              type: { type: "string", enum: Object.keys(TRIGGER_IDS) },
              x: { type: "number", description: "Where it fires (level units)" },
              y: { type: "number", description: "Where it sits (default above the level)" },
              target_group: { type: "number" },
              target_channel: { type: "number", description: "Color channel (color trigger, or pulse on a channel)" },
              duration: { type: "number", description: "Seconds" },
              easing: { type: ["string", "number"], description: `One of: ${Object.keys(EASING).join(", ")}` },
              move_x: { type: "number" }, move_y: { type: "number" },
              lock_player_x: { type: "boolean" }, lock_player_y: { type: "boolean" },
              target_pos_group: { type: "number", description: "Move: move to this group's position" },
              degrees: { type: "number" }, times360: { type: "number" }, center_group: { type: "number" }, lock_rotation: { type: "boolean" },
              opacity: { type: "number" },
              rgb: { type: "array", items: { type: "number" }, description: "[r, g, b] for pulse / color" },
              fade_in: { type: "number" }, hold: { type: "number" }, fade_out: { type: "number" }, exclusive: { type: "boolean" },
              blending: { type: "boolean" },
              delay: { type: "number", description: "Spawn delay / follow player Y delay" },
              activate: { type: "boolean", description: "Toggle: true = turn group on" },
              follow_group: { type: "number" }, x_mod: { type: "number" }, y_mod: { type: "number" },
              strength: { type: "number" }, interval: { type: "number" }, animation_id: { type: "number" },
              speed: { type: "number" }, offset: { type: "number" },
              touch: { type: "boolean" }, spawn_triggered: { type: "boolean" }, multi: { type: "boolean" },
              groups: { type: "array", items: { type: "number" }, description: "Groups of the trigger itself (so a spawn trigger can start it)" },
              extra: { type: "object", additionalProperties: { type: ["string", "number"] }, description: "Any other save keys" },
            },
            required: ["type"],
          },
        },
      },
      required: ["triggers"],
    },
    run: async (args, call) => {
      const uids = await addRaw(call, (args.triggers || []).map(triggerString));
      return { added: uids };
    },
  },
  {
    name: "gd_deco",
    description:
      "Build a whole decoration layout in an area of the open level in one go. Styles: edge_glow (glow on every exposed edge of solid blocks), " +
      "outline (lines on block edges), ground_glow, big_glows (soft background lights), particles (stars/dust, optionally floating up), " +
      "rings (spinning rings of light, with rotate triggers), beams (background light beams that sway on the beat, with move triggers), " +
      "pulse_beat (pulse triggers on a beat grid for a group or color), skyline (solid tower silhouettes behind the level, glowing rooflines, windows), " +
      "neon_blocks (restyle gameplay blocks: black blocks, bright outlines on outer edges, soft top glow). " +
      "Or give preset (neon_city, inferno, ice, toxic, void) for a whole matching look in one go. " +
      "Only real blocks get edge effects (spikes and deco are skipped). Animated styles take free group IDs automatically. " +
      "Give rgb to set the style's color channel. Always check the result with gd_screenshot and adjust.",
    inputSchema: {
      type: "object",
      properties: {
        style: { type: "string", enum: Object.keys(DECO_STYLES), description: "One style (or use preset instead)" },
        preset: { type: "string", enum: Object.keys(PALETTES), description: "A whole look: blocks, ground, background, lights, stars" },
        z_layer: { type: ["string", "number"], description: "back (behind gameplay) or front (over blocks), or a GD z layer number" },
        roof_rgb: { type: "array", items: { type: "number" } }, glow_rgb: { type: "array", items: { type: "number" } },
        windows: { type: "number", description: "skyline: share of lit windows 0-1" },
        background: { type: "boolean", description: "preset: include the skyline (default true)" },
        ...area,
        y_min: { type: "number" }, y_max: { type: "number" },
        color_channel: { type: "number", description: "Channel the deco uses (each style has its own default, 950+)" },
        rgb: { type: "array", items: { type: "number" }, description: "Set that channel to this [r, g, b]" },
        blending: { type: "boolean", description: "Default true when rgb is given" },
        opacity: { type: "number" },
        count: { type: "number" }, seed: { type: "number" }, scale: { type: "number" }, z_order: { type: "number" },
        sides: { type: "boolean", description: "edge_glow: also glow the left/right sides (default false: top/bottom only looks cleaner)" },
        thin: { type: "boolean", description: "ground_glow: false for a tall glow (default thin strip)" },
        object_id: { type: "number", description: "outline: line object to use (default 507)" },
        float: { type: "boolean", description: "particles: drift upward" },
        float_distance: { type: "number" }, float_seconds: { type: "number" },
        centers: { type: "array", items: { type: "array", items: { type: "number" } }, description: "rings: [[x, y], ...]" },
        radius: { type: "number" }, degrees_per_second: { type: "number" }, y: { type: "number" },
        spacing: { type: "number" }, distance: { type: "number" }, move_seconds: { type: "number" },
        beat: { type: "number", description: "Beat length in level units (look at the spacing of existing pulse triggers; default 180)" },
        beat_start: { type: "number" }, beats_per_move: { type: "number" }, beats_per_pulse: { type: "number" },
        target_group: { type: "number" }, target_channel: { type: "number" },
        fade_in: { type: "number" }, hold: { type: "number" }, fade_out: { type: "number" },
        min_height: { type: "number" }, max_height: { type: "number" }, window_channel: { type: "number" },
        group_from: { type: "number", description: "Look for free groups from this ID (default 900)" },
      },
      required: ["x_min", "x_max"],
    },
    run: async (args, call) => {
      if (args.preset) return decoPreset(call, args);
      const fn = DECO_STYLES[args.style];
      if (!fn) throw new Error(`Give a style (${Object.keys(DECO_STYLES).join(", ")}) or a preset (${Object.keys(PALETTES).join(", ")})`);
      return fn(call, args);
    },
  },
  {
    name: "gd_editor_camera",
    description: "Move the editor view to look at a spot (level coordinates) and/or change the zoom.",
    inputSchema: {
      type: "object",
      properties: { x: { type: "number" }, y: { type: "number" }, zoom: { type: "number", description: "0.1 to 4" } },
    },
    cmd: "editor_camera",
  },
  {
    name: "gd_editor_playtest",
    description: "Start or stop the editor playtest of the open level.",
    inputSchema: { type: "object", properties: { action: { type: "string", enum: ["start", "stop"] } } },
    cmd: "editor_playtest",
  },
  {
    name: "gd_level_export",
    description: "Get the open editor level as a raw GD level string (settings header + all objects). Big levels give a lot of text: prefer gd_editor_get_objects with filters.",
    inputSchema: { type: "object", properties: {} },
    cmd: "level_export",
  },
  {
    name: "gd_level_import",
    description: "Load objects from a raw GD level string into the open editor level (replaces everything unless replace = false). The level's settings header is skipped.",
    inputSchema: {
      type: "object",
      properties: { level_string: { type: "string" }, replace: { type: "boolean", description: "Default true" } },
      required: ["level_string"],
    },
    cmd: "level_import",
  },
];

const instructions =
  "Controls a running Geometry Dash (with the Connect MCP AI mod). Your moves show in GD's editor as an AI cursor with your name. Call gd_status first to see where the game is, and gd_reference " +
  "before building or decorating. Editor tools need a level open in the editor (gd_my_level_open or gd_my_level_new with open = edit). " +
  "Level units: one block = 30; the ground top is y = 0, the first block row is centered at y = 15. " +
  "Only add to a player's level unless they ask you to remove things, keep new animated deco in free groups (gd_editor_groups), " +
  "and look at your work with gd_screenshot.";

const byName = Object.fromEntries(tools.map((t) => [t.name, t]));

// Runs one tool; `call` sends a command to GD (local, or remote through Supabase)
async function runTool(name, args, call) {
  const tool = byName[name];
  if (!tool) return { content: [{ type: "text", text: `Unknown tool ${name}` }], isError: true };
  try {
    if (tool.run) {
      const out = await tool.run(args || {}, call);
      if (out && out.image) {
        return { content: [{ type: "image", data: out.image, mimeType: "image/png" }, { type: "text", text: out.text || "" }], isError: false };
      }
      return { content: [{ type: "text", text: typeof out === "string" ? out : JSON.stringify(out, null, 1) }], isError: false };
    }
    args = { ...(args || {}) };
    // friendly z_layer ("back" / "front") -> GD save key 24
    const withLayer = (o) => {
      if (!o || o.z_layer == null) return o;
      const { z_layer, ...rest } = o;
      return { ...rest, extra: { ...(rest.extra || {}), 24: String(zLayer(z_layer)) } };
    };
    if (Array.isArray(args.objects)) args.objects = args.objects.map(withLayer);
    if (args.set) args.set = withLayer(args.set);
    const answer = await call({ cmd: tool.cmd, ...args });
    const text = answer.ok ? JSON.stringify(answer.data ?? "done", null, 1) : `Error: ${answer.error}`;
    return { content: [{ type: "text", text }], isError: !answer.ok };
  } catch (e) {
    return { content: [{ type: "text", text: `Error: ${e.message || e}` }], isError: true };
  }
}

const toolList = () => tools.map(({ name, description, inputSchema }) => ({ name, description, inputSchema }));

// ---------------------------------------------------------------------------
// MCP over stdio (JSON-RPC 2.0, one message per line)
// ---------------------------------------------------------------------------

function send(msg) {
  process.stdout.write(JSON.stringify(msg) + "\n");
}

async function handle(msg) {
  const { id, method, params } = msg;
  const isRequest = id !== undefined && id !== null;
  try {
    if (method === "initialize") {
      if (!process.env.GD_CONNECT_AI_NAME) AI_NAME = friendlyAIName(params?.clientInfo?.name);
      return send({
        jsonrpc: "2.0",
        id,
        result: {
          protocolVersion: params?.protocolVersion || "2025-06-18",
          capabilities: { tools: {} },
          serverInfo: SERVER_INFO,
          instructions,
        },
      });
    }
    if (method === "ping") return isRequest && send({ jsonrpc: "2.0", id, result: {} });
    if (method === "tools/list") return send({ jsonrpc: "2.0", id, result: { tools: toolList() } });
    if (method === "tools/call") {
      if (!byName[params?.name]) return send({ jsonrpc: "2.0", id, error: { code: -32602, message: `Unknown tool ${params?.name}` } });
      return send({ jsonrpc: "2.0", id, result: await runTool(params.name, params.arguments, callGD) });
    }
    if (method?.startsWith("notifications/")) return; // nothing to do
    if (isRequest) send({ jsonrpc: "2.0", id, error: { code: -32601, message: `Method not found: ${method}` } });
  } catch (e) {
    if (isRequest) send({ jsonrpc: "2.0", id, error: { code: -32603, message: String(e?.message || e) } });
  }
}

module.exports = { friendlyAIName, tools, toolList, runTool, instructions, callRemote, SERVER_INFO, triggerString, DECO_STYLES };

if (require.main === module) {
  const rl = readline.createInterface({ input: process.stdin, terminal: false });
  rl.on("line", (line) => {
    if (!line.trim()) return;
    let msg;
    try {
      msg = JSON.parse(line);
    } catch {
      return send({ jsonrpc: "2.0", id: null, error: { code: -32700, message: "Parse error" } });
    }
    if (Array.isArray(msg)) msg.forEach(handle);
    else handle(msg);
  });
}
