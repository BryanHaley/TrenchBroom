#!/usr/bin/env python3
"""Turn a prefab-library .rmf (such as the Rimpository) into a prefab library the MCP
server can place.

    extract_prefabs.py rimpository_rmf.rmf -o ~/.trenchbroom/prefabs/rimpository \
        --collection rimpository --curation curation/rimpository.json

Each prefab becomes a Valve-220 map snippet plus an entry in `index.json` carrying its
category, size, behaviour, materials and description. Geometry is written in the source
file's own world coordinates and the placement command translates it, so TrenchBroom's
parser and transform code does the work rather than this script rewriting plane points.

Segmentation comes from the editor data, not from guesswork: the visgroup a prefab's
solids belong to gives the category, and objects are grouped into one prefab when their
bounds nearly touch. Names and descriptions are derived from what the geometry actually
contains - entity behaviour, breakable material, and the texture families in use - and
can be overridden per prefab by a curation file.
"""

from __future__ import annotations

import argparse
import collections
import hashlib
import json
import os
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rmf_reader  # noqa: E402
from rmf_reader import SKIP_TEXTURES  # noqa: E402

# Visgroups that hold the showroom's own furniture rather than prefabs worth placing.
NON_PREFAB_VISGROUPS = {"Lettering", "Comments", "! CREDITS"}

# Entities that only annotate the library; their text is harvested as notes instead.
ANNOTATION_CLASSNAMES = {"COMMENT", "info_null"}

# func_breakable material indices, as the Half-Life FGD defines them.
BREAKABLE_MATERIALS = {
    "0": "glass", "1": "wood", "2": "metal", "3": "flesh", "4": "cinder block",
    "5": "ceiling tile", "6": "computer", "7": "unbreakable glass", "8": "rock",
    "9": "none",
}

# Texture family -> what the thing is. Half-Life texture names are descriptive, and the
# dominant family across a prefab's faces is a good signal of what it depicts.
TEXTURE_FAMILIES: list[tuple[str, str, tuple[str, ...]]] = [
    (r"^(X|B)?CRATE|^C3A1_CRATE", "crate", ("crate", "container", "storage")),
    (r"^CARDBOX", "cardboard box", ("box", "container", "clutter")),
    (r"^FREEZER_BX", "food carton", ("box", "kitchen", "clutter")),
    (r"^(NW)?BARREL", "barrel", ("barrel", "container", "industrial")),
    (r"^OUT_DMP", "dumpster", ("dumpster", "container", "exterior")),
    (r"^AMMO\d", "ammo box", ("ammo", "military", "container")),
    (r"^XCRATE10", "ammo crate", ("ammo", "military", "crate", "container")),
    (r"^OUT_SNBAG", "sandbag wall", ("sandbags", "military", "cover")),
    (r"^BRDLY_", "Bradley APC", ("vehicle", "military", "apc")),
    (r"^TANK(TOP|SIDE|TUR|TRAK)", "tank", ("vehicle", "military", "tank")),
    (r"^TRK2?_", "truck", ("vehicle", "truck")),
    (r"^ROCKET", "rocket", ("rocket", "vehicle", "large")),
    (r"^NGIN_", "locomotive", ("train", "vehicle")),
    (r"^FLATBED_", "flatbed rail car", ("train", "vehicle")),
    (r"^SUBWAY_", "subway car", ("train", "vehicle")),
    (r"^(TRAIN\d|TRK_TREAD|TRAIN_UND)", "rail car", ("train", "vehicle")),
    (r"^OUT_RK", "desert rock", ("rock", "terrain", "exterior", "desert")),
    (r"^TNNL_RCK", "cave rock", ("rock", "terrain", "cave", "underground")),
    (r"^OUT_SND", "sand dune", ("terrain", "exterior", "desert")),
    (r"^OUT_WALL|^OUT_ROOF|^CRETE\d", "building shell", ("building", "exterior")),
    (r"^FIFTSFILE", "filing cabinet", ("cabinet", "office", "furniture")),
    (r"^(GENLOCKER|C1A1_LOCKER)", "locker", ("locker", "furniture", "storage")),
    (r"^MEDKIT", "health charger", ("health", "pickup", "interactive")),
    (r"^RECHARGE", "HEV charger", ("armour", "pickup", "interactive")),
    (r"^DUCT_", "air duct", ("duct", "vent", "industrial")),
    (r"^CLOCK", "clock", ("clock", "office", "detail")),
    (r"^(POSTER|PICTURE)", "poster", ("poster", "decal", "detail")),
    (r"^SIGN\d", "sign", ("sign", "detail")),
    (r"^FIFTIES_CCH", "couch", ("couch", "seating", "furniture")),
    (r"^(FIFTIES_DSK|PFAB_DSKDRWR|FIFTIES_TBL|TABLE)", "desk", ("desk", "office", "furniture")),
    (r"^PFAB_BKS", "bookshelf", ("books", "shelf", "furniture")),
    (r"^PFAB_TRSH", "trash can", ("trash", "clutter", "detail")),
    (r"^(LAB1_COMP|LAB1_CMP|FIFTIES_CMP|FIFTIES_MON|DRKMTL_SCRN)", "computer bank",
     ("computer", "console", "lab")),
    (r"^(C1A0B_DR|C1A1_DR|LAB1_DOOR|FIFTIES_DR\d|C1A0DR)", "door", ("door",)),
    (r"^ELEV\d", "elevator", ("elevator", "door")),
    (r"^(SILO|C3A2A_PIPE|C3A2A_TNK)", "pipework", ("pipe", "industrial")),
    (r"^C1A4_(DOME|POW|FAN|SILO)", "industrial machine", ("machine", "industrial")),
    (r"^\{FENCE", "chain fence", ("fence", "exterior")),
    (r"^CRETECRUMBLE", "breakable concrete", ("breakable", "concrete")),
    (r"^GLASS", "glass panel", ("glass", "window")),
    (r"^\{GRASS|^OUT_CAC|^PREFAB_POT", "plant", ("plant", "foliage", "detail")),
    (r"^H_SIDE", "howitzer", ("turret", "military", "weapon", "artillery")),
    (r"^C2A5_GUN", "gun turret", ("turret", "military", "weapon")),
    (r"^LAB\d|^C1A0_LAB", "lab fitting", ("lab", "science")),
    (r"^FIFTIES_", "fifties fitting", ("retro", "fitting")),
    (r"^GENERIC", "machinery", ("machine", "industrial")),
]

