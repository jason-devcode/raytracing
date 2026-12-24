"""Prepara los coches descargados (coches_descarga.py) para la ciudad. Se ejecuta con Blender:

    blender -b -P gpu/tools/coches_prepara.py -- assets/ciudad/coches [nombre...]

De cada modelo hace listos/<nombre>.glb: una sola malla a tamaño real, apoyada en y = 0 y mirando a +z, sin suelo ni motor, con
menos triángulos, texturas de 1024 como mucho, los cristales como cristal y la chapa lista para pintarla de cualquier color (el
material se llama "chapa"; si llevaba textura, su alfa dice qué es chapa y qué no). Los faros y pilotos van en listos/coches.txt.
"""
import json
import os
import struct
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector

# nombre: largo en metros, hacia dónde mira (0: ya bien, 180, 90...), si se puede repintar, materiales que sobran
COCHES = {
    "audi_rs5": (4.72, 0, True, ""), "autobus": (12.6, 180, False, "shadow"), "bmw_1": (4.24, 0, True, ""),
    "bmw_e30": (4.35, 0, True, ""), "buick": (5.27, 0, True, ""), "challenger": (5.02, 0, True, ""),
    "chevrolet_s10": (4.83, 0, True, ""), "civic": (4.18, 0, True, ""), "corvette": (4.63, 180, True, "Engine"),
    "evoque": (4.37, 0, True, ""), "grand_cherokee": (4.82, 0, True, "Motor"), "impala": (5.41, 270, False, ""),
    "mercedes_a45": (4.36, 180, True, ""), "mercedes_e": (4.88, 180, True, ""), "miata": (3.95, 0, True, ""),
    "mustang": (4.79, 0, True, "engine"), "oldsmobile": (5.28, 180, True, "M_Dome"), "policia": (5.45, 0, False, ""),
    "sprinter": (5.91, 0, True, ""), "taxi": (5.39, 0, False, ""), "tesla_3": (4.69, 180, True, ""),
    "vespa": (1.77, 180, True, ""), "vw_t2": (4.50, 0, False, "Ground"),
}
MAX_TRIS = 70000
GLASS = ("glass", "vitre", "vidro", "window", "glace", "trans")


def tree(obj):
    return Matrix(obj.matrix_world)


def principled(m):
    if not m.use_nodes:
        m.use_nodes = True
    for n in m.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED":
            return n
    m.node_tree.nodes.clear()
    n = m.node_tree.nodes.new("ShaderNodeBsdfPrincipled")
    o = m.node_tree.nodes.new("ShaderNodeOutputMaterial")
    m.node_tree.links.new(n.outputs[0], o.inputs[0])
    return n


def color_image(m):
    """La imagen que da el color, si la hay."""
    s = principled(m).inputs["Base Color"]
    todo = [l.from_node for l in s.links]
    while todo:
        n = todo.pop()
        if n.type == "TEX_IMAGE":
            return n
        for i in n.inputs:
            todo += [l.from_node for l in i.links]
    return None


def set_plain(m, color, rough, metal, transmission=0.0):
    p = principled(m)
    for name in ("Base Color", "Roughness", "Metallic", "Alpha"):
        for l in list(p.inputs[name].links):
            m.node_tree.links.remove(l)
    p.inputs["Base Color"].default_value = (*color, 1)
    p.inputs["Roughness"].default_value = rough
    p.inputs["Metallic"].default_value = metal
    p.inputs["Alpha"].default_value = 1
    p.inputs["Transmission Weight"].default_value = transmission
    m.blend_method = "OPAQUE"


