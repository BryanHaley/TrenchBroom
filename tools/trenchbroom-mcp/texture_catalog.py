#!/usr/bin/env python3
"""Builds and queries a description catalogue for the textures a mapper has available.

A texture name tells you almost nothing. `crete01` could be a wall or a floor, clean or
ruined, and nothing in the name says whether it tiles vertically. This keeps a JSON
dictionary, keyed by texture name, describing what each one looks like, where it belongs,
how to align it, and which axes it actually tiles on - the last being the thing that most
often goes wrong, because plenty of textures are built to repeat on one axis only.

Entries are written by a small vision model looking at a thumbnail, with the file name and
the collection it came from as context. Scanning is separated from describing so the
expensive half only runs on textures that are genuinely new:

    texture_catalog.py sources --add ~/Godot/hljeep/trenchbroom/textures
    texture_catalog.py status            # cheap: no image is opened at all
    texture_catalog.py scan --limit 24   # thumbnails + a manifest of what needs describing
    texture_catalog.py write - --cleanup /tmp/tb-thumbs-xxxx
    texture_catalog.py search "rusty metal floor"

Thumbnails are made with ImageMagick and live in a temporary directory that `write`
deletes, so nothing accumulates on disk.

TODO: only PNG is read at present. BMP, JPG and TGA files in a source directory are
ignored, and WAD archives are not opened at all - Half-Life WAD3 support was drafted and
removed, and would need the per-texture embedded palette to be decoded before a thumbnail
could be produced.

Standard library only; ImageMagick (`magick`, `identify`) must be on PATH.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import re
from fnmatch import fnmatch
from pathlib import Path
from typing import Any, Iterable

HOME = Path(os.environ.get("TB_MCP_TEXTURE_HOME", Path.home() / ".trenchbroom" / "textures"))
CATALOG_PATH = HOME / "catalog.json"
SOURCES_PATH = HOME / "sources.json"

TEXTURE_SUFFIX = ".png"
THUMB_PREFIX = "tb-thumbs-"

# Tool textures carry no visual information worth describing.
SKIP_NAMES = {
    "null", "skip", "hint", "clip", "aaatrigger", "bevel", "origin", "boundingbox",
    "trigger", "contentwater", "black", "white", "sky",
}

# Suffixes that mark a PBR companion map rather than something you put on a wall.
# TrenchBroom game configs exclude these from their material lists, and describing them
# would burn model calls on normal and roughness maps.
DEFAULT_EXCLUDES = [
    "*_albedo", "*_ao", "*_emission", "*_height", "*_metallic",
    "*_normal", "*_orm", "*_roughness", "*_sss", "*_specular", "*_disp",
]

# Half-Life encodes animation frames (+0..+9, +A..), random tiling variants (-0..-9),
# transparency ({) and light emission (~) in the texture name. Frames of one animation
# look the same, so one description covers the whole family.
VARIANT_PREFIX = re.compile(r"^[+\-][0-9a-zA-Z]")

SCHEMA_VERSION = 3


# --------------------------------------------------------------------------------------
# ImageMagick
# --------------------------------------------------------------------------------------


def require_imagemagick() -> None:
    if shutil.which("magick") is None or shutil.which("identify") is None:
        raise SystemExit(
            "ImageMagick is required for thumbnails: install it so that `magick` and "
            "`identify` are on PATH (brew install imagemagick)"
        )


def identify_sizes(paths: list[Path]) -> dict[Path, tuple[int, int]]:
    """Reads pixel dimensions for many files in one ImageMagick call."""
    if not paths:
        return {}

    sizes: dict[Path, tuple[int, int]] = {}
    # Chunked so the argument list cannot overflow on a large collection.
    for start in range(0, len(paths), 200):
        chunk = paths[start:start + 200]
        result = subprocess.run(
            ["identify", "-format", "%w %h\n", *[str(p) for p in chunk]],
            capture_output=True, text=True,
        )
        lines = [ln for ln in result.stdout.splitlines() if ln.strip()]
        # identify skips files it cannot read, so only trust a one-to-one result.
        if len(lines) == len(chunk):
            for path, line in zip(chunk, lines):
                try:
                    w, h = line.split()
                    sizes[path] = (int(w), int(h))
                except ValueError:
                    pass
        else:
            for path in chunk:
                one = subprocess.run(
                    ["identify", "-format", "%w %h", str(path)], capture_output=True, text=True
                )
                try:
                    w, h = one.stdout.split()
                    sizes[path] = (int(w), int(h))
                except ValueError:
                    pass
    return sizes


def make_thumbnail(source: Path, destination: Path, size: int) -> bool:
    result = subprocess.run(
        ["magick", str(source), "-resize", f"{size}x{size}>", "-strip", str(destination)],
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        print(f"thumbnail failed for {source}: {result.stderr.strip()}", file=sys.stderr)
        return False
    return True


def sweep_old_thumbnails(max_age_seconds: int = 3600) -> list[str]:
    """Removes thumbnail directories a previous run left behind."""
    removed = []
    root = Path(tempfile.gettempdir())
    try:
        candidates = list(root.glob(f"{THUMB_PREFIX}*"))
    except OSError:
        return removed
    for path in candidates:
        try:
            if path.is_dir() and time.time() - path.stat().st_mtime > max_age_seconds:
                shutil.rmtree(path, ignore_errors=True)
                removed.append(str(path))
        except OSError:
            pass
    return removed


# --------------------------------------------------------------------------------------
# Sources and naming
# --------------------------------------------------------------------------------------


def load_json(path: Path, default: Any) -> Any:
    try:
        return json.loads(path.read_text())
    except (OSError, json.JSONDecodeError):
        return default


def save_json(path: Path, value: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=1, ensure_ascii=False))


def load_sources() -> list[dict]:
    return load_json(SOURCES_PATH, {"sources": []})["sources"]


def texture_files(root: Path, excludes: list[str] | None = None) -> list[Path]:
    if not root.is_dir():
        return []
    patterns = DEFAULT_EXCLUDES if excludes is None else excludes
    return sorted(
        p for p in root.rglob(f"*{TEXTURE_SUFFIX}")
        if p.is_file() and not any(fnmatch(p.stem.lower(), pat.lower()) for pat in patterns)
    )


def texture_name(root: Path, path: Path) -> str:
    """The name a map refers to this texture by: its path under the root, no extension.

    Directory-based material configs address textures as `collection/name`, so keeping the
    relative path avoids two `metal01.png` files in different collections colliding.
    """
    return path.relative_to(root).with_suffix("").as_posix()


def collection_of(root: Path, path: Path) -> str:
    relative = path.relative_to(root)
    return relative.parts[0] if len(relative.parts) > 1 else ""


def variant_base(name: str) -> str:
    """The family a texture belongs to, ignoring animation and variant prefixes."""
    collection, _, stem = name.rpartition("/")
    stem = VARIANT_PREFIX.sub("", stem).lstrip("{~")
    return f"{collection}/{stem}".lower() if collection else stem.lower()


def interesting(name: str) -> bool:
    stem = name.rsplit("/", 1)[-1].lower().lstrip("{+-0123456789~")
    return bool(name.strip()) and stem not in SKIP_NAMES


def fingerprint(root: Path) -> str:
    """A cheap signature of a source directory: no image is opened."""
    if not root.exists():
        return "missing"
    count = 0
    newest = 0
    total = 0
    for path in root.rglob(f"*{TEXTURE_SUFFIX}"):
        if path.is_file():
            stat = path.stat()
            count += 1
            total += stat.st_size
            newest = max(newest, int(stat.st_mtime))
    return f"{count}:{total}:{newest}"


# --------------------------------------------------------------------------------------
# Catalogue
# --------------------------------------------------------------------------------------


def load_catalog() -> dict:
    catalog = load_json(CATALOG_PATH, {})
    catalog.setdefault("version", SCHEMA_VERSION)
    catalog.setdefault("textures", {})
    catalog.setdefault("source_fingerprints", {})
    return catalog


def pending_for(root: Path, known: dict, excludes: list[str] | None = None) -> list[Path]:
    return [
        path for path in texture_files(root, excludes)
        if interesting(texture_name(root, path))
        and texture_name(root, path).lower() not in known
    ]


def status() -> dict:
    catalog = load_catalog()
    known = catalog["textures"]
    recorded = catalog["source_fingerprints"]

    sources = []
    pending_total = 0

    for source in load_sources():
        root = Path(source["path"]).expanduser()
        excludes = source.get("excludes")
        current = fingerprint(root)
        # The backlog is always recomputed rather than inferred from the fingerprint: after
        # a partial run the fingerprint is current but textures remain undescribed.
        missing = pending_for(root, known, excludes) if root.exists() else []
        pending_total += len(missing)

        sources.append({
            "path": str(root),
            "exists": root.exists(),
            "changed": recorded.get(str(root)) != current,
            "texture_count": len(texture_files(root, excludes)),
            "pending": len(missing),
            "excludes": excludes if excludes is not None else DEFAULT_EXCLUDES,
        })

    return {
        "catalog": str(CATALOG_PATH),
        "described": len(known),
        "sources": sources,
        "pending": pending_total,
        "up_to_date": pending_total == 0,
    }


ENTRY_SCHEMA = {
    "name": "the texture name exactly as given",
    "appearance": "one or two sentences on what it looks like: material, colour, wear, and "
                  "any strong feature such as a seam, panel line, bolts, trim band or lettering",
    "surface": "the material in one word: concrete, brick, metal, wood, tile, rock, glass, "
               "dirt, sand, foliage, fabric, liquid, decal or other",
    "colors": ["dominant colours, lowercase, e.g. grey, rust, olive"],
    "use": ["where it belongs, e.g. exterior wall, industrial floor, ceiling, trim, terrain"],
    "tiles": {
        "x": "true if it repeats seamlessly left-to-right, else false",
        "y": "true if it repeats seamlessly top-to-bottom, else false",
        "notes": "if either axis is false, why - e.g. 'has a skirting band along the bottom'",
    },
    "alignment": "how to line it up: which way is up, what unit grid it suits, and whether a "
                 "band must sit at floor or ceiling height",
    "scale_hint": "the world size one tile should cover, e.g. '128 units at scale 1'",
    "tags": ["short lowercase keywords for searching"],
    "avoid": "anything not to do with it, or an empty string",
}


def scan(limit: int, batch_size: int, thumb_size: int, montage: bool = False) -> dict:
    require_imagemagick()
    swept = sweep_old_thumbnails()

    catalog = load_catalog()
    known = catalog["textures"]

    # One representative per variant family: describing ten frames of the same flickering
    # monitor separately would cost ten times as much and say the same thing.
    families: dict[str, dict] = {}
    for source in load_sources():
        root = Path(source["path"]).expanduser()
        for path in pending_for(root, known, source.get("excludes")):
            name = texture_name(root, path)
            family = families.setdefault(
                variant_base(name), {"root": root, "path": path, "name": name, "variants": []})
            family["variants"].append(name)
            # Prefer the plainest name as the one actually looked at.
            if len(name) < len(family["name"]):
                family["root"], family["path"], family["name"] = root, path, name

    chosen = list(families.values())[:limit] if limit else list(families.values())

    sizes = identify_sizes([f["path"] for f in chosen])
    thumbnail_dir = Path(tempfile.mkdtemp(prefix=THUMB_PREFIX))

    pending = []
    for index, family in enumerate(chosen):
        destination = thumbnail_dir / f"{index:04d}.png"
        if not make_thumbnail(family["path"], destination, thumb_size):
            continue
        width, height = sizes.get(family["path"], (0, 0))
        others = sorted(v for v in family["variants"] if v != family["name"])
        pending.append({
            "name": family["name"],
            "collection": collection_of(family["root"], family["path"]),
            "file": str(family["path"]),
            "width": width,
            "height": height,
            "thumbnail": str(destination),
            "variants": others,
        })

    batches = [pending[i:i + batch_size] for i in range(0, len(pending), batch_size)]
    result = {
        "pending_in_this_scan": len(pending),
        "variants_covered": sum(len(t["variants"]) for t in pending),
        "thumbnail_dir": str(thumbnail_dir),
        "batch_count": len(batches),
        "batches": [{"index": i, "textures": b} for i, b in enumerate(batches)],
        "schema": ENTRY_SCHEMA,
        "swept_old_thumbnail_dirs": swept,
    }

    if montage:
        # One labelled contact sheet per batch. Reading a single image costs far less than
        # a tool call per texture, which dominates at this scale.
        for batch in result["batches"]:
            sheet = thumbnail_dir / f"batch{batch['index']:03d}.png"
            tiles = [t["thumbnail"] for t in batch["textures"]]
            columns = 4
            proc = subprocess.run(
                ["magick", "montage", "-background", "#1a1a1a", "-fill", "white",
                 "-pointsize", "16", "-label", "%t",
                 "-tile", f"{columns}x", "-geometry", f"{thumb_size}x{thumb_size}+8+8",
                 *tiles, "-depth", "8", str(sheet)],
                capture_output=True, text=True)
            if proc.returncode == 0:
                batch["montage"] = str(sheet)
                batch["montage_layout"] = (
                    f"{columns} columns, left to right then top to bottom; each tile is "
                    "labelled with its index in this batch's texture list"
                )
            else:
                print(f"montage failed: {proc.stderr.strip()}", file=sys.stderr)

    return result


def parse_entries(raw: str) -> list[dict]:
    """Reads a JSON array of entries, tolerating a markdown fence around it.

    Small models wrap JSON in ```json fences more often than not, and failing the whole
    batch over three backticks would be a waste of the work.
    """
    text = raw.strip()
    if text.startswith("```"):
        text = text.split("\n", 1)[1] if "\n" in text else text
        if text.rstrip().endswith("```"):
            text = text.rstrip()[:-3]
    text = text.strip()

    if not text.startswith(("[", "{")):
        start = min(
            (i for i in (text.find("["), text.find("{")) if i >= 0), default=-1)
        if start < 0:
            raise ValueError("no JSON found in the entries")
        text = text[start:]

    try:
        parsed = json.loads(text)
        return parsed if isinstance(parsed, list) else parsed.get("textures", [parsed])
    except json.JSONDecodeError:
        # Small models slip on punctuation - a stray brace, a trailing comma - and losing
        # a whole batch of good descriptions to one bad character would be wasteful.
        # Salvage every well-formed object instead.
        salvaged = salvage_objects(text)
        if not salvaged:
            raise
        return salvaged


