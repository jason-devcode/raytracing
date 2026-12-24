"""Monta el estudio del coleccionista con los objetos escaneados de Poly Haven (estudio_descarga.py).

    blender -b --python gpu/tools/estudio_monta.py -- assets/estudio/fuente assets/estudio/estudio.blend

La habitación (paredes, molduras, ventanas, cortinas, librería, alfombra) se modela aquí, a escala
real y en metros; los objetos se posan dejando caer un rayo sobre lo que tengan debajo. Después,
export_blend.py la pasa al motor. Ejes de Blender: x a la derecha, y al fondo, z arriba; las ventanas
están en la pared x = -3."""
import bpy
import math
import os
import random
import sys

import numpy as np
from mathutils import Matrix, Vector

SRC, OUT = (os.path.abspath(a) for a in sys.argv[sys.argv.index("--") + 1:][:2])
X0, X1, Y0, Y1, H = -3.0, 3.0, -2.7, 2.4, 3.1  # la habitación
WINDOWS = [(-2.05, -0.70), (0.72, 2.07)]       # huecos en y
SILL, HEAD, WALL = 0.32, 2.72, 0.34
SUN_DIR = Vector((-0.80, -0.36, 0.50)).normalized()  # hacia el sol
SUN = (1.0, 0.74, 0.47)
SUN_POWER = 44.0
SKY_CLIP, SKY_GAIN, SKY_TURN = 5.0, 5.5, 0.30   # el jardín que se ve
SKY_LIGHT = (25.0, 25.4, 25.2)                  # la luz de cielo que entra: más que la que se ve, como en las fotos de interiores
AMBIENT = (0.30, 0.25, 0.19)  # la luz de los rebotes a partir del segundo, ajustada comparando con Cycles
rng = random.Random(7)

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene


# ------------------------------------------------------------------ materiales

def material(name, color=(0.8, 0.8, 0.8), rough=0.5, metal=0.0, maps=None, tint=None, mean=None):
    """Principled con texturas de Poly Haven (maps = carpeta con Diffuse, nor_gl y arm)."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*color, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal

    def tex(f, space):
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(f"{SRC}/{maps}/{f}.jpg", check_existing=True)
        t.image.colorspace_settings.name = space
        return t
    if maps:
        d = tex("Diffuse", "sRGB")
        if mean:  # teñir la tela: la textura dividida entre su color medio y llevada a este, en un PNG
            w, h = d.image.size
            px = np.empty(w * h * 4, np.float32)
            d.image.pixels.foreach_get(px)
            lin = px.reshape(-1, 4)[:, :3] ** 2.2
            grey = lin.mean(1, keepdims=True)
            px.reshape(-1, 4)[:, :3] = np.clip(grey / grey.mean() * np.array(mean, np.float32), 0, 1) ** (1 / 2.2)
            i = bpy.data.images.new(name, w, h)
            i.pixels.foreach_set(px)
            i.filepath_raw, i.file_format = f"{os.path.dirname(OUT)}/{name}_color.png", "PNG"
            i.save()
            bpy.data.images.remove(i)
            d.image = bpy.data.images.load(f"{os.path.dirname(OUT)}/{name}_color.png")
        if tint:
            mx = nt.nodes.new("ShaderNodeMix")
            mx.data_type, mx.blend_type = "RGBA", "MULTIPLY"
            mx.inputs[0].default_value = 1.0
            nt.links.new(d.outputs["Color"], mx.inputs[6])
            mx.inputs[7].default_value = (*tint, 1)
            nt.links.new(mx.outputs[2], b.inputs["Base Color"])
        else:
            nt.links.new(d.outputs["Color"], b.inputs["Base Color"])
        sep = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(tex("arm", "Non-Color").outputs["Color"], sep.inputs["Color"])
        nt.links.new(sep.outputs["Green"], b.inputs["Roughness"])
        n = nt.nodes.new("ShaderNodeNormalMap")
        nt.links.new(tex("nor_gl", "Non-Color").outputs["Color"], n.inputs["Color"])
        nt.links.new(n.outputs["Normal"], b.inputs["Normal"])
    return m


def glass(name, tint=(1, 1, 1)):
    """Lámina de vidrio: transparente con su reflejo, sin refractar (así pasan las sombras)."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    out, mix = nt.nodes.new("ShaderNodeOutputMaterial"), nt.nodes.new("ShaderNodeMixShader")
    t, g, f = (nt.nodes.new("ShaderNode" + k) for k in ("BsdfTransparent", "BsdfGlossy", "Fresnel"))
    t.inputs["Color"].default_value = (*tint, 1)
    g.inputs["Roughness"].default_value = 0.0
    f.inputs["IOR"].default_value = 1.5
    nt.links.new(f.outputs[0], mix.inputs[0])
    nt.links.new(t.outputs[0], mix.inputs[1])
    nt.links.new(g.outputs[0], mix.inputs[2])
    nt.links.new(mix.outputs[0], out.inputs[0])
    return m


