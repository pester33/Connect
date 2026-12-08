// Geometry Dash Connect: online MCP connector (runs on Vercel)
// Lets the Claude app (phone, web, desktop) reach GD on your phone through Supabase.
// Add it in Claude as a custom connector:  https://YOUR-APP.vercel.app/api/mcp?code=YOUR-PAIR-CODE

const { friendlyAIName, tools, toolList, runTool, instructions, callRemote, SERVER_INFO } = require("../mcp/gd-connect-mcp.js");

const byName = Object.fromEntries(tools.map((t) => [t.name, t]));

function pairCodeFrom(req) {
  const url = new URL(req.url, "http://localhost");
  return (url.searchParams.get("code") || req.headers["x-gd-connect-code"] || "").toString().trim().toUpperCase();
}

async function readBody(req) {
  if (req.body !== undefined) return typeof req.body === "string" ? JSON.parse(req.body || "null") : req.body;
  const chunks = [];
  for await (const c of req) chunks.push(c);
  const text = Buffer.concat(chunks).toString("utf8");
  return text ? JSON.parse(text) : null;
}

function aiNameFrom(req) {
  const url = new URL(req.url, "http://localhost");
  return friendlyAIName(url.searchParams.get("name") || req.headers["x-gd-connect-ai"] || "");
}

async function handle(msg, code, aiName = "AI") {
  const { id, method, params } = msg || {};
  const isRequest = id !== undefined && id !== null;
  if (!isRequest) return null; // notifications get no answer
  if (method === "initialize") {
    return {
      jsonrpc: "2.0",
      id,
      result: {
        protocolVersion: params?.protocolVersion || "2025-06-18",
        capabilities: { tools: {} },
        serverInfo: { ...SERVER_INFO, name: "geometry-dash-connect-online" },
        instructions,
      },
    };
  }
  if (method === "ping") return { jsonrpc: "2.0", id, result: {} };
  if (method === "tools/list") {
    return { jsonrpc: "2.0", id, result: { tools: toolList() } };
  }
  if (method === "tools/call") {
    const tool = byName[params?.name];
    if (!tool) return { jsonrpc: "2.0", id, error: { code: -32602, message: `Unknown tool ${params?.name}` } };
    if (code.length < 12) {
      return { jsonrpc: "2.0", id, result: { content: [{ type: "text", text: "Error: This connector's URL has no pair code. Add ?code=YOUR-CODE (from the AI button in GD) to the connector URL." }], isError: true } };
    }
    return { jsonrpc: "2.0", id, result: await runTool(params.name, params.arguments, (p) => callRemote({ _ai: aiName, ...p }, code)) };
  }
  return { jsonrpc: "2.0", id, error: { code: -32601, message: `Method not found: ${method}` } };
}

module.exports = async (req, res) => {
  res.setHeader("Cache-Control", "no-store");
  if (req.method === "GET") {
    // no server-to-client stream: every answer comes back on its POST
    res.statusCode = 405;
    res.setHeader("Allow", "POST");
    return res.end();
  }
  if (req.method === "DELETE") {
    res.statusCode = 200;
    return res.end();
  }
  if (req.method !== "POST") {
    res.statusCode = 405;
    return res.end();
  }
  let body;
  try {
    body = await readBody(req);
  } catch {
    res.statusCode = 400;
    res.setHeader("Content-Type", "application/json");
    return res.end(JSON.stringify({ jsonrpc: "2.0", id: null, error: { code: -32700, message: "Parse error" } }));
  }
  const code = pairCodeFrom(req);
  const messages = Array.isArray(body) ? body : [body];
  const aiName = aiNameFrom(req);
  const answers = (await Promise.all(messages.map((m) => handle(m, code, aiName)))).filter(Boolean);
  if (answers.length === 0) {
    res.statusCode = 202;
    return res.end();
  }
  res.statusCode = 200;
  res.setHeader("Content-Type", "application/json");
  res.end(JSON.stringify(Array.isArray(body) ? answers : answers[0]));
};
