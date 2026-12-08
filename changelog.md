# v1.5.0
- Renamed to Connect MCP AI, new logo
- Deco presets: neon_city, inferno, ice, toxic, void (blocks, ground, background, lights, stars in one go)
- New neon_blocks style; skyline now builds solid silhouettes behind the level
- Edge effects only touch real blocks (spikes, deco and moving blocks are skipped)
- Draw layers: z_layer back / front on deco and objects
- Object catalog: kind from the sprite name (solid, hazard, decoration, trigger, portal, orb, pad)
- Phone link fix: answers from GD always get through

# v1.1.0
- Phones: Claude can reach GD on Android and iOS through a pair code (AI button on the main menu)
- The bridge tries GD on your PC first, then your phone
- Online connector (api/mcp.js, for Vercel) so the Claude phone app can control GD on your phone

# v1.0.0
- First version: Claude can build in the editor, open and play levels, and read and write level files through MCP
