#!/usr/bin/env python3
"""Survey the world content of BF2 levels (rend-rewrite M5.1, the world census).

For each level under <mod dir>/Levels, from server.zip and client.zip, as the game reads them:

- Trees: every placed object with `Object.isOvergrowth 1`, from StaticObjects.con (hand-placed) and
  Overgrowth/OvergrowthCollision.con (the editor's generated overgrowth, exported as objects; run by
  Init.con's game branch). Counts by template, the densest 64 m cell and the spread; Overgrowth.con's
  settings; Overgrowth.raw (the editor's material paint, which drives generation in the editor only)
  and OvergrowthShadowmap.raw (the baked tree shadow), sampled at the trees and over the level.
- Undergrowth: Undergrowth.cfg's settings, materials and types; Undergrowth.raw's size and material
  ids; the placements retail makes per type (UndergrowthSystemRender.cpp: a lattice of
  floor(sqrt(density) * cellSize)^2 jittered candidates per cell, kept where the density map's texel
  is the material's id), counted over the whole map and within the view distance of the densest spot.
- Roads: CompiledRoads.con's objects and each compiled mesh (RoadCompiled::loadMesh): vertices,
  indices, chunks, the area its triangles cover, its texel density from its template's textures
  (Objects/Roads/Splines/<template>_compiled.dat), and how far its vertices lie above the cluster's
  ground (the primary heightmap, interpolated as Heightmap::getHeightInLocalCoords).
- Water: Water.con, the sea level, and the statics whose mesh lies under objects/water/
  (StaticMeshTemplate::m_isWater), with their heights against the sea level.

And over the shared archives:

- Tree templates: each overgrowth template's mesh and its `_lod` mesh (mesh_materials.parse_mesh):
  triangles per lod, leaf and `tile_` (trunk) materials, techniques, alpha modes, textures (size,
  format, alpha).
- Particle templates (Objects/Effects and everywhere else): by class, the fields each class sets,
  blend modes, mesh particles' geometries, emitters, trails, gas clouds.
- Decal templates, and the decal manager's settings in the content.

Usage:
  world_census.py <mod dir> [--level NAME ...] [--json out.json]

Needs numpy. Reads tools/rendvk/mesh_materials.py and terrain_census.py for the mesh and heightmap
readers.
"""

import argparse
import collections
import json
import math
import os
import re
import struct
import sys
import zipfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mesh_materials  # noqa: E402
import terrain_census  # noqa: E402


def names_of(z):
    return {n.lower().replace("\\", "/"): n for n in z.namelist()}


def member(z, names, path):
    real = names.get(path.lower().replace("\\", "/"))
    return z.read(real) if real else None


def pct(values, q):
    return float(np.percentile(values, q)) if len(values) else 0.0


# ---------------------------------------------------------------- shared archives

class Archives:
    """The client and server archives mounted under objects/ and common/, indexed by lower-cased path under objects/ or
    common/ (their mount points)."""

    def __init__(self, mod_dir):
        self.entries = {}
        # ClientArchives.con's and ServerArchives.con's mounts, in their order.
        for archive, mount in (("Objects_client.zip", "objects/"), ("Common_client.zip", "common/"),
                               ("Booster_client.zip", "objects/"), ("Objects_server.zip", "objects/"),
                               ("Common_server.zip", "common/"), ("Booster_server.zip", "objects/")):
            path = os.path.join(mod_dir, archive)
            if not os.path.isfile(path):
                continue
            z = zipfile.ZipFile(path)
            for n in z.namelist():
                self.entries.setdefault(mount + n.lower().replace("\\", "/"), (z, n))
        self.by_base = collections.defaultdict(list)
        for key in self.entries:
            self.by_base[key.rsplit("/", 1)[-1]].append(key)

    def read(self, key):
        e = self.entries.get(key.lower().replace("\\", "/"))
        return e[0].read(e[1]) if e else None

    def find(self, basename, under=""):
        return [k for k in self.by_base.get(basename.lower(), []) if k.startswith(under)]


def dds_info(data):
    """(width, height, mips, format) of a DDS file, format the FourCC or 'rgb<bits>'/'argb<bits>'."""
    if not data or data[:4] != b"DDS ":
        return None
    height, width = struct.unpack_from("<II", data, 12)
    mips = struct.unpack_from("<I", data, 28)[0] or 1
    pf_flags, fourcc, bits = struct.unpack_from("<I4sI", data, 80)
    amask = struct.unpack_from("<I", data, 104)[0]
    if pf_flags & 0x4:
        fmt = fourcc.decode("latin-1")
    else:
        fmt = ("argb" if amask else "rgb") + str(bits)
    return width, height, mips, fmt


