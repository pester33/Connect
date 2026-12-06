# Connect: Claude ↔ Geometry Dash (Geode mod + MCP bridge)

Lets Claude control Geometry Dash on your PC: build in the editor, open and play levels, and read/write level files.

How it works: the **Connect** mod runs a small server inside GD at `127.0.0.1:47390` (only this computer can reach it).
The **MCP bridge** (`mcp/gd-connect-mcp.js`) is started by Claude and passes Claude's tool calls to the mod.

## 1. Install the mod
- **GD 2.2091** (Geode 6.0.0): https://github.com/pester33/Connect/releases/download/latest-build-2.2091/pester.connect.geode
- **GD 2.2081** (Geode 5.11.2): https://github.com/pester33/Connect/releases/download/latest-build/pester.connect.geode

Windows only. Open GD: the main menu says **"Connect is ready for Claude"**.

## 2. Get the bridge
Install [Node.js](https://nodejs.org) (18 or newer). Download
[`mcp/gd-connect-mcp.js`](https://raw.githubusercontent.com/pester33/Connect/main/mcp/gd-connect-mcp.js)
and save it somewhere, for example `C:\Users\YOU\gd-connect-mcp.js`.

## 3. Add it to Claude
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

## Tools Claude gets
| Tool | What it does |
|---|---|
| `gd_status` | Current screen, open level, object count, camera; while playing: percent, attempts, player position |
| `gd_menu` | Go to the main menu |
| `gd_my_levels_list` / `gd_my_level_open` / `gd_my_level_new` | Your own levels: list, open (edit or play), create (optionally from a level string) |
| `gd_online_level_open` | Open an online level by ID (optionally play it) |
| `gd_editor_get_objects` | Read objects (filter by area, object ID, group) |
| `gd_editor_add_objects` / `gd_editor_edit_objects` / `gd_editor_delete_objects` | Place, change, delete objects |
| `gd_editor_set_color` | Set a color channel (BG, Ground, 1-999...) |
| `gd_editor_camera` / `gd_editor_playtest` | Move the view, start/stop playtest |
| `gd_level_export` / `gd_level_import` | The open level as a raw level string, or load objects from one |

## Safety
- The server only listens on `127.0.0.1`, so nothing outside your PC can connect.
- Requests must carry the `X-GD-Connect` header, and anything sent from a web page is refused, so websites can't control GD.
- Turn it off any time in the mod's settings ("Let Claude connect").
