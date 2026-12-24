"""Prepara los edificios, árboles y objetos descargados (modelos_descarga.py y ciudad_descarga.py) para la ciudad:

    blender -b -P gpu/tools/modelos_prepara.py -- assets/ciudad [nombre...]

De cada uno hace assets/ciudad/listos/<nombre>.glb: una malla a tamaño real, apoyada en y = 0. Los edificios quedan con la fachada en
z = 0 mirando a +z; lo demás, centrado. Los modelos que traen varias cosas se separan (nombre_0, nombre_1...). lista.txt dice de qué
clase es cada uno (CityKind) y cuántas veces entra en el sorteo.
"""
import json
import math
import os
import re
import struct
import sys
import tempfile

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector

M, P = "modelos/{0}.glb", "{0}/{0}.gltf"
# nombre: archivo, clase, tamaño ("h" alto, "w" ancho o "l" el lado mayor, en metros; None: como viene), giro en grados (que la fachada
# mire a -y de Blender), triángulos, y además: fuera (materiales u objetos que sobran), solo (los que se quedan), grupos (se separa),
# recto (endereza un escaneado torcido), veces.
TABLE = {
    # Casas y locales
    "casa_baja": dict(kind="Casa", yaw=0, tris=9000, times=2), "casa_chapa": dict(kind="Casa", yaw=0, tris=9000, flat=True),
    "casa_gris": dict(kind="Casa", size=("h", 6.0), yaw=90, tris=9000, drop="ground", times=3), "casa_madera": dict(kind="Casa", size=("w", 9.5), yaw=0, tris=14000, drop="Ground", times=2),
    "casa_porche": dict(kind="Casa", size=("h", 6.4), yaw=0, tris=24000, times=3), "casa_verde": dict(kind="Casa", size=("h", 8.6), yaw=0, tris=50000, drop="Site_Found", times=2),
    "casa_mural": dict(kind="Local", size=("h", 8.0), yaw=0, tris=70000, straight=True), "nave_vieja": dict(kind="Local", size=("h", 6.0), yaw=0, tris=49000, straight=True, times=2),
    "local_tienda": dict(kind="Local", size=("h", 11.5), yaw=0, tris=5000, times=2), "local_ladrillo": dict(kind="Local", size=("h", 11.0), yaw=0, tris=9000, times=2),
    "local_grafiti": dict(kind="Local", size=("h", 4.8), yaw=0, tris=9000, flat=True), "nave_ladrillo": dict(kind="Local", size=("h", 12.0), yaw=0, tris=50000, times=2),
    "almacen": dict(kind="Local", size=("h", 9.0), yaw=0, tris=9000, drop="wire_"), "edificio_escalera": dict(kind="Pisos", size=("h", 20.0), yaw=0, tris=16000, flat=True, times=2),
    "edificio_katz": dict(kind="Pisos", size=("h", 21.0), yaw=0, tris=20000, flat=True, times=2), "bloque_viejo": dict(kind="Pisos", size=("h", 17.5), yaw=0, tris=110000, times=2),
    # Árboles y plantas
    "arbol_claro": dict(kind="Arbol", size=("h", 9.5), tris=40000, times=2), "arbol_flor": dict(kind="ArbolFlor", size=("h", 7.2), tris=60000, times=1),
    "arbol_urbano": dict(kind="Arbol", size=("h", 10.0), tris=70000, times=2), "arbol_viejo": dict(kind="Arbol", size=("h", 9.0), tris=80000),
    "arboles_dos": dict(kind="Arbol", size=("h", 10.5), tris=130000, groups=True), "robles": dict(kind="Arbol", size=("h", 8.5), tris=20000, groups=True),
    "jacaranda_tree": dict(file=P, kind="Arbol", size=("h", 9.0), tris=170000, times=2), "pino": dict(kind="Arbol", size=("h", 14.0), tris=20000),
    "follaje": dict(kind="Mata", tris=9000, groups=True, size=("k", 1.0)), "pachira_aquatica_01": dict(file=P, kind="Mata", tris=40000, groups=True),
    "calathea_orbifolia_01": dict(file=P, kind="Mata", tris=9000, groups=True, size=("k", 1.5)), "anthurium_botany_01": dict(file=P, kind="Mata", tris=9000, groups=True, size=("k", 1.4)),
    "weed_plant_02": dict(file=P, kind="Hierba", tris=9000, groups=True),
    # Mobiliario
    "banco_largo": dict(kind="Banco", size=("l", 2.6), yaw=0, tris=9000, times=2), "banco_hierro": dict(kind="Banco", size=("l", 1.7), yaw=0, tris=16000, times=2),
    "contenedor": dict(kind="Contenedor", size=("k", 0.0315), tris=9000, groups=True), "cubos_reciclar": dict(kind="Cubo", size=("k", 0.0095), tris=9000, groups=True),
    "cubos": dict(kind="Cubo", size=("k", 0.0088), tris=9000, groups=True), "mesas_picnic": dict(kind="Mesa", size=("k", 0.026), tris=9000, groups=True),
    "carrito": dict(kind="Carrito", tris=9000), "barreras": dict(kind="Obra", tris=9000, groups=True), "conos": dict(kind="Obra", tris=12000, groups=True),
    "refrescos": dict(kind="Refrescos", size=("h", 1.85), tris=9000, groups=True), "periodicos": dict(kind="Prensa", size=("h", 1.25), tris=9000),
    "valla_madera": dict(kind="Valla", size=("h", 1.7), tris=9000, groups=True, along=True), "modular_chainlink_fence": dict(file=P, kind="Alambrada", tris=20000, groups=True, along=True),
    "modular_electricity_poles": dict(file=P, kind="Poste", tris=40000, groups=True), "valla_anuncio": dict(kind="Anuncio", size=("h", 11.0), tris=12000),
    "barca": dict(kind="Barca", size=("l", 6.8), tris=12000), "cartel_motel": dict(kind="Anuncio", size=("h", 9.0), yaw=90, tris=12000),
    "utility_box_02": dict(file=P, kind="Armario", tris=9000), "wooden_picnic_table": dict(file=P, kind="Mesa", tris=11000, times=2),
}
BUILDINGS = ("Casa", "Local", "Pisos")
GLASS = ("glass", "vetri")


