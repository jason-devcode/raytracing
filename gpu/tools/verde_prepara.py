"""Prepara las plantas de la ciudad con Blender: las palmeras de assets/ciudad/palmeras (coches_descarga.py) y los árboles, arbustos
y flores escaneados que ya usa el jardín del estudio (assets/estudio).

    blender -b -P gpu/tools/verde_prepara.py -- assets [nombre...]

Cada una queda en assets/ciudad/verde/<nombre>.glb: de pie en el origen, a su tamaño, con el follaje aligerado y texturas de 1024.
Los materiales que son hoja (dejan pasar la luz) se llaman "hoja ...".
"""
import os
import random
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

# nombre: (archivo, alto en metros, piezas que se quedan, triángulos como mucho)
PALMS = {"palmera_coco": ("cocotero", 10.5, ""), "palmera_datil": ("datilera", 8.6, ""), "palmera_abanico": ("abanico", 5.6, ""),
         "palmera_real1": ("reales", 12.0, "tree_001"), "palmera_real2": ("reales", 16.5, "tree_002")}
PLANTS = {"arbol_isla": (["arbol0"], 6.8, 150000), "arbol_copa": (["acacia0"], 7.6, 170000), "arbusto_a": (["lucida4"], 1.15, 28000),
          "arbusto_b": (["lucida3"], 1.6, 40000), "arbusto_c": (["laurel2"], 1.9, 45000), "arbusto_d": (["rooibos0"], 0.75, 14000)}
# Macizos: varias matas pequeñas juntas.
BEDS = {"flores_a": (["gazania0", "gazania1", "gazania2", "gazania3", "gazania4"], 26, 1.7), "flores_b": (["vinca1", "vinca2", "vinca3", "vinca4"], 22, 1.9),
        "flores_c": (["celidonia0", "celidonia1", "lirio0", "lirio1", "lirio2", "gazania3"], 34, 1.6), "helechos": (["helecho1", "helecho2", "helecho0"], 7, 1.25)}


def load(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before and o.type == "MESH"]


def join(objs):
    for o in objs:
        w = Matrix(o.matrix_world)
        o.data = o.data.copy()
        o.parent = None
        o.matrix_world = Matrix()
        o.data.transform(w)
        for i, uv in enumerate(o.data.uv_layers):
            uv.name = f"UV{i}"
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    return bpy.context.view_layer.objects.active


def is_leaf(m):
    return m.blend_method != "OPAQUE" or any(k in m.name.lower() for k in ("leaf", "leaves", "frond", "lea"))


def thin(o, limit, seed):
    """Quita hojas sueltas al azar y agranda las que quedan, hasta que haya limit triángulos."""
    tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
    if tris <= limit:
        return
    rnd = random.Random(seed)
    leaf = {i for i, m in enumerate(o.data.materials) if m and is_leaf(m)}
    bm = bmesh.new()
    bm.from_mesh(o.data)
    leaves = [f for f in bm.faces if f.material_index in leaf]
    keep = max(0.10, (limit * 0.75) / max(1, sum(len(f.verts) - 2 for f in leaves)))
    grow = min(1.75, (1 / keep) ** 0.5) if keep < 1 else 1
    seen, dead = set(), []
    for f in leaves:
        if f in seen:
            continue
        island, todo = [], [f]
        seen.add(f)
        while todo:
            g = todo.pop()
            island.append(g)
            for e in g.edges:
                for n in e.link_faces:
                    if n not in seen and n.material_index in leaf:
                        seen.add(n)
                        todo.append(n)
        if keep < 1 and rnd.random() > keep:
            dead += island
        elif grow > 1:
            vs = {v for g in island for v in g.verts}
            c = sum((v.co for v in vs), Vector()) / len(vs)
            for v in vs:
                v.co = c + (v.co - c) * grow
    bmesh.ops.delete(bm, geom=dead, context="FACES")
    bm.to_mesh(o.data)
    bm.free()
    tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
    if tris > limit * 1.15:
        d = o.modifiers.new("menos", "DECIMATE")
        d.ratio = limit / tris
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_apply(modifier="menos")