# Entity behaviour -> a phrase for the description, and tags.
BEHAVIOUR = [
    ("func_breakable", "breaks when shot", ("breakable",)),
    ("func_pushable", "can be pushed by the player", ("pushable",)),
    ("func_door_rotating", "swings open, and can be pre-rotated with its 'distance' key",
     ("rotating", "door")),
    ("momentary_door", "opens while the player holds +USE", ("door", "momentary")),
    ("func_door", "slides open", ("door",)),
    ("func_tracktrain", "rides a path of path_track entities", ("train", "moving")),
    ("func_train", "rides a path of path_corner entities", ("train", "moving")),
    ("func_rotating", "spins continuously", ("rotating", "moving")),
    ("func_plat", "raises and lowers", ("platform", "moving")),
    ("func_tank", "is a player-controllable gun", ("turret", "interactive")),
    ("func_tankmortar", "is a player-controllable mortar", ("turret", "interactive")),
    ("func_button", "is a pressable button", ("button", "interactive")),
    ("func_rot_button", "is a turnable knob or lever", ("button", "interactive")),
    ("func_recharge", "recharges the player's suit", ("pickup", "interactive")),
    ("func_healthcharger", "restores the player's health", ("pickup", "interactive")),
    ("func_water", "is swimmable water", ("water",)),
    ("func_illusionary", "is non-solid decoration", ("illusionary", "detail")),
    ("func_wall_toggle", "can be switched on and off", ("toggle",)),
    ("env_explosion", "explodes", ("explosive",)),
    ("env_shooter", "throws gibs", ("gibs",)),
    ("env_beam", "draws an electric beam", ("beam", "effect")),
    ("env_spark", "throws sparks", ("sparks", "effect")),
    ("env_sprite", "includes a glow sprite", ("sprite", "effect")),
    ("ambient_generic", "plays a looping sound", ("sound",)),
    ("light", "carries its own light entity", ("light",)),
    ("light_spot", "carries its own spotlight", ("light",)),
    ("monster_furniture", "includes a decorative model", ("model",)),
]

