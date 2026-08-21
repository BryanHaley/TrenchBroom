"""Reader for Worldcraft/Hammer/J.A.C.K. RMF 2.2 files.

The `.map` export of a prefab library loses the two things that make it navigable: the
editor's group tree, which says where one prefab ends and the next begins, and the
visgroups, which say what kind of thing it is. Both survive in the `.rmf`, so the prefab
extractor reads that instead.

Only the parts needed to rebuild Valve-220 map text are decoded, but the reader checks
that it consumed the file exactly, which catches a mis-read layout immediately.
"""

from __future__ import annotations

import struct
from typing import Any

SKIP_TEXTURES = {"NULL", "ORIGIN", "SKIP", "HINT", "CLIP", "AAATRIGGER", "BEVEL", "BOUNDINGBOX"}


class _Reader:
    def __init__(self, data: bytes):
        self.d = data
        self.p = 0

    def i32(self) -> int:
        v, = struct.unpack_from("<i", self.d, self.p)
        self.p += 4
        return v

    def f32(self) -> float:
        v, = struct.unpack_from("<f", self.d, self.p)
        self.p += 4
        return v

    def f32s(self, n: int) -> tuple:
        v = struct.unpack_from("<%df" % n, self.d, self.p)
        self.p += 4 * n
        return v

    def raw(self, n: int) -> bytes:
        v = self.d[self.p:self.p + n]
        self.p += n
        return v

    def bstr(self) -> str:
        """A byte-length-prefixed string; the length counts the trailing NUL."""
        n = self.d[self.p]
        self.p += 1
        return self.raw(n).split(b"\0")[0].decode("latin1")

    def nstr(self, n: int) -> str:
        return self.raw(n).split(b"\0")[0].decode("latin1")


def _read_face(r: _Reader) -> dict:
    texture = r.nstr(256)
    r.f32()                                   # unused
    u_axis, u_shift = r.f32s(3), r.f32()
    v_axis, v_shift = r.f32s(3), r.f32()
    rotation, u_scale, v_scale = r.f32(), r.f32(), r.f32()
    r.raw(16)                                 # unused
    vertices = [r.f32s(3) for _ in range(r.i32())]
    plane = [r.f32s(3) for _ in range(3)]
    return {
        "texture": texture,
        "u_axis": u_axis, "u_shift": u_shift,
        "v_axis": v_axis, "v_shift": v_shift,
        "rotation": rotation, "u_scale": u_scale, "v_scale": v_scale,
        "vertices": vertices, "plane": plane,
    }


def _read_object(r: _Reader) -> dict:
    kind = r.bstr()
    node: dict[str, Any] = {"type": kind}

    if kind == "CMapSolid":
        node["visgroup"] = r.i32()
        r.raw(3)                              # editor colour
        r.i32()                               # always zero
        node["faces"] = [_read_face(r) for _ in range(r.i32())]

    elif kind == "CMapGroup":
        node["visgroup"] = r.i32()
        r.raw(3)
        node["children"] = [_read_object(r) for _ in range(r.i32())]

    elif kind == "CMapEntity":
        node["visgroup"] = r.i32()
        r.raw(3)
        node["children"] = [_read_object(r) for _ in range(r.i32())]
        node["classname"] = r.bstr()
        r.i32()
        node["flags"] = r.i32()
        node["props"] = {r.bstr(): r.bstr() for _ in range(r.i32())}
        r.raw(14)
        node["origin"] = r.f32s(3)
        r.i32()

    elif kind == "CMapWorld":
        node["visgroup"] = r.i32()
        r.raw(3)
        node["children"] = [_read_object(r) for _ in range(r.i32())]
        node["classname"] = r.bstr()
        r.i32()
        node["flags"] = r.i32()
        node["props"] = {r.bstr(): r.bstr() for _ in range(r.i32())}
        r.raw(12)
        for _ in range(r.i32()):              # paths
            r.nstr(128)
            r.nstr(128)
            r.i32()
            for _ in range(r.i32()):
                r.f32s(3)
                r.nstr(128)
                r.i32()
                r.raw(4)
                for _ in range(r.i32()):
                    r.bstr()
                    r.bstr()

    else:
        raise ValueError(f"unknown RMF object type {kind!r} at offset {r.p}")

    return node


def load(path: str) -> tuple[dict[int, str], dict]:
    """Returns (visgroup id -> name, world node)."""
    data = open(path, "rb").read()
    version, = struct.unpack_from("<f", data, 0)
    if data[4:7] != b"RMF":
        raise ValueError(f"{path} is not an RMF file")
    if not 2.19 < version < 2.21:
        raise ValueError(f"{path} is RMF {version:.2f}; only 2.2 is supported")

    count, = struct.unpack_from("<i", data, 7)
    visgroups = {}
    for i in range(count):
        o = 11 + i * 140
        vid, = struct.unpack_from("<i", data, o + 132)
        visgroups[vid] = data[o:o + 128].split(b"\0")[0].decode("latin1")

    r = _Reader(data)
    r.p = 11 + count * 140
    world = _read_object(r)

    if r.p != len(data):
        raise ValueError(
            f"{path}: read {r.p} of {len(data)} bytes - the file layout is not what this "
            "reader expects, so the extraction would be wrong"
        )
    return visgroups, world


def walk(node: dict):
    yield node
    for child in node.get("children", []):
        yield from walk(child)


def bounds(node: dict):
    """World-space bounds of a node, from brush vertices and point entity origins."""
    lo = [float("inf")] * 3
    hi = [float("-inf")] * 3
    for nd in walk(node):
        for face in nd.get("faces", []):
            for v in face["vertices"]:
                for k in range(3):
                    lo[k] = min(lo[k], v[k])
                    hi[k] = max(hi[k], v[k])
        if nd["type"] == "CMapEntity" and not nd.get("children"):
            for k in range(3):
                lo[k] = min(lo[k], nd["origin"][k])
                hi[k] = max(hi[k], nd["origin"][k])
    return (tuple(lo), tuple(hi)) if lo[0] <= hi[0] else None
