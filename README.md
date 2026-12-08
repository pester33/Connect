# Connect MCP AI: Claude / any MCP AI ↔ Geometry Dash (Geode mod + MCP bridge)

Lets Claude control Geometry Dash on your PC or phone: build in the editor, open and play levels, and read/write level files.

How it works: the **Connect** mod runs a small server inside GD at `127.0.0.1:47390` (only this computer can reach it).
The **MCP bridge** (`mcp/gd-connect-mcp.js`) is started by Claude and passes Claude's tool calls to the mod.

## 1. Install the mod
- **GD 2.2091** (Geode 6.0.0): https://github.com/pester33/Connect/releases/download/latest-build-2.2091/pester.connect.geode
- **GD 2.2081** (Geode 5.11.2): https://github.com/pester33/Connect/releases/download/latest-build/pester.connect.geode

Windows, Android and iOS (iOS on GD 2.2091 only). On PC the main menu says **"Connect is ready for Claude"**.

## 2. Get the bridge
Install [Node.js](https://nodejs.org) (18 or newer). Download
[`mcp/gd-connect-mcp.js`](https://raw.githubusercontent.com/pester33/Connect/main/mcp/gd-connect-mcp.js)
and save it somewhere, for example `C:\Users\YOU\gd-connect-mcp.js`.

## 3. Add it to Claude (or another AI app)
**Claude Desktop**: Settings → Developer → Edit Config, and add this inside `claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "geometry-dash": {
      "command": "node",
      "args": ["C:\\Users\\YOU\\gd-connect-mcp.js"]
    }
  }
}
```

Then restart Claude Desktop. **Claude Code**: `claude mcp add geometry-dash -- node C:\Users\YOU\gd-connect-mcp.js`

If you change the port in the mod's settings, add `"env": { "GD_CONNECT_PORT": "12345" }` next to `"args"`.

### Other AI apps
Connect is a normal MCP server, so any AI app that supports MCP can use it. Add a server that runs
`node C:\Users\YOU\gd-connect-mcp.js` (same as above):

| App | Where |
|---|---|
| Cursor | `~/.cursor/mcp.json` (same `mcpServers` block as above) |
| Windsurf | `~/.codeium/windsurf/mcp_config.json` (same `mcpServers` block) |
| Gemini CLI | `~/.gemini/settings.json` (same `mcpServers` block) |
| LM Studio | Program → Install → Edit `mcp.json` (same `mcpServers` block) |
| VS Code (Copilot) | `.vscode/mcp.json`: `{ "servers": { "geometry-dash": { "type": "stdio", "command": "node", "args": ["C:\\Users\\YOU\\gd-connect-mcp.js"] } } }` |
| Apps with remote MCP (e.g. ChatGPT connectors) | the online connector URL below |

The AI cursor in GD's editor shows the app's name (Claude, Cursor, Gemini...). To pick your own, add
`"env": { "GD_CONNECT_AI_NAME": "Your name" }`. For the online connector, add `&name=Your%20name` to its URL.

## The AI cursor and screen view
- While the AI works in the editor, an orange cursor with its name moves to whatever it places, edits,
  selects or deletes, with a short note of what it did. Tap the **AI** button at the top left of the
  editor to show or hide it.
- `gd_screenshot` lets the AI see GD's screen (menus, editor, gameplay) as a picture. It only looks:
  it can't click or type anywhere on your computer.

## GD on your phone
1. Install the mod on your phone and tap the blue **AI** button on GD's main menu. It shows your **pair code** (like `K7QM-2XRP-91TD`).
2. On your PC, add the code to the bridge's settings in `claude_desktop_config.json`:
   ```json
   "geometry-dash": {
     "command": "node",
     "args": ["C:\\Users\\YOU\\gd-connect-mcp.js"],
     "env": { "GD_CONNECT_CODE": "K7QM-2XRP-91TD" }
   }
   ```
3. Restart Claude Desktop. The bridge tries GD on your PC first, and if it isn't open there, it reaches your phone through Supabase.

**New code** in the popup makes a fresh code; the old one stops working right away.

## Only a phone? Use the Claude app (online connector)
The `api/mcp.js` file is an online version of the bridge, so the Claude app on your phone can control GD on your phone.

1. On vercel.com: **Add New → Project**, import **pester33/Connect**, leave the settings as they are, press **Deploy**.
2. Your connector URL is `https://YOUR-APP.vercel.app/api/mcp?code=YOUR-PAIR-CODE`.
3. On claude.ai (in a browser, also works on a phone): **Settings → Connectors → Add custom connector**, paste the URL, add it.
4. In the Claude app, turn the connector on in a chat (**+** → Connectors) and ask Claude to do something in GD.

Keep the URL private: it contains your pair code.

## Tools Claude gets
| Tool | What it does |
|---|---|
| `gd_reference` | Built-in guide: coordinates, every object and trigger key, color channels, easings, glow/deco IDs, deco tips |
| `gd_screenshot` | A picture of GD's screen, so Claude can see its own building and decoration |
| `gd_object_catalog` | Every object in GD (read from the game): ID, sprite name, kind (solid, hazard, deco, trigger...), size |
| `gd_status` | Current screen, open level, object count, camera; while playing: percent, attempts, player position |
| `gd_menu` | Go to the main menu |
| `gd_my_levels_list` / `gd_my_level_open` / `gd_my_level_new` | Your own levels: list, open (edit or play), create (optionally from a level string) |
| `gd_online_level_open` | Open an online level by ID (optionally play it) |
| `gd_editor_get_objects` | Read objects (filter by area, object ID, group) |
| `gd_editor_add_objects` / `gd_editor_edit_objects` / `gd_editor_delete_objects` | Place, change (incl. add/remove groups), delete objects |
| `gd_editor_selection` | Get what you selected in the editor, or select objects for you |
| `gd_editor_groups` | Used group IDs (and which triggers target them), free ones for new deco |
| `gd_editor_add_triggers` | Move, rotate, alpha, pulse, color, spawn, toggle, stop, follow, shake, animate, follow player Y, with plain settings |
| `gd_deco` | Whole deco layouts in one go: edge_glow, outline, ground_glow, big_glows, particles, rings, beams, pulse_beat, skyline |
| `gd_editor_set_color` | Set a color channel (BG, Ground, 1-999...) |
| `gd_editor_camera` / `gd_editor_playtest` | Move the view, start/stop playtest |
| `gd_level_export` / `gd_level_import` | The open level as a raw level string, or load objects from one |

## Safety
- The server only listens on `127.0.0.1`, so nothing outside your PC can connect.
- The phone connection goes through Supabase under your pair code: the database only allows Connect's functions (no direct table access), and each needs the code, so only someone who knows it can send commands or read answers. Make a new code any time. Running your own copy? Run `supabase/connect.sql` in your project and set the URL and publishable key in the mod settings and `GD_CONNECT_SUPABASE_URL` / `GD_CONNECT_SUPABASE_KEY`. Never use a secret key.
- Requests must carry the `X-GD-Connect` header, and anything sent from a web page is refused, so websites can't control GD.
- Turn it off any time in the mod's settings ("Let Claude connect").

## Online connector on Supabase (no PC, no Vercel)
For using GD on your phone with only the Claude app:
1. Run `supabase/connect.sql` in your Supabase project (SQL Editor) if you haven't.
2. Supabase → **Edge Functions** → **Deploy a new function** → **Via Editor**. Name it `connect-mcp`,
   paste all of [`supabase/functions/connect-mcp/index.ts`](supabase/functions/connect-mcp/index.ts), Deploy.
3. In that function's **Details / Settings**, turn **off** "Verify JWT" (Claude can't send a Supabase login).
4. In Claude: **Customize > Connectors → + Add → Add custom connector**, URL:
   `https://YOUR-PROJECT.supabase.co/functions/v1/connect-mcp?code=YOUR-PHONE-PAIR-CODE`
5. Keep GD open on the phone (Android split screen, or Claude on another device).

The URL holds your pair code: keep it private, and make a new code in GD if it leaks.

