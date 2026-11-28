#!/usr/bin/env python3
"""Survey the material layers of BF2 mesh files (M3.2, the content census).

Reads every .staticmesh, .bundledmesh and .skinnedmesh in the given content archives the way the
renderer's loaders read them (Geom/MeshTemplate.cpp loadFromStream and the three templates'
readLods/readMaterials), and reports per material: the technique name, the layers it combines,
the vertex texture coordinate set each layer reads, that set's UV range over the material's
vertices, and the size of each layer's texture. Placement counts come from the levels'
StaticObjects.con (Object.create lines), matched to meshes by file name.

A file whose parse does not end exactly at its last byte is reported and left out, so the layout
assumptions are checked on every file.

Usage:
  mesh_materials.py <mod dir> [--json out.json]

<mod dir> is the mod root, such as <game>/mods/bf2: the archives ClientArchives.con mounts are read
for meshes and textures, at their mount points, and Levels/*/server.zip for StaticObjects.con.
"""

import argparse
import collections
import io
import json
import os
import re
import struct
import sys
import zipfile

D3DDECLUSAGE_TEXCOORD = 5
D3DDECLTYPE_FLOAT2 = 1

# StaticMeshStateManager.cpp g_shaderComboFlags and staticMeshDecodeShaderCombo.
COMBO_FLAGS = [0x42, 0x86, 0xA6, 0x8E, 0xAE, 0x196, 0x1B6, 0x19E, 0x1BE, None, 0x2, 0x6, 0xE,
               0x16, 0x1E, None]
FLAG_LAYER = [(0x2, "base"), (0x4, "detail"), (0x8, "dirt"), (0x10, "crack"), (0x40, "nbase"),
              (0x80, "ndetail"), (0x100, "ncrack")]


def static_combo(name):
    """The combo index staticMeshDecodeShaderCombo picks for a lowercased technique name."""
    par = "parallaxdetail" in name
    table = [
        ("basedetaildirtcrackndetailncrack", 8 if par else 7),
        ("basedetaildirtcrack", 14),
        ("basedetailcrackndetailncrack", 6 if par else 5),
        ("basedetailcrack", 13),
        ("basedetaildirtndetail", 4 if par else 3),
        ("basedetaildirt", 12),
        ("basedetailndetail", 2 if par else 1),
        ("basedetail", 11),
        ("basendetail", 0),
        ("base", 10),
    ]
    for key, combo in table:
        if key in name:
            return combo
    return None


class Reader:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def take(self, n):
        if self.pos + n > len(self.data):
            raise ValueError("read past end at %d (+%d of %d)" % (self.pos, n, len(self.data)))
        b = self.data[self.pos:self.pos + n]
        self.pos += n
        return b

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]

    def string(self):
        n = self.u32()
        return self.take(n).decode("latin-1")

    def skip(self, n):
        self.take(n)


def read_bounds(r, head, version):
    if head or version >= 10:
        r.skip(24)
    else:
        r.skip(36)


