---
name: texture-catalog
description: Build or top up the TrenchBroom texture catalogue - a JSON dictionary describing what every texture looks like, where it belongs, how it aligns and which axes it tiles on. Use when textures are missing descriptions, when texture_search returns little, when new textures have been added to a source directory, or when the user asks to scan, catalogue or describe textures.
---

# Texture catalogue

A texture name says almost nothing. `crete01` could be a wall or a floor, clean or ruined,
and nothing in the name reveals that it has a skirting band along the bottom and therefore
must never tile vertically. This skill fills that gap: a JSON dictionary keyed by texture
name, written by looking at each texture.

The catalogue lives at `~/.trenchbroom/textures/catalog.json`. Sources are listed in
`~/.trenchbroom/textures/sources.json`.

## When to run

`texture_search` and `query_materials` both report catalogue status, so you will usually
be told. Run this skill when `pending` is above zero and you are about to choose textures.

It is incremental and resumable — describing 30 now and 30 later is fine, and nothing is
ever described twice.

## The loop

**1. Check.** `texture_catalog_status`. Opens no images; costs milliseconds. If
`up_to_date` is true, stop.

If no sources are registered, ask the user which directory holds their textures and add it
with `texture_sources`. Do not guess.

**2. Scan.** `texture_catalog_scan` with a `limit` you intend to finish — 24 to 60 is a
sensible bite. It writes a temporary thumbnail per texture and returns them in batches,
along with the entry `schema`.

**3. Describe.** Delegate to Haiku 4.5 — `Agent` with `model: "haiku"`,
`subagent_type: "general-purpose"`.

Use the **montage**. Passing `montage: true` to the scan builds one labelled contact sheet
per batch, so the worker reads a single image instead of making one tool call per texture.
Measured over this library, that is roughly half the tokens and a twelfth of the tool
calls, at no visible cost to judgement quality.

Two things make a large run practical:

- **Give each worker several batches.** A subagent's fixed overhead is ~15k tokens, so one
  worker doing three batches costs far less than three workers doing one each. Three
  batches of 36 per worker, five or six workers in parallel, is a good shape.
- **Have the worker write to a file, not back to you.** Put the full instruction in a file
  per batch and tell the worker to write its JSON to a given path. Otherwise every entry
  crosses your own context on the way to disk, which for a few thousand textures is more
  than the descriptions cost to produce.

What the worker must be told:
- Read the contact sheet, which is a 4-column grid, left to right then top to bottom, each
  tile labelled with its index in the batch's texture list
- Judge from the image first; the name and pixel size are supporting context only
- **A distinct band along one edge — a skirting, a capping, a grass-to-dirt line, a roof
  edge, the defined top of a hedge or treeline — means it does not tile on that axis.**
  Matching opposite edges mean it does.
- A `{` prefix means transparency, usually a cut-out silhouette that rarely tiles
  vertically; `~` means the texture emits light; a wide short tile (256x32) is a
  horizontal band
- Emit strictly valid JSON: one `{` per entry, one `}` — small models add a stray brace

**4. Write.** `texture_catalog_write` with the entries and the `thumbnail_dir` from the
scan. This merges and deletes the thumbnails. Always pass `thumbnail_dir`.

Merging is forgiving of bad punctuation — a markdown fence, or a stray brace — because it
salvages every well-formed object rather than losing a whole batch to one character. It is
not forgiving of invented names: an entry naming a texture no source provides is rejected,
so the catalogue can never describe something that does not exist. `prune` removes any
that predate that check.

**5. Repeat** until `pending` is zero, or until you have enough for the job in hand.

## Using the result

`texture_search` searches appearance, material, use and tags rather than file names — ask
for "rusty metal floor" or filter by `surface`. `texture_describe` gives the full entry for
named textures. `query_materials` annotates each loaded material with its entry.

Before applying a texture, check `tiles`. If `y` is false, do not let the face repeat
vertically: size the brush to one tile height, or pick another texture.

## Scope

PNG only. BMP, JPG and TGA files in a source directory are skipped, and WAD archives are
not read — see the TODO in `tools/trenchbroom-mcp/texture_catalog.py`.

Thumbnails are made with ImageMagick (`magick`), so it must be on PATH.