SIZE_WORDS = [(24, "tiny"), (64, "small"), (160, "medium"), (400, "large"), (10 ** 9, "huge")]

# Adjectives that come from what the prefab does, strongest signal first. Only the first
# match is used, so a pushable breakable reads as "pushable" rather than both.
BEHAVIOUR_ADJECTIVES = [
    ("func_pushable", "pushable"),
    ("func_tracktrain", "rideable"),
    ("func_train", "rideable"),
    ("func_tank", "manned"),
    ("func_tankmortar", "manned"),
    ("func_plat", "rising"),
    ("func_door_rotating", "swinging"),
    ("momentary_door", "held-open"),
    ("func_door", "sliding"),
    ("func_rotating", "spinning"),
    ("func_breakable", "breakable"),
    ("func_recharge", "working"),
    ("func_healthcharger", "working"),
    ("func_button", "operable"),
    ("func_rot_button", "operable"),
    ("func_illusionary", "non-solid"),
]

MATERIAL_ADJECTIVES = {
    "wood": "wooden", "metal": "metal", "glass": "glass", "flesh": "fleshy",
    "cinder block": "concrete", "ceiling tile": "ceiling-tile", "computer": "computer",
    "rock": "stone",
}

# What each section of the library is for. This is the "where would I use this" half of a
# prefab's description, and the section a prefab was filed under is the one thing about
# its purpose that the source library states outright.
CATEGORY_USAGE = {
    "Common Area": "Dressing for corridors, lobbies, break rooms and other shared spaces.",
    "Computers": "Consoles and monitor banks for control rooms, labs and security posts.",
    "Crates & Containers": "Cover, clutter and supply caches for warehouses, storage bays "
                           "and loading docks.",
    "Doors": "A ready-made doorway; cut a matching hole in your wall and drop it in.",
    "Exterior": "Outdoor set dressing - terrain, cliffs and building shells for open areas.",
    "Furniture": "Room dressing for offices, quarters and waiting areas.",
    "Industrial": "Machine rooms, plant floors, pipe runs and utility spaces.",
    "Interactive": "Something the player operates: buttons, chargers, controls and levers.",
    "Kitchen": "Canteens, mess halls, break rooms and food storage.",
    "Labratory": "Research areas, medical bays and clean rooms.",
    "Lighting": "A light fitting; most carry their own light entity, so they work as dropped.",
    "Military": "Bases, checkpoints, armouries and combat set pieces.",
    "Office": "Admin areas, cubicles and reception spaces.",
    "Plants": "Greenery for interiors and courtyards.",
    "Shelves": "Storage walls for stockrooms, offices and utility spaces.",
    "Train Tracks": "Rail sections for tunnels, yards and transit maps.",
    "Vehicles": "Parked or moving vehicles for streets, yards, hangars and rail lines.",
    "Vents": "Ductwork and vent runs for crawlspaces and maintenance routes.",
}


def slugify(text: str) -> str:
    return re.sub(r"-+", "-", re.sub(r"[^a-z0-9]+", "-", text.lower())).strip("-")


def majority_visgroup(node: dict) -> int:
    """The visgroup most of a prefab's solids belong to.

    Taking the first non-zero id instead gets mixed groups wrong: a truck parked in the
    crate aisle would be filed under crates.
    """
    votes: collections.Counter = collections.Counter()
    for nd in rmf_reader.walk(node):
        if nd.get("visgroup"):
            weight = len(nd.get("faces", [])) or 1
            votes[nd["visgroup"]] += weight
    return votes.most_common(1)[0][0] if votes else 0