def bounds(objs):
    lo, hi = Vector((1e9,) * 3), Vector((-1e9,) * 3)
    for o in objs:
        for v in o.data.vertices:
            p = v.co
            for k in range(3):
                lo[k], hi[k] = min(lo[k], p[k]), max(hi[k], p[k])
    return lo, hi


def principled(m):
    for n in m.node_tree.nodes if m.use_nodes else []:
        if n.type == "BSDF_PRINCIPLED":
            return n
    return None


def join(objs):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
        for i, uv in enumerate(o.data.uv_layers):
            uv.name = f"UV{i}"
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    return bpy.context.view_layer.objects.active


def clusters(objs, gap):
    boxes = [(o, *bounds([o])) for o in objs]
    left, out = boxes[:], []
    while left:
        o, lo, hi = left.pop()
        group = [o]
        grown = True
        while grown:
            grown = False
            for b in left[:]:
                if all(b[1][k] <= hi[k] + gap and b[2][k] >= lo[k] - gap for k in (0, 1)):
                    group.append(b[0])
                    lo = Vector(map(min, lo, b[1]))
                    hi = Vector(map(max, hi, b[2]))
                    left.remove(b)
                    grown = True
        out.append(group)
    return sorted(out, key=lambda g: tuple(round(x, 2) for x in bounds(g)[0]))


def thin(o, limit):
    import random
    rnd = random.Random(7)
    tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
    leaf = {i for i, m in enumerate(o.data.materials) if m and m.blend_method != "OPAQUE"}
    if tris > limit and leaf:
        bm = bmesh.new()
        bm.from_mesh(o.data)
        leaves = [f for f in bm.faces if f.material_index in leaf]
        count = sum(len(f.verts) - 2 for f in leaves)
        keep = max(0.12, limit * 0.7 / max(count, 1))
        if keep < 1:
            grow, seen, dead = min(1.7, keep ** -0.5), set(), []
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
                if rnd.random() > keep:
                    dead += island
                else:
                    vs = {v for g in island for v in g.verts}
                    c = sum((v.co for v in vs), Vector()) / len(vs)
                    for v in vs:
                        v.co = c + (v.co - c) * grow
            bmesh.ops.delete(bm, geom=dead, context="FACES")
            bm.to_mesh(o.data)
        bm.free()
    tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
    if tris > limit * 1.1:
        d = o.modifiers.new("menos", "DECIMATE")
        d.ratio = limit / tris
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_apply(modifier="menos")


