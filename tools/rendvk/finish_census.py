#!/usr/bin/env python3
"""Survey what retail's finish takes from the content (rend-rewrite M6.1, the finish census).

For each level under <mod dir>/Levels, from server.zip and client.zip, as the game reads them:

- Sun and sky: Sky.con's light manager colours and sun direction, the flare's direction and
  texture, the dome's textures and cloud layers.
- Fog and draw range: Renderer.fogColor and Renderer.fogStartEndAndBase, the water fog, and
  GameLogic.MaximumLevelViewDistance. Retail's fog (RaCommon.fx calcFog) keeps
  f = max((end - base d) / (end - start), w) - ((d - start) / (end - start))^3 of the surface at view
  depth d, clamped to [0, 1]; the report gives the depth where the fog reaches 50 % and 90 %, and
  the fog at 100 m.
- Baked light: the terrain's lightmaps and the statics' lightmap atlases (count, size, format), and
  over the terrain's lightmaps the green channel (retail's baked sun visibility): its mean and the
  share of texels below 0.5.
- Placed lights and glows: objects in StaticObjects.con whose template is a LightSource, carries one
  (addTemplate), or draws an additive bundled mesh (a glow).

And over the shared archives:

- Light-source templates: type, dynamic, shadow flags, colour, attenuation, cone, the remaining
  flags; the templates that carry each one (addTemplate), so they group by what emits them.
- Bundled meshes with additive (alpha_one) materials: which meshes, and the templates using them.
- Static templates that set GeometryTemplate.glowing, and the flare sprite.

Usage:
  finish_census.py <mod dir> [--level NAME ...] [--json out.json]

Needs numpy and Pillow (for the lightmaps). Reads tools/rendvk/world_census.py and
mesh_materials.py.
"""

import argparse
import collections
import io
import json
import os
import re
import sys
import zipfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mesh_materials  # noqa: E402
from world_census import Archives, member, names_of  # noqa: E402

try:
    from PIL import Image
except ImportError:  # the lightmap statistics are skipped
    Image = None


def floats(text):
    return [float(x) for x in re.split(r"[/\s]+", text.strip()) if x]


def con_settings(text, wanted):
    """The last value of each wanted command (case-insensitive) in a .con text, ignoring the
    editor's branch (`if v_arg1 == BF2Editor` up to its `else`)."""
    out = {}
    skipping = False
    for raw in text.splitlines():
        line = raw.strip()
        low = line.lower()
        if low.startswith("if ") and "bf2editor" in low:
            skipping = True
            continue
        if skipping and (low == "else" or low.startswith("endif")):
            skipping = False
            continue
        if skipping or not line or low.startswith("rem"):
            continue
        parts = line.split(None, 1)
        key = parts[0].lower()
        if key in wanted:
            out[wanted[key]] = parts[1] if len(parts) > 1 else ""
    return out


SKY = {k.lower(): v for k, v in {
    "Lightmanager.skycolor": "skyColor", "Lightmanager.ambientcolor": "ambientColor",
    "Lightmanager.sunColor": "sunColor", "Lightmanager.sunSpecColor": "sunSpecColor",
    "Lightmanager.sunDirection": "sunDirection", "Lightmanager.staticSunColor": "staticSunColor",
    "Lightmanager.staticSkyColor": "staticSkyColor", "Lightmanager.effectSunColor": "effectSunColor",
    "Lightmanager.effectShadowColor": "effectShadowColor", "Lightmanager.enableSun": "enableSun",
    "terrain.sunColor": "terrainSunColor", "terrain.GIColor": "terrainGIColor",
    "Skydome.skyTexture": "skyTexture", "Skydome.hasCloudLayer": "cloudLayer",
    "Skydome.hasCloudLayer2": "cloudLayer2", "Skydome.flareTexture": "flareTexture",
    "Skydome.flareDirection": "flareDirection", "Skydome.domeRotation": "domeRotation",
    "Renderer.fogColor": "fogColor", "Renderer.fogStartEndAndBase": "fog",
    "renderer.waterFogColor": "waterFogColor", "renderer.waterFogStartEndAndBase": "waterFog",
    "GameLogic.MaximumLevelViewDistance": "viewDistance",
}.items()}


def fog_factor(fog, d):
    """The share of the surface's colour retail keeps at view depth d (1: no fog)."""
    start, end, base, floor = fog
    span = end - start
    t = max(0.0, (d - start) / span)
    close = max((end - base * d) / span, floor)
    return min(1.0, max(0.0, close - t ** 3))


def fog_depth(fog, amount):
    """The first depth (0.5 m steps, to 5 km) where the fog reaches `amount`, or None."""
    for i in range(10000):
        d = i * 0.5
        if 1.0 - fog_factor(fog, d) >= amount:
            return d
    return None