def collect(node: dict):
    textures: collections.Counter = collections.Counter()
    entities: collections.Counter = collections.Counter()
    materials: set[str] = set()
    models: set[str] = set()
    brushes = 0

    for nd in rmf_reader.walk(node):
        if nd["type"] == "CMapSolid":
            brushes += 1
            for face in nd["faces"]:
                name = face["texture"].upper().lstrip("+-0123456789~{")
                if face["texture"].upper() not in SKIP_TEXTURES and name:
                    textures[face["texture"].upper()] += 1
        elif nd["type"] == "CMapEntity":
            entities[nd["classname"]] += 1
            props = nd["props"]
            if nd["classname"] == "func_breakable" and props.get("material") in BREAKABLE_MATERIALS:
                materials.add(BREAKABLE_MATERIALS[props["material"]])
            for key in ("model", "shootmodel"):
                value = props.get(key, "")
                if value and not value.startswith("*"):
                    models.add(value)
    return textures, entities, materials, models, brushes


def family_of(textures: collections.Counter) -> tuple[str, tuple[str, ...]]:
    """The noun and tags for the texture family with the most faces in this prefab."""
    scores: collections.Counter = collections.Counter()
    tags_for: dict[str, tuple[str, ...]] = {}
    for texture, count in textures.items():
        bare = texture.lstrip("+-0123456789~{")
        for pattern, noun, tags in TEXTURE_FAMILIES:
            if re.search(pattern, bare):
                scores[noun] += count
                tags_for[noun] = tags
                break
    if not scores:
        return "", ()
    noun = scores.most_common(1)[0][0]
    return noun, tags_for[noun]


def size_word(size) -> str:
    longest = max(size)
    for limit, word in SIZE_WORDS:
        if longest < limit:
            return word
    return "huge"


def describe(prefab: dict) -> tuple[str, str, list[str]]:
    """Derives a name, a description and tags from what the prefab actually contains.

    The source library names nothing, so nothing here is invented: the adjectives come
    from entity classnames and break materials, the noun from the dominant texture family,
    and the usage line from the section the prefab was filed under.
    """
    textures = prefab["_textures"]
    entities = prefab["_entities"]
    materials = prefab["materials"]
    models = prefab["models"]
    size = prefab["size"]

    noun, family_tags = family_of(textures)
    tags = set(family_tags)
    tags.add(slugify(prefab["category"]))
    tags.add(size_word(size))

    phrases = []
    for classname, phrase, behaviour_tags in BEHAVIOUR:
        if entities.get(classname):
            phrases.append(phrase)
            tags.update(behaviour_tags)
    if not entities:
        tags.add("static")

    adjectives = []
    for material in sorted(materials):
        if material in MATERIAL_ADJECTIVES:
            adjectives.append(MATERIAL_ADJECTIVES[material])
            tags.add(slugify(material))
    for classname, adjective in BEHAVIOUR_ADJECTIVES:
        if entities.get(classname):
            adjectives.append(adjective)
            break

    if not noun:
        category = prefab["category"].rstrip("s").lower().replace("labratory", "laboratory")
        noun = f"{category} piece"

    # A prefab made of many identical entities is a stack or run of the thing, not one of
    # them, and saying so is the difference between placing one crate and placing nine.
    repeated = max(entities.values()) if entities else 0
    if repeated >= 4 and noun not in ("rock formation", "building shell"):
        noun = f"{noun} stack" if ("crate" in noun or "box" in noun) else f"{noun} assembly"
        tags.add("assembly")

    # Drop adjectives the noun already says, so a breakable "breakable concrete" panel
    # does not come out as "breakable breakable concrete".
    noun_words = set(noun.split())
    adjectives = [a for a in dict.fromkeys(adjectives) if a not in noun_words]
    name = " ".join(adjectives + [noun]).strip()

    sentences = [
        f"{name[0].upper() + name[1:]}, {size[0]}x{size[1]}x{size[2]} units, from the "
        f"{prefab['category']} section."
    ]
    if CATEGORY_USAGE.get(prefab["category"]):
        sentences.append(CATEGORY_USAGE[prefab["category"]])
    if materials:
        sentences.append("Breaks into " + " and ".join(sorted(materials)) + ".")
    if phrases:
        sentences.append("It " + ", ".join(phrases[:3]) + ".")
    if models:
        sentences.append("Uses " + ", ".join(sorted(models)) + ".")
    sentences.append(
        f"{prefab['brush_count']} brushes"
        + (f", {prefab['entity_count']} entities." if prefab["entity_count"] else ".")
    )
    if prefab["notes"]:
        # Notes are matched to prefabs by proximity in the source map, so they are
        # reported as what they are - a note found next to this thing - rather than as
        # something the author wrote about it.
        sentences.append(
            "Note found beside this prefab in the source library: "
            + " ".join(prefab["notes"])
        )

    return name, " ".join(sentences), sorted(tags)


def escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def format_vec(v) -> str:
    return " ".join(f"{x:g}" for x in v)


def face_to_map(face: dict) -> str:
    points = " ".join(f"( {format_vec(p)} )" for p in face["plane"])
    return (
        f"{points} {face['texture']} "
        f"[ {format_vec(face['u_axis'])} {face['u_shift']:g} ] "
        f"[ {format_vec(face['v_axis'])} {face['v_shift']:g} ] "
        f"{face['rotation']:g} {face['u_scale']:g} {face['v_scale']:g}"
    )


def solid_to_map(node: dict, out: list[str]) -> None:
    out.append("{")
    for face in node["faces"]:
        out.append(face_to_map(face))
    out.append("}")


def entity_to_map(node: dict, out: list[str]) -> None:
    out.append("{")
    out.append(f'"classname" "{escape(node["classname"])}"')
    for key, value in node["props"].items():
        if key not in ("classname", "origin"):
            out.append(f'"{escape(key)}" "{escape(value)}"')
    solids = [nd for nd in rmf_reader.walk(node) if nd["type"] == "CMapSolid"]
    if solids:
        for solid in solids:
            solid_to_map(solid, out)
    else:
        # Point entities keep their position in a key; brush entities get theirs from an
        # ORIGIN-textured brush, which is already part of the geometry above.
        out.append(f'"origin" "{format_vec(node["origin"])}"')
    out.append("}")


def prefab_to_map(members: list[dict]) -> str:
    """Valve-220 map text: loose brushes in a worldspawn, everything else after it.

    TrenchBroom's paste unwraps worldspawn and merges its brushes into the target map,
    which is exactly what a prefab's world geometry should do.
    """
    world_solids: list[dict] = []
    entities: list[dict] = []
    for member in members:
        for nd in [member] if member["type"] != "CMapGroup" else member["children"]:
            stack = [nd]
            while stack:
                cur = stack.pop()
                if cur["type"] == "CMapSolid":
                    world_solids.append(cur)
                elif cur["type"] == "CMapEntity":
                    entities.append(cur)
                else:
                    stack.extend(cur.get("children", []))

    out: list[str] = []
    if world_solids:
        out.append("{")
        out.append('"classname" "worldspawn"')
        for solid in world_solids:
            solid_to_map(solid, out)
        out.append("}")
    for entity in entities:
        entity_to_map(entity, out)
    return "\n".join(out) + "\n"


def cluster(items: list[dict], gap: float) -> list[list[dict]]:
    """Groups objects whose bounds come within `gap` units of each other."""
    n = len(items)
    parent = list(range(n))

    def find(x: int) -> int:
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for i in range(n):
        bi = items[i]["bounds"]
        for j in range(i + 1, n):
            bj = items[j]["bounds"]
            if all(bi[0][k] - gap <= bj[1][k] and bj[0][k] - gap <= bi[1][k] for k in range(3)):
                a, b = find(i), find(j)
                if a != b:
                    parent[a] = b

    groups: dict[int, list[dict]] = collections.defaultdict(list)
    for i in range(n):
        groups[find(i)].append(items[i])
    return list(groups.values())


def stable_key(prefab: dict) -> str:
    """An id that survives re-extraction: content, not position or ordering."""
    signature = "|".join([
        prefab["category"],
        "x".join(str(v) for v in prefab["size"]),
        ",".join(sorted(prefab["_entities"])),
        ",".join(t for t, _ in prefab["_textures"].most_common(6)),
        # Without the models, three identically sized potted plants share one key and a
        # curated name meant for one of them would land on all three.
        ",".join(prefab["models"]),
    ])
    return hashlib.sha1(signature.encode()).hexdigest()[:8]