def salvage_objects(text: str) -> list[dict]:
    """Extracts every well-formed JSON object from a damaged document."""
    decoder = json.JSONDecoder()
    found: list[dict] = []
    index = 0
    while True:
        index = text.find("{", index)
        if index < 0:
            return found
        try:
            obj, end = decoder.raw_decode(text, index)
        except json.JSONDecodeError:
            index += 1
            continue
        # Only top-level entries have a name; nested objects such as `tiles` do not.
        if isinstance(obj, dict) and "name" in obj:
            found.append(obj)
            index = end
        else:
            index += 1


def known_texture_names() -> dict[str, str]:
    """Every texture name a source actually provides, lowercase -> exact name."""
    names = {}
    for source in load_sources():
        root = Path(source["path"]).expanduser()
        for path in texture_files(root, source.get("excludes")):
            name = texture_name(root, path)
            names[name.lower()] = name
    return names


def merge(entries: Iterable[dict], model: str, cleanup: str | None) -> dict:
    catalog = load_catalog()
    stamp = time.strftime("%Y-%m-%d")
    # A model occasionally returns a name it invented, or glues the pixel size onto the
    # end of one. Entries that match no real file are rejected rather than stored, so the
    # catalogue can never describe a texture that does not exist.
    known = known_texture_names()

    written = 0
    problems = []
    for entry in entries:
        name = str(entry.get("name", "")).strip()
        if not name:
            problems.append("an entry has no name and was skipped")
            continue
        if not entry.get("appearance"):
            problems.append(f"{name}: no appearance, skipped")
            continue
        if known and name.lower() not in known:
            problems.append(f"{name}: no texture by that name, skipped")
            continue
        name = known.get(name.lower(), name)

        record = dict(entry)
        variants = record.pop("variants", []) or []
        record["name"] = name
        record["described_by"] = model
        record["described_at"] = stamp
        catalog["textures"][name.lower()] = record
        written += 1

        # Animation frames and random variants share the family's description, marked so
        # it is clear they were not looked at individually.
        for variant in variants:
            sibling = dict(record)
            sibling["name"] = variant
            sibling["variant_of"] = name
            catalog["textures"][variant.lower()] = sibling
            written += 1

    # Fingerprints are only recorded once a source has nothing left pending, so an
    # interrupted run is picked up next time instead of looking complete.
    for source in load_sources():
        root = Path(source["path"]).expanduser()
        if root.exists() and not pending_for(root, catalog["textures"], source.get("excludes")):
            catalog["source_fingerprints"][str(root)] = fingerprint(root)

    catalog["version"] = SCHEMA_VERSION
    save_json(CATALOG_PATH, catalog)

    removed = False
    if cleanup:
        path = Path(cleanup)
        if path.name.startswith(THUMB_PREFIX) and path.is_dir():
            shutil.rmtree(path, ignore_errors=True)
            removed = True

    return {
        "written": written,
        "total": len(catalog["textures"]),
        "problems": problems,
        "thumbnails_removed": removed,
    }


