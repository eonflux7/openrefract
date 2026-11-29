#!/usr/bin/env python3
"""Survey the terrain data of BF2 levels (rend-rewrite M4.1, the terrain census).

For each level under <mod dir>/Levels:

- Heightdata.con (server.zip), as heightmap.con's console commands fill world::HeightmapCluster:
  the cluster size, the tile size, every tile's sector, grid size, scale, bit resolution and file,
  and the sea-water level. The tiles' heights are read as Heightmap::loadHeightData reads them
  (16-bit samples clamped to 0xFF00) and placed in world space as the cluster places them
  (Physics/HeightmapCluster.cpp addHeightmap, Physics/Heightmap.cpp getHeightFromGrid): sample
  (column c, row r) of the tile in sector (sx, sz) sits at x = sx * tileSize + (c - size / 2) *
  scale.x, z likewise, height = sample * scale.y. The seams between tiles are compared there.
- terraindata.raw's header (client.zip), as Geom/Terrain.cpp load reads it: the scales, patch size
  and count, the detail and colour map sizes and the map base names.
- terraindata.raw's surrounding patches (client.zip, M4.2), parsed through the whole file as
  Terrain::load reads it: the ring retail draws, each vertex placed as SurroundingPatch places it.
  Its heights are compared with the cluster's ring at every vertex and, at the ring's inner edge,
  with the primary's and the ring tile's own edge samples: where the drawn ground differs from the
  ground physics uses (and the native terrain draws).
- The patches' maps (client.zip): every colour, detail, low-detail and lightmap DDS's size, format
  and mip count; for each kind, how the maps of neighbouring patches meet (whether a patch's edge
  texels repeat its neighbour's, which says whether the maps carry shared border texels); and from
  the detail maps, how many layers a texel weighs and what the weights sum to.

Usage:
  terrain_census.py <mod dir> [--level NAME ...] [--json out.json] [--no-images]

Needs numpy, and Pillow for the DDS decodes (the border and weight checks).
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

import numpy as np

try:
    from PIL import Image
except ImportError:  # the size census still runs
    Image = None


def zip_names(z):
    """Lower-cased archive path -> real path."""
    return {n.lower(): n for n in z.namelist()}


def read_member(z, names, path):
    real = names.get(path.lower())
    return z.read(real) if real else None


# ---------------------------------------------------------------- heightmap cluster

def parse_heightdata(text):
    cluster = {"clusterSize": None, "heightmapSize": None, "seaWaterLevel": None, "tiles": []}
    tile = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.lower().startswith("rem"):
            continue
        parts = line.split()
        cmd = parts[0].lower()
        args = parts[1:]
        if cmd == "heightmapcluster.setclustersize":
            cluster["clusterSize"] = int(args[0])
        elif cmd == "heightmapcluster.setheightmapsize":
            cluster["heightmapSize"] = int(args[0])
        elif cmd == "heightmapcluster.setseawaterlevel":
            cluster["seaWaterLevel"] = float(args[0])
        elif cmd == "heightmapcluster.addheightmap":
            tile = {"sector": (int(args[1]), int(args[2]))}
            cluster["tiles"].append(tile)
        elif cmd == "heightmap.setsize" and tile is not None:
            tile["size"] = (int(args[0]), int(args[1]))
        elif cmd == "heightmap.setscale" and tile is not None:
            tile["scale"] = tuple(float(v) for v in args[0].split("/"))
        elif cmd == "heightmap.setbitresolution" and tile is not None:
            tile["bits"] = int(args[0])
        elif cmd == "heightmap.loadheightdata" and tile is not None:
            tile["file"] = args[0]
        elif cmd == "heightmap.setmaterialscale" and tile is not None:
            tile["materialScale"] = int(args[0])
        elif cmd == "heightmap.loadmaterialdata" and tile is not None:
            tile["materialFile"] = args[0]
    return cluster


def load_tile_heights(z, names, level_dir, tile):
    # The files are named from the mod root ("Levels/<level>/..."); server.zip mounts at the level.
    rel = tile["file"].replace("\\", "/")
    prefix = "levels/" + level_dir.lower() + "/"
    member = rel[len(prefix):] if rel.lower().startswith(prefix) else rel
    data = read_member(z, names, member)
    if data is None:
        return None
    sx, sz = tile["size"]
    if tile["bits"] == 16:
        a = np.frombuffer(data, dtype="<u2", count=sx * sz).astype(np.float64)
        a = np.minimum(a, 0xFF00)
    else:
        a = np.frombuffer(data, dtype=np.uint8, count=sx * sz).astype(np.float64)
    tile["bytes"] = len(data)
    return a.reshape(sz, sx) * tile["scale"][1]   # [row z][column x], metres


def world_coords(cluster, tile):
    """World x of every column and z of every row."""
    sx, sz = tile["size"]
    pos_x = int(tile["sector"][0] * cluster["heightmapSize"])
    pos_z = int(tile["sector"][1] * cluster["heightmapSize"])
    xs = pos_x + (np.arange(sx) - sx // 2) * tile["scale"][0]
    zs = pos_z + (np.arange(sz) - sz // 2) * tile["scale"][2]
    return xs, zs


def edge_samples(cluster, tile, side):
    """The samples on one side of a tile: (positions along the edge, heights, the fixed coord)."""
    h = tile["heights"]
    xs, zs = world_coords(cluster, tile)
    if side == "W":
        return zs, h[:, 0], xs[0]
    if side == "E":
        return zs, h[:, -1], xs[-1]
    if side == "N":   # low z
        return xs, h[0, :], zs[0]
    return xs, h[-1, :], zs[-1]


def seam(cluster, a, b, side_a):
    """Compare a's edge with the neighbour b's opposite edge at the positions both hold samples."""
    opposite = {"W": "E", "E": "W", "N": "S", "S": "N"}[side_a]
    pa, ha, fa = edge_samples(cluster, a, side_a)
    pb, hb, fb = edge_samples(cluster, b, opposite)
    if abs(fa - fb) > 1e-3:
        return {"gap": float(fb - fa)}
    common = np.intersect1d(np.round(pa, 3), np.round(pb, 3))
    ia = np.searchsorted(np.round(pa, 3), common)
    ib = np.searchsorted(np.round(pb, 3), common)
    d = np.abs(ha[ia] - hb[ib])
    return {"samples": int(len(common)), "maxDiff": float(d.max()), "meanDiff": float(d.mean())}


def cluster_census(z, names, level_dir):
    text = read_member(z, names, "Heightdata.con")
    if text is None:
        return None
    cluster = parse_heightdata(text.decode("latin-1"))
    by_sector = {}
    for tile in cluster["tiles"]:
        tile["heights"] = load_tile_heights(z, names, level_dir, tile)
        by_sector[tuple(tile["sector"])] = tile
        if tile["heights"] is not None:
            xs, zs = world_coords(cluster, tile)
            tile["world"] = [float(xs[0]), float(xs[-1]), float(zs[0]), float(zs[-1])]
            tile["heightRange"] = [float(tile["heights"].min()), float(tile["heights"].max())]
            tile["extent"] = [(tile["size"][0] - 1) * tile["scale"][0],
                              (tile["size"][1] - 1) * tile["scale"][2]]
    seams = []
    for (sx, sz), tile in sorted(by_sector.items()):
        if tile["heights"] is None:
            continue
        for side, (dx, dz) in (("E", (1, 0)), ("S", (0, 1))):
            other = by_sector.get((sx + dx, sz + dz))
            if other is None or other["heights"] is None:
                continue
            s = seam(cluster, tile, other, side)
            s["between"] = [[sx, sz], [sx + dx, sz + dz]]
            s["primary"] = (sx, sz) == (0, 0) or (sx + dx, sz + dz) == (0, 0)
            seams.append(s)
    cluster["seams"] = seams

    # The ring's grid, if the primary were downsampled onto it: the primary's samples at the ring's
    # spacing, and how far its own full-resolution heights stray from that coarse ground.
    primary = by_sector.get((0, 0))
    ring = [t for k, t in by_sector.items() if k != (0, 0) and t["heights"] is not None]
    if primary is not None and primary["heights"] is not None and ring:
        step = ring[0]["scale"][0] / primary["scale"][0]
        cluster["ringStepInPrimarySamples"] = step
        if step == int(step) and (primary["size"][0] - 1) % int(step) == 0:
            s = int(step)
            coarse = primary["heights"][::s, ::s]
            # bilinear back up to the primary's grid, as the coarse region would draw it
            n = coarse.shape[0]
            up = np.zeros_like(primary["heights"])
            f = np.arange(primary["size"][0]) / s
            i0 = np.minimum(np.floor(f).astype(int), n - 2)
            t = f - i0
            rows = coarse[i0] * (1 - t)[:, None] + coarse[i0 + 1] * t[:, None]
            up = rows[:, i0] * (1 - t)[None, :] + rows[:, i0 + 1] * t[None, :]
            d = np.abs(up - primary["heights"])
            cluster["primaryVsCoarse"] = {"maxDiff": float(d.max()), "p99": float(np.percentile(d, 99)),
                                          "mean": float(d.mean())}
    cluster["_bySector"] = by_sector  # for ring_census; removed by drop_heights
    return cluster


def drop_heights(cluster):
    if cluster:
        cluster.pop("_bySector", None)
        for tile in cluster["tiles"]:
            tile.pop("heights", None)


# ---------------------------------------------------------------- terraindata.raw

class Reader:
    def __init__(self, data):
        self.d = data
        self.o = 0

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.o)[0]
        self.o += 4
        return v

    def f32(self):
        v = struct.unpack_from("<f", self.d, self.o)[0]
        self.o += 4
        return v

    def byte(self):
        v = self.d[self.o]
        self.o += 1
        return v

    def vec(self, n):
        return [self.f32() for _ in range(n)]

    def line(self):
        end = self.d.index(b"\n", self.o)
        s = self.d[self.o:end].decode("latin-1")
        self.o = end + 1
        return s


def parse_terraindata(data):
    """terraindata.raw read as Terrain::load reads it (Geom/Terrain.cpp load, loadDetailTextures,
    TerrainBaseGrid.inc, QuadPatchLoad.inc, QuadPatch.cpp loadDetailLayers,
    TerrainSurroundingGeometry.inc, SurroundingPatchLoad.inc), for version 0x18 or later. Returns the
    header fields and the surrounding patches: slot and per-vertex height (secondary units)."""
    r = Reader(data)
    version, has_version = struct.unpack_from("<HH", data, 0)
    r.o = 4
    if not has_version or version < 0x18:
        return {"version": version, "error": "version below 0x18 is not parsed"}
    t = {"version": version}
    t["primaryWorldScale"] = r.vec(3)
    t["secondaryWorldScale"] = r.vec(3)
    r.u32()
    r.u32(); r.u32()  # max and min height
    t["patchSize"] = r.u32()
    r.byte()
    t["patchCount"] = r.u32()
    r.u32(); r.u32()  # detail and colour map sizes
    for _ in range(4):
        r.line()
    r.vec(2)
    r.u32()
    if version >= 0x17:
        r.u32()
    r.u32()
    r.vec(3); r.vec(3); r.vec(3)  # sun, GI and water colours
    detail = r.u32()
    for _ in range(detail):
        r.line(); r.byte(); r.vec(2); r.u32(); r.u32(); r.byte()
    # LOD tables (version 0x1A on): 21 records of 2 + 18 + 18 words, then 64 of 6.
    if version >= 0x1A:
        r.o += 4 * (21 * 38 + 64 * 6)
    else:
        r.o += 4 * 9
    lod_indices = r.u32()
    r.o += 2 * lod_indices
    compact = r.byte() if version >= 0x19 else 0
    t["compact"] = compact
    n = t["patchSize"]
    vertex_bytes = 20 if compact else 24
    for _ in range(t["patchCount"] ** 2):
        r.o += 4 * 4 + 12 + 4                     # grid x, z, max and min height, sphere
        r.o += vertex_bytes * (n + 1) * (n + 1)
        marker = r.u32()
        while marker != 0xFFFFFFFF:
            # QuadPatchDetailLayer::load, after the marker word
            r.u32(); r.vec(3); r.u32()
            index_count = r.u32()
            r.u32(); r.o += 4
            tables = r.u32()
            r.o += 24 * tables + 2 * index_count
            marker = r.u32()
    # The ring's grids, generated as buildSurroundingGeometry does; vertex counts per kind.
    span = int((t["patchSize"] * t["patchCount"]) * t["primaryWorldScale"][0] / t["secondaryWorldScale"][0])
    q, h = span // 4, span // 2

    def grid(parts):
        xs, zs = [], []
        for x0, z0, x1, z1, step in parts:
            for z in range(z0, z1 + 1, step):
                for x in range(x0, x1 + 1, step):
                    xs.append(x)
                    zs.append(z)
        return np.array(xs, dtype=np.float64), np.array(zs, dtype=np.float64)

    side = grid([(0, 0, span, q, 1), (0, q, span, h, 2), (0, h, span, span, 4)])
    corner = grid([(0, 0, q, q, 1), (q, 0, h, q, 2), (0, q, h, h, 2), (h, 0, span, h, 4),
                   (0, h, span, span, 4)])
    patches = []
    slot = r.u32()
    while slot != 0xFFFFFFFF:
        if slot > 7:
            return dict(t, error="surrounding slot %d: the parse went wrong" % slot)
        r.u32(); r.u32(); r.vec(3); r.u32()
        is_corner = slot in (0, 2, 4, 6)
        xs, zs = corner if is_corner else side
        count = len(xs)
        heights = np.frombuffer(data, dtype="<f4", count=count, offset=r.o).astype(np.float64)
        r.o += 4 * count + 12 * count              # heights, then normals
        patches.append({"slot": slot, "x": xs, "z": zs, "heights": heights})
        slot = r.u32()
    t["ring"] = patches
    t["span"] = span
    return t


def ring_placement(slot, span_world, scale):
    """SurroundingPatch::setupPlacement: world x and z from the grid's (x, z), as row vectors."""
    h, half = span_world, span_world // 2
    left, right = -h - half, h - half
    s = scale
    # (a, b, c, d, ox, oz): world x = x * a + z * c + ox, world z = x * b + z * d + oz
    table = {
        0: (0, s, -s, 0, left + h, right),
        1: (s, 0, 0, s, -half, right),
        2: (s, 0, 0, s, right, right),
        3: (0, -s, s, 0, right, -half + h),
        4: (0, -s, s, 0, right, left + h),
        5: (-s, 0, 0, -s, -half + h, left + h),
        6: (-s, 0, 0, -s, left + h, left + h),
        7: (0, s, -s, 0, left + h, -half),
    }
    return table[slot]


