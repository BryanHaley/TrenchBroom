# TrenchBroom MCP bridge

Lets an MCP client (Claude Code, or anything else that speaks MCP) build levels *through
TrenchBroom* instead of editing `.map` files by hand. Edits go through the editor's own
command stack, so they are undoable, they respect the grid and the current layer, and the
map you see on screen is always the map the agent is working on.

There are two pieces:

| Piece | Where | What it does |
| --- | --- | --- |
| `TbMcpLib` | `lib/TbMcpLib` | A command server inside TrenchBroom, listening on loopback. |
| `trenchbroom_mcp.py` | this directory | An MCP stdio server that forwards tool calls to it. |

The bridge is pure standard-library Python 3 — nothing to install.

## Running it

Start TrenchBroom with the server enabled:

```bash
TrenchBroom --mcp-port 24380 mymap.map
```

`--mcp-port 0` picks a free port. Either way the port is written to
`$TMPDIR/trenchbroom-mcp.port`, and the bridge reads it from there, so you normally do not
have to configure a port anywhere. `TB_MCP_PORT` works too. Without one of those the
server is never started and TrenchBroom opens no sockets.

Check the connection:

```bash
python3 tools/trenchbroom-mcp/trenchbroom_mcp.py --selftest
```

### Claude Code

This repository ships a `.mcp.json`, so running `claude` from the repository root offers
the `trenchbroom` server on first use. Elsewhere:

```bash
claude mcp add trenchbroom -- python3 /path/to/TrenchBroom/tools/trenchbroom-mcp/trenchbroom_mcp.py
```

The bridge connects lazily and reconnects on its own, so the order you start things in
does not matter, and restarting TrenchBroom does not require restarting the client.

## What the tools are for

**Look before you build.** `map_status` says what is loaded. `query_nodes` is the workhorse:
it finds nodes by type, classname, material, name, layer, entity property, or position,
and returns the node ids every other tool takes. `query_stats` gives a whole-map summary
for the price of one call.

**Prefer facts to pictures.** `pick_ray` answers "is this doorway clear?" and "what is
behind that wall?" exactly, in one call. `pick_grid` casts a grid of rays and returns an
ascii material map with per-cell distances — a text substitute for a screenshot that costs
a fraction as much and is easier to reason about:

```
1111222222222222222222222222222222221111     . (nothing)
1111112222222222222222222222222222111111     1 wall
1111111111111111111111111111111111111111     2 ceiling
1111111111111111113333111111111111111111     3 hall
1111111111111111113443111111111111111111     4 step
1111111111111111113443111111111111111111     5 floor
1111111555555555555555555555555551111111
5555555555555555555555555555555555555555
```

`view_screenshot` is still there for judging how something *looks*; `view_camera` with
`frame` aims at a box or the selection first.

**Reach for a prefab before brushwork.** `prefab_list` searches installed prefab
libraries by text, category, tag or maximum size; `prefab_place` drops one into the map,
grouped and correctly aligned. A crate, a working charger, a rideable train or a cliff
face is one call, not fifty brushes.

**Build the shell with the generators.** There is a vocabulary of architectural shapes
rather than just boxes:

| Tool | Covers |
| --- | --- |
| `build_room` | Rooms on any outline - rectangle, L, T, U, cross, trapezoid, octagon, ellipse, or explicit points - with openings cut into named walls or numbered edges. |
| `build_wall` | Free-standing walls along a path or an arc, so curved and angled walls are one call. |
| `build_arch` | Arched openings: round, segmental, pointed, horseshoe, elliptical, flat. Cut them through existing walls, build the ring of voussoirs, or build a wall panel with the opening already in it. |
| `build_vault` | The solid above a curved ceiling: barrel, groin, cloister, dome, half dome. |
| `build_roof` | Solid roofs: gable, hip, shed, pyramid, cone, spire, mansard, sawtooth. |
| `build_column` | One column or a whole colonnade - round, square, fluted, tapered, with base and capital. |
| `build_catwalk` | Walkways with pipe railings; deck off gives railings alone. |
| `build_stairs` | Straight flights, floating slabs, spiral stairs and ramps. |
| `brush_create` | Solid primitives: box, cylinder, cone, sphere, arch, pyramid, frustum, n-sided prism, wedge, torus. |

Arched openings are computed as piers and spandrels rather than carved, so walls stay
tidy. Curved and angled shapes land on fractional coordinates by nature; select them and
call `edit_vertices` with action `snap` to put them back on the grid.

`build_room` also produces a hollow room from clean axis-aligned
brushes, with doors and windows computed analytically rather than carved with CSG — so the
walls stay tidy and nothing else in the map gets cut. `build_hallway` connects two points
and stops exactly where you tell it, so it butts against the rooms instead of overlapping
them. `build_stairs` and `build_doorway` round out the set. Everything else is available
too: `brush_create`, `csg`, `transform`, `edit_extrude`, `face_attributes`, and so on.

**Batch anything multi-step.** `tb_batch` runs a list of commands as a single undo step
without a round trip between them. If a step fails the whole batch rolls back and the map
is left exactly as it was, so a half-built room never survives an error.

**Entities come from the FGD.** `fgd_search` finds the classname, `fgd_describe` gives you
every property with its type, default, choices and spawnflag bits, and `entity_create` and
`entity_properties` apply them. A wrong classname is refused with suggestions rather than
silently written into the map.

Run `tb_describe` against a live instance for the full list, including the dotted command
names that `tb_batch` takes.

## Textures