def search(query: str, tags: list[str], surface: str, collection: str, limit: int,
           include_variants: bool = False) -> dict:
    catalog = load_catalog()
    words = [w for w in query.lower().split() if w]

    scored = []
    for record in catalog["textures"].values():
        # Animation frames and random variants share one picture and one description, so
        # showing all ten of them crowds out nine other textures. The family
        # representative stands for the set and names its variants.
        if not include_variants and record.get("variant_of"):
            continue
        haystack = " ".join([
            record.get("name", ""),
            record.get("appearance", ""),
            record.get("surface", ""),
            record.get("alignment", ""),
            " ".join(record.get("use", []) or []),
            " ".join(record.get("tags", []) or []),
            " ".join(record.get("colors", []) or []),
        ]).lower()

        if surface and record.get("surface", "").lower() != surface.lower():
            continue
        if collection and record.get("collection", "").lower() != collection.lower():
            continue
        if tags and not all(t.lower() in haystack for t in tags):
            continue

        # Name hits outrank prose hits, so searching "metal" finds metal01 before a
        # concrete texture whose description happens to mention a metal trim.
        score = sum(3 if w in record.get("name", "").lower() else 1 for w in words if w in haystack)
        if words and score == 0:
            continue
        scored.append((score, record))

    scored.sort(key=lambda pair: -pair[0])
    results = [r for _, r in scored[:limit or len(scored)]]

    # Tell the caller which other names share each result's description.
    if not include_variants:
        siblings: dict[str, list[str]] = {}
        for record in catalog["textures"].values():
            if record.get("variant_of"):
                siblings.setdefault(record["variant_of"].lower(), []).append(record["name"])
        results = [
            dict(r, variant_names=sorted(siblings[r["name"].lower()]))
            if r["name"].lower() in siblings else r
            for r in results
        ]

    return {"total": len(scored), "textures": results}