M = {"pared": material("pared", maps="white_plaster_02", mean=(0.56, 0.49, 0.39)),
     "techo": material("techo", maps="white_plaster_02", mean=(0.70, 0.67, 0.62)),
     "suelo": material("suelo", maps="diagonal_parquet", tint=(0.56, 0.55, 0.58)),
     "blanco": material("madera_blanca", (0.72, 0.69, 0.63), 0.38),
     "verde": material("madera_verde", (0.034, 0.050, 0.036), 0.40),
     "lino": material("lino", maps="rough_linen", mean=(0.50, 0.44, 0.35)),
     "laton": material("laton", (0.72, 0.50, 0.22), 0.28, 1.0),
     "vidrio": glass("vidrio_ventana", (0.97, 0.98, 0.97))}
TILE = {"pared": 2.0, "techo": 2.0, "suelo": 2.2, "lino": 0.35}



# ------------------------------------------------------------------ geometría propia

def mesh(name, verts, faces, mat, uv=None, smooth=False):
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], faces)
    me.materials.append(M[mat])
    o = bpy.data.objects.new(name, me)
    sc.collection.objects.link(o)
    layer = me.uv_layers.new(name="UVMap")
    s = 1.0 / TILE.get(mat, 1.0)
    for p in me.polygons:
        p.use_smooth = smooth
        n = [abs(c) for c in p.normal]
        for li in p.loop_indices:
            i = me.loops[li].vertex_index
            if uv:
                layer.data[li].uv = uv[i]
            else:  # la cara, proyectada en metros sobre el plano al que más se parece
                c = me.vertices[i].co
                a = (c.y, c.z) if n[0] >= max(n[1:]) else (c.x, c.z) if n[1] >= n[2] else (c.x, c.y)
                layer.data[li].uv = (a[0] * s, a[1] * s)
    return o


def box(name, lo, hi, mat, bevel=0.0):
    x, y, z = zip(lo, hi)
    v = [(x[i], y[j], z[k]) for k in (0, 1) for j in (0, 1) for i in (0, 1)]
    f = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
    o = mesh(name, v, f, mat)
    if bevel:
        b = o.modifiers.new("bisel", "BEVEL")
        b.width, b.segments, b.limit_method = bevel, 3, "ANGLE"
        b.harden_normals = True
        o.data.use_auto_smooth = True
        for p in o.data.polygons:
            p.use_smooth = True
    return o


def profile_strip(name, points, along, mat):
    """Una moldura: el perfil (distancia a la pared, altura) extruido a lo largo de la pared."""
    (ax, ay), (bx, by), (nx, ny) = along
    v, f = [], []
    for px, py in ((ax, ay), (bx, by)):
        v += [(px + nx * d, py + ny * d, z) for d, z in points]
    n = len(points)
    for i in range(n - 1):
        f.append((i, i + 1, n + i + 1, n + i))
    o = mesh(name, v, f, mat)
    return o


def cylinder(name, a, b, r, mat, sides=24):
    a, b = Vector(a), Vector(b)
    d = (b - a).normalized()
    u = d.cross(Vector((0, 0, 1)) if abs(d.z) < 0.9 else Vector((1, 0, 0))).normalized()
    w = d.cross(u)
    v = [tuple(c + r * (math.cos(t) * u + math.sin(t) * w)) for c in (a, b) for t in (2 * math.pi * k / sides for k in range(sides))]
    f = [(k, (k + 1) % sides, sides + (k + 1) % sides, sides + k) for k in range(sides)]
    return mesh(name, v, f, mat, smooth=True)


def room():
    t = 0.2
    box("suelo", (X0 - WALL, Y0 - t, -t), (X1 + t, Y1 + t, 0), "suelo")
    box("techo", (X0 - WALL, Y0 - t, H), (X1 + t, Y1 + t, H + t), "techo")
    box("pared_fondo", (X0 - WALL, Y1, 0), (X1 + t, Y1 + t, H), "pared")
    box("pared_derecha", (X1, Y0, 0), (X1 + t, Y1, H), "pared")
    box("pared_frente", (X0 - WALL, Y0 - t, 0), (X1 + t, Y0, H), "pared")
    # La de las ventanas, a trozos.
    ys = [Y0] + [y for w in WINDOWS for y in w] + [Y1]
    for i in range(0, len(ys), 2):
        box("pared_ventanas", (X0 - WALL, ys[i], 0), (X0, ys[i + 1], H), "pared")
    for a, b in WINDOWS:
        box("antepecho", (X0 - WALL, a, 0), (X0, b, SILL), "pared")
        box("dintel", (X0 - WALL, a, HEAD), (X0, b, H), "pared")
        window(a, b)
    # Rodapié y cornisa, con perfil de moldura clásica.
    foot = [(0.0, 0.17), (0.010, 0.17), (0.016, 0.155), (0.016, 0.14), (0.024, 0.13), (0.026, 0.12), (0.026, 0.0)]
    crown = [(0.0, H - 0.17), (0.012, H - 0.165), (0.014, H - 0.145)] + \
            [(0.014 + 0.10 * (1 - math.cos(a)), H - 0.145 + 0.10 * math.sin(a)) for a in (math.pi / 2 * k / 10 for k in range(11))] + \
            [(0.128, H - 0.045), (0.140, H - 0.030), (0.140, H)]
    walls = [((X0, Y1), (X1, Y1), (0, -1)), ((X0, Y0), (X0, Y1), (1, 0)), ((X1, Y1), (X1, Y0), (-1, 0)), ((X1, Y0), (X0, Y0), (0, 1))]
    for k, w in enumerate(walls):
        profile_strip("rodapie%d" % k, foot, w, "blanco")
        profile_strip("cornisa%d" % k, crown, w, "techo")