def cutout(img):
    """Hay texturas de hojas sobre fondo negro y sin transparencia: el recorte se saca de ese negro, y el
    color de las hojas se extiende por el fondo para que los bordes no queden oscuros. None si no lo es."""
    w, h = img.size
    if w != h or w & (w - 1):
        return None
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)
    top = px[..., :3].max(-1)
    if px[..., 3].min() < .9 or (top < .02).mean() < .25:
        return None
    alpha = np.clip((top - .045) / .06, 0, 1)
    solid = (top > .13).astype(np.float32)
    # Media de lo opaco a cada escala, y al volver se rellena lo vacío con la escala de encima.
    levels = [(px[..., :3] * solid[..., None], solid)]
    while levels[-1][1].shape[0] > 2:
        c, a = levels[-1]
        levels.append((sum(c[i::2, j::2] for i in (0, 1) for j in (0, 1)), sum(a[i::2, j::2] for i in (0, 1) for j in (0, 1))))
    fill = levels[-1][0] / np.maximum(levels[-1][1], 1e-6)[..., None]
    for c, a in reversed(levels[:-1]):
        fill = fill.repeat(2, 0).repeat(2, 1)
        k = np.minimum(a, 1)[..., None]
        fill = k * c / np.maximum(a, 1e-6)[..., None] + (1 - k) * fill
    out = np.concatenate([fill, alpha[..., None]], -1).astype(np.float32)
    i = bpy.data.images.new("recorte", w, h, alpha=True)
    i.alpha_mode = "CHANNEL_PACKED"
    i.pixels.foreach_set(out.ravel())
    i.update()
    i.pack()
    return i


def old_materials(path):
    """Los materiales de tipo especular / brillo, que Blender ya no lee: su textura se saca del propio archivo."""
    if not path.endswith(".glb"):
        return
    with open(path, "rb") as f:
        head = f.read(20)
        info = json.loads(f.read(struct.unpack("<I", head[12:16])[0]))
        f.read(8)
        data = f.read()
    folder = tempfile.mkdtemp()
    images = {}

    def image(tex):
        i = info["textures"][tex["index"]]["source"]
        if i not in images:
            im = info["images"][i]
            v = info["bufferViews"][im["bufferView"]]
            to = f"{folder}/{i}." + ("jpg" if "jpeg" in im.get("mimeType", "") else "png")
            with open(to, "wb") as out:
                out.write(data[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]])
            images[i] = bpy.data.images.load(to)
            images[i].pack()
        return images[i]

    for g in info["materials"]:
        sg = g.get("extensions", {}).get("KHR_materials_pbrSpecularGlossiness")
        m = bpy.data.materials.get(g.get("name", ""))
        if not sg or not m:
            continue
        m.use_nodes = True
        t = m.node_tree
        t.nodes.clear()
        p, o = t.nodes.new("ShaderNodeBsdfPrincipled"), t.nodes.new("ShaderNodeOutputMaterial")
        t.links.new(p.outputs[0], o.inputs[0])
        p.inputs["Base Color"].default_value = (*sg.get("diffuseFactor", [1, 1, 1, 1])[:3], 1)
        p.inputs["Metallic"].default_value = 0
        p.inputs["Roughness"].default_value = 0.35 if "metal" in m.name.lower() else 0.75
        mode = g.get("alphaMode", "OPAQUE")
        m.blend_method = "OPAQUE" if mode == "OPAQUE" else "BLEND" if mode == "BLEND" else "CLIP"
        if "diffuseTexture" in sg:
            n = t.nodes.new("ShaderNodeTexImage")
            n.image = image(sg["diffuseTexture"])
            t.links.new(n.outputs["Color"], p.inputs["Base Color"])
            if mode != "OPAQUE":
                t.links.new(n.outputs["Alpha"], p.inputs["Alpha"])
        elif mode == "BLEND":
            p.inputs["Alpha"].default_value = sg.get("diffuseFactor", [1, 1, 1, 1])[3]
        if "normalTexture" in g:
            n, k = t.nodes.new("ShaderNodeTexImage"), t.nodes.new("ShaderNodeNormalMap")
            n.image = image(g["normalTexture"])
            n.image.colorspace_settings.name = "Non-Color"
            t.links.new(n.outputs["Color"], k.inputs["Color"])
            t.links.new(k.outputs["Normal"], p.inputs["Normal"])