def ring_census(cluster, t):
    """The retail ring's drawn heights against the cluster's ring and, at its inner edge, the primary."""
    by_sector = cluster.get("_bySector") or {}
    primary = by_sector.get((0, 0))
    if not t or "ring" not in t or primary is None or primary.get("heights") is None:
        return None
    T = cluster["heightmapSize"]
    sec = t["secondaryWorldScale"]
    span_world = int(t["primaryWorldScale"][0]) * (t["patchSize"] * t["patchCount"])

    def tile_sample(tile, x, z):
        xs, zs = world_coords(cluster, tile)
        c = np.round((x - xs[0]) / tile["scale"][0]).astype(int)
        r = np.round((z - zs[0]) / tile["scale"][2]).astype(int)
        ok = (c >= 0) & (c < tile["size"][0]) & (r >= 0) & (r < tile["size"][1])
        out = np.full(x.shape, np.nan)
        out[ok] = tile["heights"][r[ok], c[ok]]
        return out

    all_d, edge_vs_primary, edge_vs_ring, outer_heights = [], [], [], []
    for p in t["ring"]:
        a, b, c, d, ox, oz = ring_placement(p["slot"], span_world, int(sec[0]))
        wx = p["x"] * a + p["z"] * c + ox
        wz = p["x"] * b + p["z"] * d + oz
        drawn = p["heights"] * sec[1]
        # The cluster's ring at each vertex: any ring tile holding a sample there (on a seam the
        # largest difference of the tiles that do).
        ring_best = np.full(wx.shape, np.nan)
        for (sx, sz), tile in by_sector.items():
            if (sx, sz) == (0, 0) or tile.get("heights") is None:
                continue
            v = np.abs(tile_sample(tile, wx, wz) - drawn)
            ring_best = np.where(np.isnan(ring_best), v, np.where(np.isnan(v), ring_best, np.maximum(ring_best, v)))
        # The ring's outermost row (the cluster's edge) apart: retail draws it at height 0.
        outer = (np.abs(np.abs(wx) - 1.5 * T) < 1e-3) | (np.abs(np.abs(wz) - 1.5 * T) < 1e-3)
        outer_heights.append(drawn[outer])
        keep = ~outer & ~np.isnan(ring_best)
        all_d.append(ring_best[keep])
        inner = ((np.abs(np.abs(wx) - T / 2) < 1e-3) & (np.abs(wz) <= T / 2 + 1e-3)) | \
                ((np.abs(np.abs(wz) - T / 2) < 1e-3) & (np.abs(wx) <= T / 2 + 1e-3))
        if inner.any():
            ps = tile_sample(primary, wx[inner], wz[inner])
            edge_vs_primary.append(np.abs(ps - drawn[inner])[~np.isnan(ps)])
            edge_vs_ring.append(ring_best[inner][~np.isnan(ring_best[inner])])

    def stats(parts):
        v = np.concatenate(parts) if parts else np.array([])
        if not len(v):
            return None
        return {"n": int(len(v)), "max": float(v.max()), "p99": float(np.percentile(v, 99)),
                "mean": float(v.mean()), "over1m": float((v > 1.0).mean())}

    outer_all = np.concatenate(outer_heights) if outer_heights else np.array([])
    return {"patches": len(t["ring"]), "all": stats(all_d), "innerVsPrimary": stats(edge_vs_primary),
            "innerVsRing": stats(edge_vs_ring),
            "outerEdge": {"n": int(len(outer_all)), "maxHeight": float(np.abs(outer_all).max()) if len(outer_all) else 0.0}}