def window(a, b):
    x = X0 - 0.20  # el plano de la carpintería, a media pared
    for lo, hi in (((x - .04, a, SILL), (x + .04, a + .06, HEAD)), ((x - .04, b - .06, SILL), (x + .04, b, HEAD)),
                   ((x - .04, a, HEAD - .06), (x + .04, b, HEAD)), ((x - .04, a, SILL), (x + .04, b, SILL + .08)),
                   ((x - .035, (a + b) / 2 - .045, SILL), (x + .045, (a + b) / 2 + .045, HEAD))):
        box("marco", lo, hi, "blanco", 0.006)
    for s in range(1, 4):
        z = SILL + .08 + (HEAD - .06 - SILL - .08) * s / 4
        box("cuarteron", (x - .02, a + .05, z - .014), (x + .02, b - .05, z + .014), "blanco", 0.005)
    for k in (1, 3):
        y = a + (b - a) * k / 4
        box("cuarteron", (x - .02, y - .014, SILL + .06), (x + .02, y + .014, HEAD - .05), "blanco", 0.005)
    mesh("vidrio", [(x, a, SILL), (x, b, SILL), (x, b, HEAD), (x, a, HEAD)], [(0, 1, 2, 3)], "vidrio")
    box("alfeizar", (X0 - WALL + .1, a - .05, SILL - .035), (X0 + .05, b + .05, SILL + .004), "blanco", 0.008)
    # Jambas de madera por dentro.
    for lo, hi in (((X0 - .002, a - .10, SILL), (X0 + .022, a, HEAD + .10)), ((X0 - .002, b, SILL), (X0 + .022, b + .10, HEAD + .10)),
                   ((X0 - .002, a, HEAD), (X0 + .022, b, HEAD + .10))):
        box("jamba", lo, hi, "blanco", 0.007)
    # La luz del cielo que entra: seis paneles por ventana, que ni se ven ni se reflejan.
    for i in range(2):
        for j in range(3):
            y0, y1, z0, z1 = a + .06, b - .06, SILL + .08, HEAD - .06
            l = bpy.data.lights.new("cielo", "AREA")
            l.shape, l.size, l.size_y = "RECTANGLE", (y1 - y0) / 2, (z1 - z0) / 3
            top = max(SKY_LIGHT)
            l.color, l.energy = [c / top for c in SKY_LIGHT], top * 4 * l.size * l.size_y
            o = bpy.data.objects.new("cielo", l)
            o.location = (x + .06, y0 + (y1 - y0) * (i + .5) / 2, z0 + (z1 - z0) * (j + .5) / 3)
            o.rotation_euler = (math.pi / 2, 0, -math.pi / 2)  # su -z local, hacia +x
            o.visible_camera = o.visible_glossy = o.visible_transmission = False
            sc.collection.objects.link(o)
    # Barra y cortinas.
    zr = 2.90
    cylinder("barra", (X0 + .11, a - .42, zr), (X0 + .11, b + .42, zr), 0.013, "laton")
    for y in (a - .42, b + .42):
        bpy.ops.mesh.primitive_uv_sphere_add(radius=0.028, location=(X0 + .11, y, zr), segments=24, ring_count=12)
        bpy.context.object.data.materials.append(M["laton"])
        bpy.ops.object.shade_smooth()
    curtain(a - .37, a + .03, zr - .01, 1)
    curtain(b - .03, b + .37, zr - .01, 2)


def curtain(y0, y1, top, seed):
    """Tela plisada: ondas que nacen apretadas en la barra y se abren y se tuercen al caer."""
    r = random.Random(seed + int(y0 * 100))
    nu, nv, folds = 220, 60, 7
    ph = [r.uniform(0, 6.28) for _ in range(6)]
    v, uv, f = [], [], []
    for j in range(nv + 1):
        t = j / nv
        z = top - t * (top - 0.012)
        for i in range(nu + 1):
            s = i / nu
            wave = 2 * math.pi * folds * (s + 0.018 * math.sin(3 * t + ph[0]) + 0.012 * math.sin(7 * s + 4 * t + ph[1]))
            amp = 0.028 + 0.020 * t + 0.008 * math.sin(5 * s + ph[2])
            x = X0 + 0.11 + amp * math.sin(wave) + 0.012 * math.sin(2 * wave + ph[3]) * t
            y = y0 + (y1 - y0) * (0.5 + (s - 0.5) * (0.94 + 0.10 * t)) + 0.012 * math.cos(wave) * (0.5 + t)
            v.append((x, y, z))
            uv.append((s * (y1 - y0) * 2.6 / TILE["lino"], z / TILE["lino"]))
    for j in range(nv):
        for i in range(nu):
            a = j * (nu + 1) + i
            f.append((a, a + 1, a + nu + 2, a + nu + 1))
    mesh("cortina", v, f, "lino", uv, True)


