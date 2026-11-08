#!/usr/bin/env python3
"""MCP bridge to a running TrenchBroom instance.

TrenchBroom exposes a line-oriented JSON command server on the loopback interface when
it is started with --mcp-port. This script speaks MCP over stdio on one side and that
command protocol on the other, so an agent can build levels through the editor instead of
editing .map files by hand.

Only the Python standard library is used, so there is nothing to install.

Usage:
    trenchbroom_mcp.py [--port N] [--host H]
    trenchbroom_mcp.py --selftest      # check that TrenchBroom is reachable

Port resolution order: --port, $TB_MCP_PORT, the port file TrenchBroom writes to the
system temp directory, then the default (24380).
"""

from __future__ import annotations

import argparse
import base64
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from typing import Any

SERVER_NAME = "trenchbroom"
SERVER_VERSION = "1.0.0"
DEFAULT_PORT = 24380
PORT_FILE = Path(tempfile.gettempdir()) / "trenchbroom-mcp.port"

SUPPORTED_PROTOCOLS = ("2025-06-18", "2025-03-26", "2024-11-05")


# --------------------------------------------------------------------------------------
# Schema fragments
# --------------------------------------------------------------------------------------

# Deliberately undescribed: the description would be repeated ~80 times across the tool
# catalog, so the coordinate convention is stated once in the server instructions instead.
VEC3 = {
    "type": "array",
    "items": {"type": "number"},
    "minItems": 3,
    "maxItems": 3,
}

VEC2 = {
    "type": "array",
    "items": {"type": "number"},
    "minItems": 2,
    "maxItems": 2,
}

BOUNDS = {
    "type": "object",
    "description": (
        "An axis-aligned box, given as {min, max}, {origin, size} or {center, size}."
    ),
    "properties": {
        "min": VEC3,
        "max": VEC3,
        "origin": VEC3,
        "center": VEC3,
        "size": VEC3,
    },
}

DETAIL = {
    "type": "string",
    "enum": ["summary", "standard", "full"],
    "description": (
        "How much to return per node. 'summary' is id/type/bounds, 'standard' adds entity"
        " properties and face materials, 'full' adds every vertex."
    ),
}

FOOTPRINT = {
    "type": "object",
    "description": (
        "A room outline. Either explicit 'points' ([[x,y],...]), or a named 'shape' with "
        "its own parameters. Use this instead of 'bounds' whenever the room should not be "
        "a plain box."
    ),
    "properties": {
        "points": {"type": "array", "items": {"type": "array", "items": {"type": "number"}}},
        "shape": {
            "type": "string",
            "enum": ["rect", "circle", "ellipse", "polygon", "l", "t", "u", "cross", "trapezoid"],
        },
        "bounds": BOUNDS,
        "center": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
        "radius": {"type": "number"},
        "radii": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
        "sides": {"type": "integer", "description": "8 for an octagon, 24+ reads as round."},
        "rotation": {"type": "number"},
        "notch": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
        "corner": {"type": "integer", "description": "Which corner an L notch is cut from, 0-3."},
        "bar_depth": {"type": "number"},
        "stem_width": {"type": "number"},
        "notch_width": {"type": "number"},
        "notch_depth": {"type": "number"},
        "arm_width_x": {"type": "number"},
        "arm_width_y": {"type": "number"},
        "top_width": {"type": "number"},
    },
}

EDGE_OPENINGS = {
    "type": "array",
    "description": "Doors and windows, placed by the index of the wall run they cut.",
    "items": {
        "type": "object",
        "properties": {
            "edge": {"type": "integer", "description": "Index of the outline edge or path segment."},
            "width": {"type": "number"},
            "height": {"type": "number"},
            "sill": {"type": "number", "description": "Height above the floor; 0 for a doorway."},
            "offset": {"type": "number", "description": "Shift from the middle of the run."},
            "at": {"type": "number", "description": "Distance from the start of the run instead."},
        },
        "required": ["edge"],
    },
}

MATERIALS = {
    "type": "object",
    "description": "Materials per surface. Any omitted key falls back to 'default'.",
    "properties": {
        "default": {"type": "string"},
        "wall": {"type": "string"},
        "floor": {"type": "string"},
        "ceiling": {"type": "string"},
        "trim": {"type": "string"},
    },
}

NODE_FILTER = {
    "type": {
        "type": "array",
        "items": {
            "type": "string",
            "enum": ["world", "layer", "group", "entity", "brush", "patch"],
        },
        "description": "Restrict to these node types.",
    },
    "classname": {
        "type": "string",
        "description": "Entity classname, case-insensitive glob, e.g. 'func_*'.",
    },
    "material": {
        "type": "string",
        "description": "Matches brushes with any face using this material (glob).",
    },
    "name": {"type": "string", "description": "Node name, case-insensitive glob."},
    "layer": {"type": "string", "description": "Layer name (glob)."},
    "selected": {"type": "boolean", "description": "Only selected / only unselected."},
    "property": {
        "type": "object",
        "description": "Entities carrying this property (value is an optional glob).",
        "properties": {"key": {"type": "string"}, "value": {"type": "string"}},
        "required": ["key"],
    },
    "within": dict(BOUNDS, description="Only nodes fully inside this box."),
    "touching": dict(BOUNDS, description="Only nodes intersecting this box."),
    "near": {
        "type": "object",
        "description": "Only nodes whose bounds come within 'radius' of 'point'.",
        "properties": {"point": VEC3, "radius": {"type": "number"}},
        "required": ["point", "radius"],
    },
    "visible_only": {"type": "boolean", "description": "Skip hidden nodes."},
}


def tool(name: str, command: str, description: str, properties: dict, required=None,
         local: str | None = None):
    """Declares a tool. `local` names a host-side handler instead of a TrenchBroom command."""
    return {
        "name": name,
        "command": command,
        "local": local,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": properties,
            "required": required or [],
            "additionalProperties": False,
        },
    }


CATALOG_SCRIPT = str(Path(__file__).resolve().parent / "texture_catalog.py")


def run_catalog(args: list[str], stdin_text: str | None = None) -> Any:
    """Runs the texture catalogue tool and returns its JSON output."""
    result = subprocess.run(
        [sys.executable, CATALOG_SCRIPT, *args],
        capture_output=True, text=True, input=stdin_text,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or "texture_catalog.py failed")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as e:
        raise RuntimeError(f"texture_catalog.py returned unreadable output: {e}") from e