def slim(o, factor):
    """Adelgaza el tronco alrededor de su propio eje, rebanada a rebanada (las hojas no)."""
    bark = {i for i, m in enumerate(o.data.materials) if not is_leaf(m) and any(k in m.name.lower() for k in ("bark_01", "tree_0mat", "tree_2mat"))}
    vs = {v for p in o.data.polygons if p.material_index in bark for v in p.vertices}
    zs = [o.data.vertices[v].co.z for v in vs]
    lo, step = min(zs), (max(zs) - min(zs)) / 24
    slices = {}
    for v in vs:
        slices.setdefault(int((o.data.vertices[v].co.z - lo) / step), []).append(o.data.vertices[v].co.copy())
    mid = {k: sum(c, Vector()) / len(c) for k, c in slices.items()}
    for v in vs:
        co = o.data.vertices[v].co
        t = (co.z - lo) / step
        k = int(t)
        a, b = mid[k], mid.get(k + 1, mid[k])
        c = a.lerp(b, min(1, max(0, t - k - 0.5))) if b is not a else a
        co.x, co.y = c.x + (co.x - c.x) * factor, c.y + (co.y - c.y) * factor


def finish(o, height, out, name):
    co = [v.co for v in o.data.vertices]
    lo = min(c.z for c in co)
    hi = max(c.z for c in co)
    foot = [c for c in co if c.z < lo + 0.03 * (hi - lo)]
    at = sum(foot, Vector()) / len(foot)
    k = height / (hi - lo) if height else 1
    o.data.transform(Matrix.Scale(k, 4) @ Matrix.Translation(Vector((-at.x, -at.y, -lo))))
    for m in o.data.materials:
        if is_leaf(m):
            m.blend_method = "CLIP"
            m.name = "hoja " + m.name
        else:
            m.blend_method = "OPAQUE"
    for img in bpy.data.images:
        if max(img.size) > 1024:
            img.scale(min(img.size[0], 1024), min(img.size[1], 1024))
            img.pack()
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    os.makedirs(out, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=f"{out}/{name}.glb", export_format="GLB", use_selection=True, export_apply=True, export_animations=False)
    print(f"PLANTA {name}: {sum(len(p.vertices) - 2 for p in o.data.polygons)} triángulos, {[m.name for m in o.data.materials]}", flush=True)


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    root, only = args[0].rstrip("/"), args[1:]
    out = root + "/ciudad/verde"
    for name in only or [*PALMS, *PLANTS, *BEDS]:
        bpy.ops.wm.read_factory_settings(use_empty=True)
        if name in PALMS:
            file, height, part = PALMS[name]
            objs = load(f"{root}/ciudad/palmeras/{file}.glb")
            o = join([o for o in objs if part in o.name.lower()])
            slim(o, {"palmera_datil": 0.62, "palmera_real1": 0.55, "palmera_real2": 0.60}.get(name, 0.9))
            finish(o, height, out, name)
        elif name in PLANTS:
            files, height, limit = PLANTS[name]
            o = join(load(f"{root}/estudio/estudio_{files[0]}.glb"))
            thin(o, limit, 5)
            finish(o, height, out, name)
        else:
            files, count, scale = BEDS[name]
            rnd = random.Random(name)
            kinds = [join(load(f"{root}/estudio/estudio_{f}.glb")) for f in files]
            all_ = []
            for i in range(count):
                src = kinds[rnd.randrange(len(kinds))]
                o = src.copy()
                o.data = src.data.copy()
                bpy.context.scene.collection.objects.link(o)
                a, r = i * 2.4, 0.60 * ((i + 0.5) / count) ** 0.5
                k = scale * rnd.uniform(0.85, 1.35)
                import math
                o.data.transform(Matrix.Translation(Vector((r * math.cos(a) * 1.25, r * math.sin(a), 0))) @ Matrix.Rotation(rnd.uniform(0, 6.28), 4, "Z") @ Matrix.Scale(k, 4))
                all_.append(o)
            for k in kinds:
                bpy.data.objects.remove(k)
            finish(join(all_), 0, out, name)


main()