def terrain_header(z, names):
    real = names.get("terraindata.raw")
    if not real:
        return None
    with z.open(real) as f:
        data = f.read(4096)
    r = Reader(data)
    version = struct.unpack_from("<HH", data, 0)
    r.o = 4
    h = {"version": version[0], "flag": version[1]}
    h["primaryWorldScale"] = r.vec(3)
    h["secondaryWorldScale"] = r.vec(3)
    r.u32()
    h["maxHeight"] = r.f32()
    h["minHeight"] = r.f32()
    h["patchSize"] = r.u32()
    h["subdividePatches"] = r.byte()
    h["patchCount"] = r.u32()
    h["detailmapSize"] = r.u32()
    h["colormapSize"] = r.u32()
    h["colormapBase"] = r.line()
    h["detailmapBase"] = r.line()
    h["lowDetailmapBase"] = r.line()
    h["lightmapBase"] = r.line()
    return h


# ---------------------------------------------------------------- DDS maps

def dds_header(data):
    if data[:4] != b"DDS ":
        return None
    height, width = struct.unpack_from("<II", data, 12)
    mips = struct.unpack_from("<I", data, 28)[0] or 1
    pf_flags, fourcc, bits = struct.unpack_from("<I4sI", data, 80)
    fmt = fourcc.decode("latin-1") if pf_flags & 0x4 else "RGB%d" % bits
    return {"w": width, "h": height, "mips": mips, "fmt": fmt}