def rug_material():
    """Una alfombra oriental: medallón, campo de flores geométricas y cenefas, todo simétrico, con los
    colores algo desiguales de los tintes naturales y la trama del lino escaneado (color y relieve)."""
    w, h = 2048, 1458
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    X, Y = (x - w / 2) / h, (y - h / 2) / h        # centro en 0; el ancho mide 1.4
    ax, ay = np.abs(X), np.abs(Y)
    edge = np.minimum(w / 2 / h - ax, 0.5 - ay)    # distancia al borde
    red, navy, cream, gold, rust = (np.array(c, np.float32) for c in ((.105, .022, .018), (.018, .022, .034), (.30, .235, .155), (.185, .105, .042), (.115, .040, .024)))
    img = np.empty((h, w, 3), np.float32)
    img[:] = red

    def paint(mask, c):
        img[mask] = c

    def flowers(px, py, size, petals, inner, outer):
        r, a = np.hypot(px, py) / size, np.arctan2(py, px)
        rim = 0.72 + 0.28 * np.abs(np.cos(a * petals / 2))
        return r < rim * outer, r < rim * inner
    # Campo: flores al tresbolillo unidas por una retícula de rombos.
    p = 0.066
    qx, qy = ax / p, ay / p
    lattice = np.abs(np.abs((qx + qy) % 2 - 1) - np.abs((qx - qy) % 2 - 1))
    paint((np.abs((qx + qy) % 2 - 1) < .040) | (np.abs((qx - qy) % 2 - 1) < .040), navy)
    row = np.floor(qy + .5)
    fx, fy = ((qx + .5 * (row % 2) + .5) % 1 - .5) * p, (qy - row) * p
    out, inn = flowers(fx, fy, .024, 8, .50, 1.0)
    paint(out, np.where((((row + np.floor(qx + .5 * (row % 2) + .5)) % 2) == 0)[..., None], gold, cream)[out])
    paint(inn, navy)
    # Medallón central, en capas.
    r, a = np.hypot(X / 1.45, Y), np.arctan2(Y, X / 1.45)
    lobes = 1 + .10 * np.abs(np.cos(6 * a)) + .03 * np.cos(24 * a)
    for rad, c in ((.262, gold), (.254, navy), (.205, cream), (.198, rust), (.140, gold), (.134, navy), (.070, cream), (.060, red)):
        paint(r < rad * lobes, c)
    ring = (r > .212) & (r < .250)
    paint(ring & (np.abs((a * 36 / math.pi) % 2 - 1) < .33), gold)
    ring = (r > .148) & (r < .192)
    paint(ring & (np.abs((a * 24 / math.pi) % 2 - 1) < .42), cream)
    # Esquinas: un cuarto de medallón en cada una.
    cr = np.hypot((w / 2 / h - .115 - ax) / 1.25, .5 - .115 - ay)
    ca = np.arctan2(.5 - .115 - ay, w / 2 / h - .115 - ax)
    cl = 1 + .10 * np.abs(np.cos(6 * ca))
    for rad, c in ((.215, gold), (.208, navy), (.150, rust), (.090, cream), (.080, navy)):
        paint((cr < rad * cl) & (edge > .115), c)
    # Cenefas, de dentro a fuera.
    along = np.where(w / 2 / h - ax < .5 - ay, Y, X)
    for lo, hi, c in ((.108, .115, cream), (.096, .108, navy), (.036, .096, rust), (.028, .036, cream), (.012, .028, navy), (0, .012, red)):
        paint((edge >= lo) & (edge < hi), c)
    band = (edge >= .036) & (edge < .096)
    s = ((along / .058 + .5) % 1 - .5) * .058
    out, inn = flowers(s, edge - .066, .019, 6, .5, 1.0)
    paint(band & out, cream)
    paint(band & inn, navy)
    paint(band & (np.abs(edge - .066 - .020 * np.sin(along / .058 * 2 * math.pi)) < .0028) & ~out, gold)
    paint((edge >= .098) & (edge < .106) & (((along / .018) % 1) < .5), gold)
    paint((edge >= .015) & (edge < .025) & (((along / .024) % 1) < .5), gold)
    # Tintes desiguales por franjas ("abrash"), desgaste y trama.
    r1 = np.random.RandomState(3)
    streak = np.interp(np.arange(h), np.linspace(0, h, 40), r1.uniform(.84, 1.12, 40))[:, None, None]
    img *= streak.astype(np.float32) * r1.uniform(.88, 1.12, (h, w, 1)).astype(np.float32)

    def tiled(f):
        i = bpy.data.images.load(f"{SRC}/rough_linen/{f}.jpg", check_existing=True)
        px = np.empty(i.size[0] * i.size[1] * 4, np.float32)
        i.pixels.foreach_get(px)
        px = px.reshape(i.size[1], i.size[0], 4)[..., :3]
        px = px[::2, ::2]
        return np.tile(px, (2, 3, 1))[:h, :w]
    weave = tiled("Diffuse").mean(-1, keepdims=True)
    img *= np.clip(weave / weave.mean(), .5, 1.6)
    m = material("alfombra", rough=0.95)
    nt = m.node_tree
    for name, px, space in (("color", np.where(img <= .0031308, img * 12.92, 1.055 * np.maximum(img, 1e-6) ** (1 / 2.4) - .055), "sRGB"),
                            ("relieve", tiled("nor_gl"), "Non-Color")):
        a4 = np.ones((h, w, 4), np.float32)
        a4[..., :3] = px
        path = os.path.dirname(OUT) + f"/alfombra_{name}.png"
        i = bpy.data.images.new("alf", w, h)
        i.pixels.foreach_set(a4.ravel())
        i.filepath_raw, i.file_format = path, "PNG"
        i.save()
        bpy.data.images.remove(i)
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(path)
        t.image.colorspace_settings.name = space
        if name == "color":
            nt.links.new(t.outputs["Color"], nt.nodes["Principled BSDF"].inputs["Base Color"])
        else:
            n = nt.nodes.new("ShaderNodeNormalMap")
            nt.links.new(t.outputs["Color"], n.inputs["Color"])
            nt.links.new(n.outputs["Normal"], nt.nodes["Principled BSDF"].inputs["Normal"])
    return m