def extract(rmf_path: str, gap: float) -> tuple[list[dict], list[str]]:
    visgroups, world = rmf_reader.load(rmf_path)
    warnings: list[str] = []

    annotations: list[tuple[tuple, str]] = []
    items: list[dict] = []

    for child in world["children"]:
        bounds = rmf_reader.bounds(child)
        if bounds is None:
            continue

        category = visgroups.get(majority_visgroup(child), "Uncategorised")
        if category in NON_PREFAB_VISGROUPS:
            continue

        entity_nodes = [nd for nd in rmf_reader.walk(child) if nd["type"] == "CMapEntity"]
        if entity_nodes and all(nd["classname"] in ANNOTATION_CLASSNAMES for nd in entity_nodes):
            # The author's usage notes; attached below to whatever they sit next to.
            for nd in entity_nodes:
                for key, value in nd["props"].items():
                    if not key.startswith("_"):
                        text = f"{key} {value}".strip()
                        if len(text) > 8:
                            annotations.append((nd["origin"], text))
            continue

        items.append({"category": category, "bounds": bounds, "node": child})

    prefabs = []
    for members in cluster(items, gap):
        lo = tuple(min(m["bounds"][0][i] for m in members) for i in range(3))
        hi = tuple(max(m["bounds"][1][i] for m in members) for i in range(3))
        categories = collections.Counter(m["category"] for m in members)

        textures: collections.Counter = collections.Counter()
        entities: collections.Counter = collections.Counter()
        materials: set[str] = set()
        models: set[str] = set()
        brushes = 0
        for m in members:
            t, e, mat, mod, b = collect(m["node"])
            textures += t
            entities += e
            materials |= mat
            models |= mod
            brushes += b

        prefab = {
            "category": categories.most_common(1)[0][0],
            "bounds": {"min": [round(v, 3) for v in lo], "max": [round(v, 3) for v in hi]},
            "size": [round(hi[i] - lo[i]) for i in range(3)],
            "brush_count": brushes,
            "entity_count": sum(entities.values()),
            "entities": dict(entities.most_common()),
            "materials": sorted(materials),
            "models": sorted(models),
            "textures": [t for t, _ in textures.most_common(8)],
            "notes": [],
            "_textures": textures,
            "_entities": entities,
            "_members": [m["node"] for m in members],
        }
        prefabs.append(prefab)

    # Attach each annotation to the nearest prefab it plausibly belongs to.
    for origin, text in annotations:
        best, best_distance = None, 512.0
        for prefab in prefabs:
            lo, hi = prefab["bounds"]["min"], prefab["bounds"]["max"]
            closest = [min(max(origin[k], lo[k]), hi[k]) for k in range(3)]
            distance = sum((closest[k] - origin[k]) ** 2 for k in range(3)) ** 0.5
            if distance < best_distance:
                best, best_distance = prefab, distance
        if best is not None and text not in best["notes"]:
            best["notes"].append(text if text.endswith((".", "!", "?")) else text + ".")
        else:
            warnings.append(f"note not attached to any prefab: {text[:60]}")

    prefabs.sort(key=lambda p: (p["category"], -(p["size"][0] * p["size"][1] * p["size"][2])))
    return prefabs, warnings


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("rmf", help="the prefab library .rmf to read")
    parser.add_argument("-o", "--out", required=True, help="directory to write the library to")
    parser.add_argument("--collection", default=None,
                        help="collection name (defaults to the rmf's file name)")
    parser.add_argument("--gap", type=float, default=8.0,
                        help="how close two objects must be to count as one prefab")
    parser.add_argument("--curation", default=None,
                        help="JSON file of per-prefab name/description/tag overrides")
    parser.add_argument("--credit", default=None, help="attribution line for the collection")
    parser.add_argument("--license", default=None, help="licence of the source library")
    parser.add_argument("--write-curation-stub", action="store_true",
                        help="also write a curation file pre-filled with derived values")
    args = parser.parse_args()

    collection = args.collection or Path(args.rmf).stem
    prefabs, warnings = extract(args.rmf, args.gap)

    curation = {}
    if args.curation:
        if not os.path.exists(args.curation):
            print(f"curation file {args.curation} does not exist", file=sys.stderr)
            return 1
        curation = {
            k: v for k, v in json.load(open(args.curation)).items() if not k.startswith("_")
        }

    out = Path(args.out).expanduser()
    geometry = out / "geometry"
    if geometry.exists():
        shutil.rmtree(geometry)
    geometry.mkdir(parents=True, exist_ok=True)

    # Two prefabs that match on every measured signal share a curation key, which means a
    # curated name lands on both. That is right for interchangeable terrain tiles and
    # wrong for anything else, so it is reported rather than hidden.
    key_counts: collections.Counter = collections.Counter(stable_key(p) for p in prefabs)

    used: set[str] = set()
    entries = []
    matched_curation: set[str] = set()
    derived_ids_used: set[str] = set()
    for prefab in prefabs:
        key = stable_key(prefab)
        name, description, tags = describe(prefab)

        # Curation can key on the content hash, which survives renames, or on the id the
        # derivation produces, which is what you actually see in index.json and is much
        # easier to author against. The derived id is used for the lookup so that a
        # curated name does not move the entry out from under its own key.
        derived_id = slugify(f"{collection}-{name}")
        if derived_id in derived_ids_used:
            size = prefab["size"]
            derived_id = slugify(f"{collection}-{name}-{size[0]}x{size[1]}x{size[2]}")
        base_derived = derived_id
        suffix = 2
        while derived_id in derived_ids_used:
            derived_id = f"{base_derived}-{suffix}"
            suffix += 1
        derived_ids_used.add(derived_id)

        override = curation.get(key) or curation.get(derived_id) or {}
        matched_curation.update(k for k in (key, derived_id) if k in curation)

        name = override.get("name", name)
        description = override.get("description", description)
        tags = sorted(set(tags) | set(override.get("tags", [])))

        # Ids stay meaningful when a name repeats: the footprint tells two crates apart
        # far better than a counter does.
        prefab_id = slugify(f"{collection}-{name}")
        if prefab_id in used:
            size = prefab["size"]
            prefab_id = slugify(f"{collection}-{name}-{size[0]}x{size[1]}x{size[2]}")
        base = prefab_id
        suffix = 2
        while prefab_id in used:
            prefab_id = f"{base}-{suffix}"
            suffix += 1
        used.add(prefab_id)

        map_text = prefab_to_map(prefab["_members"])
        (geometry / f"{prefab_id}.map").write_text(map_text)

        entries.append({
            "id": prefab_id,
            "key": key,
            "name": name,
            "collection": collection,
            "category": prefab["category"],
            "description": description,
            "tags": tags,
            "size": prefab["size"],
            "bounds": prefab["bounds"],
            "brush_count": prefab["brush_count"],
            "entity_count": prefab["entity_count"],
            "entities": prefab["entities"],
            "materials": prefab["materials"],
            "models": prefab["models"],
            "textures": prefab["textures"],
            "geometry": f"geometry/{prefab_id}.map",
        })

    index = {
        "version": 1,
        "collection": collection,
        "source": os.path.basename(args.rmf),
        "credit": args.credit,
        "license": args.license,
        "map_format": "Valve",
        "prefab_count": len(entries),
        "categories": sorted({e["category"] for e in entries}),
        "prefabs": entries,
    }
    (out / "index.json").write_text(json.dumps(index, indent=1))

    if args.write_curation_stub:
        stub = {
            e["key"]: {"name": e["name"], "description": e["description"], "tags": e["tags"]}
            for e in entries
        }
        stub_path = out / "curation-stub.json"
        stub_path.write_text(json.dumps(stub, indent=1))
        print(f"wrote curation stub {stub_path}")

    # A curation entry whose key matches nothing is a silent no-op, and usually means the
    # key was mistyped or the prefab it described was re-segmented.
    for key in sorted(set(curation) - matched_curation):
        name = curation[key].get("name", "?")
        warnings.append(f"curation key {key} ({name}) matched no prefab")

    for key, count in sorted(key_counts.items()):
        if count > 1:
            names = [e["id"] for e in entries if e["key"] == key]
            warnings.append(
                f"{count} prefabs are identical on every measured signal and share the "
                f"curation key {key}: {', '.join(names)}"
            )

    print(f"{len(entries)} prefabs -> {out}")
    for category in index["categories"]:
        n = sum(1 for e in entries if e["category"] == category)
        print(f"  {n:4d}  {category}")
    for warning in warnings:
        print(f"  warning: {warning}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