def decode(data):
    if Image is None:
        return None
    try:
        return np.asarray(Image.open(io.BytesIO(data)).convert("RGBA")).astype(np.float64)
    except Exception:
        return None


PATCH_RE = {
    "colour": re.compile(r"^colormaps/tx(\d\d)x(\d\d)\.dds$"),
    "detail1": re.compile(r"^detailmaps/tx(\d\d)x(\d\d)_1\.dds$"),
    "detail2": re.compile(r"^detailmaps/tx(\d\d)x(\d\d)_2\.dds$"),
    "lowDetail": re.compile(r"^lowdetailmaps/tx(\d\d)x(\d\d)\.dds$"),
    "lightmap": re.compile(r"^lightmaps/tx(\d\d)x(\d\d)\.dds$"),
}
RING_RE = {
    "ringColour": re.compile(r"^colormaps/tx_s(\d)\.dds$"),
    "ringLowDetail": re.compile(r"^lowdetailmaps/tx_s(\d)\.dds$"),
}


def edge_match(maps, channels):
    """How the maps of horizontally and vertically neighbouring patches meet.

    seam: mean difference between a patch's last texel line and its neighbour's first one.
    inner: mean difference between the last two lines inside one patch (the content's own
    gradient there, within one compression block).
    block: mean difference between neighbouring lines across the patch's interior 4-texel block
    boundaries, the same step that the seam crosses but inside one map.
    A seam well below block means the edge texels are repeated in both maps; a seam about the size
    of block means each map ends half a texel inside the patch's edge.
    """
    seam, inner, block, pairs = [], [], [], 0
    for (x, zz), a in maps.items():
        for (dx, dz) in ((1, 0), (0, 1)):
            b = maps.get((x + dx, zz + dz))
            if b is None or a.shape != b.shape:
                continue
            if dx:   # the name's first number is x: columns
                ea, eb, ia = a[:, -1, channels], b[:, 0, channels], a[:, -2, channels]
            else:
                ea, eb, ia = a[-1, :, channels], b[0, :, channels], a[-2, :, channels]
            seam.append(np.abs(ea - eb).mean())
            inner.append(np.abs(ea - ia).mean())
            n = a.shape[1] if dx else a.shape[0]
            cut = np.arange(4, n, 4)
            if dx:
                block.append(np.abs(a[:, cut - 1][..., channels] - a[:, cut][..., channels]).mean())
            else:
                block.append(np.abs(a[cut - 1][..., channels] - a[cut][..., channels]).mean())
            pairs += 1
    if not pairs:
        return None
    return {"pairs": pairs, "seam": float(np.mean(seam)), "inner": float(np.mean(inner)),
            "block": float(np.mean(block))}