def prepare(src, name, out):
    length, turn, paintable, drop = COCHES[name]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    path = f"{src}/{name}.glb"
    bpy.ops.import_scene.gltf(filepath=path)
    with open(path, "rb") as f:
        head = f.read(20)
        info = json.loads(f.read(struct.unpack("<I", head[12:16])[0]))
    scene = bpy.context.scene
    # Blender ya no lee los materiales de tipo especular / brillo: su color, a mano.
    for g in info["materials"]:
        sg = g.get("extensions", {}).get("KHR_materials_pbrSpecularGlossiness")
        m = bpy.data.materials.get(g.get("name", ""))
        if sg and m:
            spec = sum(sg.get("specularFactor", [0, 0, 0])) / 3
            c = sg.get("diffuseFactor", [1, 1, 1, 1])[:3]
            metal = 1.0 if spec > 0.4 else 0.0
            set_plain(m, sg.get("specularFactor", c)[:3] if metal else c, max(0.05, 1 - sg.get("glossinessFactor", 0.5)), metal)
            if g.get("alphaMode") == "BLEND":
                m.blend_method = "BLEND"
                principled(m).inputs["Alpha"].default_value = 0.3 if "Glass" in m.name else 1

    # Todo en una malla, en el mundo.
    meshes = [o for o in scene.objects if o.type == "MESH" and len(o.data.polygons)]
    for o in meshes:
        w = tree(o)
        o.data = o.data.copy()
        o.modifiers.clear()
        o.parent = None
        o.matrix_world = Matrix()
        o.data.transform(w)
        if w.determinant() < 0:
            o.data.flip_normals()
    bpy.ops.object.select_all(action="DESELECT")
    for o in meshes:
        o.select_set(True)
        for uv in o.data.uv_layers: # al juntarlas se casan por nombre
            uv.name = "UV" + str(list(o.data.uv_layers).index(uv))
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.object.join()
    car = bpy.context.view_layer.objects.active
    for o in list(scene.objects):
        if o != car:
            bpy.data.objects.remove(o)
    me = car.data

    # Fuera el suelo, las sombras pintadas y el motor.
    import bmesh
    bm = bmesh.new()
    bm.from_mesh(me)
    z = [v.co.z for v in bm.verts]
    lo, hi = min(z), max(z)
    span = max(v.co.x for v in bm.verts) - min(v.co.x for v in bm.verts), max(v.co.y for v in bm.verts) - min(v.co.y for v in bm.verts)
    bad = []
    for f in bm.faces:
        n = me.materials[f.material_index].name if me.materials and me.materials[f.material_index] else ""
        flat = max(v.co.z for v in f.verts) < lo + 0.02 * (hi - lo) and f.calc_area() > 0.01 * span[0] * span[1]
        if flat or any(d and n.startswith(d) for d in drop.split(",")):
            bad.append(f)
    bmesh.ops.delete(bm, geom=bad, context="FACES")
    bm.to_mesh(me)
    bm.free()

    me.transform(Matrix.Rotation(np.radians(turn), 4, "Z"))
    co = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    used = np.zeros(len(co), bool)
    idx = np.empty(len(me.loops), int)
    me.loops.foreach_get("vertex_index", idx)
    used[idx] = True
    a, b = co[used].min(0), co[used].max(0)
    k = length / (b[1] - a[1])
    me.transform(Matrix.Scale(k, 4) @ Matrix.Translation(Vector((-(a[0] + b[0]) / 2, -(a[1] + b[1]) / 2, -a[2]))))
    half = Vector(((b[0] - a[0]) / 2, (b[1] - a[1]) / 2, b[2] - a[2])) * k
    print(f"COCHE {name}: {half.x * 2:.2f} x {half.y * 2:.2f} x {half.z:.2f} m, {len(me.polygons)} caras", flush=True)

    # ¿Qué material se ve más desde fuera? Ése es la chapa.
    dg = bpy.context.evaluated_depsgraph_get()
    dg.update()
    seen = {}
    colors = {}

    def look(o, d, count=True):
        for _ in range(4): # a través de los cristales, no: el primer choque
            ok, p, n, face = car.ray_cast(o, d)
            if ok and count:
                i = me.polygons[face].material_index
                seen[i] = seen.get(i, 0) + 1
            return p if ok else None

    for u in np.linspace(-0.95, 0.95, 90):
        for v in np.linspace(0.05, 0.98, 40):
            look(Vector((5, u * half.y, v * half.z)), Vector((-1, 0, 0)))
            look(Vector((-half.x + 2 * half.x * v, u * half.y, 9)), Vector((0, 0, -1)))

    def is_glass(m):
        p = principled(m)
        named = any(g in m.name.lower() for g in GLASS) and "light" not in m.name.lower()
        clear = m.blend_method == "BLEND" and not p.inputs["Alpha"].links and p.inputs["Alpha"].default_value < 0.9
        return named or clear

    paint = -1
    if paintable:
        for i, n in sorted(seen.items(), key=lambda t: -t[1]):
            m = me.materials[i]
            c = principled(m).inputs["Base Color"].default_value[:3]
            if is_glass(m) or (max(c) < 0.06 and not color_image(m)):
                continue
            paint = i
            break
    print("  chapa:", me.materials[paint].name if paint >= 0 else "-", [(me.materials[i].name, n) for i, n in sorted(seen.items(), key=lambda t: -t[1])[:5]], flush=True)

    for i, m in enumerate(me.materials):
        if m is None or i == paint:
            continue
        p = principled(m)
        c = [x for x in p.inputs["Base Color"].default_value[:3]]
        if is_glass(m):
            if c[0] > 0.15 and c[0] > 2.0 * max(c[1], c[2], 0.02): # piloto o intermitente: plástico de color
                set_plain(m, [x * 0.55 for x in c], 0.08, 0)
            else:
                cover = "light" in m.name.lower()
                set_plain(m, (0.92, 0.93, 0.94) if cover else (0.36, 0.40, 0.40), 0.0, 0, 1.0)
            m.name = "cristal " + m.name
        else:
            m.blend_method = "OPAQUE"
            for l in list(p.inputs["Alpha"].links):
                m.node_tree.links.remove(l)
            p.inputs["Alpha"].default_value = 1
            if max(c) > 0.95 and p.inputs["Metallic"].default_value > 0.9 and not color_image(m):
                p.inputs["Base Color"].default_value = (0.72, 0.72, 0.73, 1) # cromado
                p.inputs["Roughness"].default_value = max(0.06, min(p.inputs["Roughness"].default_value, 0.45))

    if paint >= 0:
        m = me.materials[paint]
        node = color_image(m)
        if node:
            img = node.image
            w, h = img.size
            if max(w, h) > 1024:
                img.scale(min(w, 1024), min(h, 1024))
                w, h = img.size
            px = np.empty(w * h * 4, np.float32)
            img.pixels.foreach_get(px)
            px = px.reshape(h, w, 4)
            # El color de la chapa: el más corriente en sus caras, pesado por su superficie.
            uv = me.uv_layers[0].data
            pick, weight = [], []
            for f in me.polygons:
                if f.material_index != paint:
                    continue
                q = sum((Vector(uv[l].uv) for l in f.loop_indices), Vector((0, 0))) / f.loop_total
                pick.append(px[int((q.y % 1) * h) % h, int((q.x % 1) * w) % w, :3])
                weight.append(f.area)
            pick, weight = np.array(pick), np.array(weight)
            keys, inv = np.unique((pick * 14).astype(int), axis=0, return_inverse=True)
            sums = np.bincount(inv.ravel(), weights=weight * (pick.max(1) > 0.02))
            ref = np.average(pick[inv.ravel() == sums.argmax()], axis=0, weights=weight[inv.ravel() == sums.argmax()])
            lum = max(ref.max(), 0.02)
            near = np.abs(px[..., :3] / np.maximum(px[..., :3].max(2, keepdims=True), 0.02) - ref / lum).max(2)
            level = px[..., :3].max(2) / lum
            mask = np.clip((0.36 - near) / 0.16, 0, 1) * np.clip((level - 0.35) / 0.25, 0, 1)
            shade = np.clip(level, 0, 1.12)[..., None] * 0.89
            px[..., :3] = px[..., :3] * (1 - mask[..., None]) + shade * mask[..., None]
            px[..., 3] = mask
            new = bpy.data.images.new("chapa", w, h, alpha=True)
            new.pixels.foreach_set(px.ravel())
            new.update()
            new.pack()
            node.image = new
            node.image.alpha_mode = "CHANNEL_PACKED"
            p = principled(m)
            for l in list(m.node_tree.links):
                if l.to_socket == p.inputs["Alpha"]:
                    m.node_tree.links.remove(l)
            m.node_tree.links.new(node.outputs["Alpha"], p.inputs["Alpha"])
            m.blend_method = "BLEND" # para que la máscara viaje en el alfa
            print("  textura de chapa, color de partida", ref.round(3), "pintado %.0f %%" % (100 * mask.mean()))
        else:
            set_plain(m, (1, 1, 1), 0.06, 0)
        m.name = "chapa"

    # Texturas más pequeñas.
    for img in bpy.data.images:
        if img.size[0] > 1024 or img.size[1] > 1024:
            img.scale(min(img.size[0], 1024), min(img.size[1], 1024))
            img.pack()

    tris = sum(len(p.vertices) - 2 for p in me.polygons)
    if tris > MAX_TRIS:
        d = car.modifiers.new("menos", "DECIMATE")
        d.ratio = MAX_TRIS / tris
        d.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = car
        bpy.ops.object.modifier_apply(modifier="menos")
        me = car.data
        me.free_normals_split()
        me.use_auto_smooth = True
        me.auto_smooth_angle = np.radians(38)
        for p in me.polygons:
            p.use_smooth = True

    # Dónde van los faros y los pilotos: donde un rayo, de frente y por detrás, toca la carrocería.
    dg = bpy.context.evaluated_depsgraph_get()
    dg.update()
    x = 0.66 * half.x * (0.93 if name != "autobus" else 1.05)
    y = {"vespa": 0.60, "autobus": 0.24, "sprinter": 0.33, "vw_t2": 0.42, "corvette": 0.52, "miata": 0.50, "chevrolet_s10": 0.44, "evoque": 0.53, "grand_cherokee": 0.52}.get(name, 0.46) * half.z
    if name == "vespa":
        x = 0
    # (en Blender el coche mira a -y)
    ok1, p, _, _ = car.ray_cast(Vector((x, -20, y)), Vector((0, 1, 0)))
    ok2, q, _, _ = car.ray_cast(Vector((x, 20, y + 0.10)), Vector((0, -1, 0)))
    front = (x, y, -p.y + 0.004 if ok1 else half.y)
    rear = (x, y + 0.10, -q.y - 0.004 if ok2 else -half.y)
    bpy.ops.object.select_all(action="DESELECT")
    car.select_set(True)
    os.makedirs(out, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=f"{out}/{name}.glb", export_format="GLB", use_selection=True, export_apply=True, export_animations=False)
    return f"{name} {int(paint >= 0)} " + " ".join(f"{v:.3f}" for v in front + rear)


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    src, only = args[0].rstrip("/"), args[1:]
    out = src + "/listos"
    table = {}
    if os.path.exists(out + "/coches.txt"):
        table = {l.split()[0]: l.strip() for l in open(out + "/coches.txt") if l.strip()}
    for name in only or COCHES:
        if os.path.exists(f"{src}/{name}.glb"):
            table[name] = prepare(src, name, out)
            with open(out + "/coches.txt", "w") as f:
                f.write("\n".join(table.values()) + "\n")


main()