def parse_mesh(data, kind):
    """Returns the mesh's geometry and its materials, or raises ValueError."""
    r = Reader(data)
    head = r.u32()
    version = r.u32()
    if version < 3:
        raise ValueError("version %d" % version)
    r.skip(13)
    geom_count = r.u32()
    lod_counts = [r.u32() for _ in range(geom_count)]
    attr_count = r.u32()
    attrs = [struct.unpack("<HHBBBB", r.take(8)) for _ in range(attr_count)]
    prim_type = r.u32()
    stride = r.u32()
    vcount = r.u32()
    vertices = r.take(stride * vcount)
    icount = r.u32()
    indices = r.take(2 * icount)
    if kind != "skinned":
        r.skip(4)  # readTrailer

    # readLods
    for g in range(geom_count):
        for _ in range(lod_counts[g]):
            read_bounds(r, head, version)
            if kind == "static":
                nodes = r.u32()
                r.skip(nodes * 64)
            elif kind == "bundled":
                r.u32()
            else:
                palettes = r.u32()
                for _ in range(palettes):
                    n = r.u32()
                    r.skip(68 * n)

    materials = []
    for g in range(geom_count):
        for lod in range(lod_counts[g]):
            mcount = r.u32()
            for _ in range(mcount):
                m = {"geom": g, "lod": lod}
                if kind == "static":
                    m["alpha"] = r.u32()
                    r.string()  # fx name
                elif kind == "bundled":
                    m["alpha"] = r.u32() if version >= 5 else 0
                    r.string()
                else:
                    r.string()
                m["technique"] = r.string().lower()
                maps = [r.string() for _ in range(r.u32())]
                m["maps"] = maps
                m["vstart"] = r.u32()
                m["istart"] = r.u32()
                m["icount"] = r.u32()
                m["vcount"] = r.u32()
                r.skip(8)
                if kind == "static" and version >= 11:
                    r.skip(24)
                materials.append(m)

    if r.pos != len(data):
        raise ValueError("parse ended at %d of %d bytes" % (r.pos, len(data)))

    # The texture coordinate sets in declaration order (Stream 0xFF ends the list).
    uv_offsets = []
    for stream, offset, typ, method, usage, index in attrs:
        if stream == 0xFF:
            break
        if usage == D3DDECLUSAGE_TEXCOORD:
            if typ != D3DDECLTYPE_FLOAT2:
                raise ValueError("texcoord type %d" % typ)
            uv_offsets.append(offset)

    return {
        "version": version, "prim": prim_type, "stride": stride, "vcount": vcount,
        "vertices": vertices, "indices": indices, "uv_offsets": uv_offsets,
        "materials": materials,
    }


def uv_range(mesh, material, uv_set):
    """Min and max of one texture coordinate set over the vertices the material's indices use."""
    if uv_set is None or uv_set >= len(mesh["uv_offsets"]):
        return None
    offset = mesh["uv_offsets"][uv_set]
    stride = mesh["stride"]
    verts = mesh["vertices"]
    idx = mesh["indices"]
    seen = set()
    umin = vmin = float("inf")
    umax = vmax = float("-inf")
    start = material["istart"]
    for i in range(material["icount"]):
        vi = (material["vstart"] + struct.unpack_from("<H", idx, 2 * (start + i))[0]) & 0xFFFF
        if vi in seen:
            continue
        seen.add(vi)
        u, v = struct.unpack_from("<ff", verts, vi * stride + offset)
        umin = min(umin, u); umax = max(umax, u)
        vmin = min(vmin, v); vmax = max(vmax, v)
    if not seen:
        return None
    return (umin, umax, vmin, vmax)


def same_uv(mesh, material, a, b):
    """True when two texture coordinate sets hold the same values on every vertex the material uses."""
    offs = mesh["uv_offsets"]
    if a is None or b is None or a >= len(offs) or b >= len(offs):
        return None
    stride = mesh["stride"]
    verts = mesh["vertices"]
    idx = mesh["indices"]
    start = material["istart"]
    for i in range(material["icount"]):
        vi = (material["vstart"] + struct.unpack_from("<H", idx, 2 * (start + i))[0]) & 0xFFFF
        pa = struct.unpack_from("<ff", verts, vi * stride + offs[a])
        pb = struct.unpack_from("<ff", verts, vi * stride + offs[b])
        if abs(pa[0] - pb[0]) > 1e-4 or abs(pa[1] - pb[1]) > 1e-4:
            return False
    return True


def static_layers(mesh, template_flags):
    """Layer -> texture coordinate set, as StaticMeshTemplate::finalizeMaterials assigns them.

    Set 0 is the base stream. The extra streams are allocated over the whole template in flag
    order: detail, dirt, crack; the last set is the lightmap's.
    """
    sets = {"base": 0}
    nxt = 1
    for bit, layer in ((0x4, "detail"), (0x8, "dirt"), (0x10, "crack")):
        if template_flags & bit:
            sets[layer] = nxt
            nxt += 1
    # Normal maps read the same coordinates as their colour layer.
    sets["nbase"] = 0
    if "detail" in sets:
        sets["ndetail"] = sets["detail"]
    if "crack" in sets:
        sets["ncrack"] = sets["crack"]
    return sets