def rug(cx, cy, w, d, yaw):
    """Alfombra con algo de grosor, el borde caído y un relieve apenas visible."""
    nx, ny = 180, 120
    v, uv, f = [], [], []
    R = Matrix.Rotation(yaw, 3, "Z")
    for j in range(ny + 1):
        for i in range(nx + 1):
            s, t = i / nx, j / ny
            p = R @ Vector(((s - .5) * w, (t - .5) * d, 0))
            edge = min(s * w, (1 - s) * w, t * d, (1 - t) * d)
            z = 0.012 * min(1.0, edge / 0.012) ** 0.5 + 0.0015 * math.sin(9 * p.x + 2 * p.y) * math.sin(7 * p.y)
            v.append((cx + p.x, cy + p.y, z))
            uv.append((s, t))
    for j in range(ny):
        for i in range(nx):
            a = j * (nx + 1) + i
            f.append((a, a + 1, a + nx + 2, a + nx + 1))
    mesh("alfombra", v, f, "alfombra", uv, True)


# ------------------------------------------------------------------ objetos escaneados

CLEAR = {"vintage_cabinet_01_glass": 1, "vintage_grandfather_clock_01_glass": 1, "mantel_clock_01_glass": 1, "hanging_picture_frame_01_glass": 1,
         "standing_picture_frame_01_glass": 1, "magnifying_glass_01_lense": 1, "vintage_microscope_glass": 1, "Camera_01_lens": 1,
         "round_spectacles_glass": .35}


def bounds(objs):
    P = [o.matrix_world @ Vector(c) for o in objs if o.type == "MESH" for c in o.bound_box]
    return Vector([min(p[i] for p in P) for i in range(3)]), Vector([max(p[i] for p in P) for i in range(3)])


def surface_below(x, y, z):
    bpy.context.view_layer.update()
    hit, p, *_ = sc.ray_cast(bpy.context.evaluated_depsgraph_get(), Vector((x, y, z)), Vector((0, 0, -1)))
    return p.z if hit else 0.0


def load(asset, only=None):
    """Importa el modelo y devuelve sus mallas, sueltas y con la transformación aplicada."""
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=f"{SRC}/{asset}/{asset}.gltf")
    bpy.context.view_layer.update()
    new = [o for o in bpy.data.objects if o not in before]
    keep = [o for o in new if o.type == "MESH" and (only is None or only(o.name))]
    mats = {o: o.matrix_world.copy() for o in keep}
    for o in keep:
        o.parent = None
        o.matrix_world = mats[o]
        for i, m in enumerate(o.data.materials):
            base = m.name.split(".")[0]
            if base in CLEAR:
                if base + "_claro" not in M:
                    M[base + "_claro"] = glass(base + "_claro", (CLEAR[base],) * 3)
                o.data.materials[i] = M[base + "_claro"]
    for o in new:
        if o not in keep:
            bpy.data.objects.remove(o)
    return keep


def place(objs, x, y, yaw=0.0, top=None, z=None, scale=1.0, tilt=0.0, center=True, turn=None):
    """Gira los objetos (yaw en grados) y los posa en (x, y): sobre lo que haya bajo top, o a la altura z."""
    lo, hi = bounds(objs)
    c = Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z)) if center else Vector((0, 0, lo.z))
    R = Matrix.Rotation(math.radians(yaw), 4, "Z") @ Matrix.Rotation(math.radians(tilt), 4, "X")
    if turn:
        R = Matrix.Rotation(math.radians(yaw), 4, "Z") @ Matrix.Rotation(math.radians(turn[0]), 4, turn[1])
    if z is None:
        z = surface_below(x, y, top if top is not None else H - 0.1)
    for o in objs:
        o.matrix_world = Matrix.Translation((x, y, z)) @ R @ Matrix.Scale(scale, 4) @ Matrix.Translation(-c) @ o.matrix_world
    bpy.context.view_layer.update()
    if tilt or turn:  # al inclinarlo cambia su punto más bajo
        dz = z - bounds(objs)[0].z
        for o in objs:
            o.matrix_world = Matrix.Translation((0, 0, dz)) @ o.matrix_world
        bpy.context.view_layer.update()
    return objs


def clone(objs):
    out = []
    for o in objs:
        c = o.copy()
        sc.collection.objects.link(c)
        out.append(c)
    return out


# ------------------------------------------------------------------ libros