def maps_census(z, names, images, budget_mb):
    out = {}
    found = collections.defaultdict(dict)
    for low, real in names.items():
        for kind, rx in list(PATCH_RE.items()) + list(RING_RE.items()):
            m = rx.match(low)
            if m:
                key = tuple(int(g) for g in m.groups())
                found[kind][key] = real
    for kind, entries in found.items():
        sizes = collections.Counter()
        for key, real in entries.items():
            h = dds_header(z.read(real)[:128])
            sizes["%dx%d %s mips %d" % (h["w"], h["h"], h["fmt"], h["mips"])] += 1
        out[kind] = {"count": len(entries), "sizes": dict(sizes)}
        if kind in PATCH_RE:
            xs = [k[0] for k in entries]
            zs = [k[1] for k in entries]
            out[kind]["grid"] = [min(xs), max(xs), min(zs), max(zs)]

    if not images:
        return out
    decoded = {}
    for kind in ("colour", "detail1", "detail2", "lowDetail", "lightmap"):
        maps = {}
        for key, real in found.get(kind, {}).items():
            img = decode(z.read(real))
            if img is not None:
                maps[key] = img
        decoded[kind] = maps
        channels = [0, 1, 2]
        out.setdefault(kind, {})["edges"] = edge_match(maps, channels)

    # Detail weights: layer i reads map i / 3, channels blue, green, red (README, Terrain import).
    keys = sorted(set(decoded["detail1"]) | set(decoded["detail2"]))
    layer_counts = collections.Counter()
    sums = []
    for key in keys:
        layers = []
        for kind in ("detail1", "detail2"):
            img = decoded[kind].get(key)
            if img is None:
                continue
            for ch in (2, 1, 0):
                layers.append(img[:, :, ch] / 255.0)
        if not layers:
            continue
        w = np.stack(layers)
        nonzero = (w > 2.0 / 255.0).sum(axis=0)
        for n, c in zip(*np.unique(nonzero, return_counts=True)):
            layer_counts[int(n)] += int(c)
        sums.append(w.sum(axis=0).ravel())
    if sums:
        s = np.concatenate(sums)
        total = sum(layer_counts.values())
        out["weights"] = {
            "patchesWithDetailMaps": len(keys),
            "layersPerTexel": {str(k): round(v / total, 5) for k, v in sorted(layer_counts.items())},
            "sum": {"p1": float(np.percentile(s, 1)), "p50": float(np.percentile(s, 50)),
                    "p99": float(np.percentile(s, 99)), "max": float(s.max())},
        }
    return out