def bake_texels(layers):
    """Texels per axis a single texture over the dirt (or crack) UV set would need to hold every
    layer at its authored density: for each layer, its UV extent times its texture size, scaled
    into the dirt set by the ratio of the extents. None when a size or range is unknown."""
    target = next((l for l in layers if l["layer"] == "dirt"), None) or \
        next((l for l in layers if l["layer"] == "crack"), None)
    if not target or not target["uv"]:
        return None
    need = 0
    for l in layers:
        if l["layer"] in ("ndetail", "ncrack", "nbase") or not l["uv"] or not isinstance(l["size"], tuple):
            continue
        ext = max(l["uv"][1] - l["uv"][0], l["uv"][3] - l["uv"][2])
        need = max(need, ext * max(l["size"]))
    return int(need) if need else None


def dds_size(data):
    if len(data) < 20 or data[:4] != b"DDS ":
        return None
    height, width = struct.unpack_from("<II", data, 12)
    return (width, height)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("mod_dir")
    ap.add_argument("--json", help="write every material record to this file")
    args = ap.parse_args()

    # The client archives at their mount points (ClientArchives.con), in mount order.
    archives = []
    with open(os.path.join(args.mod_dir, "ClientArchives.con"), encoding="latin-1") as f:
        for line in f:
            m = re.match(r"\s*fileManager\.mountArchive\s+(\S+)\s+(\S+)", line, re.I)
            if m:
                archives.append((zipfile.ZipFile(os.path.join(args.mod_dir, m.group(1))),
                                 m.group(2).strip("/\\").lower() + "/"))

    # Case-insensitive index of every mounted entry; the first mount of a path wins.
    entries = {}
    for z, mount in archives:
        for info in z.infolist():
            key = mount + info.filename.lower().replace("\\", "/")
            entries.setdefault(key, (z, info.filename))

    # Placements from the levels' StaticObjects.con.
    placements = collections.Counter()
    levels_with = collections.defaultdict(set)
    levels_dir = os.path.join(args.mod_dir, "Levels")
    for level in sorted(os.listdir(levels_dir)):
        path = os.path.join(levels_dir, level, "server.zip")
        if not os.path.isfile(path):
            continue
        with zipfile.ZipFile(path) as z:
            for info in z.infolist():
                if info.filename.lower().endswith("staticobjects.con"):
                    text = z.read(info.filename).decode("latin-1")
                    for m in re.finditer(r"^\s*Object\.create\s+(\S+)", text, re.M | re.I):
                        placements[m.group(1).lower()] += 1
                        levels_with[m.group(1).lower()].add(level)

    texture_sizes = {}

    def texture(mesh_dir, name):
        """Resolve a map name as the state managers do and return its DDS size."""
        n = name.replace("\\", "/").replace("@@ABSOLUTE@@", "")
        if "specularlut" in n.lower():
            return "lut"
        if "/" in n:
            key = n.lower()
        else:
            key = (mesh_dir + "textures/" + n).lower()
        if key in texture_sizes:
            return texture_sizes[key]
        hit = entries.get(key)
        size = None
        if hit:
            z, real = hit
            with z.open(real) as f:
                size = dds_size(f.read(32))
        texture_sizes[key] = size
        return size

    records = []
    failures = []
    for key in sorted(entries):
        kind = None
        for ext, k in ((".staticmesh", "static"), (".bundledmesh", "bundled"),
                       (".skinnedmesh", "skinned")):
            if key.endswith(ext):
                kind = k
        if not kind:
            continue
        z, real = entries[key]
        data = z.read(real)
        try:
            mesh = parse_mesh(data, kind)
        except (ValueError, struct.error) as e:
            failures.append((real, str(e)))
            continue
        # m_path is the directory above Meshes/.
        base_dir = key.rsplit("/", 1)[0] + "/"
        if base_dir.endswith("meshes/"):
            base_dir = base_dir[:-len("meshes/")]
        template = key.rsplit("/", 1)[1].rsplit(".", 1)[0]

        template_flags = 0
        if kind == "static":
            for m in mesh["materials"]:
                c = static_combo(m["technique"])
                if c is not None and COMBO_FLAGS[c]:
                    template_flags |= COMBO_FLAGS[c]
            sets = static_layers(mesh, template_flags)

        for m in mesh["materials"]:
            rec = {"file": real, "kind": kind, "template": template, "geom": m["geom"],
                   "lod": m["lod"], "technique": m["technique"], "alpha": m["alpha"] if "alpha" in m else 0,
                   "placements": placements.get(template, 0),
                   "levels": len(levels_with.get(template, ())),
                   "uv_sets": len(mesh["uv_offsets"]), "layers": []}
            maps = [x for x in m["maps"] if "specularlut" not in x.lower()]
            if kind == "static":
                combo = static_combo(m["technique"])
                rec["combo"] = combo
                flags = COMBO_FLAGS[combo] if combo is not None else None
                layer_names = [l for bit, l in FLAG_LAYER if flags and flags & bit]
                rec["parallax"] = bool(flags and flags & 0x20)
                for i, name in enumerate(maps):
                    layer = layer_names[i] if i < len(layer_names) else "extra%d" % i
                    s = sets.get(layer)
                    rng = uv_range(mesh, m, s)
                    rec["layers"].append({"layer": layer, "map": name, "uv_set": s, "uv": rng,
                                          "size": texture(base_dir, name)})
                if "dirt" in layer_names or "crack" in layer_names:
                    rec["dirt_same_as_base"] = same_uv(mesh, m, 0, sets.get("dirt"))
                    rec["crack_same_as_base"] = same_uv(mesh, m, 0, sets.get("crack"))
                    rec["crack_same_as_dirt"] = same_uv(mesh, m, sets.get("dirt"), sets.get("crack"))
                    last = len(mesh["uv_offsets"]) - 1
                    rec["dirt_same_as_lightmap"] = (same_uv(mesh, m, sets.get("dirt"), last)
                                                    if sets.get("dirt") not in (None, last) else None)
                    rec["bake_texels"] = bake_texels(rec["layers"])
            else:
                for i, name in enumerate(m["maps"]):
                    lname = name.lower()
                    if "specularlut" in lname:
                        layer = "speclut"
                    elif i == 0:
                        layer = "colour"
                    elif lname.endswith("_b.dds") or lname.endswith("_b_os.dds"):
                        layer = "normal"
                    else:
                        layer = "map%d" % i
                    rec["layers"].append({"layer": layer, "map": name, "uv_set": 0 if layer != "speclut" else None,
                                          "uv": uv_range(mesh, m, 0) if layer != "speclut" else None,
                                          "size": texture(base_dir, name) if layer != "speclut" else None})
            records.append(rec)

    report(records, failures, texture_sizes)
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"records": records, "failures": failures}, f, indent=1)