**Assets come from the game path and the enabled mods.** `map_game` reads and sets both,
lists the mods a game directory offers, and reloads. If `map_status` reports an
`assets_warning`, or materials and entity definitions come back as zero, start there —
without a game path and a mod TrenchBroom cannot find the palette, the WADs or the FGD,
and every face renders untextured.

`map_wads` manages the WAD list on worldspawn and enables or disables material
collections. `map_texture_lock` controls alignment lock and UV lock — **turn alignment
lock on before moving, rotating or scaling anything already textured**, or the textures
slide across the faces.

`face_attributes` sets material, UV offset, scale, rotation and surface flags, with
`mode` of `set`, `add` or `multiply` so you can nudge or halve without reading current
values first. Flags can be given as names (`surface_flag_names`) rather than raw bits;
`query_surface_flags` lists what the game defines. `face_uv` fits, aligns and justifies;
`face_uv_transfer` copies alignment from one face onto others so a texture runs
continuously around a corner, and can shear, turn the UV axes, or reset to defaults.

### The texture catalogue

A texture name says almost nothing. `crete01` could be a wall or a floor, and nothing in
the name reveals a skirting band that stops it tiling vertically. The catalogue is a JSON
dictionary keyed by texture name, written by a small vision model looking at a thumbnail:

```json
"country/hayside": {
  "surface": "foliage",
  "appearance": "Cut hay bale side, straw-yellow with horizontal banding.",
  "tiles": {"x": true, "y": false, "notes": "The bale's cut top edge does not meet its base."},
  "alignment": "Horizontal bands run across; sits with the cut edge up.",
  "use": ["barn interior", "farm prop"]
}
```

`texture_search` searches that by what things look like — "rusty metal floor", or filtered
by `surface` — rather than by file name. `texture_describe` gives full entries.
`query_materials` annotates each loaded material with its entry, and both report catalogue
staleness, so a stale catalogue announces itself at the moment you go looking for a
texture.

Building it: `texture_sources` registers a directory, `texture_catalog_status` is a cheap
check that opens no images, `texture_catalog_scan` writes temporary thumbnails in batches,
and `texture_catalog_write` merges the descriptions and deletes the thumbnails. The
`texture-catalog` skill drives the loop. It is incremental — describe thirty now and thirty
later; nothing is ever described twice.

Half-Life animation frames (`+0FLICKERMON`…`+9FLICKERMON`) and random-tile variants
(`-0SILO2_WALL1`…) are one family: the family is looked at once and its variants inherit
the description with a `variant_of` marker. Searches return the family, noting how many
frames share it. Invented names are rejected at merge time against the real file list.

PNG only for now; see the TODO in `texture_catalog.py` for WAD and other formats.
ImageMagick must be on PATH.

## Prefabs

`prefab_list`, `prefab_describe` and `prefab_place` work from prefab collections on disk.
Placing one pastes it through TrenchBroom's own map parser and then moves it, so the
geometry, entity keys and texture alignment arrive exactly as the library author built
them; the result is grouped and selected.

By default a prefab lands with the middle of its footprint at the position you give and
its base at that height, which means a floor coordinate does what you expect. `anchor`
picks a different reference point, `rotation` turns it about that point, and
`missing_materials` in the reply lists any textures the open map has not loaded - useful,
because a Half-Life prefab in a map without the Half-Life WADs is geometrically correct
and completely untextured.

### Building a collection

```bash
python3 tools/trenchbroom-mcp/extract_prefabs.py path/to/library.rmf \
    -o ~/.trenchbroom/prefabs/<name> --collection <name> \
    --curation tools/trenchbroom-mcp/curation/<name>.json
```

Collections are looked for in `$TB_MCP_PREFABS` (a path list), then TrenchBroom's user
data directory, then `~/.trenchbroom/prefabs`. `prefab_list` with `reload` set re-reads
them without restarting anything.

The extractor reads `.rmf` rather than `.map` because the two things that make a prefab
library navigable only survive in the editor format: the group tree, which says where one
prefab ends and the next begins, and the visgroups, which say what kind of thing it is.

### What is derived, and what is not

A prefab library of this kind names nothing. Segmentation and category come from the
editor data and are exact. Names, descriptions and tags are **derived** from what the
geometry contains - entity behaviour, `func_breakable` material, the dominant texture
family, and the size - so they are accurate but often generic ("operable machinery",
"large cave rock"). Nothing is invented to fill the gap.

Where a prefab's identity can be established, a curation file overrides the derived
values. `curation/rimpository.json` does this for around sixty of them. Entries key on
either the content hash or the derived id, both of which are printed in `index.json`, and
the extractor warns about any curation entry that stops matching.

## Node ids

Ids are handed out per session and are only valid while the node is part of the map.
Anything that recreates nodes — a CSG operation, grouping, undo — retires the old ids, and
the tools return fresh ones in their responses. If an id has gone stale you get an error
saying so; re-run the query rather than guessing.

## The wire protocol

Useful if you want to drive TrenchBroom from something other than MCP. Newline-delimited
JSON over TCP on the loopback interface. On connect the server sends a `hello` line listing
every command it supports. After that:

```json
--> {"id": 1, "command": "build.room", "params": {"bounds": {"min": [0,0,0], "max": [256,256,128]}}}
<-- {"id": 1, "ok": true, "result": {"brush_count": 6, "brushes": [...]}}
<-- {"id": 2, "ok": false, "error": "bounds: required parameter is missing, ..."}
```

Every request gets exactly one response, and responses carry the request's `id`, so
requests can be pipelined. Commands run on the GUI thread in arrival order.