# ---------------------------------------------------------------- report

def mb(bytes_):
    return bytes_ / (1024.0 * 1024.0)


def texture_bytes(w, h, bytes_per_texel, mips=True):
    total = w * h * bytes_per_texel
    return total * 4.0 / 3.0 if mips else total


def stitched(level):
    """The whole-terrain textures the import would stitch, by the patch count and map sizes.

    A patch's map of n texels per side gives n texels per patch width if texel-centred; with a
    shared edge texel, n - 1. Both are listed; the report chooses with the edge check.
    """
    th = level.get("terrain")
    maps = level.get("maps", {})
    if not th:
        return None
    count = th["patchCount"]
    res = {}
    for kind in ("colour", "detail1", "lowDetail", "lightmap"):
        info = maps.get(kind)
        if not info or not info["sizes"]:
            continue
        size = int(next(iter(info["sizes"])).split("x")[0])
        res[kind] = {"perPatch": size, "texelCentred": count * size, "sharedEdge": count * (size - 1) + 1,
                     "texelSpacingM": th["patchSize"] * th["primaryWorldScale"][0] / size}
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("mod")
    ap.add_argument("--level", action="append")
    ap.add_argument("--json")
    ap.add_argument("--no-images", action="store_true")
    ap.add_argument("--budget-mb", type=float, default=192.0)
    args = ap.parse_args()

    levels_dir = os.path.join(args.mod, "Levels")
    report = {}
    for level in sorted(os.listdir(levels_dir), key=str.lower):
        if args.level and level.lower() not in [l.lower() for l in args.level]:
            continue
        server = os.path.join(levels_dir, level, "server.zip")
        client = os.path.join(levels_dir, level, "client.zip")
        if not (os.path.exists(server) and os.path.exists(client)):
            continue
        entry = {}
        with zipfile.ZipFile(server) as z:
            entry["cluster"] = cluster_census(z, zip_names(z), level)
        with zipfile.ZipFile(client) as z:
            names = zip_names(z)
            entry["terrain"] = terrain_header(z, names)
            raw = read_member(z, names, "terraindata.raw")
            if raw is not None and entry["cluster"]:
                parsed = parse_terraindata(raw)
                entry["ringDrawn"] = ring_census(entry["cluster"], parsed) if "error" not in parsed \
                    else {"error": parsed["error"]}
            drop_heights(entry["cluster"])
            entry["maps"] = maps_census(z, names, not args.no_images, args.budget_mb)
        entry["stitched"] = stitched(entry)
        report[level] = entry
        print_level(level, entry)
        sys.stdout.flush()
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1, default=list)