def prepare(root, name, t):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=f"{root}/" + t.get("file", M).format(name))
    old_materials(f"{root}/" + t.get("file", M).format(name))
    objs = [o for o in bpy.context.scene.objects if o.type == "MESH" and len(o.data.polygons)]
    drop = re.compile(t["drop"], re.I) if "drop" in t else None
    kept = []
    for o in objs:
        w = Matrix(o.matrix_world)
        o.data = o.data.copy()
        o.modifiers.clear()
        o.parent = None
        o.matrix_world = Matrix()
        o.data.transform(w)
        if w.determinant() < 0:
            o.data.flip_normals()
        if not o.data.materials or (drop and any(m and drop.match(m.name) for m in o.data.materials)):
            continue
        kept.append(o)
    for m in bpy.data.materials:
        p = principled(m)
        if not p:
            continue
        if t.get("file") == P and p.inputs["Base Color"].links and (m.blend_method != "OPAQUE" or t["kind"] in ("Arbol", "Mata", "Hierba")):
            node = p.inputs["Base Color"].links[0].from_node
            cut = cutout(node.image) if node.type == "TEX_IMAGE" else None # los de Poly Haven traen las hojas sobre negro
            if cut:
                node.image = cut
                m.node_tree.links.new(node.outputs["Alpha"], p.inputs["Alpha"])
                m.blend_method = "CLIP"
        glass = any(g in m.name.lower() for g in GLASS)
        a = p.inputs["Alpha"]
        if glass or (m.blend_method == "BLEND" and not a.links and a.default_value < 0.8):
            for s in ("Base Color", "Roughness", "Metallic", "Alpha"): # en la ciudad los cristales opacos y pulidos se leen mejor
                for l in list(p.inputs[s].links):
                    m.node_tree.links.remove(l)
            p.inputs["Base Color"].default_value = (0.025, 0.030, 0.034, 1)
            p.inputs["Roughness"].default_value = 0.03
            p.inputs["Metallic"].default_value = 0
            a.default_value = 1
            m.blend_method = "OPAQUE"
            m.name = "vidrio " + m.name
        elif m.blend_method != "OPAQUE" and not a.links:
            m.blend_method = "OPAQUE"
        elif m.blend_method != "OPAQUE":
            m.blend_method = "CLIP"
            if t["kind"] in ("Arbol", "ArbolFlor", "Mata", "Hierba"):
                m.name = "hoja " + m.name
    if t.get("groups"):
        if len(kept) == 1: # todo en una malla: por piezas sueltas
            bpy.ops.object.select_all(action="DESELECT")
            kept[0].select_set(True)
            bpy.context.view_layer.objects.active = kept[0]
            bpy.ops.mesh.separate(type="LOOSE")
            kept = [o for o in bpy.context.scene.objects if o.type == "MESH" and o.select_get()]
        lo, hi = bounds(kept)
        groups = clusters(kept, 0.002 * (hi - lo).length)
    else:
        groups = [kept]
    lines = []
    for n, g in enumerate(groups):
        o = join(g)
        me = o.data
        if t.get("flat"): # fuera la peana
            lo, hi = bounds([o])
            bm = bmesh.new()
            bm.from_mesh(me)
            area = (hi.x - lo.x) * (hi.y - lo.y)
            bad = [f for f in bm.faces if max(v.co.z for v in f.verts) < lo.z + 0.06 * (hi.z - lo.z) and (f.calc_area() > 0.004 * area)]
            bmesh.ops.delete(bm, geom=bad, context="FACES")
            bmesh.ops.delete(bm, geom=[v for v in bm.verts if not v.link_faces], context="VERTS")
            bm.to_mesh(me)
            bm.free()
        if t.get("straight"): # el giro que da la caja más pequeña
            pts = [(v.co.x, v.co.y) for v in list(me.vertices)[:: max(1, len(me.vertices) // 4000)]]
            best = min(range(-45, 45), key=lambda a: (lambda c, s: (max(x * c - y * s for x, y in pts) - min(x * c - y * s for x, y in pts)) * (max(x * s + y * c for x, y in pts) - min(x * s + y * c for x, y in pts)))(math.cos(math.radians(a)), math.sin(math.radians(a))))
            me.transform(Matrix.Rotation(math.radians(best), 4, "Z"))
        me.transform(Matrix.Rotation(math.radians(t.get("yaw", 0)), 4, "Z"))
        lo, hi = bounds([o])
        d = hi - lo
        if t.get("along") and d.y > d.x: # a lo largo de x
            me.transform(Matrix.Rotation(math.radians(90), 4, "Z"))
            lo, hi = bounds([o])
            d = hi - lo
        how, size = t.get("size") or ("k", 1.0)
        k = size if how == "k" else size / {"h": d.z, "w": d.x, "l": max(d.x, d.y)}[how]
        front = t["kind"] in BUILDINGS
        co = [v.co for v in me.vertices]
        if t["kind"] in ("Arbol", "ArbolFlor", "Mata"): # el pie, en el origen (algunos traen raíces bajo tierra)
            foot = [c for c in co if c.z < lo.z + 0.06 * d.z]
            at = sum(foot, Vector()) / len(foot)
            base = lo.z + (0.10 * d.z if name in ("arboles_dos", "arbol_viejo", "arbol_urbano") else 0)
            me.transform(Matrix.Scale(k, 4) @ Matrix.Translation(Vector((-at.x, -at.y, -base))))
        else:
            me.transform(Matrix.Scale(k, 4) @ Matrix.Translation(Vector((-(lo.x + hi.x) / 2, -lo.y if front else -(lo.y + hi.y) / 2, -lo.z))))
        if max(d) * k < 0.12 or len(me.polygons) < 4:
            bpy.data.objects.remove(o)
            continue
        thin(o, t["tris"])
        for p in me.polygons:
            p.use_smooth = p.use_smooth
        out = name if len(groups) == 1 else f"{name}_{n}"
        bpy.ops.object.select_all(action="DESELECT")
        o.select_set(True)
        for img in bpy.data.images:
            if max(img.size) > 1024:
                img.scale(min(img.size[0], 1024), min(img.size[1], 1024))
                img.pack()
        os.makedirs(root + "/listos", exist_ok=True)
        bpy.ops.export_scene.gltf(filepath=f"{root}/listos/{out}.glb", export_format="GLB", use_selection=True, export_apply=True, export_animations=False)
        lines.append(f"{out} {t['kind']} {t.get('times', 1)}")
        print(f"MODELO {out}: {t['kind']} {d.x * k:.2f} x {d.y * k:.2f} x {d.z * k:.2f} m, {sum(len(p.vertices) - 2 for p in o.data.polygons)} triángulos", flush=True)
    return lines


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    root, only = args[0].rstrip("/"), args[1:]
    path, table = root + "/listos/lista.txt", {}
    if os.path.exists(path):
        for l in open(path):
            table.setdefault(re.sub(r"_\d$|_1\d$", "", l.split()[0]) if l.split()[0] not in TABLE else l.split()[0], []).append(l.strip())
    for name in only or TABLE:
        try:
            table[name] = prepare(root, name, TABLE[name])
        except Exception as e: # que uno falle no estropea los demás
            print(f"AVISO {name}: {e}", flush=True)
            continue
        with open(path, "w") as f:
            f.write("\n".join(l for v in table.values() for l in v) + "\n")


main()