def lightmap_census(client, cnames):
    terrain = sorted(n for n in cnames if re.match(r"^lightmaps/tx\d\dx\d\d\.dds$", n))
    objects = sorted(n for n in cnames if re.match(r"^lightmaps/objects/.*\.dds$", n))
    out = {"terrainMaps": len(terrain), "objectAtlases": len(objects)}

    def header(n):
        data = member(client, cnames, n)
        if not data or data[:4] != b"DDS ":
            return None, data
        h, w = np.frombuffer(data[12:20], "<u4")
        flags, fourcc, bits = np.frombuffer(data[80:84], "<u4")[0], data[84:88], np.frombuffer(data[88:92], "<u4")[0]
        fmt = fourcc.decode("latin-1") if flags & 4 else "RGB%d" % bits
        return (int(w), int(h), fmt), data

    if terrain:
        out["terrainHeader"] = header(terrain[0])[0]
    if objects:
        out["objectHeader"] = header(objects[0])[0]
    if Image is not None and terrain:
        greens, reds, blues = [], [], []
        for n in terrain:
            _, data = header(n)
            try:
                img = np.asarray(Image.open(io.BytesIO(data)).convert("RGB")).astype(np.float32) / 255.0
            except Exception:
                continue
            reds.append(img[..., 0].ravel())
            greens.append(img[..., 1].ravel())
            blues.append(img[..., 2].ravel())
        if greens:
            g = np.concatenate(greens)
            r = np.concatenate(reds)
            b = np.concatenate(blues)
            out["terrainGreen"] = {"mean": float(g.mean()), "below50": float((g < 0.5).mean()),
                                   "below90": float((g < 0.9).mean())}
            out["terrainRed"] = {"mean": float(r.mean()), "above10": float((r > 0.1).mean())}
            out["terrainBlue"] = {"mean": float(b.mean())}
    return out


def placed_objects(text):
    """(template, position) of each Object.create in a StaticObjects.con text."""
    out, cur = [], None
    for line in text.splitlines():
        line = line.strip()
        m = re.match(r"(?i)^Object\.create\s+(\S+)", line)
        if m:
            cur = [m.group(1).lower(), None]
            out.append(cur)
            continue
        m = re.match(r"(?i)^Object\.absolutePosition\s+(\S+)", line)
        if m and cur:
            cur[1] = floats(m.group(1))
    return out


def level_census(mod_dir, level, kinds):
    d = os.path.join(mod_dir, "Levels", level)
    server = zipfile.ZipFile(os.path.join(d, "server.zip"))
    client = zipfile.ZipFile(os.path.join(d, "client.zip"))
    snames, cnames = names_of(server), names_of(client)
    out = {"level": level}
    settings = {}
    for n in sorted(snames):
        if n.endswith(".con") and not n.startswith("gamemodes/") and n != "staticobjects.con":
            settings.update(con_settings(member(server, snames, n).decode("latin-1"), SKY))
    out["sky"] = settings
    if "fog" in settings:
        fog = floats(settings["fog"])
        out["fogDepth50"] = fog_depth(fog, 0.5)
        out["fogDepth90"] = fog_depth(fog, 0.9)
        out["fogAt100"] = 1.0 - fog_factor(fog, 100.0)
        out["fogAtEnd"] = 1.0 - fog_factor(fog, fog[1])
    out["lightmaps"] = lightmap_census(client, cnames)
    placed = collections.Counter()
    text = member(server, snames, "StaticObjects.con")
    if text:
        for template, _ in placed_objects(text.decode("latin-1")):
            if template in kinds:
                placed[(kinds[template], template)] += 1
    out["placed"] = {"%s:%s" % k: n for k, n in placed.items()}
    return out


# ---------------------------------------------------------------- shared archives