def describe(names: list[str]) -> dict:
    catalog = load_catalog()
    found, missing = [], []
    for name in names:
        record = catalog["textures"].get(name.lower())
        if record is None:
            # Accept a bare name for a texture stored as collection/name.
            matches = [
                r for key, r in catalog["textures"].items()
                if key.rsplit("/", 1)[-1] == name.lower()
            ]
            record = matches[0] if len(matches) == 1 else None
        (found.append(record) if record else missing.append(name))
    return {"textures": found, "missing": missing}


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("status")
    sub.add_parser("cleanup")
    sub.add_parser("prune")

    p = sub.add_parser("sources")
    p.add_argument("--add", action="append", default=[])
    p.add_argument("--remove", action="append", default=[])

    p = sub.add_parser("scan")
    p.add_argument("--limit", type=int, default=0)
    p.add_argument("--batch", type=int, default=12)
    p.add_argument("--thumb", type=int, default=192)
    p.add_argument("--montage", action="store_true",
                   help="also build one labelled contact sheet per batch")

    p = sub.add_parser("write")
    p.add_argument("entries", help="JSON file of entries, or - for stdin")
    p.add_argument("--model", default="claude-haiku-4-5-20251001")
    p.add_argument("--cleanup", default=None, help="thumbnail directory to delete")

    p = sub.add_parser("search")
    p.add_argument("query", nargs="?", default="")
    p.add_argument("--tag", action="append", default=[])
    p.add_argument("--surface", default="")
    p.add_argument("--collection", default="")
    p.add_argument("--limit", type=int, default=20)
    p.add_argument("--include-variants", action="store_true",
                   help="also return animation frames and random variants")

    p = sub.add_parser("describe")
    p.add_argument("names", nargs="+")

    args = parser.parse_args()

    if args.command == "status":
        result = status()
    elif args.command == "cleanup":
        result = {"removed": sweep_old_thumbnails(max_age_seconds=0)}
    elif args.command == "prune":
        catalog = load_catalog()
        known = known_texture_names()
        stale = [k for k in catalog["textures"] if k not in known]
        for key in stale:
            del catalog["textures"][key]
        save_json(CATALOG_PATH, catalog)
        result = {"pruned": stale, "remaining": len(catalog["textures"])}
    elif args.command == "sources":
        config = load_json(SOURCES_PATH, {"sources": []})
        paths = [s["path"] for s in config["sources"]]
        for path in args.add:
            resolved = str(Path(path).expanduser().resolve())
            if resolved not in paths:
                config["sources"].append({"path": resolved})
                paths.append(resolved)
        for path in args.remove:
            resolved = str(Path(path).expanduser().resolve())
            config["sources"] = [s for s in config["sources"] if s["path"] != resolved]
        if args.add or args.remove:
            save_json(SOURCES_PATH, config)
        result = {"sources": config["sources"], "config": str(SOURCES_PATH)}
    elif args.command == "scan":
        result = scan(args.limit, args.batch, args.thumb, args.montage)
    elif args.command == "write":
        raw = sys.stdin.read() if args.entries == "-" else Path(args.entries).read_text()
        result = merge(parse_entries(raw), args.model, args.cleanup)
    elif args.command == "search":
        result = search(args.query, args.tag, args.surface, args.collection, args.limit,
                        args.include_variants)
    else:
        result = describe(args.names)

    json.dump(result, sys.stdout, indent=1, ensure_ascii=False)
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