def bake_books():
    """48 portadas en 3 atlas de 4096 (cada libro, una casilla de 1024): su material mezcla portada,
    hojas y máscaras en capas, y el motor sólo entiende una textura."""
    folder = os.path.dirname(OUT)
    blend = f"{SRC}/decorative_book_set_01/decorative_book_set_01.blend"
    with bpy.data.libraries.load(blend) as (src, dst):
        names = [n for n in src.objects if n.startswith(("book_hardcover", "book_softcover", "catalogue_hardcover", "magazine"))]
        names.sort(key=lambda n: (not n.startswith("book_hard"), n.startswith("magazine"), n))
        dst.objects = names[:31 + 4 + 8] + [n for n in names if n.startswith("magazine")][:5]
    books = [o for o in dst.objects if o and o.type == "MESH"][:48]
    for o in books:
        sc.collection.objects.link(o)
        o.location = (0, 0, -50)
        o.rotation_euler = (0, 0, 0)
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 1
    sc.render.bake.margin = 6
    done = []
    for page in range(math.ceil(len(books) / 16)):
        path = f"{folder}/libros_{page}.png"
        fresh = not os.path.exists(path)
        atlas = np.ones((4096, 4096, 4), np.float32) if fresh else None
        mat = material("libros_%d" % page, rough=0.52)
        for k, o in enumerate(books[page * 16:page * 16 + 16]):
            me = o.data
            base = me.uv_layers[0]
            for l in me.uv_layers:  # el horneado escribe en las UV de las hojas y tapas (las que no se repiten)
                if "cover" not in l.name.lower() and l.active_render:
                    base = l
            me.uv_layers.active = base
            if fresh:
                img = bpy.data.images.new("casilla", 1024, 1024)
                for m in me.materials:
                    n = m.node_tree.nodes.new("ShaderNodeTexImage")
                    n.image = img
                    m.node_tree.nodes.active = n
                bpy.ops.object.select_all(action="DESELECT")
                o.select_set(True)
                bpy.context.view_layer.objects.active = o
                bpy.ops.object.bake(type="DIFFUSE", pass_filter={"COLOR"}, use_clear=True)
                a = np.empty(1024 * 1024 * 4, np.float32)
                img.pixels.foreach_get(a)
                atlas[(k // 4) * 1024:(k // 4 + 1) * 1024, (k % 4) * 1024:(k % 4 + 1) * 1024] = a.reshape(1024, 1024, 4)
                bpy.data.images.remove(img)
            uv = np.empty(len(me.loops) * 2, np.float32)
            base.data.foreach_get("uv", uv)
            uv = (np.clip(uv.reshape(-1, 2), 0, 1) + [k % 4, k // 4]) / 4
            while me.uv_layers:
                me.uv_layers.remove(me.uv_layers[0])
            me.uv_layers.new(name="UVMap").data.foreach_set("uv", uv.astype(np.float32).ravel())
            me.materials.clear()
            me.materials.append(mat)
            done.append(o)
        if fresh:
            atlas[..., 3] = 1
            img = bpy.data.images.new("libros", 4096, 4096)
            img.pixels.foreach_set(atlas.ravel())
            img.filepath_raw, img.file_format = path, "PNG"
            img.save()
            bpy.data.images.remove(img)
        t = mat.node_tree.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(path)
        mat.node_tree.links.new(t.outputs["Color"], mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"])
    return done


def shelf_row(books, x0, x1, y, z, height):
    """Libros de pie desde x0 hasta x1, con algún hueco y el último de cada grupo apoyado."""
    x = x0
    while x < x1 - 0.05:
        group = rng.randint(5, 13)
        lean = 0.0
        for k in range(group):
            b = rng.choice([o for o in books if o.dimensions.z < height - 0.015 and o.dimensions.y < 0.24])
            w = max(b.dimensions.x, 0.006) + 0.0015
            if x + w > x1:
                return
            o = clone([b])[0]
            s = rng.uniform(0.94, 1.0)
            o.matrix_world = Matrix.Translation((x + w / 2, y - 0.012 + rng.uniform(-0.012, 0.012) + b.dimensions.y / 2, z)) @ Matrix.Scale(s, 4)
            x += w
        x += rng.choice([0.0, 0.0, 0.03, 0.07])


def stack(books, x, y, z, n, yaw):
    """Una pila de libros tumbados; devuelve la altura a la que queda."""
    for k in range(n):
        o = clone([books[k]])[0]
        t = o.dimensions.x
        o.matrix_world = Matrix.Translation((x + rng.uniform(-.008, .008), y + rng.uniform(-.008, .008), z + t / 2)) @ \
            Matrix.Rotation(math.radians(yaw + rng.uniform(-9, 9)), 4, "Z") @ Matrix.Rotation(math.pi / 2, 4, "Y") @ \
            Matrix.Translation((0, 0, -o.dimensions.z / 2))
        z += t + 0.0008
    bpy.context.view_layer.update()
    return z


def bookcase(x0, x1, books):
    d, t, top = 0.31, 0.032, 2.62
    y0, y1 = Y1 - d, Y1
    box("lib_fondo", (x0, y1 - .012, 0), (x1, y1, top), "verde")
    mid = (x0 + x1) / 2
    for x in (x0, mid - t / 2, x1 - t):
        box("lib_montante", (x, y0, 0), (x + t, y1, top), "verde", 0.003)
        box("lib_pilastra", (x - .009, y0 - .014, .10), (x + t + .009, y0 + .004, top), "verde", 0.004)
    box("lib_zocalo", (x0 - .012, y0 - .020, 0), (x1 + .012, y0 + .01, .10), "verde", 0.004)
    box("lib_remate", (x0 - .035, y0 - .045, top - .01), (x1 + .035, y1, top + .035), "verde", 0.008)
    box("lib_friso", (x0 - .010, y0 - .016, top - .09), (x1 + .010, y0 + .01, top), "verde", 0.004)
    zs = [0.10, 0.49, 0.86, 1.21, 1.56, 1.90, 2.23]
    cells = []
    for i, z in enumerate(zs):
        box("lib_balda", (x0 + .01, y0 + .004, z - t * .8), (x1 - .01, y1 - .01, z), "verde", 0.003)
        up = (zs[i + 1] if i + 1 < len(zs) else top - .08) - t
        cells += [(x0 + t + .012, mid - t / 2 - .012, z, up - z), (mid + t / 2 + .012, x1 - t - .012, z, up - z)]
    return cells, y0


# ------------------------------------------------------------------ montaje

def furnish():
    books = bake_books()
    rug(0.05, 0.10, 3.3, 2.35, math.radians(-4))
    cells, y = bookcase(-2.28, -0.42, books)
    special = {3: "enciclopedia", 4: "caballo", 7: "microscopio", 8: "prismaticos", 11: "jarron"}
    for i, (a, b, z, h) in enumerate(cells):
        kind = special.get(i)
        if kind == "enciclopedia":
            e = load("book_encyclopedia_set_01")
            place(e, (a + b) / 2 - .10, y + .13, 0, z=z)
            shelf_row(books, a + .70, b, y + .02, z, h)
        elif kind == "caballo":
            place(load("horse_statue_01"), a + .17, y + .15, 25, z=z)
            shelf_row(books, a + .36, b, y + .02, z, h)
        elif kind == "microscopio":
            shelf_row(books, a, b - .30, y + .02, z, h)
            place(load("antique_ceramic_vase_01"), b - .14, y + .15, 0, z=z, scale=0.68)
        elif kind == "prismaticos":
            t = stack([o for o in books if o.dimensions.z < .24][5:], a + .16, y + .15, z, 4, 4)
            place(load("vintage_binocular"), a + .16, y + .13, 20, z=t)
            shelf_row(books, a + .34, b, y + .02, z, h)
        elif kind == "jarron":
            shelf_row(books, a, b - .24, y + .02, z, h)
            place(load("brass_vase_01"), b - .11, y + .15, 0, z=z, scale=0.40)
        else:
            shelf_row(books, a, b, y + .02, z, h)

    # La vitrina, con lo suyo encima, y el reloj de pie.
    place(load("vintage_cabinet_01"), 1.52, Y1 - .36, 0, z=0)
    c = (1.52, Y1 - .42)
    holder = load("brass_candleholders", lambda n: n.startswith("brass_candleholder_02"))
    place(load("mantel_clock_01"), c[0] + .02, c[1], 0, top=1.15)
    place(load("ceramic_vase_01"), c[0] - .62, c[1] + .02, 0, top=1.15, scale=.9)
    place(holder, c[0] + .55, c[1] - .02, 8, top=1.15)
    place(load("standing_picture_frame_01"), c[0] - .33, c[1] + .02, -78, top=1.15)
    place(load("vintage_grandfather_clock_01"), 0.05, Y1 - .25, 0, z=0)

    # Entre las ventanas: el busto en su mesita y el cuadro.
    place(load("side_table_01"), X0 + .28, 0.01, 90, z=0)
    place(load("marble_bust_01"), X0 + .27, 0.02, 72, top=.9)
    place(load("fancy_picture_frame_02"), X0 + .05, 0.01, 90, z=1.42)
    place(load("potted_plant_01"), X0 + .47, 1.93, 200, z=0, scale=1.12)
    place(load("potted_plant_02"), X0 + .46, -1.62, 30, z=0)

    # El rincón de lectura.
    place(load("mid_century_lounge_chair"), -1.25, 0.92, 47, top=.05)
    place(load("Ottoman_01"), -0.50, 0.06, 41, top=.05, scale=.86)
    pillow = load("throw_pillows_01", lambda n: "pillow01" in n)
    place(pillow, -1.33, 0.99, 47, z=.50, scale=.82, tilt=-12)
    t = stack([o for o in books if o.dimensions.z > .22][3:], -0.55, 0.05, surface_below(-0.55, 0.05, 1.0) + .002, 1, 60)
    place(load("round_spectacles"), -0.53, 0.04, 65, z=t)

    # La mesa baja: ajedrez a medias, té, cámara y lupa.
    place(load("modern_coffee_table_01"), 0.95, -0.28, 76, top=.05)
    z = surface_below(0.95, -0.28, .8)
    chess = load("chess_set")
    place(chess, 0.68, -0.24, 60, z=z, scale=.66)
    tea = load("tea_set_01", lambda n: any(k in n for k in ("teapot", "saucer_circular_03", "cup_small_01")))
    piece = lambda key: [o for o in tea if key in o.name]
    place(piece("teapot"), 1.17, -0.14, 150, z=z)
    s = piece("saucer_circular_03")
    place(s, 1.25, -0.36, 0, z=z)
    place(piece("cup_small_01"), 1.25, -0.36, 40, z=z + .012)
    place(load("Camera_01"), 1.02, -0.47, 25, z=z)
    place(load("magnifying_glass_01"), 0.98, -0.10, 115, z=z, turn=(90, "X"))

    # Por el suelo y contra la librería.
    place(load("vintage_suitcase", lambda n: "suitcase_01" in n), -2.52, -0.80, 97, z=0)
    place(load("wicker_basket_01"), -2.32, 0.66, 80, z=0, scale=1.05)
    for k, o in enumerate([b for b in books if b.name.startswith("magazine")][:4]):
        m = clone([o])[0]
        m.matrix_world = Matrix.Translation((-2.40 + .045 * k, 0.66, .03)) @ Matrix.Rotation(math.radians(-14 + 9 * k), 4, "Y") @ Matrix.Scale(.95, 4)
    place(load("Ukulele_01"), -0.80, Y1 - .50, -6, z=0, tilt=-15, scale=1.1)
    place(load("modern_ceiling_lamp_01"), 0.15, 0.25, 0, z=H - .95)
    for o in books:  # los originales, fuera
        bpy.data.objects.remove(o)


def outdoors():
    """El jardín: un trozo de esfera lejos con la foto HDR, que además es lo que ilumina (en Cycles)."""
    img = bpy.data.images.load(f"{SRC}/symmetrical_garden_02_4k.hdr")
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)[..., :3]
    bpy.data.images.remove(img)
    px = np.roll(px, int(SKY_TURN * w), axis=1)[:, w // 4:3 * w // 4]  # 180 grados en torno a la ventana
    lo, hi = int(h * .28), int(h * .86)
    px = px[lo:hi]
    clipped = np.minimum(px, SKY_CLIP)
    sc["rt_ambient"] = AMBIENT
    x = clipped / SKY_CLIP
    enc = np.where(x <= .0031308, x * 12.92, 1.055 * np.maximum(x, 1e-6) ** (1 / 2.4) - .055)
    out = np.ones((*enc.shape[:2], 4), np.float32)
    out[..., :3] = enc
    path = os.path.dirname(OUT) + "/jardin.png"
    i = bpy.data.images.new("jardin", out.shape[1], out.shape[0])
    i.pixels.foreach_set(out.ravel())
    i.filepath_raw, i.file_format = path, "PNG"
    i.save()
    bpy.data.images.remove(i)
    m = bpy.data.materials.new("jardin")
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    t = m.node_tree.nodes.new("ShaderNodeTexImage")
    t.image = bpy.data.images.load(path)
    m.node_tree.links.new(t.outputs["Color"], b.inputs["Emission Color"])
    b.inputs["Emission Strength"].default_value = SKY_CLIP * SKY_GAIN
    b.inputs["Base Color"].default_value = (0, 0, 0, 1)
    b.inputs["Specular IOR Level"].default_value = 0
    m["rt_backdrop"] = 1
    m.cycles.emission_sampling = "NONE"
    M["jardin"] = m
    nu, nv, R = 64, 32, 40.0
    v, uv, f = [], [], []
    for j in range(nv + 1):
        e = (lo + (hi - lo) * j / nv) / h * math.pi - math.pi / 2
        for k in range(nu + 1):
            a = math.pi / 2 + math.pi * k / nu  # del +y al -y pasando por -x
            v.append((R * math.cos(e) * math.cos(a), R * math.cos(e) * math.sin(a), 1.4 + R * math.sin(e)))
            uv.append((1 - k / nu, j / nv))
    for j in range(nv):
        for k in range(nu):
            a = j * (nu + 1) + k
            f.append((a, a + 1, a + nu + 2, a + nu + 1))
    o = mesh("jardin", v, f, "jardin", uv, True)
    o.visible_shadow = o.visible_diffuse = False  # su luz ya la dan los paneles
    s = bpy.data.lights.new("sol", "SUN")
    s.color, s.energy, s.angle = SUN, SUN_POWER, math.radians(0.6)
    so = bpy.data.objects.new("sol", s)
    so.rotation_euler = SUN_DIR.to_track_quat("Z", "Y").to_euler()
    sc.collection.objects.link(so)


def camera():
    c = bpy.data.cameras.new("camara")
    o = bpy.data.objects.new("camara", c)
    o.location = (2.62, -2.30, 1.38)
    o.rotation_euler = (Vector((-0.38, 1.05, 0.90)) - o.location).to_track_quat("-Z", "Y").to_euler()
    c.lens, c.clip_start = 23, 0.02
    sc.collection.objects.link(o)
    sc.camera = o
    sc.render.resolution_x, sc.render.resolution_y = 1920, 1080


M["alfombra"] = rug_material()
room()
furnish()
outdoors()
camera()
bpy.ops.outliner.orphans_purge(do_recursive=True)
sc.view_settings.view_transform, sc.view_settings.look = "Filmic", "High Contrast"
sc.render.engine = "CYCLES"
print("triángulos:", sum(len(p.vertices) - 2 for o in sc.objects if o.type == "MESH" for p in o.data.polygons), "objetos:", len(sc.objects))
bpy.ops.wm.save_as_mainfile(filepath=OUT, compress=True)