def templates(archives):
    """Every ObjectTemplate.create across the archives: class, properties set on it (until the next
    create or activeSafe), and its addTemplate children. Also GeometryTemplate.create's class and the
    glowing flag."""
    objs, geoms = {}, {}
    for key, (z, real) in sorted(archives.entries.items()):
        if not key.endswith((".con", ".tweak")):
            continue
        cur = gcur = None
        for line in z.read(real).decode("latin-1").splitlines():
            line = line.strip()
            m = re.match(r"(?i)^ObjectTemplate\.(create|activeSafe)\s+(\S+)\s+(\S+)", line)
            if m:
                name = m.group(3).lower()
                cur = objs.setdefault(name, {"class": m.group(2).lower(), "props": {}, "children": [],
                                             "file": key})
                continue
            m = re.match(r"(?i)^GeometryTemplate\.create\s+(\S+)\s+(\S+)", line)
            if m:
                gcur = geoms.setdefault(m.group(2).lower(), {"class": m.group(1).lower(), "file": key})
                continue
            m = re.match(r"(?i)^GeometryTemplate\.(\w+)\s*(.*)$", line)
            if m and gcur is not None:
                gcur[m.group(1).lower()] = m.group(2).strip()
                continue
            m = re.match(r"(?i)^ObjectTemplate\.addTemplate\s+(\S+)", line)
            if m and cur is not None:
                cur["children"].append(m.group(1).lower())
                continue
            m = re.match(r"(?i)^ObjectTemplate\.(\w+)\s*(.*)$", line)
            if m and cur is not None:
                cur["props"][m.group(1).lower()] = m.group(2).strip()
    return objs, geoms


def light_census(objs):
    lights = {n: t for n, t in objs.items() if t["class"] == "lightsource"}
    parents = collections.defaultdict(list)
    for name, t in objs.items():
        for child in t["children"]:
            if child in lights:
                parents[child].append(name)
    rows = []
    for name, t in sorted(lights.items()):
        p = t["props"]
        rows.append({
            "name": name, "type": p.get("lighttype", "?"), "dynamic": p.get("isdynamic", "0"),
            "dynamicShadow": p.get("castsdynamicshadow", "0"), "staticShadow": p.get("castsstaticshadow", "0"),
            "colour": p.get("color", ""), "range1": p.get("attenuationrange1", ""),
            "range2": p.get("attenuationrange2", ""), "cone": p.get("coneangle1", ""),
            "perPixel": p.get("supportsperpixel", ""), "perVertex": p.get("supportspervertex", ""),
            "glow": p.get("supportsglow", ""), "projector": p.get("projectortexture", ""),
            "affectingType": p.get("affectingtype", ""), "lightmapped": p.get("affectlightmappedobjects", ""),
            "parents": parents.get(name, []), "file": t["file"],
        })
    return rows


def family(name):
    for prefix, label in (("em_muzz", "muzzle flash"), ("em_vexp", "vehicle explosion"), ("em_exp", "explosion"),
                          ("e_exp", "explosion"), ("em_", "other effect"), ("lightmap", "lightmap bake")):
        if name.startswith(prefix):
            return label
    return "object"


def bundled_additive(archives, objs, geoms):
    """Bundled meshes with an alpha_one material, and the object templates whose geometry they are."""
    by_geometry = collections.defaultdict(list)
    for name, t in objs.items():
        g = t["props"].get("geometry")
        if g:
            by_geometry[g.lower()].append(name)
    out = []
    failures = 0
    for key in sorted(archives.entries):
        if not key.endswith(".bundledmesh"):
            continue
        try:
            mesh = mesh_materials.parse_mesh(archives.read(key), "bundled")
        except Exception:
            failures += 1
            continue
        additive = [m for m in mesh["materials"] if "alpha_one" in m["technique"]]
        if not additive:
            continue
        geometry = key.rsplit("/", 2)[-3] if key.count("/") >= 2 else key
        base = os.path.splitext(key.rsplit("/", 1)[-1])[0]
        textures = sorted({mp.rsplit("/", 1)[-1].lower() for m in additive for mp in m["maps"]})
        out.append({"mesh": key, "geometry": base, "parts": len(additive),
                    "lod0Parts": sum(1 for m in additive if m["lod"] == 0),
                    "techniques": sorted({m["technique"] for m in additive}), "textures": textures,
                    "objects": sorted(by_geometry.get(base, []))[:6], "folder": geometry})
    return out, failures


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("mod_dir")
    ap.add_argument("--level", action="append")
    ap.add_argument("--json")
    args = ap.parse_args()

    archives = Archives(args.mod_dir)
    print("[finish_census] templates", file=sys.stderr, flush=True)
    objs, geoms = templates(archives)
    lights = light_census(objs)
    print("[finish_census] bundled additive materials", file=sys.stderr, flush=True)
    additive, additive_failures = bundled_additive(archives, objs, geoms)
    kinds = {}
    for a in additive:
        for o in a["objects"]:
            kinds[o] = "glow"
    # A template carries a light when a light is among its children, at any depth (a glow3 bundle
    # carries houselight_big, which carries houselight_big_lightsource).
    carriers = {row["name"] for row in lights}
    while True:
        more = {n for n, t in objs.items() if n not in carriers and carriers.intersection(t["children"])}
        if not more:
            break
        carriers |= more
    for name in carriers:
        if name in kinds:
            kinds[name] += " with a light"
        else:
            kinds[name] = "light carrier"
    for row in lights:
        kinds[row["name"]] = "light"
    levels = args.level or sorted(x for x in os.listdir(os.path.join(args.mod_dir, "Levels"))
                                  if os.path.isfile(os.path.join(args.mod_dir, "Levels", x, "server.zip")))
    result = {"levels": [], "lights": lights, "additive": additive, "additiveFailures": additive_failures}
    for level in levels:
        print("[finish_census] %s" % level, file=sys.stderr, flush=True)
        result["levels"].append(level_census(args.mod_dir, level, kinds))
    result["glowing"] = sorted(n for n, g in geoms.items() if g.get("glowing", "0") not in ("0", ""))
    result["flare"] = {n: t for n, t in geoms.items() if "flare" in n}
    if args.json:
        with open(args.json, "w") as f:
            json.dump(result, f, indent=1)
    report(result)