def tiles(rng, limit=1.05):
    """True when a UV range spans more than one texture repeat on either axis."""
    if not rng:
        return None
    return (rng[1] - rng[0]) > limit or (rng[3] - rng[2]) > limit


def report(records, failures, texture_sizes):
    files = collections.Counter((r["kind"], r["file"]) for r in records)
    by_kind = collections.Counter(k for k, _ in files)
    print("Parsed meshes: %s; parse failures: %d" % (dict(by_kind), len(failures)))
    for f, e in failures[:20]:
        print("  FAIL %s: %s" % (f, e))
    missing = sum(1 for v in texture_sizes.values() if v is None)
    print("Texture references: %d distinct, %d not found in the client archives"
          % (len(texture_sizes), missing))

    # Only LOD 0 of the main geom says what a material looks like up close; count every LOD too.
    for kind in ("static", "bundled", "skinned"):
        rs = [r for r in records if r["kind"] == kind]
        if not rs:
            continue
        print("\n== %s meshes: %d materials (all geoms and LODs), %d at geom 0 LOD 0" %
              (kind, len(rs), sum(1 for r in rs if r["geom"] == 0 and r["lod"] == 0)))
        lod0 = [r for r in rs if r["geom"] == 0 and r["lod"] == 0]
        combos = collections.Counter()
        placed = collections.Counter()
        templates = collections.defaultdict(set)
        for r in lod0:
            key = "+".join(l["layer"] for l in r["layers"]) or "(no maps)"
            if kind == "static" and r.get("parallax"):
                key += " (parallax)"
            combos[key] += 1
            templates[key].add(r["template"])
        # Placements are per template: count a template once per combination.
        tmpl_place = {}
        for r in lod0:
            tmpl_place[r["template"]] = r["placements"]
        for key, ts in templates.items():
            placed[key] = sum(tmpl_place[t] for t in ts)
        print("  layer combination                         materials  templates  placements")
        for key, n in combos.most_common():
            print("  %-42s %9d  %9d  %10d" % (key, n, len(templates[key]), placed[key]))

        techs = collections.Counter(r["technique"] for r in lod0)
        print("  techniques (geom 0 LOD 0): " + ", ".join("%s %d" % t for t in techs.most_common(25)))

        # Per layer: how often its UVs tile, and its texture sizes.
        print("  layer      count  uv set(s)        tiles  in 0..1  texture sizes (most common)")
        layer_stats = collections.defaultdict(list)
        for r in lod0:
            for l in r["layers"]:
                layer_stats[l["layer"]].append(l)
        for layer in sorted(layer_stats, key=lambda x: -len(layer_stats[x])):
            ls = layer_stats[layer]
            sets = collections.Counter(l["uv_set"] for l in ls)
            t = sum(1 for l in ls if tiles(l["uv"]))
            inside = sum(1 for l in ls if l["uv"] and tiles(l["uv"]) is False
                         and l["uv"][0] >= -0.05 and l["uv"][2] >= -0.05
                         and l["uv"][1] <= 1.05 and l["uv"][3] <= 1.05)
            sizes = collections.Counter("%dx%d" % l["size"] if isinstance(l["size"], tuple)
                                        else str(l["size"]) for l in ls)
            print("  %-9s %6d  %-15s %6d  %7d  %s" % (
                layer, len(ls), ",".join("%s:%d" % kv for kv in sorted(sets.items(), key=str)), t,
                inside, ", ".join("%s %d" % s for s in sizes.most_common(4))))

        if kind == "static":
            dirt = [r for r in lod0 if any(l["layer"] in ("dirt", "crack") for l in r["layers"])]
            if dirt:
                def frac(field, value):
                    return sum(1 for r in dirt if r.get(field) is value)
                print("  materials with dirt or crack: %d" % len(dirt))
                print("    dirt UVs identical to base UVs: %d yes, %d no" %
                      (frac("dirt_same_as_base", True), frac("dirt_same_as_base", False)))
                print("    crack UVs identical to base UVs: %d yes, %d no" %
                      (frac("crack_same_as_base", True), frac("crack_same_as_base", False)))
                print("    crack UVs identical to dirt UVs: %d yes, %d no" %
                      (frac("crack_same_as_dirt", True), frac("crack_same_as_dirt", False)))
                # The baking question: base tiles while dirt does not.
                bt = sum(1 for r in dirt if tiles(next((l["uv"] for l in r["layers"]
                                                         if l["layer"] == "base"), None)))
                print("    of these, base UVs tile: %d; base inside 0..1: %d" % (bt, len(dirt) - bt))
                print("    dirt UVs identical to the lightmap set: %d yes, %d no" %
                      (frac("dirt_same_as_lightmap", True), frac("dirt_same_as_lightmap", False)))
                need = sorted(r["bake_texels"] for r in dirt if r.get("bake_texels"))
                if need:
                    q = lambda f: need[min(len(need) - 1, int(f * len(need)))]
                    print("    texels per axis to bake all layers into one texture: p50 %d, p90 %d,"
                          " max %d (%d known); over 4096: %d" %
                          (q(0.5), q(0.9), need[-1], len(need), sum(1 for x in need if x > 4096)))
            alpha = collections.Counter(r["alpha"] for r in lod0)
            print("  alpha modes (0 opaque, 1 blend, 2 test): %s" % dict(alpha))


if __name__ == "__main__":
    main()