def dxt1_has_alpha(data):
    """Whether any DXT1 block of the top mip uses the 3-colour mode with its transparent index."""
    h, w = struct.unpack_from("<II", data, 12)
    blocks = max(1, w // 4) * max(1, h // 4)
    a = np.frombuffer(data, dtype="<u2", count=blocks * 4, offset=128).reshape(-1, 4)
    three = a[:, 0] <= a[:, 1]
    if not three.any():
        return False
    idx = np.frombuffer(data, dtype="<u4", count=blocks * 2, offset=128).reshape(-1, 2)[:, 1][three]
    # any 2-bit index equal to 3
    for s in range(16):
        if (((idx >> (2 * s)) & 3) == 3).any():
            return True
    return False


# ---------------------------------------------------------------- objects in .con files

OBJ_CREATE = re.compile(r"^\s*Object\.create\s+(\S+)", re.I)


def placed_objects(text):
    """Every Object.create block: name, position, isOvergrowth."""
    out = []
    cur = None
    for raw in text.splitlines():
        line = raw.strip()
        m = OBJ_CREATE.match(line)
        if m:
            cur = {"name": m.group(1), "pos": None, "overgrowth": False, "matrix": None}
            out.append(cur)
            continue
        if cur is None:
            continue
        low = line.lower()
        if low.startswith("object.absoluteposition"):
            cur["pos"] = [float(v) for v in line.split()[1].split("/")]
        elif low.startswith("object.absolutetransformation"):
            rows = re.findall(r"\[([^\]]+)\]", line)
            if len(rows) == 4:
                cur["pos"] = [float(v) for v in rows[3].split("/")[:3]]
                cur["matrix"] = [[float(v) for v in r.split("/")] for r in rows]
        elif low.startswith("object.isovergrowth"):
            cur["overgrowth"] = line.split()[1] == "1"
    return out


# ---------------------------------------------------------------- trees

def tree_census(server, snames, client, cnames, cluster):
    out = {}
    trees = []
    for path, source in (("StaticObjects.con", "static"),
                         ("Overgrowth/OvergrowthCollision.con", "generated")):
        data = member(server, snames, path)
        if data is None:
            continue
        for o in placed_objects(data.decode("latin-1")):
            if o["overgrowth"] and o["pos"]:
                o["source"] = source
                trees.append(o)
    out["count"] = len(trees)
    out["bySource"] = dict(collections.Counter(t["source"] for t in trees))
    out["templates"] = dict(collections.Counter(t["name"].lower() for t in trees).most_common())
    if trees:
        p = np.array([t["pos"] for t in trees])
        cells = collections.Counter(zip(np.floor(p[:, 0] / 64).astype(int), np.floor(p[:, 2] / 64).astype(int)))
        out["densest64mCell"] = max(cells.values())
        out["occupied64mCells"] = len(cells)
        out["extent"] = [float(p[:, 0].min()), float(p[:, 0].max()), float(p[:, 2].min()), float(p[:, 2].max())]
        # within the overgrowth view distance (500 m) of the densest spot
        best = 0
        cx = p[:, 0]
        cz = p[:, 2]
        for (gx, gz) in list(cells)[:4000]:
            x, zc = gx * 64 + 32, gz * 64 + 32
            n = int(((cx - x) ** 2 + (cz - zc) ** 2 < 500.0 ** 2).sum())
            best = max(best, n)
        out["mostWithin500m"] = best
    out["_positions"] = [(t["name"].lower(), t["pos"], t["matrix"]) for t in trees]

    # Overgrowth.con
    data = member(server, snames, "Overgrowth/Overgrowth.con")
    if data is not None:
        text = data.decode("latin-1")
        settings = {}
        for m in re.finditer(r"^\s*Overgrowth\.(\w+)\s+(\S+)", text, re.M):
            if m.group(1) in ("viewDistance", "viewDistanceScale", "closeDistPercentage", "closeDistFade", "lodTimer"):
                settings[m.group(1)] = float(m.group(2))
        settings["materials"] = re.findall(r"^\s*Overgrowth\.addMaterial\s+(\S+)\s+(\d+)", text, re.M)
        settings["typeGeometries"] = sorted(set(g.lower() for g in re.findall(r"OvergrowthType\.geometry\s+(\S+)", text)))
        out["settings"] = settings

    # Overgrowth.raw (material paint) and the shadow map: one byte per primary sample.
    for key, path in (("paint", "Overgrowth/Overgrowth.raw"), ("shadow", "Overgrowth/OvergrowthShadowmap.raw")):
        data = member(server, snames, path)
        if data is None:
            continue
        n = int(round(math.sqrt(len(data))))
        a = np.frombuffer(data, dtype=np.uint8, count=n * n).reshape(n, n)
        info = {"size": n, "nonzero": float((a != 0).mean())}
        if key == "paint":
            info["ids"] = {int(k): int(v) for k, v in zip(*np.unique(a, return_counts=True))}
        else:
            info["mean"] = float(a.mean() / 255.0)
            info["below255"] = float((a < 255).mean())
            info["histogram"] = [int(v) for v in np.histogram(a, bins=8, range=(0, 256))[0]]
            if trees and cluster:
                # sampled at the trees, as addStaticObjects' sampleShadow: the map covers the primary
                primary = cluster["_bySector"].get((0, 0))
                if primary:
                    ext = (primary["size"][0] - 1) * primary["scale"][0]
                    p = np.array([t["pos"] for t in trees])
                    col = np.clip(((p[:, 0] + ext / 2) / ext * (n - 1)).astype(int), 0, n - 1)
                    row = np.clip(((p[:, 2] + ext / 2) / ext * (n - 1)).astype(int), 0, n - 1)
                    s = a[row, col] / 255.0
                    info["atTrees"] = {"mean": float(s.mean()), "below0.5": float((s < 0.5).mean()),
                                       "below1": float((s < 1.0).mean())}
        out[key] = info
    return out


def tree_templates(archives, names):
    """The overgrowth templates' meshes and their _lod meshes."""
    out = {}
    textures = {}
    for name in sorted(names):
        rec = {}
        for suffix in ("", "_lod"):
            keys = archives.find(name + suffix + ".staticmesh", "objects/vegitation")
            if not keys:
                rec["mesh" + suffix] = None
                continue
            data = archives.read(keys[0])
            try:
                mesh = mesh_materials.parse_mesh(data, "static")
            except ValueError as e:
                rec["mesh" + suffix] = {"error": str(e)}
                continue
            lods = collections.defaultdict(lambda: {"triangles": 0, "leafTriangles": 0, "trunkTriangles": 0,
                                                     "vertices": 0, "materials": []})
            for m in mesh["materials"]:
                key = "%d/%d" % (m["geom"], m["lod"])
                L = lods[key]
                tris = m["icount"] // 3
                L["triangles"] += tris
                L["vertices"] += m["vcount"]
                trunk = any("tile_" in x.lower() for x in m["maps"])
                L["trunkTriangles" if trunk else "leafTriangles"] += tris
                L["materials"].append({"technique": m["technique"], "alpha": m["alpha"],
                                       "maps": [x.lower() for x in m["maps"]], "triangles": tris,
                                       "trunk": trunk})
                for t in m["maps"]:
                    tk = t.lower().replace("\\", "/")
                    if tk not in textures:
                        data_t = archives.read(tk)
                        info = dds_info(data_t)
                        if info:
                            alpha = info[3] in ("DXT3", "DXT5") or info[3].startswith("argb")
                            if info[3] == "DXT1":
                                alpha = dxt1_has_alpha(data_t)
                            textures[tk] = {"size": info[:2], "mips": info[2], "format": info[3], "alpha": alpha}
                        else:
                            textures[tk] = None
            rec["mesh" + suffix] = {"path": keys[0], "lods": dict(lods)}
        out[name] = rec
    return out, textures


def leaf_layers(archives, name, axis=0, res=0.05):
    """Depth complexity of the template's lod 0 leaf triangles seen along a horizontal axis: per
    covered pixel of a `res` m grid, how many leaf triangles cover it (alpha not applied: an upper
    bound on what cut-out shading does without a prepass). Returns (mean, p95, max, covered m²)."""
    keys = archives.find(name + ".staticmesh", "objects/vegitation")
    if not keys:
        return None
    mesh = mesh_materials.parse_mesh(archives.read(keys[0]), "static")
    stride = mesh["stride"]
    verts = np.frombuffer(mesh["vertices"], dtype=np.uint8).reshape(-1, stride)
    pos = np.frombuffer(verts[:, :12].tobytes(), dtype="<f4").reshape(-1, 3)
    idx = np.frombuffer(mesh["indices"], dtype="<u2")
    tris = []
    for m in mesh["materials"]:
        if m["geom"] != 0 or m["lod"] != 0:
            continue
        if any("tile_" in x.lower() for x in m["maps"]):
            continue
        i = idx[m["istart"]:m["istart"] + m["icount"]].astype(np.int64) + m["vstart"]
        tris.append(pos[i].reshape(-1, 3, 3))
    if not tris:
        return None
    t = np.concatenate(tris)
    # project onto the plane across `axis` (x: view along x, so (z, y))
    uv = t[:, :, [2, 1]] if axis == 0 else t[:, :, [0, 1]]
    lo = uv.reshape(-1, 2).min(0)
    hi = uv.reshape(-1, 2).max(0)
    w = int((hi[0] - lo[0]) / res) + 2
    h = int((hi[1] - lo[1]) / res) + 2
    if w * h > 4_000_000:
        res *= math.sqrt(w * h / 4_000_000)
        w = int((hi[0] - lo[0]) / res) + 2
        h = int((hi[1] - lo[1]) / res) + 2
    count = np.zeros((h, w), dtype=np.int32)
    for tri in uv:
        p = (tri - lo) / res
        x0, y0 = np.floor(p.min(0)).astype(int)
        x1, y1 = np.ceil(p.max(0)).astype(int)
        if x1 <= x0 or y1 <= y0:
            continue
        xs = np.arange(x0, x1) + 0.5
        ys = np.arange(y0, y1) + 0.5
        X, Y = np.meshgrid(xs, ys)
        (ax, ay), (bx, by), (cx, cy) = p
        d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(d) < 1e-12:
            continue
        l1 = ((by - cy) * (X - cx) + (cx - bx) * (Y - cy)) / d
        l2 = ((cy - ay) * (X - cx) + (ax - cx) * (Y - cy)) / d
        inside = (l1 >= 0) & (l2 >= 0) & (l1 + l2 <= 1)
        count[y0:y1, x0:x1] += inside
    covered = count[count > 0]
    if not len(covered):
        return None
    return (float(covered.mean()), pct(covered, 95), int(covered.max()), float(len(covered) * res * res))


# ---------------------------------------------------------------- undergrowth

def parse_undergrowth_cfg(text):
    """Settings, materials and types as UndergrowthSystemLoad's tokenizer reads them."""
    tokens = re.findall(r"[{}]|[^\s{}]+", text)
    out = {"settings": {}, "materials": []}
    i = 0
    stack = []
    material = None
    typ = None
    while i < len(tokens):
        t = tokens[i]
        if t == "{":
            stack.append(t)
            i += 1
            continue
        if t == "}":
            stack.pop()
            if len(stack) == 1:
                typ = None
            elif len(stack) == 0:
                material = None
            i += 1
            continue
        low = t.lower()
        if not stack and low == "material":
            material = {"name": tokens[i + 1], "id": int(tokens[i + 2]), "types": [], "settings": {}}
            out["materials"].append(material)
            i += 3
            continue
        if len(stack) == 1 and low == "type":
            typ = {"name": tokens[i + 1]}
            material["types"].append(typ)
            i += 2
            continue
        # key with values up to the next key
        j = i + 1
        values = []
        while j < len(tokens) and re.match(r"^[-+.\d]", tokens[j]):
            values.append(float(tokens[j]))
            j += 1
        if not values and j < len(tokens) and tokens[j] not in "{}":
            values = [tokens[j]]
            j += 1
        target = typ if typ is not None else (material["settings"] if material is not None else out["settings"])
        target[t] = values[0] if len(values) == 1 else values
        i = j
    return out


def undergrowth_census(client, cnames, heights_size, patch_info):
    cfg = member(client, cnames, "Undergrowth.cfg")
    raw = member(client, cnames, "Undergrowth.raw")
    if cfg is None:
        return None
    out = parse_undergrowth_cfg(cfg.decode("latin-1"))
    if raw is not None:
        n = int(round(math.sqrt(len(raw))))
        a = np.frombuffer(raw, dtype=np.uint8, count=n * n).reshape(n, n)
        out["rawSize"] = n
        ids, counts = np.unique(a, return_counts=True)
        out["rawIds"] = {int(k): float(v) / a.size for k, v in zip(ids, counts)}
        # the placements retail makes: per material id with types, its texel share times the
        # lattice's count per m² (floor(sqrt(d) * cell)^2 / cell^2) times the map's area
        world = patch_info["worldSize"]
        cell = patch_info["cellSize"]
        texel_area = (world / (n - 1)) ** 2
        vd = out["settings"].get("ViewDistance", 50.0)
        # densest spot: the share of each id within a view-distance disc, maximised over a coarse grid
        step = max(1, int(round(vd / (world / (n - 1)) / 2)))
        r = int(round(vd / (world / (n - 1))))
        yy, xx = np.mgrid[-r:r + 1, -r:r + 1]
        disc = (xx ** 2 + yy ** 2) <= r * r
        per_type = []
        total_map = 0.0
        busiest = 0.0
        for m in out["materials"]:
            share = out["rawIds"].get(m["id"], 0.0)
            for t in m["types"]:
                d = float(t.get("Density", 0.01))
                lattice = int(math.sqrt(d) * cell)
                per_m2 = lattice * lattice / (cell * cell)
                count = share * a.size * texel_area * per_m2
                total_map += count
                per_type.append({"material": m["name"], "id": m["id"], "type": t["name"], "density": d,
                                 "perM2": per_m2, "mesh": t.get("Mesh"), "texture": t.get("Texture"),
                                 "size": t.get("RandomSizeScale"), "sway": t.get("TypeSwayScale"),
                                 "terrainColorScale": t.get("TerrainColorScale"),
                                 "mapCount": count})
        out["types"] = per_type
        out["mapPlacements"] = total_map
        # within the view distance of the busiest point
        mask_ids = {m["id"]: sum(int(math.sqrt(float(t.get("Density", 0.01))) * cell) ** 2 / cell ** 2
                                 for t in m["types"]) for m in out["materials"] if m["types"]}
        dens = np.zeros_like(a, dtype=np.float32)
        for k, v in mask_ids.items():
            dens[a == k] = v
        # integral image for a square window approximating the disc (scaled by pi/4)
        S = np.pad(dens, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
        best = 0.0
        for y in range(r, n - r, step):
            for x in range(r, n - r, step):
                s = S[y + r + 1, x + r + 1] - S[y - r, x + r + 1] - S[y + r + 1, x - r] + S[y - r, x - r]
                best = max(best, float(s))
        out["mostWithinViewDistance"] = best * texel_area * math.pi / 4
        out["viewDistance"] = vd
    return out


# ---------------------------------------------------------------- roads

def parse_road_mesh(data):
    r = struct.Struct
    o = 0
    minor, major = struct.unpack_from("<HH", data, o)
    o += 4
    origin = struct.unpack_from("<3f", data, o)
    o += 12
    radius = struct.unpack_from("<f", data, o)[0]
    o += 4
    bmin = struct.unpack_from("<3f", data, o)
    o += 12
    bmax = struct.unpack_from("<3f", data, o)
    o += 12
    order, vcount = struct.unpack_from("<iI", data, o)
    o += 8
    per = 12 + (12 if (major == 1 and minor == 2) else 0) + 16 + (16 if (major == 1 and minor == 2) else 0) \
        + (4 if (major >= 1 and minor >= 3) else 0)
    v = np.frombuffer(data, dtype=np.uint8, count=vcount * per, offset=o).reshape(vcount, per)
    o += vcount * per
    pos = np.frombuffer(v[:, :12].tobytes(), dtype="<f4").reshape(-1, 3)
    uvo = 12 + (12 if (major == 1 and minor == 2) else 0)
    uv0 = np.frombuffer(v[:, uvo:uvo + 8].tobytes(), dtype="<f4").reshape(-1, 2)
    uv1 = np.frombuffer(v[:, uvo + 8:uvo + 16].tobytes(), dtype="<f4").reshape(-1, 2)
    icount = struct.unpack_from("<I", data, o)[0]
    o += 4
    idx = np.frombuffer(data, dtype="<u2", count=icount, offset=o).astype(np.int64)
    o += 2 * icount
    chunks = 0
    if major >= 1 and minor >= 4:
        chunks = struct.unpack_from("<I", data, o)[0]
        o += 4 + chunks * 24
    return {"version": "%d.%d" % (major, minor), "origin": origin, "bmin": bmin, "bmax": bmax, "order": order,
            "pos": pos, "uv0": uv0, "uv1": uv1, "idx": idx, "chunks": chunks, "parsedTo": o, "size": len(data)}


def ground_height(cluster, x, z):
    """The cluster's height at world (x, z) on the primary, as Heightmap::getHeightInLocalCoords
    (split by the (x+1, z)-(x, z+1) diagonal); NaN outside it."""
    p = cluster["_bySector"].get((0, 0))
    h = p["heights"]
    n = p["size"][0]
    s = p["scale"][0]
    fx = x / s + (n - 1) / 2.0
    fz = z / s + (n - 1) / 2.0
    ix = np.floor(fx).astype(int)
    iz = np.floor(fz).astype(int)
    ok = (ix >= 0) & (iz >= 0) & (ix < n - 1) & (iz < n - 1)
    ix = np.clip(ix, 0, n - 2)
    iz = np.clip(iz, 0, n - 2)
    tx = fx - ix
    tz = fz - iz
    h00 = h[iz, ix]
    h10 = h[iz, ix + 1]
    h01 = h[iz + 1, ix]
    h11 = h[iz + 1, ix + 1]
    lower = tx + tz < 1
    a = h00 + (h10 - h00) * tx + (h01 - h00) * tz
    b = h11 + (h01 - h11) * (1 - tx) + (h10 - h11) * (1 - tz)
    out = np.where(lower, a, b)
    return np.where(ok, out, np.nan)


def road_template_textures(archives, template):
    keys = archives.find(template.lower() + "_compiled.dat", "objects/roads")
    if not keys:
        return None
    data = archives.read(keys[0])
    lines = data.split(b"\n", 2)
    tex = [lines[0].decode("latin-1").strip(), lines[1].decode("latin-1").strip()]
    rest = lines[2]
    blend, fx, fy, prio = struct.unpack_from("<fffI", rest, 0) if len(rest) >= 16 else (None, None, None, None)
    sizes = []
    for t in tex:
        key = t.lower().replace("\\", "/")
        info = dds_info(archives.read(key if key.endswith(".dds") else key + ".dds"))
        sizes.append(list(info[:2]) + [info[3]] if info else None)
    return {"textures": tex, "sizes": sizes, "blend": blend, "fadeOff": [fx, fy], "priority": prio}


def road_census(server, snames, client, cnames, archives, cluster):
    data = member(server, snames, "CompiledRoads.con")
    if data is None:
        return None
    entries = []
    cur = None
    for line in data.decode("latin-1").splitlines():
        line = line.strip()
        if line.lower().startswith("object.create"):
            cur = {"template": line.split()[1]}
            entries.append(cur)
        elif line.lower().startswith("object.geometry.loadmesh") and cur is not None:
            cur["mesh"] = line.split()[1]
        elif line.lower().startswith("object.absoluteposition") and cur is not None:
            cur["pos"] = [float(v) for v in line.split()[1].split("/")]
    out = {"count": len(entries), "roads": []}
    all_above = []
    templates = {}
    for e in entries:
        rel = e.get("mesh", "").replace("\\", "/")
        rel = re.sub(r"(?i)^levels/[^/]+/", "", rel)
        mdata = member(client, cnames, rel)
        if mdata is None:
            continue
        m = parse_road_mesh(mdata)
        world = m["pos"] + np.array(e["pos"])
        tri = world[m["idx"].reshape(-1, 3)]
        e1 = tri[:, 1] - tri[:, 0]
        e2 = tri[:, 2] - tri[:, 0]
        area_xz = 0.5 * np.abs(e1[:, 0] * e2[:, 2] - e1[:, 2] * e2[:, 0])
        # texel density: world length per uv unit along the triangles' edges, against the texture
        t = e["template"].lower()
        if t not in templates:
            templates[t] = road_template_textures(archives, t)
        tinfo = templates[t]
        uvt = m["uv0"][m["idx"].reshape(-1, 3)]
        du1 = uvt[:, 1] - uvt[:, 0]
        du2 = uvt[:, 2] - uvt[:, 0]
        # metres per uv unit along u and v (solve the 2x2 for each triangle in xz)
        det = du1[:, 0] * du2[:, 1] - du1[:, 1] * du2[:, 0]
        good = np.abs(det) > 1e-9
        dpdu = (e1[good][:, [0, 2]] * du2[good][:, 1:2] - e2[good][:, [0, 2]] * du1[good][:, 1:2]) / det[good][:, None]
        dpdv = (e2[good][:, [0, 2]] * du1[good][:, 0:1] - e1[good][:, [0, 2]] * du2[good][:, 0:1]) / det[good][:, None]
        mu = np.linalg.norm(dpdu, axis=1)
        mv = np.linalg.norm(dpdv, axis=1)
        rec = {"template": t, "version": m["version"], "vertices": int(len(m["pos"])), "indices": int(len(m["idx"])),
               "chunks": m["chunks"], "areaM2": float(area_xz.sum()),
               "extent": [float(world[:, 0].min()), float(world[:, 0].max()),
                          float(world[:, 2].min()), float(world[:, 2].max())],
               "metresPerU": pct(mu, 50) if len(mu) else None, "metresPerV": pct(mv, 50) if len(mv) else None,
               "parsedAll": m["parsedTo"] == m["size"]}
        if cluster:
            g = ground_height(cluster, world[:, 0], world[:, 2])
            above = world[:, 1] - g
            above = above[~np.isnan(above)]
            if len(above):
                rec["above"] = [float(above.min()), pct(above, 50), float(above.max())]
                all_above.append(above)
        out["roads"].append(rec)
    out["templates"] = templates
    if all_above:
        a = np.concatenate(all_above)
        out["above"] = {"min": float(a.min()), "p1": pct(a, 1), "p50": pct(a, 50), "p99": pct(a, 99),
                        "max": float(a.max())}
    if out["roads"]:
        ex = np.array([r["extent"] for r in out["roads"]])
        out["area"] = float(sum(r["areaM2"] for r in out["roads"]))
        out["vertices"] = int(sum(r["vertices"] for r in out["roads"]))
        out["bbox"] = [float(ex[:, 0].min()), float(ex[:, 1].max()), float(ex[:, 2].min()), float(ex[:, 3].max())]
    return out


# ---------------------------------------------------------------- water

def water_census(server, snames, archives, cluster):
    out = {}
    data = member(server, snames, "Water.con")
    if data is not None:
        out["settings"] = {m.group(1): m.group(2) for m in
                           re.finditer(r"^\s*(?:renderer|terrain)\.(water\w+)\s+(\S+)", data.decode("latin-1"), re.M)}
    sky = member(server, snames, "Sky.con")
    if sky is not None:
        out["skyWater"] = {m.group(1): m.group(2) for m in
                           re.finditer(r"^\s*terrain\.(\w*[wW]ater\w*)\s+(\S+)", sky.decode("latin-1"), re.M)}
    out["seaLevel"] = cluster["seaWaterLevel"] if cluster else None
    if cluster and out["seaLevel"] is not None:
        # the share of the ground below the sea level: the primary, and the ring's tiles
        below = {}
        for sector, tile in cluster["_bySector"].items():
            if tile.get("heights") is None:
                continue
            key = "primary" if sector == (0, 0) else "ring"
            n, b = below.get(key, (0, 0))
            below[key] = (n + tile["heights"].size, b + int((tile["heights"] < out["seaLevel"]).sum()))
        out["belowSea"] = {k: round(b / n, 3) for k, (n, b) in below.items()}
    so = member(server, snames, "StaticObjects.con")
    statics = []
    if so is not None:
        for o in placed_objects(so.decode("latin-1")):
            if archives.find(o["name"].lower() + ".staticmesh", "objects/water"):
                statics.append(o)
    out["statics"] = dict(collections.Counter(o["name"].lower() for o in statics))
    if statics and out["seaLevel"] is not None:
        ys = [o["pos"][1] for o in statics if o["pos"]]
        out["staticHeightsVsSea"] = [round(y - out["seaLevel"], 2) for y in sorted(set(ys))][:40]
    return out


def water_meshes(archives, names):
    out = {}
    for name in sorted(names):
        keys = archives.find(name + ".staticmesh", "objects/water")
        mesh = mesh_materials.parse_mesh(archives.read(keys[0]), "static")
        pos = np.frombuffer(np.frombuffer(mesh["vertices"], dtype=np.uint8).reshape(-1, mesh["stride"])[:, :12].tobytes(),
                            dtype="<f4").reshape(-1, 3)
        mats = [{"technique": m["technique"], "maps": m["maps"], "triangles": m["icount"] // 3}
                for m in mesh["materials"] if m["geom"] == 0 and m["lod"] == 0]
        out[name] = {"path": keys[0], "extent": [float(v) for v in np.concatenate([pos.min(0), pos.max(0)])],
                     "materials": mats}
    return out


# ---------------------------------------------------------------- particles and decals

PARTICLE_CLASSES = ("spriteparticlesystem", "meshparticlesystem", "trailsystem", "particlesystememitter",
                    "nonscreenalignedparticlesystem")


def template_census(archives):
    """Every ObjectTemplate.create of a particle, emitter, bundle or decal class across the archives,
    with the properties set on it (until the next create)."""
    classes = collections.Counter()
    fields = collections.defaultdict(collections.Counter)
    values = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
    names = collections.defaultdict(set)
    files = collections.Counter()
    seen = set()
    wanted = PARTICLE_CLASSES + ("emitter", "particle", "effectbundle", "decal", "lightsource", "wheeleffectbundle",
                                 "groundeffectbundle", "airdrafteffectbundle", "bundle")
    for key, (z, real) in archives.entries.items():
        if not key.endswith((".con", ".tweak")):
            continue
        text = z.read(real).decode("latin-1")
        cur = None
        for line in text.splitlines():
            line = line.strip()
            m = re.match(r"(?i)^ObjectTemplate\.create\s+(\S+)\s+(\S+)", line)
            if m:
                cls = m.group(1).lower()
                cur = None
                if cls in wanted:
                    ident = (cls, m.group(2).lower())
                    if ident in seen:
                        continue
                    seen.add(ident)
                    cur = cls
                    classes[cls] += 1
                    names[cls].add(m.group(2).lower())
                    files[key.split("/")[1] if "/" in key else key] += 1
                continue
            m = re.match(r"(?i)^ObjectTemplate\.activeSafe\s+(\S+)\s+(\S+)", line)
            if m:
                cur = m.group(1).lower() if m.group(1).lower() in wanted else None
                continue
            m = re.match(r"(?i)^ObjectTemplate\.(\w+)\s*(.*)$", line)
            if m and cur:
                f = m.group(1)
                fields[cur][f] += 1
                if cur in PARTICLE_CLASSES or cur == "decal" or f.lower() in ("blendmode", "particletype", "drawordertype", "geometry", "collisiontype",
                                 "hascollision", "usedistancefade", "maxnrofparticles", "lightmapfaderange",
                                 "intensity", "templatename", "gascloudtype", "timetolive", "particlemaxsize",
                                 "texture", "type", "alphaintensity", "emitframequency", "hasnormalmap",
                                 "decaltexture", "decalmaxangle", "decalscale", "collisionsubtype",
                                 "uselocalspace", "writez", "issound", "lightcolor", "radius", "maxnumparticles",
                                 "maxnrofparticles", "affectsgroundcollision", "size", "isstatic", "decaltexturename",
                                 "animationenable", "randomsize", "particletype", "addtemplate"):
                    values[cur][f][m.group(2).strip()[:60]] += 1
    return classes, fields, values, files


def decal_settings(archives, mod_dir):
    out = collections.Counter()
    for key, (z, real) in archives.entries.items():
        if not key.endswith(".con"):
            continue
        for m in re.finditer(r"(?im)^\s*(decalManager\.\w+\s+\S+)", z.read(real).decode("latin-1")):
            out[m.group(1)] += 1
    for root, _, files in os.walk(mod_dir):
        if "Levels" in root:
            continue
        for f in files:
            if f.lower().endswith(".con"):
                try:
                    text = open(os.path.join(root, f), encoding="latin-1").read()
                except OSError:
                    continue
                for m in re.finditer(r"(?im)^\s*(decalManager\.\w+\s+\S+|renderer\.\w*decal\w*\s+\S+)", text):
                    out[m.group(1) + " (" + f + ")"] += 1
    return dict(out)



# ---------------------------------------------------------------- overdraw

def alpha_mips(image_bytes):
    """The alpha channel of a DDS image and its 2x2-box mip chain, as float arrays in 0..1."""
    from PIL import Image
    import io
    a = np.asarray(Image.open(io.BytesIO(image_bytes)).convert("RGBA"))[:, :, 3].astype(np.float32) / 255.0
    mips = [a]
    while min(mips[-1].shape) > 1:
        m = mips[-1]
        h, w = m.shape[0] // 2 * 2, m.shape[1] // 2 * 2
        m = m[:h, :w]
        mips.append(0.25 * (m[0::2, 0::2] + m[1::2, 0::2] + m[0::2, 1::2] + m[1::2, 1::2]))
    return mips


class Raster:
    """Counts, per pixel, the triangles that cover it (`geometry`) and those whose alpha passes the
    alpha test (`passing`): the fragments a cut-out surface shades without a depth prepass, at most
    (drawn back to front, every one shades; front to back with early depth, fewer)."""

    def __init__(self, width, height):
        self.w, self.h = width, height
        self.geometry = np.zeros((height, width), dtype=np.int32)
        self.passing = np.zeros((height, width), dtype=np.int32)

    def triangle(self, p, uv=None, mips=None, alpha_ref=0.5):
        """p: 3x2 pixel positions; uv: 3x2 texture coordinates (0..1) or None for opaque."""
        x0, y0 = np.floor(p.min(0)).astype(int)
        x1, y1 = np.ceil(p.max(0)).astype(int)
        x0, y0 = max(x0, 0), max(y0, 0)
        x1, y1 = min(x1, self.w), min(y1, self.h)
        if x1 <= x0 or y1 <= y0:
            return
        (ax, ay), (bx, by), (cx, cy) = p
        d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(d) < 1e-9:
            return
        X, Y = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
        l1 = ((by - cy) * (X - cx) + (cx - bx) * (Y - cy)) / d
        l2 = ((cy - ay) * (X - cx) + (ax - cx) * (Y - cy)) / d
        l3 = 1.0 - l1 - l2
        inside = (l1 >= 0) & (l2 >= 0) & (l3 >= 0)
        if not inside.any():
            return
        self.geometry[y0:y1, x0:x1] += inside
        if uv is None or mips is None:
            self.passing[y0:y1, x0:x1] += inside
            return
        # the mip whose texel matches the pixel: texel area over pixel area
        tex_area = abs((uv[1, 0] - uv[0, 0]) * (uv[2, 1] - uv[0, 1]) - (uv[2, 0] - uv[0, 0]) * (uv[1, 1] - uv[0, 1]))
        tex_area *= mips[0].shape[0] * mips[0].shape[1] * 0.5
        lod = 0.5 * math.log2(max(tex_area / max(abs(d) * 0.5, 1e-6), 1.0))
        a = mips[min(int(round(lod)), len(mips) - 1)]
        u = l1 * uv[0, 0] + l2 * uv[1, 0] + l3 * uv[2, 0]
        v = l1 * uv[0, 1] + l2 * uv[1, 1] + l3 * uv[2, 1]
        tx = np.clip((np.mod(u, 1.0) * a.shape[1]).astype(int), 0, a.shape[1] - 1)
        ty = np.clip((np.mod(v, 1.0) * a.shape[0]).astype(int), 0, a.shape[0] - 1)
        self.passing[y0:y1, x0:x1] += inside & (a[ty, tx] >= alpha_ref)

    def stats(self):
        g = self.geometry[self.geometry > 0]
        q = self.passing[self.passing > 0]
        return {"covered": float((self.passing > 0).mean()),
                "geometry": [float(g.mean()) if len(g) else 0.0, pct(g, 95), int(g.max()) if len(g) else 0],
                "passing": [float(q.mean()) if len(q) else 0.0, pct(q, 95), int(q.max()) if len(q) else 0],
                "screenMean": float(self.passing.mean())}


def camera_project(points, eye, yaw, pitch, fov_y, w, h):
    """World points (n, 3) to pixels (n, 2) and view depth (n,), BF2's axes: yaw from +z to +x."""
    cy, sy = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    cp, sp = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))
    fwd = np.array([sy * cp, sp, cy * cp])
    right = np.array([cy, 0.0, -sy])
    up = np.cross(fwd, right)
    d = points - eye
    z = d @ fwd
    x = d @ right
    y = d @ up
    f = 0.5 * h / math.tan(math.radians(fov_y) * 0.5)
    with np.errstate(divide="ignore", invalid="ignore"):
        px = w * 0.5 + f * x / z
        py = h * 0.5 - f * y / z
    return np.stack([px, py], 1), z


def undergrowth_meshes(client, cnames):
    """Undergrowth.dat's types: name -> (positions (n, 3), uv (n, 2), indices)."""
    data = member(client, cnames, "Undergrowth.dat")
    out = {}
    if data is None:
        return out
    o = 0

    def u32():
        nonlocal o
        v = struct.unpack_from("<I", data, o)[0]
        o += 4
        return v

    def string():
        nonlocal o
        n = u32()
        v = data[o:o + n].decode("latin-1")
        o += n
        return v

    version = u32()
    for _ in range(u32()):
        material = string()
        mid = u32()
        o += 4
        for _ in range(u32()):
            name, mesh, texture = string(), string(), string()
            size = struct.unpack_from("<2f", data, o)
            rnd = struct.unpack_from("<2f", data, o + 8)
            o += 24
            density = struct.unpack_from("<f", data, o)[0]
            o += 12 + (4 if version >= 2 else 0) + 1
            n = u32()
            v = np.frombuffer(data, dtype=np.uint8, count=n * 24, offset=o).reshape(n, 24)
            o += n * 24
            pos = np.frombuffer(v[:, :12].tobytes(), dtype="<f4").reshape(n, 3)
            uv = np.frombuffer(v[:, 12:16].tobytes(), dtype="<i2").reshape(n, 2).astype(np.float32) / 32767.0
            k = u32()
            idx = np.frombuffer(data, dtype="<u2", count=k, offset=o).astype(np.int64)
            o += 2 * k
            k = u32()
            o += 4 * k
            out[(mid, name)] = {"material": material, "id": mid, "pos": pos, "uv": uv, "idx": idx, "size": size,
                                "random": rnd, "density": density, "texture": texture}
    return out


def grass_overdraw(client, cnames, ug, w=320, h=200, fov_y=55.0, seed=1):
    """Grass on flat ground around the eye, as retail places the busiest material (a jittered
    lattice per type at its density, out to the view distance), seen at standing and prone eye
    heights, level and 15 degrees down; with the atlas's alpha against AlphaRef."""
    meshes = undergrowth_meshes(client, cnames)
    atlas = member(client, cnames, "UndergrowthAtlas0.dds")
    if not meshes or atlas is None or not ug:
        return None
    mips = alpha_mips(atlas)
    ref = float(ug["settings"].get("AlphaRef", 0.19))
    vd = float(ug["settings"].get("ViewDistance", 50.0))
    by_material = collections.defaultdict(list)
    for k, m in meshes.items():
        by_material[m["id"]].append(m)
    # the material with the most placements per m² that the map paints
    shares = ug.get("rawIds", {})
    best = max(by_material, key=lambda k: sum(t["density"] for t in by_material[k]) if shares.get(k, 0) > 0.01 else 0)
    rng = np.random.default_rng(seed)
    tris, uvs = [], []
    count = 0
    for t in by_material[best]:
        lat = int(math.sqrt(t["density"]) * vd * 2)
        if lat == 0:
            continue
        g = (np.arange(lat) + 0.5) / lat * 2 * vd - vd
        X, Z = np.meshgrid(g, g)
        jitter = (rng.random(X.shape) * 2 - 1) * (0.2 / math.sqrt(t["density"]))
        X = X + jitter
        Z = Z + (rng.random(X.shape) * 2 - 1) * (0.2 / math.sqrt(t["density"]))
        keep = X ** 2 + Z ** 2 < vd * vd
        X, Z = X[keep], Z[keep]
        count += len(X)
        scale = t["random"][0] + (t["random"][1] - t["random"][0]) * rng.random(len(X))
        yaw = rng.random(len(X)) * 2 * math.pi
        c, sn = np.cos(yaw), np.sin(yaw)
        P = t["pos"]
        tri = P[t["idx"].reshape(-1, 3)]                                # (k, 3, 3)
        uvt = t["uv"][t["idx"].reshape(-1, 3)]
        for i in range(len(X)):
            q = tri * scale[i]
            x = q[..., 0] * c[i] - q[..., 2] * sn[i] + X[i]
            z = q[..., 0] * sn[i] + q[..., 2] * c[i] + Z[i]
            tris.append(np.stack([x, q[..., 1], z], -1))
            uvs.append(uvt)
    if not tris:
        return None
    T = np.concatenate(tris)
    U = np.concatenate(uvs)
    out = {"material": by_material[best][0]["material"], "instances": count, "triangles": int(len(T)),
           "viewDistance": vd, "alphaRef": ref, "views": {}}
    for name, eye_h, pitch in (("standing level", 1.8, 0.0), ("standing 15 down", 1.8, -15.0),
                               ("prone level", 0.4, 0.0)):
        r = Raster(w, h)
        pts, z = camera_project(T.reshape(-1, 3), np.array([0.0, eye_h, 0.0]), 0.0, pitch, fov_y, w, h)
        pts = pts.reshape(-1, 3, 2)
        z = z.reshape(-1, 3)
        vis = (z > 0.1).all(1)
        for p, uv in zip(pts[vis], U[vis]):
            r.triangle(p, uv, mips, ref)
        out["views"][name] = r.stats()
    return out


def tree_mesh(archives, name):
    keys = archives.find(name + ".staticmesh", "objects/vegitation")
    if not keys:
        return None
    mesh = mesh_materials.parse_mesh(archives.read(keys[0]), "static")
    v = np.frombuffer(mesh["vertices"], dtype=np.uint8).reshape(-1, mesh["stride"])
    pos = np.frombuffer(v[:, :12].tobytes(), dtype="<f4").reshape(-1, 3)
    o = mesh["uv_offsets"][0]
    uv = np.frombuffer(v[:, o:o + 8].tobytes(), dtype="<f4").reshape(-1, 2)
    idx = np.frombuffer(mesh["indices"], dtype="<u2").astype(np.int64)
    parts = []
    for m in mesh["materials"]:
        if m["geom"] != 0 or m["lod"] != 0:
            continue
        i = idx[m["istart"]:m["istart"] + m["icount"]] + m["vstart"]
        trunk = any("tile_" in x.lower() for x in m["maps"])
        tex = None if trunk or not m["maps"] else m["maps"][0].lower().replace("\\", "/")
        parts.append({"tri": pos[i].reshape(-1, 3, 3), "uv": uv[i].reshape(-1, 3, 2), "texture": tex,
                      "alphaTest": m["alpha"] == 2 or m["alpha"] == 1})
    return parts


def tree_overdraw(archives, server, snames, cluster, trees, w=320, h=200, fov_y=55.0):
    """Looking through the level's densest stand: the eye 1.8 m above the ground at the centre of
    the 64 m cell holding the most trees, eight headings, every tree within 150 m at lod 0, with the
    leaf textures' alpha (tested at 0.5)."""
    if not trees:
        return None
    p = np.array([t[1] for t in trees])
    meshes, alpha = {}, {}
    for name, _, _ in trees:
        if name not in meshes:
            meshes[name] = tree_mesh(archives, name)
    # the 64 m cell with the most leaf area seen side-on (the sum of the trees' leaf triangle areas)
    def leaf_area(name):
        a = 0.0
        for part in meshes.get(name) or []:
            if part["texture"]:
                e1 = part["tri"][:, 1] - part["tri"][:, 0]
                e2 = part["tri"][:, 2] - part["tri"][:, 0]
                a += float(0.5 * np.linalg.norm(np.cross(e1, e2), axis=1).sum())
        return a
    areas = {name: leaf_area(name) for name in meshes}
    cells = collections.Counter()
    for (name, pos, _), cx_, cz_ in zip(trees, np.floor(p[:, 0] / 64).astype(int), np.floor(p[:, 2] / 64).astype(int)):
        cells[(cx_, cz_)] += areas.get(name, 0.0)
    (gx, gz), _ = cells.most_common(1)[0]
    n = int(((np.floor(p[:, 0] / 64) == gx) & (np.floor(p[:, 2] / 64) == gz)).sum())
    cx, cz = gx * 64 + 32.0, gz * 64 + 32.0
    gy = float(ground_height(cluster, np.array([cx]), np.array([cz]))[0]) if cluster else float(p[:, 1].mean())
    eye = np.array([cx, gy + 1.8, cz])
    near = [(name, pos, m) for name, pos, m in trees if (pos[0] - cx) ** 2 + (pos[2] - cz) ** 2 < 150.0 ** 2]
    for name, _, _ in near:
        for part in meshes.get(name) or []:
            t = part["texture"]
            if t and t not in alpha:
                data = archives.read(t)
                alpha[t] = alpha_mips(data) if data else None
    views = []
    for yaw in range(0, 360, 45):
        r = Raster(w, h)
        for name, pos, m in near:
            M = np.array(m) if m else np.vstack([np.eye(3, 4), [pos[0], pos[1], pos[2], 1.0]])
            for part in meshes.get(name) or []:
                q = part["tri"].reshape(-1, 3)
                world = q @ M[:3, :3] + M[3, :3]         # row vectors, as the object's transformation
                pts, z = camera_project(world, eye, yaw, 0.0, fov_y, w, h)
                pts = pts.reshape(-1, 3, 2)
                z = z.reshape(-1, 3)
                vis = (z > 0.1).all(1)
                mips = alpha.get(part["texture"]) if part["texture"] else None
                for q, uv in zip(pts[vis], part["uv"][vis]):
                    r.triangle(q, uv if mips else None, mips, 0.5)
        views.append(r.stats())
    kinds = collections.Counter(name for name, pos, _ in near if abs(pos[0] - cx) < 32 and abs(pos[2] - cz) < 32)
    return {"cell": [cx, cz], "treesInCell": n, "treesWithin150m": len(near), "views": views,
            "cellTemplates": dict(kinds.most_common(6))}

# ---------------------------------------------------------------- main

def level_census(mod_dir, level, archives, overdraw=False):
    d = os.path.join(mod_dir, "Levels", level)
    server = zipfile.ZipFile(os.path.join(d, "server.zip"))
    client = zipfile.ZipFile(os.path.join(d, "client.zip"))
    snames, cnames = names_of(server), names_of(client)
    cluster = terrain_census.cluster_census(server, terrain_census.zip_names(server), level)
    primary = cluster["_bySector"].get((0, 0)) if cluster else None
    world = (primary["size"][0] - 1) * primary["scale"][0] if primary else 2048.0
    # the undergrowth's cells: every terrain patch (128 samples) cut PatchSubdivide times
    out = {"level": level, "worldSize": world}
    out["trees"] = tree_census(server, snames, client, cnames, cluster)
    ug_cfg = member(client, cnames, "Undergrowth.cfg")
    sub = 15
    if ug_cfg is not None:
        m = re.search(r"PatchSubdivide\s+(\d+)", ug_cfg.decode("latin-1"))
        sub = int(m.group(1)) if m else 15
    patch_info = {"worldSize": world, "cellSize": 128 * primary["scale"][0] / sub if primary else 256.0 / sub}
    out["undergrowth"] = undergrowth_census(client, cnames, None, patch_info)
    out["roads"] = road_census(server, snames, client, cnames, archives, cluster)
    out["water"] = water_census(server, snames, archives, cluster)
    if overdraw:
        print("[world_census] %s overdraw" % level, file=sys.stderr, flush=True)
        out["overdraw"] = {"grass": grass_overdraw(client, cnames, out["undergrowth"]),
                           "trees": tree_overdraw(archives, server, snames, cluster, out["trees"]["_positions"])}
    terrain_census.drop_heights(cluster)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("mod_dir")
    ap.add_argument("--level", action="append")
    ap.add_argument("--json")
    ap.add_argument("--no-layers", action="store_true", help="skip the leaf depth-complexity raster")
    ap.add_argument("--overdraw", action="append", default=[],
                    help="levels to rasterise grass and tree views for (slow; repeatable)")
    args = ap.parse_args()

    archives = Archives(args.mod_dir)
    levels = args.level or sorted(x for x in os.listdir(os.path.join(args.mod_dir, "Levels"))
                                  if os.path.isfile(os.path.join(args.mod_dir, "Levels", x, "server.zip")))
    result = {"levels": []}
    tree_names = set()
    water_names = set()
    for level in levels:
        print("[world_census] %s" % level, file=sys.stderr, flush=True)
        L = level_census(args.mod_dir, level, archives, level in args.overdraw)
        tree_names.update(L["trees"]["templates"])
        water_names.update(L["water"]["statics"])
        L["trees"].pop("_positions", None)
        result["levels"].append(L)

    print("[world_census] tree templates", file=sys.stderr, flush=True)
    result["treeTemplates"], result["treeTextures"] = tree_templates(archives, tree_names)
    if not args.no_layers:
        layers = {}
        for name in sorted(tree_names):
            try:
                layers[name] = [leaf_layers(archives, name, 0), leaf_layers(archives, name, 2)]
            except Exception as e:  # a mesh the raster cannot read is reported, not fatal
                layers[name] = str(e)
        result["leafLayers"] = layers
    result["waterMeshes"] = water_meshes(archives, water_names)
    print("[world_census] particle and decal templates", file=sys.stderr, flush=True)
    classes, fields, values, files = template_census(archives)
    result["templates"] = {"classes": dict(classes), "fields": {k: dict(v) for k, v in fields.items()},
                           "values": {k: {f: dict(c.most_common(12)) for f, c in v.items()} for k, v in values.items()},
                           "files": dict(files)}
    result["decalSettings"] = decal_settings(archives, args.mod_dir)

    if args.json:
        with open(args.json, "w") as f:
            json.dump(result, f, indent=1, default=lambda o: o.tolist() if hasattr(o, "tolist") else str(o))
    report(result)


def report(r):
    print("\n== Trees (placed overgrowth objects)")
    print("%-24s %6s %6s %6s %5s %6s %6s %5s %6s %6s %7s" % (
        "level", "trees", "static", "gen", "tmpl", "dense", "in500", "view", "close", "shadow", "atTrees"))
    for L in r["levels"]:
        t = L["trees"]
        s = t.get("settings", {})
        sh = t.get("shadow", {})
        print("%-24s %6d %6d %6d %5d %6s %6s %5s %6s %6s %7s" % (
            L["level"], t["count"], t["bySource"].get("static", 0), t["bySource"].get("generated", 0),
            len(t["templates"]), t.get("densest64mCell", "-"), t.get("mostWithin500m", "-"),
            int(s["viewDistance"]) if "viewDistance" in s else "-", s.get("closeDistPercentage", "-"),
            "%.2f" % sh["mean"] if sh else "-",
            "%.2f" % sh["atTrees"]["mean"] if sh.get("atTrees") else "-"))
    print("\n== Tree templates (lod 0: triangles leaf/trunk; _lod mesh triangles; leaf layers side-on)")
    for name, rec in sorted(r["treeTemplates"].items()):
        m = rec.get("mesh")
        if not m or "lods" not in m:
            print("  %-28s %s" % (name, m))
            continue
        lods = m["lods"]
        l0 = lods.get("0/0", {})
        chain = " ".join("%s:%d" % (k, v["triangles"]) for k, v in sorted(lods.items()))
        lod = rec.get("mesh_lod")
        lodtri = (lod["lods"].get("0/0", {}).get("triangles") if lod and "lods" in lod else None)
        techs = sorted(set(x["technique"] for x in l0.get("materials", [])))
        lay = r.get("leafLayers", {}).get(name)
        lay = " ".join("%.1f/%.0f/%d" % (a[0], a[1], a[2]) if a else "-" for a in lay) if isinstance(lay, list) else lay
        print("  %-28s leaf %5d trunk %5d  chain %-30s _lod %-6s %s  layers %s" % (
            name, l0.get("leafTriangles", 0), l0.get("trunkTriangles", 0), chain, lodtri, techs, lay))
    print("\n== Tree textures")
    for k, v in sorted(r["treeTextures"].items()):
        print("  %-70s %s" % (k, v))
    print("\n== Undergrowth")
    for L in r["levels"]:
        u = L["undergrowth"]
        if not u:
            print("  %-24s none" % L["level"])
            continue
        s = u["settings"]
        types = ", ".join("%s/%s d%.2f %.2f/m2 %.0fk" % (t["material"], t["type"], t["density"], t["perM2"],
                                                       t["mapCount"] / 1000) for t in u.get("types", []))
        print("  %-24s raw %4s vd %s fade %s sub %s sway %s ids %s\n      %s\n      map %.1f M, within view of the busiest spot %.0f k" % (
            L["level"], u.get("rawSize"), s.get("ViewDistance"), s.get("ViewDistanceFadeScale"),
            s.get("PatchSubdivide"), s.get("SwayScale"),
            {k: round(v, 3) for k, v in u.get("rawIds", {}).items()}, types,
            u.get("mapPlacements", 0) / 1e6, u.get("mostWithinViewDistance", 0) / 1000))
    print("\n== Roads")
    for L in r["levels"]:
        R = L["roads"]
        if not R or not R["roads"]:
            print("  %-24s none" % L["level"])
            continue
        mu = [x["metresPerU"] for x in R["roads"] if x["metresPerU"]]
        mv = [x["metresPerV"] for x in R["roads"] if x["metresPerV"]]
        print("  %-24s %3d roads %7d verts %8.0f m2 bbox %s above %s m/u %.1f..%.1f m/v %.1f..%.1f chunks %d versions %s" % (
            L["level"], R["count"], R["vertices"], R["area"], [round(x) for x in R["bbox"]],
            {k: round(v, 2) for k, v in R.get("above", {}).items()},
            min(mu), max(mu), min(mv), max(mv), sum(x["chunks"] for x in R["roads"]),
            sorted(set(x["version"] for x in R["roads"]))))
    tmpl = {}
    for L in r["levels"]:
        if L["roads"]:
            tmpl.update(L["roads"]["templates"])
    print("  road templates:")
    for k, v in sorted(tmpl.items()):
        print("    %-36s %s" % (k, v))
    print("\n== Water")
    for L in r["levels"]:
        w = L["water"]
        print("  %-24s sea %s below sea %s statics %s heights-vs-sea %s" % (
            L["level"], w.get("seaLevel"), w.get("belowSea"), w.get("statics"), w.get("staticHeightsVsSea")))
        print("      %s %s" % (w.get("settings"), w.get("skyWater")))
    for k, v in sorted(r["waterMeshes"].items()):
        print("  mesh %-30s %s" % (k, v))
    print("\n== Templates")
    for cls, n in sorted(r["templates"]["classes"].items()):
        print("  %-34s %5d" % (cls, n))
        fields = r["templates"]["fields"].get(cls, {})
        print("      fields: " + ", ".join("%s %d" % kv for kv in sorted(fields.items(), key=lambda kv: -kv[1])))
        for f, c in r["templates"]["values"].get(cls, {}).items():
            print("      %s: %s" % (f, c))
    print("\n== Overdraw (fragments per covered pixel: mean / p95 / max; geometry, then alpha-passing)")
    for L in r["levels"]:
        o = L.get("overdraw")
        if not o:
            continue
        g = o.get("grass")
        if g:
            print("  %-24s grass %s, %d instances in %d m, %d triangles, alpha ref %.2f" % (
                L["level"], g["material"], g["instances"], g["viewDistance"], g["triangles"], g["alphaRef"]))
            for k, v in g["views"].items():
                print("      %-18s covered %.2f  geometry %s  passing %s  per screen pixel %.2f" % (
                    k, v["covered"], v["geometry"], v["passing"], v["screenMean"]))
        t = o.get("trees")
        if t:
            print("  %-24s trees: %d in the 64 m cell with the most leaf area %s, %d within 150 m: %s" % (
                L["level"], t["treesInCell"], [round(v) for v in t["cell"]], t["treesWithin150m"], t["cellTemplates"]))
            for i, v in enumerate(t["views"]):
                print("      yaw %3d  covered %.2f  geometry %s  passing %s  per screen pixel %.2f" % (
                    i * 45, v["covered"], v["geometry"], v["passing"], v["screenMean"]))
    print("\n== Decal settings")
    for k, v in sorted(r["decalSettings"].items()):
        print("  %s x%d" % (k, v))


if __name__ == "__main__":
    main()