def fmt(v, digits=2):
    return "-" if v is None else ("%.*f" % (digits, v) if isinstance(v, float) else str(v))


def report(r):
    print("## Levels: sun, fog and draw range\n")
    print("| Level | Sun direction | Fog start/end/base/w | View | 50 % | 90 % | at 100 m | Water fog | Flare |")
    print("| ----- | ------------- | -------------------- | ---- | ---- | ---- | -------- | --------- | ----- |")
    for L in r["levels"]:
        s = L["sky"]
        print("| %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            L["level"], s.get("sunDirection", "-"), s.get("fog", "-"), s.get("viewDistance", "-"),
            fmt(L.get("fogDepth50"), 0), fmt(L.get("fogDepth90"), 0), fmt(L.get("fogAt100")),
            s.get("waterFog", "-"), "yes" if s.get("flareTexture") else "no"))
    print("\n## Levels: baked light\n")
    print("| Level | Terrain lightmaps | Format | Green mean | Green < 0.5 | Green < 0.9 | Red mean | Red > 0.1 | Object atlases | Placed lights and glows |")
    print("| ----- | ----------------- | ------ | ---------- | ----------- | ----------- | -------- | --------- | -------------- | ----------------------- |")
    for L in r["levels"]:
        m = L["lightmaps"]
        g, rd = m.get("terrainGreen", {}), m.get("terrainRed", {})
        h = m.get("terrainHeader")
        print("| %s | %d | %s | %s | %s | %s | %s | %s | %d | %s |" % (
            L["level"], m["terrainMaps"], "%dx%d %s" % h if h else "-", fmt(g.get("mean")), fmt(g.get("below50")),
            fmt(g.get("below90")), fmt(rd.get("mean")), fmt(rd.get("above10")), m["objectAtlases"],
            ", ".join("%s %d" % kv for kv in sorted(L["placed"].items())) or "-"))
    print("\n## Light-source templates\n")
    fam = collections.Counter()
    for row in r["lights"]:
        fam[(family(row["name"]), row["type"].lower(), row["dynamic"], row["dynamicShadow"])] += 1
    print("| Family | Type | Dynamic | Dynamic shadow | Templates |")
    print("| ------ | ---- | ------- | -------------- | --------- |")
    for (f, t, dyn, sh), n in sorted(fam.items()):
        print("| %s | %s | %s | %s | %d |" % (f, t, dyn, sh, n))
    print("\n| Template | Type | Dyn | Shadow d/s | Colour | Range 1/2 | Cone | Glow | Carried by |")
    print("| -------- | ---- | --- | ---------- | ------ | --------- | ---- | ---- | ---------- |")
    for row in r["lights"]:
        print("| %s | %s | %s | %s/%s | %s | %s/%s | %s | %s | %s |" % (
            row["name"], row["type"], row["dynamic"], row["dynamicShadow"], row["staticShadow"], row["colour"],
            row["range1"], row["range2"], row["cone"], row["glow"], ", ".join(row["parents"][:3])))
    print("\n## Bundled additive materials (alpha_one)\n")
    print("%d meshes (%d unreadable)" % (len(r["additive"]), r["additiveFailures"]))
    print("\n| Mesh | Parts (lod 0) | Textures | Objects |")
    print("| ---- | ------------- | -------- | ------- |")
    for a in r["additive"]:
        print("| %s | %d (%d) | %s | %s |" % (a["mesh"], a["parts"], a["lod0Parts"], ", ".join(a["textures"][:3]),
                                             ", ".join(a["objects"][:3])))
    print("\n## Glowing statics: %s" % (", ".join(r["glowing"]) or "none"))
    print("\n## Flare templates\n")
    for n, t in sorted(r["flare"].items()):
        print("- %s: %s" % (n, {k: v for k, v in t.items() if k != "file"}))


if __name__ == "__main__":
    main()
