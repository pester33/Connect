#!/usr/bin/env node
// Geometry Dash Connect: MCP bridge
// Claude starts this file; it passes Claude's tool calls to the Connect mod running inside GD
// (a local server on 127.0.0.1). No packages needed, just Node.js 18 or newer.

const http = require("http");
const readline = require("readline");

const PORT = Number(process.env.GD_CONNECT_PORT || 47390);
// Pair code from the Connect popup in GD (the AI button on the main menu): lets Claude reach GD on your phone
const CODE = (process.env.GD_CONNECT_CODE || "").trim().toUpperCase();
const FIREBASE = (process.env.GD_CONNECT_FIREBASE || "https://playground-z-1daf9-default-rtdb.firebaseio.com").replace(/\/+$/, "");
const SERVER_INFO = { name: "geometry-dash-connect", version: "1.1.0" };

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

// Through Firebase: drop the command under the pair code, wait for GD on the phone to answer
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function callRemote(payload, code = CODE) {
  const base = `${FIREBASE}/connect/${encodeURIComponent(code)}`;
  try {
    const sent = await fetch(`${base}/cmd.json`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ p: JSON.stringify(payload), t: { ".sv": "timestamp" } }),
    });
    if (!sent.ok) {
      return { ok: false, error: sent.status === 401 || sent.status === 403
        ? "Firebase refused the command. Check the pair code (12 characters) and the database rules."
        : `Firebase error ${sent.status}` };
    }
    const { name: id } = await sent.json();
    const deadline = Date.now() + 30000;
    while (Date.now() < deadline) {
      await sleep(350);
      const res = await fetch(`${base}/res/${id}.json`);
      if (!res.ok) continue;
      const answer = await res.json();
      if (answer && typeof answer.r === "string") {
        fetch(`${base}/res/${id}.json`, { method: "DELETE" }).catch(() => {});
        try {
          return JSON.parse(answer.r);
        } catch {
          return { ok: false, error: "Bad answer from GD" };
        }
      }
    }
    // nobody picked it up: take it back so it doesn't run later by surprise
    fetch(`${base}/cmd/${id}.json`, { method: "DELETE" }).catch(() => {});
    return { ok: false, error: "GD on your phone didn't answer. Is GD open with Connect, and is the pair code right?" };
  } catch (e) {
    return { ok: false, error: `Couldn't reach Firebase: ${e.message}` };
  }
}

// GD on this PC first; if it isn't open there, GD on the phone (when a pair code is set)
async function callGD(payload) {
  const local = await callLocal(payload);
  if (!local.notRunning) return local;
  if (CODE.length >= 12) return callRemote(payload);
  return {
    ok: false,
    error: `${local.error} Open GD with the Connect mod. To use GD on your phone, set GD_CONNECT_CODE to the pair code from the Connect popup (AI button on GD's main menu).`,
  };
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

const objectFields = {
  id: { type: "number", description: "GD object ID (e.g. 1 = default block, 8 = spike, 914 = text, 1007 = alpha trigger)" },
  x: { type: "number", description: "X position in level units (one grid block = 30 units; blocks sit on multiples of 30 plus 15)" },
  y: { type: "number", description: "Y position (the ground top is at 105 in a normal level; the first block row centers at y = 105)" },
  rotation: { type: "number", description: "Rotation in degrees" },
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
  extra: {
    type: "object",
    description: "Any other GD object properties, as GD save keys to values, e.g. {\"31\": \"base64 text\"} for text objects",
    additionalProperties: { type: "string" },
  },
};

const tools = [
  {
    name: "gd_status",
    description: "See what Geometry Dash is showing right now: the screen (main menu, editor, playing...), the open level, object count, camera, and while playing the percent, attempts and player position.",
    inputSchema: { type: "object", properties: {} },
    cmd: "status",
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
        full: { type: "boolean", description: "Also return each object's full GD save string" },
      },
    },
    cmd: "editor_get_objects",
  },
  {
    name: "gd_editor_add_objects",
    description: "Place objects in the open editor level. Give a list of objects, and/or raw GD object strings. Can be undone in GD.",
    inputSchema: {
      type: "object",
      properties: {
        objects: { type: "array", items: { type: "object", properties: objectFields, required: ["id"] } },
        raw: { type: "string", description: "Raw GD objects, e.g. \"1,1,2,45,3,105;1,8,2,75,3,105\"" },
      },
    },
    cmd: "editor_add_objects",
  },
  {
    name: "gd_editor_edit_objects",
    description: "Change objects in the open editor level: move (x, y or dx, dy), rotate, scale, flip, set groups or colors. Returns each object's new uid.",
    inputSchema: {
      type: "object",
      properties: {
        uids: { type: "array", items: { type: "number" } },
        set: {
          type: "object",
          properties: { ...objectFields, dx: { type: "number", description: "Move by this much on X" }, dy: { type: "number", description: "Move by this much on Y" } },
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
    name: "gd_editor_set_color",
    description: "Set a color channel in the open level (1-999, 1000 = BG, 1001 = Ground, 1002 = Line, 1009 = Ground 2, 1013/1014 = Middleground).",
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
    description: "Get the open editor level as a raw GD level string (settings header + all objects).",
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
  "Controls a running Geometry Dash (with the Connect mod). Call gd_status first to see where the game is. " +
  "Editor tools need a level open in the editor (gd_my_level_open or gd_my_level_new with open = edit). " +
  "Level units: one block = 30; the ground top is y = 105 at the start of a level.";

const byName = Object.fromEntries(tools.map((t) => [t.name, t]));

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
    if (method === "tools/list") {
      return send({
        jsonrpc: "2.0",
        id,
        result: { tools: tools.map(({ name, description, inputSchema }) => ({ name, description, inputSchema })) },
      });
    }
    if (method === "tools/call") {
      const tool = byName[params?.name];
      if (!tool) return send({ jsonrpc: "2.0", id, error: { code: -32602, message: `Unknown tool ${params?.name}` } });
      const answer = await callGD({ cmd: tool.cmd, ...(params.arguments || {}) });
      const text = answer.ok ? JSON.stringify(answer.data ?? "done", null, 1) : `Error: ${answer.error}`;
      return send({ jsonrpc: "2.0", id, result: { content: [{ type: "text", text }], isError: !answer.ok } });
    }
    if (method?.startsWith("notifications/")) return; // nothing to do
    if (isRequest) send({ jsonrpc: "2.0", id, error: { code: -32601, message: `Method not found: ${method}` } });
  } catch (e) {
    if (isRequest) send({ jsonrpc: "2.0", id, error: { code: -32603, message: String(e?.message || e) } });
  }
}

module.exports = { tools, instructions, callRemote, SERVER_INFO };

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