def print_level(level, e):
    c, t = e["cluster"], e["terrain"]
    print("== %s" % level)
    if c:
        print("  cluster %s x %s m, sea %s, %d tiles" % (c["clusterSize"], c["heightmapSize"],
                                                       c["seaWaterLevel"], len(c["tiles"])))
        shapes = collections.Counter()
        for tile in c["tiles"]:
            primary = tuple(tile["sector"]) == (0, 0)
            shapes["%s %sx%s scale %s %d-bit extent %s" % (
                "primary" if primary else "ring", tile["size"][0], tile["size"][1],
                "/".join("%g" % v for v in tile["scale"]), tile["bits"], tile.get("extent"))] += 1
        for s, n in shapes.items():
            print("    %d x %s" % (n, s))
        for tile in c["tiles"]:
            if tuple(tile["sector"]) == (0, 0):
                print("    primary world %s, heights %s" % (tile.get("world"), tile.get("heightRange")))
        prim = [s for s in c["seams"] if s["primary"]]
        ring = [s for s in c["seams"] if not s["primary"]]
        for name, group in (("primary-ring", prim), ("ring-ring", ring)):
            if group:
                gaps = [s for s in group if "gap" in s]
                ok = [s for s in group if "gap" not in s]
                print("    seams %s: %d, max diff %.3f m, mean %.3f m%s" % (
                    name, len(group), max([s["maxDiff"] for s in ok] or [0]),
                    np.mean([s["meanDiff"] for s in ok]) if ok else 0,
                    ", %d with a gap" % len(gaps) if gaps else ""))
        if "primaryVsCoarse" in c:
            p = c["primaryVsCoarse"]
            print("    primary vs its %g-sample downsample: max %.2f m, p99 %.2f m, mean %.3f m" % (
                c["ringStepInPrimarySamples"], p["maxDiff"], p["p99"], p["mean"]))
    rd = e.get("ringDrawn")
    if rd:
        if "error" in rd:
            print("    retail ring: %s" % rd["error"])
        else:
            o = rd.get("outerEdge")
            if o:
                print("    retail ring (%d patches), outer edge: %d vertices, largest height drawn %.2f m" % (
                    rd["patches"], o["n"], o["maxHeight"]))
            for key, label in (("all", "every vertex but the outer edge vs the cluster's ring"),
                               ("innerVsPrimary", "inner edge vs the primary"),
                               ("innerVsRing", "inner edge vs the ring tile")):
                s = rd.get(key)
                if s:
                    print("    retail ring (%d patches), %s: %d vertices, max %.2f m, p99 %.2f m, mean %.3f m, "
                          "%.1f %% over 1 m" % (rd["patches"], label, s["n"], s["max"], s["p99"], s["mean"],
                                                100 * s["over1m"]))
    if t:
        print("  terraindata v%d: patch %d x %d, scales %s / %s, detailmap %d, colormap %d" % (
            t["version"], t["patchSize"], t["patchCount"],
            "/".join("%g" % v for v in t["primaryWorldScale"]),
            "/".join("%g" % v for v in t["secondaryWorldScale"]),
            t["detailmapSize"], t["colormapSize"]))
    for kind, info in sorted(e["maps"].items()):
        if kind == "weights":
            continue
        edges = info.get("edges")
        print("    %-13s %4d  %s%s%s" % (kind, info.get("count", 0), info.get("sizes"),
                                      " grid %s" % info["grid"] if "grid" in info else "",
                                      "  edges seam %.2f block %.2f inner %.2f (%d pairs)" % (
                                          edges["seam"], edges["block"], edges["inner"], edges["pairs"]) if edges else ""))
    w = e["maps"].get("weights")
    if w:
        print("    weights: %d patches, layers per texel %s, sum %s" % (
            w["patchesWithDetailMaps"], w["layersPerTexel"],
            {k: round(v, 3) for k, v in w["sum"].items()}))


if __name__ == "__main__":
    main()