TOOLS: list[dict[str, Any]] = [
    # ---- session ---------------------------------------------------------------------
    tool(
        "map_status",
        "map.status",
        "Overview of the open map: file, format, game, grid, node counts, selection and "
        "undo state. Cheap; call it first when you do not know what is loaded.",
        {},
    ),
    tool(
        "map_save",
        "map.save",
        "Save the map, optionally to a new path.",
        {"path": {"type": "string", "description": "Save as this file instead."}},
    ),
    tool(
        "map_undo",
        "map.undo",
        "Undo the last edit. A whole tb_batch or build_* call undoes as one step.",
        {"count": {"type": "integer", "minimum": 1}},
    ),
    tool(
        "map_redo",
        "map.redo",
        "Redo the last undone edit.",
        {"count": {"type": "integer", "minimum": 1}},
    ),
    tool(
        "map_grid",
        "map.grid",
        "Read or set the grid. Size is a power-of-two exponent (4 = 16 units). The grid "
        "also sets the wall thickness used by CSG hollow.",
        {
            "size": {"type": "integer", "minimum": -3, "maximum": 8},
            "snap": {"type": "boolean"},
        },
    ),
    tool(
        "map_material",
        "map.material",
        "Read or set the material applied to newly created brushes.",
        {"name": {"type": "string"}},
    ),
    tool(
        "map_layers",
        "map.layers",
        "List, create, rename, hide or isolate layers, or move the selection to one.",
        {
            "action": {
                "type": "string",
                "enum": [
                    "list",
                    "create",
                    "rename",
                    "set_current",
                    "move_selection",
                    "hide",
                    "show",
                    "isolate",
                    "omit_from_export",
                ],
            },
            "name": {"type": "string"},
            "layer": {"type": "string", "description": "Target layer by name."},
            "id": {"type": "integer", "description": "Target layer by node id."},
            "value": {"type": "boolean"},
            "set_current": {"type": "boolean"},
        },
    ),
    tool(
        "map_groups",
        "map.groups",
        "Group or ungroup the selection, open/close a group, or work with linked groups.",
        {
            "action": {
                "type": "string",
                "enum": [
                    "create",
                    "ungroup",
                    "open",
                    "close",
                    "rename",
                    "linked_duplicate",
                    "separate",
                ],
            },
            "name": {"type": "string"},
            "id": {"type": "integer", "description": "Group node id, for open."},
        },
        ["action"],
    ),
    tool(
        "map_visibility",
        "map.visibility",
        "Hide, isolate, show, lock or unlock nodes. Defaults to the selection.",
        {
            "action": {
                "type": "string",
                "enum": [
                    "hide",
                    "isolate",
                    "show_all",
                    "reset",
                    "lock",
                    "unlock",
                    "reset_lock",
                ],
            },
            "ids": {"type": "array", "items": {"type": "integer"}},
        },
        ["action"],
    ),
    # ---- inspection ------------------------------------------------------------------
    tool(
        "query_nodes",
        "query.nodes",
        "Find nodes by type, classname, material, name, layer, property or position. "
        "This is the main way to look at a map without rendering it. Node ids returned "
        "here are what every other tool takes.",
        dict(
            NODE_FILTER,
            detail=DETAIL,
            offset={"type": "integer", "minimum": 0},
            limit={"type": "integer", "minimum": 0, "description": "0 means no limit."},
        ),
    ),
    tool(
        "query_node",
        "query.node",
        "Full detail for specific nodes: entity properties plus every brush face with "
        "its material, plane and vertices.",
        {
            "id": {"type": "integer"},
            "ids": {"type": "array", "items": {"type": "integer"}},
            "detail": DETAIL,
            "include_children": {"type": "boolean"},
        },
    ),
    tool(
        "query_selection",
        "query.selection",
        "What is selected right now, and its combined bounds.",
        {"detail": DETAIL},
    ),
    tool(
        "query_materials",
        "query.materials",
        "List or search the materials (textures) this map can use. Call before setting "
        "materials so you use names that actually exist.",
        {
            "search": {"type": "string"},
            "used_only": {"type": "boolean"},
            "limit": {"type": "integer", "minimum": 0},
        },
    ),
    tool(
        "query_issues",
        "query.issues",
        "Run TrenchBroom's map validators: missing classnames, invalid vertices, empty "
        "brush entities, objects outside the world bounds and so on.",
        {"limit": {"type": "integer", "minimum": 0}},
    ),
    tool(
        "query_map_text",
        "query.map_text",
        "The exact .map source for the selection or for given nodes. Use when you need "
        "precise plane definitions or want to check what will be written to disk.",
        {"ids": {"type": "array", "items": {"type": "integer"}}},
    ),
    tool(
        "query_stats",
        "query.stats",
        "Cheap whole-map overview: brush and face counts, and the most used classnames "
        "and materials.",
        {"limit": {"type": "integer", "minimum": 0}},
    ),
    # ---- FGD / entities --------------------------------------------------------------
    tool(
        "fgd_search",
        "fgd.search",
        "Search this game's entity definitions by name or description. Use it to find "
        "the right classname before creating an entity.",
        {
            "text": {"type": "string"},
            "type": {"type": "string", "enum": ["any", "point", "brush"]},
            "used_only": {"type": "boolean"},
            "limit": {"type": "integer", "minimum": 0},
        },
    ),
    tool(
        "fgd_describe",
        "fgd.describe",
        "Full FGD detail for a classname: every property with its type, default value, "
        "choices and spawnflag bits.",
        {
            "classname": {
                "oneOf": [
                    {"type": "string"},
                    {"type": "array", "items": {"type": "string"}},
                ]
            }
        },
        ["classname"],
    ),
    tool(
        "entity_create",
        "entity.create",
        "Create a point entity at a position, or turn the selected brushes into a brush "
        "entity (func_door, trigger_*, ...).",
        {
            "classname": {"type": "string"},
            "origin": dict(VEC3, description="Point entities only."),
            "properties": {
                "type": "object",
                "description": "Key/value pairs applied after creation.",
                "additionalProperties": {"type": "string"},
            },
            "ids": {
                "type": "array",
                "items": {"type": "integer"},
                "description": "Brush entities: the brushes to wrap. Defaults to the "
                "selection.",
            },
            "snap": {"type": "boolean", "description": "Snap origin to grid (default true)."},
        },
        ["classname"],
    ),
    tool(
        "entity_properties",
        "entity.properties",
        "Set, remove or rename properties, or toggle a spawnflag, on the selected "
        "entities (or on given ids).",
        {
            "action": {"type": "string", "enum": ["set", "remove", "rename", "flag"]},
            "key": {"type": "string"},
            "value": {
                "description": "String value for 'set', boolean for 'flag'.",
            },
            "properties": {
                "type": "object",
                "description": "Set several keys at once.",
                "additionalProperties": {"type": "string"},
            },
            "keys": {"type": "array", "items": {"type": "string"}},
            "new_key": {"type": "string"},
            "flag_index": {"type": "integer", "description": "Spawnflag bit index."},
            "flag_value": {
                "type": "integer",
                "description": "Spawnflag bit value from the FGD (1, 2, 4, ...).",
            },
            "ids": {"type": "array", "items": {"type": "integer"}},
        },
    ),
    # ---- selection -------------------------------------------------------------------
    tool(
        "select",
        "select",
        "Change the selection. Most editing tools act on it. Accepts the same filters as "
        "query_nodes, plus face selection by material or by facing direction. With action "
        "'faces', 'material', 'facing', 'ids' and 'bounds' all narrow together - but "
        "'material' on its own selects that material's faces across the WHOLE map, which "
        "is right for a material sweep and disastrous otherwise, so pass 'ids' or 'bounds' "
        "whenever you mean a few brushes.",
        dict(
            NODE_FILTER,
            action={
                "type": "string",
                "enum": [
                    "all",
                    "none",
                    "invert",
                    "nodes",
                    "query",
                    "touching",
                    "contained",
                    "siblings",
                    "faces",
                    "linked_groups",
                ],
            },
            mode={"type": "string", "enum": ["replace", "add", "remove"]},
            ids={"type": "array", "items": {"type": "integer"}},
            bounds=dict(
                BOUNDS,
                description="For touching/contained, and to narrow a face selection to "
                "the brushes meeting this box.",
            ),
            remove_originals={"type": "boolean"},
            faces={
                "type": "array",
                "description": "Explicit faces to select.",
                "items": {
                    "type": "object",
                    "properties": {
                        "brush_id": {"type": "integer"},
                        "face_index": {"type": "integer"},
                    },
                    "required": ["brush_id", "face_index"],
                },
            },
            facing={
                "type": "string",
                "enum": [
                    "up",
                    "down",
                    "north",
                    "south",
                    "east",
                    "west",
                    "+x",
                    "-x",
                    "+y",
                    "-y",
                    "horizontal",
                    "side",
                ],
                "description": "Select faces of the selected brushes pointing this way - "
                "'up' gives you every floor, 'side' gives the walls.",
            },
            facing_vector=VEC3,
            tolerance={"type": "number"},
            from_selection={
                "type": "boolean",
                "description": "Convert the selected brushes into a selection of all "
                "their faces.",
            },
            detail=DETAIL,
        ),
    ),
    # ---- geometry --------------------------------------------------------------------
    tool(
        "brush_create",
        "brush.create",
        "Create a solid primitive: box, cylinder, cone, sphere, arch, pyramid, frustum, "
        "n-sided prism, wedge, torus, or the convex hull of a point set. The result is "
        "selected.",
        {
            "shape": {
                "type": "string",
                "enum": [
                    "cuboid",
                    "cylinder",
                    "hollow_cylinder",
                    "cone",
                    "sphere",
                    "icosphere",
                    "arch",
                    "pyramid",
                    "frustum",
                    "prism",
                    "wedge",
                    "torus",
                    "from_points",
                ],
            },
            "top_scale": {"type": "number", "description": "Frustum: 0 is a point, 1 no taper."},
            "tube_radius": {"type": "number", "description": "Torus: thickness of the ring."},
            "tube_sides": {"type": "integer"},
            "radius": {"type": "number"},
            "rotation": {"type": "number"},
            "flip": {"type": "boolean", "description": "Wedge: slope towards the other end."},
            "bounds": BOUNDS,
            "points": {"type": "array", "items": VEC3},
            "material": {"type": "string"},
            "axis": {"type": "string", "enum": ["x", "y", "z"]},
            "sides": {"type": "integer", "minimum": 3},
            "circle_alignment": {
                "type": "string",
                "enum": ["edge", "vertex", "scalable"],
            },
            "precision": {"type": "integer"},
            "rings": {"type": "integer"},
            "iterations": {"type": "integer"},
            "thickness": {"type": "number", "description": "hollow_cylinder and arch."},
            "snap": {"type": "boolean"},
            "select": {"type": "boolean"},
        },
    ),
    tool(
        "csg",
        "csg",
        "Constructive solid geometry on the selected brushes. 'subtract' carves the "
        "selected brushes out of everything they touch and removes them; 'hollow' turns "
        "solids into shells using the current grid size as thickness.",
        {"op": {"type": "string", "enum": ["subtract", "union", "intersect", "hollow"]}},
        ["op"],
    ),
    tool(
        "transform",
        "transform",
        "Move, rotate, scale, flip or shear the selection.",
        {
            "op": {
                "type": "string",
                "enum": ["translate", "rotate", "scale", "flip", "shear"],
            },
            "delta": VEC3,
            "angle": {"type": "number", "description": "Degrees, counter-clockwise."},
            "axis": {
                "description": "'x', 'y', 'z' or an explicit [x, y, z] direction.",
            },
            "center": dict(VEC3, description="Defaults to the selection centre."),
            "factors": VEC3,
            "to_bounds": dict(BOUNDS, description="Scale so the selection fills this box."),
            "side": VEC3,
            "snap": {"type": "boolean"},
        },
        ["op"],
    ),
    tool(
        "edit_duplicate",
        "edit.duplicate",
        "Duplicate the selection, optionally offsetting and repeating it - the quick way "
        "to lay out a row of pillars or lights.",
        {
            "offset": VEC3,
            "count": {"type": "integer", "minimum": 1},
        },
    ),
    tool(
        "edit_delete",
        "edit.delete",
        "Delete the selection, or specific nodes.",
        {"ids": {"type": "array", "items": {"type": "integer"}}},
    ),
    tool(
        "edit_extrude",
        "edit.extrude",
        "Push the selected faces along their normal. Combine with select(action='faces', "
        "facing='up') to raise every floor at once.",
        {"distance": {"type": "number"}, "delta": VEC3},
    ),
    tool(
        "edit_vertices",
        "edit.vertices",
        "Snap, move, add or remove brush vertices.",
        {
            "action": {"type": "string", "enum": ["snap", "move", "add", "remove"]},
            "positions": {"type": "array", "items": VEC3},
            "position": VEC3,
            "delta": VEC3,
            "snap_to": {"type": "number"},
        },
        ["action"],
    ),
    tool(
        "edit_move_to_entity",
        "edit.move_to_entity",
        "Move brushes into an existing brush entity.",
        {
            "entity_id": {"type": "integer"},
            "ids": {"type": "array", "items": {"type": "integer"}},
        },
        ["entity_id"],
    ),
    tool(
        "face_attributes",
        "face.attributes",
        "Change material, UV offset/scale/rotation and surface flags on the selected "
        "faces.",
        {
            "material": {"type": "string"},
            "offset": VEC2,
            "scale": VEC2,
            "rotation": {"type": "number"},
            "surface_flags": {"type": "integer"},
            "surface_contents": {"type": "integer"},
            "surface_value": {"type": "number"},
            "flags_as_bits": {
                "type": "boolean",
                "description": "Set the given bits instead of replacing the whole value.",
            },
            "axis": {"type": "string", "enum": ["reset", "paraxial", "parallel"]},
            "mode": {
                "type": "string",
                "enum": ["set", "add", "multiply"],
                "description": "How numeric values combine with the current ones.",
            },
        },
    ),
    tool(
        "face_uv",
        "face.uv",
        "Fit, align or justify the UV alignment of the selected faces.",
        {
            "action": {"type": "string", "enum": ["auto_fit", "fit", "align", "justify"]},
            "direction": {"type": "string"},
            "policy": {"type": "string", "enum": ["best", "next", "prev"]},
            "fit_mode": {"type": "string", "enum": ["fit_to_face", "trim_sheet"]},
        },
        ["action"],
    ),
    # ---- prefabs ---------------------------------------------------------------------
    tool(
        "build_room",
        "build.room",
        "Build a hollow room, with door and window openings cut into its walls. Pass "
        "'bounds' for a rectangular room, or 'footprint' for an L-shaped, octagonal, "
        "round, cross or trapezoidal one - most rooms read better when they are not a "
        "box. Openings are computed analytically, so walls stay tidy and nothing "
        "neighbouring is carved.",
        {
            "bounds": BOUNDS,
            "footprint": FOOTPRINT,
            "floor_z": {"type": "number", "description": "With 'footprint': the floor height."},
            "height": {"type": "number", "description": "With 'footprint': interior height."},
            "interior": {
                "type": "boolean",
                "description": "Treat 'bounds' as the space to stand in; walls grow "
                "outwards from it.",
            },
            "thickness": {"type": "number", "description": "Defaults to the grid size."},
            "walls": {
                "type": "array",
                "items": {"type": "string", "enum": ["north", "south", "east", "west"]},
                "description": "Which walls to build. Default: all four. North is +y.",
            },
            "floor": {"type": "boolean"},
            "ceiling": {"type": "boolean"},
            "openings": {
                "type": "array",
                "description": "Doors and windows to leave out of the walls. With "
                "'footprint', use 'edge' (an index) instead of 'side'.",
                "items": {
                    "type": "object",
                    "properties": {
                        "side": {
                            "type": "string",
                            "enum": ["north", "south", "east", "west"],
                        },
                        "edge": {"type": "integer"},
                        "width": {"type": "number"},
                        "height": {"type": "number"},
                        "sill": {
                            "type": "number",
                            "description": "Height above the floor. 0 for a doorway.",
                        },
                        "offset": {
                            "type": "number",
                            "description": "Shift from the middle of the wall.",
                        },
                        "center": {
                            "type": "number",
                            "description": "Absolute world coordinate along the wall.",
                        },
                        "through": {
                            "type": "boolean",
                            "description": "Also cut the opposite wall.",
                        },
                    },
                    "required": ["side"],
                },
            },
            "materials": MATERIALS,
            "group": {"type": "string", "description": "Group the result under this name."},
            "snap": {"type": "boolean"},
        },
        ["bounds"],
    ),
    tool(
        "build_hallway",
        "build.hallway",
        "Build a corridor between two floor-centre points. Width and height describe the "
        "interior; the ends stay open so it joins the rooms it connects.",
        {
            "from": VEC3,
            "to": VEC3,
            "width": {"type": "number"},
            "height": {"type": "number"},
            "thickness": {"type": "number"},
            "cap_ends": {"type": "boolean"},
            "walls": {"type": "array", "items": {"type": "string"}},
            "floor": {"type": "boolean"},
            "ceiling": {"type": "boolean"},
            "openings": {"type": "array", "items": {"type": "object"}},
            "materials": MATERIALS,
            "group": {"type": "string"},
        },
        ["from", "to"],
    ),
    tool(
        "build_doorway",
        "build.doorway",
        "Cut a doorway through existing walls with a CSG subtract. Use this to connect "
        "rooms that are already built; for a room you are about to build, put the "
        "opening in build_room instead.",
        {
            "position": dict(VEC3, description="Centre of the opening at its base."),
            "bounds": dict(BOUNDS, description="Or give the cut volume directly."),
            "width": {"type": "number"},
            "height": {"type": "number"},
            "depth": {
                "type": "number",
                "description": "How far the cut reaches through the wall.",
            },
            "axis": {
                "type": "string",
                "enum": ["x", "y"],
                "description": "The direction you walk through the doorway.",
            },
            "anchor": {"type": "string", "enum": ["base", "center"]},
            "clear": {
                "type": "number",
                "description": "How far past the wall the cut reaches on both sides "
                "(default 16). An opening is a hole a player walks through, so trim, a "
                "dado or a pipe run that projects from the wall face has to go with it - "
                "cutting only the wall's own thickness leaves the projecting half as a "
                "bar across the doorway at knee height. It cannot eat anything else: the "
                "cut is still only as wide and tall as the opening.",
            },
            "materials": MATERIALS,
            "snap": {"type": "boolean"},
        },
    ),
    tool(
        "build_connect",
        "build.connect",
        "Join two spaces with a corridor AND cut the opening it needs through whatever "
        "walls are in the way, then check the result is walkable. Use this instead of "
        "placing a hallway and cutting doorways separately - it is what stops a corridor "
        "overlapping a wall or stopping short of one. 'from' and 'to' are floor-centre "
        "points inside each space.",
        {
            "from": dict(VEC3, description="Floor-centre point in the first space."),
            "to": dict(VEC3, description="Floor-centre point in the second space."),
            "width": {"type": "number"},
            "height": {"type": "number"},
            "thickness": {"type": "number"},
            "carve": {
                "type": "boolean",
                "description": "Cut the opening through the walls; on by default.",
            },
            "reach": {
                "type": "number",
                "description": "How far past each end the cut reaches.",
            },
            "verify": {
                "type": "boolean",
                "description": "Check the connection is walkable afterwards; on by "
                "default.",
            },
            "cap_ends": {"type": "boolean"},
            "floor": {"type": "boolean"},
            "ceiling": {"type": "boolean"},
            "materials": MATERIALS,
            "group": {"type": "string"},
        },
        required=["from", "to"],
    ),
    tool(
        "nav_path",
        "nav.path",
        "Find a walking route between two points, and say exactly why there is none when "
        "there is not - including the closest the route got, which is where the missing "
        "connection belongs. The cheapest way to check a room, door or catwalk is really "
        "connected.",
        {
            "from": VEC3,
            "to": VEC3,
            "max_points": {
                "type": "integer",
                "description": "Cap on returned path corners; 24 by default.",
            },
            "cell_size": {
                "type": "number",
                "description": "Sampling resolution in units; 16 by default. Larger is "
                "faster and coarser.",
            },
            "agent_height": {"type": "number", "description": "72 for a HL player."},
            "agent_radius": {"type": "number", "description": "16 for a HL player."},
            "step_height": {
                "type": "number",
                "description": "How far the agent steps up without jumping; 18.",
            },
            "max_drop": {
                "type": "number",
                "description": "How far the agent may fall and keep going; 384.",
            },
            "diagonal": {"type": "boolean"},
            "region": dict(BOUNDS, description="Limit sampling to this box."),
        },
        required=["from", "to"],
    ),
    tool(
        "nav_reachable",
        "nav.reachable",
        "Everything reachable on foot from one point, and - by name - which groups or "
        "layers the player cannot get to. Run it from the info_player_start to find "
        "rooms that were built but never connected.",
        {
            "from": VEC3,
            "group_by": {
                "type": "string",
                "enum": ["group", "layer"],
                "description": "What to report reachability per; groups by default.",
            },
            "cell_size": {
                "type": "number",
                "description": "Sampling resolution in units; 16 by default. Larger is "
                "faster and coarser.",
            },
            "agent_height": {"type": "number", "description": "72 for a HL player."},
            "agent_radius": {"type": "number", "description": "16 for a HL player."},
            "step_height": {
                "type": "number",
                "description": "How far the agent steps up without jumping; 18.",
            },
            "max_drop": {
                "type": "number",
                "description": "How far the agent may fall and keep going; 384.",
            },
            "diagonal": {"type": "boolean"},
            "region": dict(BOUNDS, description="Limit sampling to this box."),
        },
        required=["from"],
    ),
    tool(
        "nav_build",
        "nav.build",
        "Sample the map into the cached walkable height field that nav_path and "
        "nav_reachable run on, and report how much of the map an agent can stand in. The "
        "field is cached and rebuilt automatically when the map changes; call this to pay "
        "that cost up front or to inspect it.",
        {
            "force": {"type": "boolean", "description": "Rebuild even if still valid."},
            "cell_size": {
                "type": "number",
                "description": "Sampling resolution in units; 16 by default. Larger is "
                "faster and coarser.",
            },
            "agent_height": {"type": "number", "description": "72 for a HL player."},
            "agent_radius": {"type": "number", "description": "16 for a HL player."},
            "step_height": {
                "type": "number",
                "description": "How far the agent steps up without jumping; 18.",
            },
            "max_drop": {
                "type": "number",
                "description": "How far the agent may fall and keep going; 384.",
            },
            "diagonal": {"type": "boolean"},
            "region": dict(BOUNDS, description="Limit sampling to this box."),
        },
    ),
    tool(
        "query_clearance",
        "query.clearance",
        "Ask what is already in a volume before building there. Returns what it would "
        "hit, whether each hit is a joint (bearing, embedding - fine) or a "
        "straight-through penetration (nonsense), and what is underneath. Use it to place "
        "a prop, column or prefab without discovering afterwards that it runs through a "
        "catwalk.",
        {
            "bounds": dict(BOUNDS, description="The volume to test."),
            "position": dict(VEC3, description="Or a point, with 'size'."),
            "size": dict(VEC3, description="Extent around 'position'; a player by default."),
            "anchor": {"type": "string", "enum": ["base", "center"]},
            "joint_tolerance": {
                "type": "number",
                "description": "How close to an end of the volume an overlap may reach "
                "and still count as a joint rather than a penetration; 16 by default.",
            },
            "limit": {"type": "integer", "minimum": 1},
        },
    ),
    tool(
        "query_leaks",
        "query.leaks",
        "Check the map is watertight by flooding the empty space from outside and seeing "
        "whether it gets in. Pass 'from' (a point inside the level) to trace the route the "
        "void takes to escape - where that path crosses what should be a wall is the hole. "
        "A leak is invisible from inside and fatal to the compile.",
        {
            "from": dict(VEC3, description="A point inside the level, to trace from."),
            "cell_size": {"type": "number", "description": "Sampling size; 16 by default. Must not exceed the thinnest wall."},
            "region": dict(BOUNDS, description="Limit the sampled volume."),
        },
    ),
    tool(
        "build_prop",
        "build.prop",
        "Build a piece of low-resolution furniture filling a box: table, bench, block, "
        "shelf, drum, tank, cabinet, bin, panel, saw, hook, trolley. Architecture makes a "
        "room; props make it a place - and the right props make it nameable, which is how "
        "a player navigates. Much of the Half-Life texture set is made for objects rather "
        "than surfaces (+0FUSEBOX, LAB1_PANEL*, OUT_BOX2*, C3A1_CRATE*); props nearly "
        "always want uv 'fit', because a wall-scale material on table-scale geometry "
        "renders as noise.",
        {
            "kind": {
                "type": "string",
                "enum": ["table", "bench", "block", "shelf", "drum", "tank",
                         "cabinet", "bin", "panel", "saw", "hook", "trolley"],
            },
            "bounds": dict(BOUNDS, description="The box the prop fills."),
            "position": dict(VEC3, description="Or where it stands, with 'size'."),
            "size": dict(VEC3, description="Extent around 'position'."),
            "anchor": {"type": "string", "enum": ["base", "center"]},
            "angle": {
                "type": "number",
                "description": "Rotation in degrees. Scattering props off the grid is most "
                "of what makes a room look used rather than arranged.",
            },
            "facing": {
                "type": "string",
                "enum": ["-x", "+x", "-y", "+y"],
                "description": "Which way a cabinet or panel presents its face.",
            },
            "sides": {"type": "integer", "minimum": 3},
            "levels": {"type": "integer", "minimum": 2},
            "material": {"type": "string"},
            "group": {"type": "string"},
            "uv": {"type": "string", "enum": ["keep", "fit", "align"]},
        },
        required=["kind"],
    ),
    tool(
        "build_trim",
        "build.trim",
        "Run a band round the inside of a room at a height - a dado, kick plate, pipe "
        "support or hazard stripe. Pass the room's own footprint; the band straddles the "
        "wall face so half is buried and half projects. A blank wall has no scale until "
        "something horizontal crosses it, which is why this is the cheapest fix for a room "
        "that reads as an empty box.",
        {
            "footprint": {"type": "object", "description": "Same shape build_room takes."},
            "path": {"type": "array", "items": VEC3, "description": "Or an open polyline."},
            "z": {"type": "number", "description": "Height of the band's base."},
            "band_height": {"type": "number"},
            "depth": {"type": "number", "description": "How far it projects from the wall."},
            "closed": {"type": "boolean"},
            "skip_openings": {
                "type": "boolean",
                "description": "Leave gaps where there is no wall behind the band, so it "
                "does not run across doorways and block them. On by default; check "
                "'gaps_left_for_openings' in the response.",
            },
            "probe": {"type": "number"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
        required=["z"],
    ),
    tool(
        "build_pipes",
        "build.pipes",
        "Run a bundle of parallel pipes along a path, with brackets at intervals. Services "
        "on display are the signature of industrial space: they give a wall a datum, the "
        "brackets give it a rhythm, and round forms catch light differently from the flat "
        "wall behind. Works for vertical drops as well as horizontal runs.",
        {
            "path": {"type": "array", "items": VEC3},
            "count": {"type": "integer", "minimum": 1},
            "radius": {"type": "number"},
            "sides": {"type": "integer", "minimum": 3},
            "spacing": {"type": "number"},
            "stack": {"type": "string", "enum": ["vertical", "horizontal"]},
            "brackets": {"type": "boolean"},
            "bracket_spacing": {"type": "number"},
            "bracket_depth": {"type": "number"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
        required=["path"],
    ),
    tool(
        "query_validate",
        "query.validate",
        "Sweep the map for the structural mistakes that are invisible one room at a "
        "time: brushes sharing volume, and areas the player cannot reach. Pass 'from' "
        "(usually the player start) to include the reachability check.",
        {
            "from": dict(VEC3, description="Where the player begins."),
            "overlaps": {"type": "boolean"},
            "limit": {"type": "integer", "minimum": 1},
        },
    ),
    tool(
        "design_critique",
        "design.critique",
        "Measure every room against human scale and proportion and say how each will "
        "read to a player standing in it - which are boxes, which are corridors in "
        "disguise, and how the ceiling height lands.",
        {
            "group_by": {"type": "string", "enum": ["group", "layer"]},
            "name": {"type": "string"},
            "layer": {"type": "string"},
            "thickness": {
                "type": "number",
                "description": "Shell thickness, to get from outside size to interior.",
            },
            "cube_tolerance": {"type": "number"},
        },
    ),
    tool(
        "design_bays",
        "design.bays",
        "Lay a structural frame of columns and beams across a space on a regular module. "
        "This is what gives a large industrial or civic interior its rhythm, and it gives "
        "everything else in the room a grid to line up to.",
        {
            "bounds": BOUNDS,
            "module": {
                "type": "number",
                "description": "Bay spacing; 256 by default.",
            },
            "column_size": {"type": "number"},
            "beam_depth": {"type": "number"},
            "columns": {"type": "boolean"},
            "beams": {"type": "boolean"},
            "ridge_axis": {"type": "string", "enum": ["x", "y", "both"]},
            "inset": {"type": "number"},
            "material": {"type": "string"},
            "group": {"type": "string"},
            "snap": {"type": "boolean"},
        },
        required=["bounds"],
    ),
    tool(
        "query_sightlines",
        "query.sightlines",
        "How far the player can see from a point, sweeping the horizon, plus whether one "
        "specific target is in view. Use it to find where a vista wants a focal point, "
        "and to check a landmark is visible from where it needs to be.",
        {
            "from": VEC3,
            "to": dict(VEC3, description="Test this one vista as well."),
            "rays": {"type": "integer", "minimum": 4},
            "max_distance": {"type": "number"},
            "step": {"type": "number"},
            "eye_height": {"type": "number"},
        },
        required=["from"],
    ),
    tool(
        "build_stairs",
        "build.stairs",
        "Build stairs filling a box: solid blocks, floating slabs, a spiral winding "
        "around a centre, or a plain ramp.",
        {
            "bounds": BOUNDS,
            "steps": {"type": "integer", "minimum": 1},
            "direction": {"type": "string", "enum": ["+x", "-x", "+y", "-y"]},
            "style": {
                "type": "string",
                "enum": ["blocks", "slabs", "spiral", "ramp"],
                "description": "'spiral' winds around a centre; 'ramp' is a plain slope.",
            },
            "center": VEC3,
            "inner_radius": {"type": "number"},
            "outer_radius": {"type": "number"},
            "turns": {"type": "number", "description": "Spiral: 1 is a full revolution."},
            "clockwise": {"type": "boolean"},
            "step_thickness": {"type": "number"},
            "from": VEC3,
            "to": VEC3,
            "width": {"type": "number"},
            "thickness": {"type": "number"},
            "materials": MATERIALS,
            "group": {"type": "string"},
            "snap": {"type": "boolean"},
        },
        ["bounds"],
    ),
    tool(
        "build_wall",
        "build.wall",
        "Build a free-standing wall along a path or an arc, with openings cut into "
        "individual runs. This is how you make curved and angled walls.",
        {
            "path": {"type": "array", "items": VEC3},
            "arc": {
                "type": "object",
                "description": "A curved wall instead of a path.",
                "properties": {
                    "center": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                    "radius": {"type": "number"},
                    "radii": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                    "start_angle": {"type": "number"},
                    "end_angle": {"type": "number"},
                    "segments": {"type": "integer"},
                    "z": {"type": "number"},
                },
            },
            "height": {"type": "number"},
            "thickness": {"type": "number"},
            "closed": {"type": "boolean", "description": "Join the last point back to the first."},
            "openings": EDGE_OPENINGS,
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
    ),
    tool(
        "build_arch",
        "build.arch",
        "Cut an arched opening through existing walls, or build an arch ring or an arched "
        "wall panel. Round, segmental, pointed, horseshoe, elliptical and flat.",
        {
            "position": dict(VEC3, description="Middle of the opening at floor level."),
            "panel": dict(BOUNDS, description="For mode 'wall': the panel to build."),
            "width": {"type": "number"},
            "rise": {"type": "number", "description": "How far the curve rises above the springing."},
            "springing": {"type": "number", "description": "Height where the curve starts."},
            "depth": {"type": "number", "description": "How far the cut reaches through the wall."},
            "style": {
                "type": "string",
                "enum": ["round", "segmental", "pointed", "horseshoe", "elliptical", "flat"],
            },
            "mode": {
                "type": "string",
                "enum": ["cut", "void", "ring", "wall"],
                "description": "'cut' carves existing geometry; 'void' leaves the cutter "
                "for you to place; 'ring' builds voussoirs; 'wall' builds a panel with the "
                "opening already in it.",
            },
            "axis": {"type": "string", "enum": ["x", "y"], "description": "Direction you walk through."},
            "segments": {"type": "integer"},
            "ring_depth": {"type": "number"},
            "snap": {"type": "boolean"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
    ),
    tool(
        "build_vault",
        "build.vault",
        "Build the solid above a curved ceiling, so the room below reads as vaulted: "
        "barrel, groin, cloister, dome or half dome. Use this rather than build_roof for "
        "anything the player stands under.",
        {
            "bounds": BOUNDS,
            "style": {
                "type": "string",
                "enum": ["barrel", "groin", "cloister", "dome", "half_dome"],
            },
            "thickness": {"type": "number", "description": "Solid added above the crown."},
            "axis": {"type": "string", "enum": ["x", "y"], "description": "Barrel: the way it runs."},
            "segments": {"type": "integer"},
            "rings": {"type": "integer", "description": "Dome: horizontal courses."},
            "snap": {"type": "boolean"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
        ["bounds"],
    ),
    tool(
        "build_roof",
        "build.roof",
        "Build a roof as a solid mass on top of a footprint: gable, hip, shed, pyramid, "
        "cone, spire, mansard or sawtooth. Sawtooth is the classic factory profile.",
        {
            "bounds": dict(BOUNDS, description="The building the roof sits on."),
            "style": {
                "type": "string",
                "enum": ["gable", "hip", "shed", "pyramid", "cone", "spire", "mansard", "sawtooth"],
            },
            "peak_height": {"type": "number"},
            "overhang": {"type": "number"},
            "sides": {"type": "integer", "description": "Cone and spire."},
            "bays": {"type": "integer", "description": "Sawtooth."},
            "ridge_axis": {"type": "string", "enum": ["x", "y"]},
            "snap": {"type": "boolean"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
        ["bounds"],
    ),
    tool(
        "build_column",
        "build.column",
        "Build one column or a whole colonnade - round, square, fluted or tapered, with "
        "an optional base and capital.",
        {
            "position": VEC3,
            "positions": {"type": "array", "items": VEC3},
            "along": {
                "type": "object",
                "description": "A run of evenly spaced columns.",
                "properties": {
                    "from": VEC3,
                    "to": VEC3,
                    "count": {"type": "integer"},
                    "spacing": {"type": "number"},
                },
                "required": ["from", "to"],
            },
            "height": {"type": "number"},
            "radius": {"type": "number"},
            "style": {"type": "string", "enum": ["round", "square", "fluted", "tapered"]},
            "sides": {"type": "integer"},
            "base": {"type": "boolean"},
            "capital": {"type": "boolean"},
            "snap": {"type": "boolean"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
    ),
    tool(
        "build_catwalk",
        "build.catwalk",
        "Build a walkway with pipe railings along a path. Set deck false for railings on "
        "their own, along a balcony edge or a stair.",
        {
            "path": {"type": "array", "items": VEC3},
            "width": {"type": "number"},
            "thickness": {"type": "number"},
            "railings": {"type": "string", "enum": ["both", "left", "right", "none"]},
            "railing_height": {"type": "number"},
            "rail_thickness": {"type": "number"},
            "post_spacing": {"type": "number"},
            "posts": {"type": "boolean"},
            "mid_rail": {"type": "boolean"},
            "deck": {"type": "boolean"},
            "material": {"type": "string"},
            "group": {"type": "string"},
        },
        ["path"],
    ),
    # ---- non-visual and visual inspection --------------------------------------------
    tool(
        "pick_ray",
        "pick.ray",
        "Cast a ray and report what it hits, nearest first, with the face material and "
        "hit point. The cheap way to check clearance, alignment, or what is behind a "
        "wall - no rendering involved.",
        {
            "origin": VEC3,
            "direction": VEC3,
            "to": dict(VEC3, description="Aim at this point instead of giving a direction."),
            "max_distance": {"type": "number"},
            "limit": {"type": "integer", "minimum": 0},
        },
        ["origin"],
    ),
    tool(
        "pick_point",
        "pick.point",
        "Report which brushes or entities contain a point. Use it to check whether a spot "
        "is inside solid geometry before putting something there.",
        {"point": VEC3},
        ["point"],
    ),
    tool(
        "pick_grid",
        "pick.grid",
        "Cast a grid of rays from a viewpoint and return an ascii material map plus "
        "per-cell distances and node ids. A text substitute for a screenshot: far cheaper "
        "and often enough to understand a layout.",
        {
            "from": VEC3,
            "direction": VEC3,
            "to": VEC3,
            "fov": {"type": "number"},
            "cols": {"type": "integer", "minimum": 2, "maximum": 128},
            "rows": {"type": "integer", "minimum": 2, "maximum": 128},
            "max_distance": {"type": "number"},
        },
        ["from"],
    ),
    tool(
        "pick_screen",
        "pick.screen",
        "Pick through the actual 3D view at pixel (x, y) - use it to identify something "
        "you noticed in a screenshot.",
        {
            "x": {"type": "number"},
            "y": {"type": "number"},
            "max_distance": {"type": "number"},
            "limit": {"type": "integer"},
        },
        ["x", "y"],
    ),
    tool(
        "view_camera",
        "view.camera",
        "Read or move the 3D view camera. 'frame' aims it at a box or the selection, "
        "which is usually what you want before a screenshot.",
        {
            "position": VEC3,
            "direction": VEC3,
            "look_at": VEC3,
            "up": VEC3,
            "fov": {"type": "number"},
            "focus_selection": {"type": "boolean"},
            "frame": {
                "type": "object",
                "properties": {
                    "bounds": BOUNDS,
                    "direction": VEC3,
                    "distance_scale": {"type": "number"},
                },
            },
        },
    ),
    tool(
        "view_screenshot",
        "view.screenshot",
        "Render the 3D view and return the image. Use it to judge how something looks; "
        "for questions about what exists or where, query_nodes and pick_grid are cheaper "
        "and more precise.",
        {
            "path": {"type": "string"},
            "max_width": {
                "type": "integer",
                "description": "Scale down to at most this width (default 1024).",
            },
        },
    ),
    # ---- prefabs ---------------------------------------------------------------------
    tool(
        "prefab_list",
        "prefab.list",
        "Browse the installed prefab libraries - ready-made crates, doors, vehicles, "
        "machinery, terrain and set pieces. Search by free text, category, tag or maximum "
        "size. Check here before modelling something out of brushes by hand.",
        {
            "search": {
                "type": "string",
                "description": "Matches id, name, category, description and tags.",
            },
            "category": {"type": "string"},
            "collection": {"type": "string"},
            "tags": {
                "type": "array",
                "items": {"type": "string"},
                "description": "Every tag must be present. Useful ones: breakable, "
                "pushable, door, vehicle, light, cover, static, set-piece, and size words "
                "(tiny/small/medium/large/huge).",
            },
            "max_size": dict(VEC3, description="Only prefabs that fit inside this box."),
            "offset": {"type": "integer", "minimum": 0},
            "limit": {"type": "integer", "minimum": 0},
            "reload": {
                "type": "boolean",
                "description": "Re-read the collections from disk first.",
            },
        },
    ),
    tool(
        "prefab_describe",
        "prefab.describe",
        "Full detail for a prefab: what entities it contains, what it breaks into, which "
        "textures it needs and how big it is.",
        {
            "id": {
                "oneOf": [
                    {"type": "string"},
                    {"type": "array", "items": {"type": "string"}},
                ]
            }
        },
        ["id"],
    ),
    tool(
        "prefab_place",
        "prefab.place",
        "Place a prefab in the open map. By default it lands with the middle of its "
        "footprint at 'position' and its base at that height, so a floor position is what "
        "you want. The result is grouped and selected, and reports any textures the map "
        "does not have loaded.",
        {
            "id": {"type": "string"},
            "position": VEC3,
            "anchor": {
                "type": "string",
                "enum": ["base", "center", "min", "top", "source"],
                "description": "Which part of the prefab lands on 'position'. 'base' is "
                "the middle of the footprint at floor level; 'source' keeps the prefab's "
                "original coordinates and ignores 'position'.",
            },
            "rotation": {
                "type": "number",
                "description": "Degrees about Z, applied about the anchor point.",
            },
            "snap": {"type": "boolean", "description": "Snap position to grid (default true)."},
            "group": {"type": "boolean", "description": "Group the result (default true)."},
            "group_name": {"type": "string"},
        },
        ["id"],
    ),
    # ---- texturing -------------------------------------------------------------------
    tool(
        "map_game",
        "map.game",
        "Read or set the game directory and enabled mods, and reload assets. TrenchBroom "
        "finds textures, palettes and entity definitions through these, so check here "
        "first when map_status reports an assets_warning or materials come back as zero.",
        {
            "action": {
                "type": "string",
                "enum": ["info", "set_path", "set_mods", "add_mod", "remove_mod", "reload"],
            },
            "path": {"type": "string", "description": "The game directory."},
            "mods": {"type": "array", "items": {"type": "string"}},
        },
    ),
    tool(
        "map_texture_lock",
        "map.texture_lock",
        "Read or set alignment lock and UV lock. Turn alignment lock ON before moving, "
        "rotating or scaling geometry you have already textured, or the textures slide "
        "across the faces.",
        {
            "alignment": {
                "type": "boolean",
                "description": "Keep textures put when brushes move, rotate or scale.",
            },
            "uv": {"type": "boolean", "description": "Keep UVs put when vertices are dragged."},
        },
    ),
    tool(
        "map_wads",
        "map.wads",
        "List, add, remove or replace the WADs this map loads, enable or disable material "
        "collections, or reload them from disk. Without the right WADs every face is "
        "untextured, so check this first if materials are missing.",
        {
            "action": {
                "type": "string",
                "enum": ["list", "add", "remove", "set", "enable", "disable", "reload"],
            },
            "paths": {"type": "array", "items": {"type": "string"}},
        },
    ),
    tool(
        "query_surface_flags",
        "query.surface_flags",
        "The surface and content flags this game defines, with names and bit values. Use "
        "the names with face_attributes rather than guessing numbers.",
        {},
    ),
    tool(
        "face_uv_transfer",
        "face.uv_transfer",
        "Copy UV alignment from one face onto the selected faces so a texture runs "
        "continuously around a corner, shear them, turn their UV axes, or reset them.",
        {
            "action": {"type": "string", "enum": ["copy", "shear", "rotate", "reset"]},
            "from": {
                "type": "object",
                "description": "The face to copy alignment from.",
                "properties": {
                    "brush_id": {"type": "integer"},
                    "face_index": {"type": "integer"},
                },
                "required": ["brush_id", "face_index"],
            },
            "factors": VEC2,
            "angle": {"type": "number"},
            "wrap": {
                "type": "string",
                "enum": ["projection", "rotation"],
                "description": "'rotation' wraps around a corner; 'projection' projects flat.",
            },
            "paraxial": {"type": "boolean", "description": "Reset to paraxial axes."},
        },
        ["action"],
    ),
    # ---- texture catalogue -----------------------------------------------------------
    tool(
        "texture_search",
        "",
        "Search the texture catalogue by what textures LOOK like rather than by name - "
        "material, colour, where they belong, and which axes they tile on. Prefer this "
        "over query_materials when choosing a texture, because names like 'crete01' say "
        "nothing about whether a texture tiles vertically.",
        {
            "query": {"type": "string", "description": "Free text, e.g. 'rusty metal floor'."},
            "surface": {
                "type": "string",
                "description": "Exact material: concrete, brick, metal, wood, tile, rock, "
                "glass, dirt, sand, foliage, fabric, liquid, decal.",
            },
            "collection": {"type": "string", "description": "Restrict to one collection."},
            "tag": {"type": "array", "items": {"type": "string"}},
            "limit": {"type": "integer"},
            "include_variants": {
                "type": "boolean",
                "description": "Also return animation frames and random-tile variants, "
                "which share one description. Off by default.",
            },
        },
        local="texture_search",
    ),
    tool(
        "texture_describe",
        "",
        "Full catalogue entry for named textures: appearance, where it belongs, how to "
        "align it, and which axes it tiles on. Accepts 'collection/name' or a bare name.",
        {"names": {"type": "array", "items": {"type": "string"}}},
        ["names"],
        local="texture_describe",
    ),
    tool(
        "texture_catalog_status",
        "",
        "Cheap check of whether the texture catalogue is up to date. Opens no images; "
        "safe to call before any texture search.",
        {},
        local="texture_catalog_status",
    ),
    tool(
        "texture_catalog_scan",
        "",
        "Find textures with no catalogue entry yet and write a temporary thumbnail for "
        "each, returned in batches ready to be described. Follow with texture_catalog_write.",
        {
            "limit": {"type": "integer", "description": "Textures this scan, 0 for all."},
            "batch": {"type": "integer", "description": "Textures per batch, default 12."},
            "thumb": {"type": "integer", "description": "Thumbnail pixels, default 192."},
        },
        local="texture_catalog_scan",
    ),
    tool(
        "texture_catalog_write",
        "",
        "Merge described entries into the catalogue and delete the thumbnails. Pass the "
        "thumbnail_dir from the scan so nothing is left on disk.",
        {
            "entries": {
                "type": "array",
                "description": "One object per texture, matching the scan's schema.",
                "items": {"type": "object"},
            },
            "thumbnail_dir": {"type": "string"},
            "model": {"type": "string", "description": "Recorded as provenance."},
        },
        ["entries"],
        local="texture_catalog_write",
    ),
    tool(
        "texture_sources",
        "",
        "List, add or remove the texture directories the catalogue scans.",
        {
            "add": {"type": "array", "items": {"type": "string"}},
            "remove": {"type": "array", "items": {"type": "string"}},
        },
        local="texture_sources",
    ),
    # ---- meta ------------------------------------------------------------------------
    tool(
        "tb_batch",
        "mcp.batch",
        "Run a sequence of commands as a single undoable step, without a round trip "
        "between each one. If any step fails the whole batch is rolled back and the map "
        "is left untouched. Use this for anything multi-step. Command names are the "
        "dotted ones from tb_describe, e.g. 'brush.create', 'select', 'transform'.",
        {
            "commands": {
                "type": "array",
                "description": "Steps to run in order.",
                "items": {
                    "type": "object",
                    "properties": {
                        "command": {"type": "string"},
                        "params": {"type": "object"},
                    },
                    "required": ["command"],
                },
            },
            "name": {"type": "string", "description": "Undo step name."},
            "transaction": {
                "type": "boolean",
                "description": "Wrap in one undo step and roll back on failure. Default "
                "true.",
            },
            "stop_on_error": {"type": "boolean"},
            "results": {
                "type": "string",
                "enum": ["all", "last", "none"],
                "description": "How much to return. Use 'none' or 'last' for long batches.",
            },
        },
        ["commands"],
    ),
    tool(
        "tb_describe",
        "mcp.describe",
        "List every command the running TrenchBroom exposes, with its parameters. Use it "
        "to find the command names for tb_batch.",
        {"filter": {"type": "string"}},
    ),
]

# Everything that adds geometry takes the same placement-collision policy. Declaring it
# once here keeps the tools consistent and means a new builder picks it up for free.
COLLIDE_COMMANDS = {
    "build.room", "build.hallway", "build.connect", "build.stairs", "build.wall",
    "build.arch", "build.vault", "build.roof", "build.column", "build.catwalk",
    "brush.create", "design.bays", "build.trim", "build.pipes", "build.prop",
}
COLLIDE_PROPERTIES = {
    "collide": {
        "type": "string",
        "enum": ["off", "warn", "skip", "trim", "refuse"],
        "description": (
            "What to do when a piece would pass through geometry that is already there. "
            "'warn' (default) builds anyway and reports it. 'skip' leaves those pieces "
            "out - right for repeated independent elements like columns and props, wrong "
            "for a room shell where dropping a wall leaves a hole. 'trim' shortens them "
            "so they stop at what they ran into, which is what turns a column speared "
            "through a catwalk into a column that holds it up. 'refuse' fails the call "
            "and changes nothing. 'off' skips the check."
        ),
    },
    "joint_tolerance": {
        "type": "number",
        "description": (
            "How close to an end of a new piece an overlap may reach and still count as a "
            "joint - bearing or embedding - rather than a penetration. A wall thickness "
            "is the natural value; 16 by default."
        ),
    },
    "collide_limit": {"type": "integer", "minimum": 1},
}

for _t in TOOLS:
    if _t.get("command") in COLLIDE_COMMANDS:
        _t["inputSchema"]["properties"].update(COLLIDE_PROPERTIES)

# prefab_place takes the same policy plus its own material remapping.
_prefab = next((t for t in TOOLS if t.get("command") == "prefab.place"), None)
if _prefab is not None:
    _prefab["inputSchema"]["properties"].update({
        "collide": COLLIDE_PROPERTIES["collide"],
        "joint_tolerance": COLLIDE_PROPERTIES["joint_tolerance"],
        "remap_materials": {
            "type": "boolean",
            "description": (
                "Point faces whose material the map cannot resolve at one of the same "
                "name under a loaded collection. On by default: prefabs name materials "
                "bare, and without this they arrive as featureless grey geometry."
            ),
        },
    })

_entity = next((t for t in TOOLS if t.get("command") == "entity.create"), None)
if _entity is not None:
    _entity["inputSchema"]["properties"]["tool_material"] = {
        "type": "string",
        "description": (
            "Material for the brushes of an invisible brush entity. Defaults by "
            "classname: SKIP for trigger_*, CLIP for func_ladder and func_monsterclip. "
            "Pass an empty string to keep the brushes' own materials."
        ),
    }

TOOLS_BY_NAME = {t["name"]: t for t in TOOLS}


# --------------------------------------------------------------------------------------
# Connection to TrenchBroom
# --------------------------------------------------------------------------------------


class TrenchBroomError(RuntimeError):
    pass


class TrenchBroomClient:
    """Keeps one connection to the editor, reconnecting when TrenchBroom restarts."""

    def __init__(self, host: str, port: int | None):
        self._host = host
        self._configured_port = port
        self._socket: socket.socket | None = None
        self._stream = None
        self._next_id = 1
        self._lock = threading.Lock()
        self.hello: dict[str, Any] | None = None

    def resolve_port(self) -> int:
        if self._configured_port:
            return self._configured_port
        env = os.environ.get("TB_MCP_PORT", "").strip()
        if env.isdigit():
            return int(env)
        try:
            text = PORT_FILE.read_text().strip()
            if text.isdigit():
                return int(text)
        except OSError:
            pass
        return DEFAULT_PORT

    def _connect(self) -> None:
        port = self.resolve_port()
        try:
            sock = socket.create_connection((self._host, port), timeout=30.0)
        except OSError as e:
            raise TrenchBroomError(
                f"cannot reach TrenchBroom on {self._host}:{port} ({e}). Start it with "
                f"--mcp-port {DEFAULT_PORT} (or set TB_MCP_PORT), and make sure a map is "
                "open."
            ) from e

        sock.settimeout(300.0)
        self._socket = sock
        self._stream = sock.makefile("rwb")

        line = self._stream.readline()
        if not line:
            raise TrenchBroomError("TrenchBroom closed the connection during the handshake")
        self.hello = json.loads(line)

    def _close(self) -> None:
        try:
            if self._stream is not None:
                self._stream.close()
            if self._socket is not None:
                self._socket.close()
        except OSError:
            pass
        self._stream = None
        self._socket = None
        self.hello = None

    def call(self, command: str, params: dict[str, Any]) -> Any:
        with self._lock:
            for attempt in (0, 1):
                if self._stream is None:
                    self._connect()
                try:
                    return self._call_once(command, params)
                except (OSError, TrenchBroomError) as e:
                    self._close()
                    # One retry covers the case where TrenchBroom was restarted between
                    # two tool calls.
                    if attempt == 1 or isinstance(e, TrenchBroomError) and "cannot reach" in str(e):
                        raise
            raise TrenchBroomError("unreachable")

    def _call_once(self, command: str, params: dict[str, Any]) -> Any:
        assert self._stream is not None
        request_id = self._next_id
        self._next_id += 1

        payload = json.dumps(
            {"id": request_id, "command": command, "params": params}
        ).encode("utf-8")
        self._stream.write(payload + b"\n")
        self._stream.flush()

        while True:
            line = self._stream.readline()
            if not line:
                raise TrenchBroomError(
                    "TrenchBroom closed the connection - was the application quit?"
                )
            message = json.loads(line)
            if message.get("type") == "hello":
                self.hello = message
                continue
            if message.get("id") != request_id:
                continue
            if message.get("ok"):
                return message.get("result")
            raise TrenchBroomError(message.get("error", "the command failed"))


# --------------------------------------------------------------------------------------
# MCP server
# --------------------------------------------------------------------------------------


def text_content(text: str) -> dict[str, Any]:
    return {"type": "text", "text": text}


def dump(value: Any) -> str:
    return json.dumps(value, ensure_ascii=False, default=str)


def catalog_status_brief() -> dict[str, Any]:
    """The cheap staleness check, folded into anything that searches for textures."""
    try:
        status = run_catalog(["status"])
    except Exception as e:  # noqa: BLE001 - never block a texture search on the catalogue
        return {"available": False, "error": str(e)}

    brief = {
        "available": True,
        "described": status["described"],
        "pending": status["pending"],
        "up_to_date": status["up_to_date"],
    }
    if status["pending"]:
        brief["hint"] = (
            f"{status['pending']} textures have no catalogue entry yet; run "
            "texture_catalog_scan to describe them, or search anyway on what is described"
        )
    if not status["sources"]:
        brief["hint"] = (
            "no texture directories are registered; add one with texture_sources"
        )
    return brief


def handle_local(handler: str, arguments: dict[str, Any]) -> Any:
    """Tools served on this side rather than by TrenchBroom."""
    if handler == "texture_catalog_status":
        return run_catalog(["status"])

    if handler == "texture_sources":
        args = ["sources"]
        for path in arguments.get("add", []) or []:
            args += ["--add", path]
        for path in arguments.get("remove", []) or []:
            args += ["--remove", path]
        return run_catalog(args)

    if handler == "texture_catalog_scan":
        args = ["scan"]
        for key, flag in (("limit", "--limit"), ("batch", "--batch"), ("thumb", "--thumb")):
            if arguments.get(key) is not None:
                args += [flag, str(arguments[key])]
        result = run_catalog(args)
        result["how_to_describe"] = (
            "For each batch, look at every thumbnail image and emit one JSON object per "
            "texture matching 'schema'. Judge tiling from the image: a band along one edge "
            "means it does not tile on that axis. Then call texture_catalog_write with the "
            "entries and this thumbnail_dir."
        )
        return result

    if handler == "texture_catalog_write":
        entries = arguments.get("entries") or []
        args = ["write", "-"]
        if arguments.get("thumbnail_dir"):
            args += ["--cleanup", arguments["thumbnail_dir"]]
        if arguments.get("model"):
            args += ["--model", arguments["model"]]
        return run_catalog(args, stdin_text=json.dumps(entries))

    if handler == "texture_search":
        args = ["search", arguments.get("query", "")]
        for tag in arguments.get("tag", []) or []:
            args += ["--tag", tag]
        if arguments.get("surface"):
            args += ["--surface", arguments["surface"]]
        if arguments.get("collection"):
            args += ["--collection", arguments["collection"]]
        if arguments.get("limit") is not None:
            args += ["--limit", str(arguments["limit"])]
        if arguments.get("include_variants"):
            args.append("--include-variants")
        result = run_catalog(args)
        result["catalog"] = catalog_status_brief()
        return result

    if handler == "texture_describe":
        return run_catalog(["describe", *(arguments.get("names") or [])])

    raise RuntimeError(f"no handler for {handler}")


def call_tool(client: TrenchBroomClient, name: str, arguments: dict[str, Any]) -> dict:
    spec = TOOLS_BY_NAME.get(name)
    if spec is None:
        return {
            "content": [text_content(f"Unknown tool '{name}'.")],
            "isError": True,
        }

    arguments = dict(arguments or {})

    # Screenshots are capped by default so a look at the map does not cost a huge image.
    if name == "view_screenshot":
        arguments.setdefault("max_width", 1024)

    if spec.get("local"):
        try:
            return {"content": [text_content(dump(handle_local(spec["local"], arguments)))]}
        except Exception as e:  # noqa: BLE001 - surfaced to the model, never fatal
            return {"content": [text_content(f"{type(e).__name__}: {e}")], "isError": True}

    try:
        result = client.call(spec["command"], arguments)
    except TrenchBroomError as e:
        return {"content": [text_content(f"TrenchBroom: {e}")], "isError": True}
    except Exception as e:  # noqa: BLE001 - surfaced to the model, never fatal
        return {"content": [text_content(f"{type(e).__name__}: {e}")], "isError": True}

    # Looking through the material list is the moment a stale catalogue matters, so the
    # cheap check rides along with it rather than needing a separate call.
    if name == "query_materials" and isinstance(result, dict):
        result["catalog"] = catalog_status_brief()
        described = {}
        try:
            names = [m.get("name", "") for m in result.get("materials", [])]
            if names:
                for entry in run_catalog(["describe", *names]).get("textures", []):
                    described[entry["name"].lower()] = entry
                    described[entry["name"].rsplit("/", 1)[-1].lower()] = entry
        except Exception:  # noqa: BLE001 - annotation is a bonus, not a requirement
            pass
        for material in result.get("materials", []):
            entry = described.get(material.get("name", "").lower())
            if entry:
                material["described"] = {
                    "surface": entry.get("surface"),
                    "appearance": entry.get("appearance"),
                    "tiles": entry.get("tiles"),
                    "use": entry.get("use"),
                }

    if name == "view_screenshot" and isinstance(result, dict) and result.get("path"):
        try:
            data = Path(result["path"]).read_bytes()
        except OSError as e:
            return {
                "content": [text_content(f"Rendered, but the image could not be read: {e}")],
                "isError": True,
            }
        return {
            "content": [
                {
                    "type": "image",
                    "data": base64.b64encode(data).decode("ascii"),
                    "mimeType": "image/png",
                },
                text_content(dump({k: v for k, v in result.items() if k != "path"})),
            ]
        }

    return {"content": [text_content(dump(result))]}


def handle(client: TrenchBroomClient, message: dict) -> dict | None:
    method = message.get("method")
    request_id = message.get("id")

    if method == "initialize":
        requested = (message.get("params") or {}).get("protocolVersion")
        version = requested if requested in SUPPORTED_PROTOCOLS else SUPPORTED_PROTOCOLS[0]
        return {
            "jsonrpc": "2.0",
            "id": request_id,
            "result": {
                "protocolVersion": version,
                "capabilities": {"tools": {}},
                "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                "instructions": (
                    "Drives a running TrenchBroom instance. All positions are [x, y, z] "
                    "in world units, Quake convention, +z up. Start with map_status. "
                    "Prefer query_nodes, pick_ray and pick_grid over screenshots when you "
                    "need facts rather than a look. Look in prefab_list before building props out of "
                    "brushes by hand, and use build_room's 'footprint', build_wall, build_arch, "
                    "build_vault and build_roof rather than assembling curves and peaks out of "
                    "boxes. Curved and angled shapes land on fractional coordinates; select them "
                    "and call edit_vertices with action 'snap' to put them back on the grid. "
                    "Group multi-step edits into tb_batch so they undo as one step and roll back "
                    "cleanly on failure."
                ),
            },
        }

    if method == "notifications/initialized":
        return None

    if method == "ping":
        return {"jsonrpc": "2.0", "id": request_id, "result": {}}

    if method == "tools/list":
        return {
            "jsonrpc": "2.0",
            "id": request_id,
            "result": {
                "tools": [
                    {
                        "name": t["name"],
                        "description": t["description"],
                        "inputSchema": t["inputSchema"],
                    }
                    for t in TOOLS
                ]
            },
        }

    if method == "tools/call":
        params = message.get("params") or {}
        result = call_tool(client, params.get("name", ""), params.get("arguments") or {})
        return {"jsonrpc": "2.0", "id": request_id, "result": result}

    if request_id is None:
        return None

    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "error": {"code": -32601, "message": f"Method not found: {method}"},
    }


def serve(client: TrenchBroomClient) -> None:
    stdout = sys.stdout
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            continue

        try:
            response = handle(client, message)
        except Exception as e:  # noqa: BLE001 - a bug here must not kill the session
            response = {
                "jsonrpc": "2.0",
                "id": message.get("id"),
                "error": {"code": -32603, "message": f"{type(e).__name__}: {e}"},
            }

        if response is not None:
            stdout.write(json.dumps(response) + "\n")
            stdout.flush()


def selftest(client: TrenchBroomClient) -> int:
    port = client.resolve_port()
    print(f"Connecting to {client._host}:{port} ...")
    try:
        status = client.call("map.status", {})
    except TrenchBroomError as e:
        print(f"FAILED: {e}")
        return 1

    commands = (client.hello or {}).get("commands", [])
    print(f"Connected. TrenchBroom exposes {len(commands)} commands.")
    print(f"Map:       {status.get('filename')} ({status.get('map_format')})")
    print(f"Game:      {status.get('game')}")
    print(f"Counts:    {dump(status.get('counts'))}")

    exposed = {c["name"] for c in commands}
    missing = sorted({t["command"] for t in TOOLS} - exposed)
    if missing:
        print(f"WARNING: this bridge exposes commands TrenchBroom does not have: {missing}")
        return 1

    print(f"All {len(TOOLS)} MCP tools map to commands this TrenchBroom supports.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=None)
    parser.add_argument(
        "--selftest",
        action="store_true",
        help="Check that TrenchBroom is reachable and the tool list matches, then exit.",
    )
    args = parser.parse_args()

    client = TrenchBroomClient(args.host, args.port)

    if args.selftest:
        return selftest(client)

    serve(client)
    return 0


if __name__ == "__main__":
    sys.exit(main())
