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
DOOR = (-2.05, -0.70)                          # la puerta al jardín (hueco en y)
WINDOWS = [DOOR, (0.72, 2.07)]                 # y la ventana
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
     "piedra": material("piedra", maps="sandstone_blocks_08", tint=(0.60, 0.58, 0.56)),
     "sillar": material("sillar", (0.36, 0.33, 0.28), 0.85),
     "teja": material("teja", maps="grey_roof_tiles_02", tint=(0.34, 0.34, 0.36)),
     "losas": material("losas", maps="stone_pathway_02"),
     "cesped": material("cesped", maps="leafy_grass", tint=(0.50, 0.64, 0.34)),
     "tierra": material("tierra", maps="brown_mud_leaves_01", tint=(0.75, 0.70, 0.66)),
     "zinc": material("zinc", (0.30, 0.31, 0.32), 0.42, 1.0),
     "lino": material("lino", maps="rough_linen", mean=(0.50, 0.44, 0.35)),
     "laton": material("laton", (0.72, 0.50, 0.22), 0.28, 1.0),
     "vidrio": glass("vidrio_ventana", (0.97, 0.98, 0.97))}
TILE = {"pared": 2.0, "techo": 2.0, "suelo": 2.2, "lino": 0.35, "piedra": 2.4, "teja": 1.9, "losas": 2.6, "cesped": 2.6, "tierra": 2.0}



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
        box("dintel", (X0 - WALL, a, HEAD), (X0, b, H), "pared")
        if (a, b) == DOOR:
            door(a, b)
        else:
            box("antepecho", (X0 - WALL, a, 0), (X0, b, SILL), "pared")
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


def sky_panels(x, a, b, z0, z1):
    """La luz del cielo que entra: seis paneles por hueco, que ni se ven ni se reflejan."""
    y0, y1 = a + .06, b - .06
    for i in range(2):
        for j in range(3):
            l = bpy.data.lights.new("cielo", "AREA")
            l.shape, l.size, l.size_y = "RECTANGLE", (y1 - y0) / 2, (z1 - z0) / 3
            top = max(SKY_LIGHT)
            l.color, l.energy = [c / top for c in SKY_LIGHT], top * 4 * l.size * l.size_y
            o = bpy.data.objects.new("cielo", l)
            o.location = (x + .06, y0 + (y1 - y0) * (i + .5) / 2, z0 + (z1 - z0) * (j + .5) / 3)
            o.rotation_euler = (math.pi / 2, 0, -math.pi / 2)  # su -z local, hacia +x
            o.visible_camera = o.visible_glossy = o.visible_transmission = False
            sc.collection.objects.link(o)


def jamb(a, b, z):
    for lo, hi in (((X0 - .002, a - .10, z), (X0 + .022, a, HEAD + .10)), ((X0 - .002, b, z), (X0 + .022, b + .10, HEAD + .10)),
                   ((X0 - .002, a, HEAD), (X0 + .022, b, HEAD + .10))):
        box("jamba", lo, hi, "blanco", 0.007)


def door(a, b):
    """Puerta acristalada de dos hojas, abiertas hacia la terraza: por aquí se sale al jardín."""
    x = X0 - 0.20
    for lo, hi in (((x - .05, a, 0), (x + .05, a + .05, HEAD)), ((x - .05, b - .05, 0), (x + .05, b, HEAD)), ((x - .05, a, HEAD - .05), (x + .05, b, HEAD))):
        box("marco", lo, hi, "blanco", 0.006)
    box("umbral", (X0 - WALL - .05, a, -.06), (X0 + .01, b, .012), "sillar", 0.008)
    w = (b - a) / 2 - .055
    for hinge, side, angle in ((a + .05, 1, 104), (b - .05, -1, -96)):
        parts = []
        y = lambda t: side * t * w
        rail = lambda n, t0, t1, z0, z1, d=.022: parts.append(box(n, (-d, min(y(t0), y(t1)), z0), (d, max(y(t0), y(t1)), z1), "blanco", 0.005))
        s = .085 / w
        rail("hoja", 0, s, .02, HEAD - .06)
        rail("hoja", 1 - s, 1, .02, HEAD - .06)
        rail("hoja", s, 1 - s, HEAD - .06 - .09, HEAD - .06)
        rail("hoja", s, 1 - s, .02, .02 + .24)
        for k in range(1, 5):
            z = .26 + (HEAD - .15 - .26) * k / 5
            rail("hoja", s, 1 - s, z - .012, z + .012, .012)
        rail("hoja", .5 - .012 / w, .5 + .012 / w, .26, HEAD - .15, .012)
        g = mesh("vidrio", [(0, y(s), .26), (0, y(1 - s), .26), (0, y(1 - s), HEAD - .15), (0, y(s), HEAD - .15)], [(0, 1, 2, 3)], "vidrio")
        parts.append(g)
        for d in (-.05, .05):  # la manilla
            parts.append(cylinder("manilla", (0, y(1 - s / 2), 1.04), (d, y(1 - s / 2), 1.04), .008, "laton", 12))
            parts.append(cylinder("manilla", (d, y(1 - s / 2), 1.04), (d, y(1 - s / 2) - side * .11, 1.04), .008, "laton", 12))
        R = Matrix.Translation((x - .02, hinge, 0)) @ Matrix.Rotation(math.radians(angle), 4, "Z")
        for o in parts:
            o.matrix_world = R @ o.matrix_world
    jamb(a, b, 0)
    sky_panels(x, a, b, .10, HEAD - .06)
    dress(a, b)


def window(a, b, real=True):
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
    if not real:
        return
    jamb(a, b, SILL)
    sky_panels(x, a, b, SILL + .08, HEAD - .06)
    dress(a, b)


def dress(a, b):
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
    # Una pieza de medio metro no necesita texturas de 2048: con 1024 va sobrada.
    lo, hi = bounds(keep)
    if max(hi - lo) < .75 or asset.startswith(("shrub", "flower", "grass", "fern", "periwinkle", "dandelion", "celandine", "wild")):
        for o in keep:
            for m in o.data.materials:
                m["rt_max_tex"] = 1024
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
    place(load("side_table_01"), X0 + .28, 0.20, 90, z=0)
    place(load("marble_bust_01"), X0 + .27, 0.21, 72, top=.9)
    place(load("fancy_picture_frame_02"), X0 + .05, 0.01, 90, z=1.42)
    place(load("potted_plant_01"), X0 + .47, 1.93, 200, z=0, scale=1.12)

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
    place(load("vintage_suitcase", lambda n: "suitcase_01" in n), -2.56, -0.42, 97, z=0)
    place(load("wicker_basket_01"), -2.32, 0.66, 80, z=0, scale=1.05)
    for k, o in enumerate([b for b in books if b.name.startswith("magazine")][:4]):
        m = clone([o])[0]
        m.matrix_world = Matrix.Translation((-2.40 + .045 * k, 0.66, .03)) @ Matrix.Rotation(math.radians(-14 + 9 * k), 4, "Y") @ Matrix.Scale(.95, 4)
    place(load("Ukulele_01"), -0.80, Y1 - .50, -6, z=0, tilt=-15, scale=1.1)
    place(load("modern_ceiling_lamp_01"), 0.15, 0.25, 0, z=H - .95)
    for o in books:  # los originales, fuera
        bpy.data.objects.remove(o)


# ------------------------------------------------------------------ la casa por fuera

EX = X0 - WALL                     # la cara de fuera de la pared de las ventanas
HX, HY0, HY1, EAVE = 5.6, -6.6, 5.6, 3.42  # hasta dónde llega la casa y dónde empieza el tejado
RIDGE_X, RIDGE_Z = (EX + HX) / 2, 6.35
GROUND = -0.10


def facade():
    """La casa: el estudio es sólo una habitación. Muros de piedra con el hueco de la puerta y de tres
    ventanas en la fachada (las otras dos, con una habitación a oscuras detrás), tejado y chimenea."""
    t = .30
    fake = [(-5.55, -4.25), (3.55, 4.85)]
    holes = sorted(WINDOWS + fake)
    x0, x1 = EX - .075, EX + .005
    ys = [HY0] + [y for h in holes for y in h] + [HY1]
    for i in range(0, len(ys), 2):
        box("muro", (x0, ys[i], GROUND - .3), (x1, ys[i + 1], EAVE), "piedra")
    for a, b in holes:
        low = GROUND - .3 if (a, b) == DOOR else SILL
        if low > 0:
            box("muro", (x0, a, GROUND - .3), (x1, b, SILL), "piedra")
        box("muro", (x0, a, HEAD), (x1, b, EAVE), "piedra")
        # Recercado de sillería: dintel, jambas y alféizar.
        box("sillar", (x0 - .035, a - .22, HEAD - .004), (x1, b + .22, HEAD + .24), "sillar", .010)
        for k in range(8):
            z = max(low, 0) + (HEAD - max(low, 0)) * k / 8
            w = .20 if k % 2 else .13
            for lo, hi in ((a - w, a + .004), (b - .004, b + w)):
                box("sillar", (x0 - .030, lo, z + .003), (x1, hi, z + (HEAD - max(low, 0)) / 8 - .003), "sillar", .010)
        if low > 0:
            box("sillar", (x0 - .075, a - .22, SILL - .09), (x1, b + .22, SILL + .002), "sillar", .010)
    for a, b in fake:
        window(a, b, real=False)
        box("oscuro", (X0 + .9, a - .6, 0), (X0 + 1.0, b + .6, H), "oscuro")
        for y0, y1 in ((a - .6, a - .55), (b + .55, b + .6)):
            box("oscuro", (EX, y0, 0), (X0 + 1.0, y1, H), "oscuro")
        curtain(a - .02, a + .34, 2.88, 5)
        curtain(b - .34, b + .02, 2.88, 6)
    # Los otros tres lados y los hastiales.
    box("muro", (x1, HY0, GROUND - .3), (HX, HY0 + t, EAVE), "piedra")
    box("muro", (x1, HY1 - t, GROUND - .3), (HX, HY1, EAVE), "piedra")
    box("muro", (HX - t, HY0, GROUND - .3), (HX, HY1, EAVE), "piedra")
    for y0, y1 in ((HY0, HY0 + t), (HY1 - t, HY1)):
        v = [(x, y, z) for y in (y0, y1) for x, z in ((x0, EAVE), (HX, EAVE), (RIDGE_X, RIDGE_Z - .06))]
        mesh("hastial", v, [(0, 1, 2), (3, 5, 4)], "piedra")
    # Tejado: dos aguas con su grosor, el alero blanco, caballete, canalón y bajante.
    over = .42
    slope = (RIDGE_Z - EAVE) / (RIDGE_X - x0)
    for side in (-1, 1):
        ex = (x0 - over) if side < 0 else (HX + over)
        ez = EAVE - over * slope
        for dz, mat in ((.10, "teja"), (0.0, "blanco")):
            v = [(ex, HY0 - over, ez + dz), (ex, HY1 + over, ez + dz), (RIDGE_X, HY1 + over, RIDGE_Z + dz), (RIDGE_X, HY0 - over, RIDGE_Z + dz)]
            length = math.hypot(RIDGE_X - ex, RIDGE_Z - ez)
            uv = [(HY0 / TILE["teja"], 0), (HY1 / TILE["teja"], 0), (HY1 / TILE["teja"], length / TILE["teja"]), (HY0 / TILE["teja"], length / TILE["teja"])]
            mesh("tejado", v, [(0, 1, 2, 3)], mat, uv)
        box("alero", (min(ex, ex + .02 * side), HY0 - over, ez - .13), (max(ex, ex + .02 * side), HY1 + over, ez + .11), "blanco", .006)
        for y in (HY0 - over, HY1 + over):  # la tabla que remata cada hastial
            v = [(ex, y, ez - .06), (ex, y, ez + .12), (RIDGE_X, y, RIDGE_Z + .12), (RIDGE_X, y, RIDGE_Z - .06)]
            v += [(p[0], y + (.03 if y > 0 else -.03), p[2]) for p in v]
            mesh("cabio", v, [(0, 1, 2, 3), (4, 7, 6, 5), (1, 5, 6, 2), (0, 3, 7, 4)], "blanco")
        # Canalón de media caña.
        n, r = 14, .065
        v = [(ex + side * r + r * math.cos(math.pi * q / n) * -side, y, ez - .02 - r * math.sin(math.pi * q / n)) for y in (HY0 - over, HY1 + over) for q in range(n + 1)]
        mesh("canalon", v, [(q, q + 1, n + 2 + q, n + 1 + q) for q in range(n)], "zinc", None, True)
    cylinder("caballete", (RIDGE_X, HY0 - over, RIDGE_Z + .08), (RIDGE_X, HY1 + over, RIDGE_Z + .08), .11, "sillar", 20)
    ex, ez = x0 - over - .065, EAVE - over * slope - .08
    cylinder("bajante", (ex, HY1 - .25, ez), (x0 - .06, HY1 - .25, ez - .45), .038, "zinc")
    cylinder("bajante", (x0 - .06, HY1 - .25, ez - .45), (x0 - .06, HY1 - .25, GROUND), .038, "zinc")
    cx, cy = RIDGE_X + .55, 3.4
    box("chimenea", (cx - .42, cy - .55, 4.6), (cx + .42, cy + .55, 7.35), "piedra")
    box("chimenea", (cx - .50, cy - .63, 7.33), (cx + .50, cy + .63, 7.47), "sillar", .015)
    for d in (-.26, .26):
        cylinder("sombrerete", (cx, cy + d, 7.45), (cx, cy + d, 7.85), .13, "barro")
    # El techo del estudio y los huecos del desván, para que no se cuele la luz.
    box("desvan", (EX, HY0 + t, EAVE - .05), (HX - t, HY1 - t, EAVE - .01), "oscuro")


# ------------------------------------------------------------------ el jardín

def height(x, y):
    """El terreno: llano junto a la casa, ondulado y algo más alto al alejarse."""
    d = max(0.0, max(-10.5 - x, x - 7.5, abs(y) - 8.5))
    far = max(0.0, d - 40)
    k = min(1.0, d / 16.0)
    k = k * k * (3 - 2 * k)
    return GROUND + k * (0.55 + 0.35 * math.sin(x * .21 + 1.3) * math.cos(y * .17) + 0.02 * min(d, 40)) + min(9.0, .0022 * far * far) * (.75 + .35 * math.sin(x * .023 + 2) * math.cos(y * .019)) + .012 * math.sin(x * 1.7) * math.sin(y * 1.9 + .5)


PATH = [(-9.2, -1.35), (-11.2, -1.6), (-13.4, -2.8), (-15.8, -4.9), (-18.6, -6.6), (-22.0, -7.4), (-27.0, -7.2)]


def path_distance(x, y):
    p, best = Vector((x, y)), 99.0
    for a, b in zip(PATH, PATH[1:]):
        a, b = Vector(a), Vector(b)
        t = max(0.0, min(1.0, (p - a).dot(b - a) / (b - a).length_squared))
        best = min(best, (a + (b - a) * t - p).length)
    return best


def bed(x, y):
    """¿Es parterre? Cuánto se mete dentro (metros); negativo fuera."""
    around = min(x + 10.6, -8.45 - x, y + 7.0, 6.2 - y)         # la franja delante de la terraza
    side1 = min(x + 10.6, EX - x, y - 4.55, 6.6 - y)            # a la izquierda y a la derecha
    side2 = min(x + 10.6, EX - x, -5.55 - y, y + 7.6)
    island = 2.1 - math.hypot((x + 15.6) / 1.25, y - 3.4)       # y una isla en el césped, con un árbol
    wave = .22 * math.sin(1.7 * x + .6) * math.sin(1.3 * y) + .12 * math.sin(3.1 * y + x)
    return min(max(around, side1, side2, island) + wave, path_distance(x, y) - .95)


def ground():
    # Una malla más fina cerca de la casa.
    def axis(lo, hi, mid0, mid1, fine, coarse):
        a = list(np.arange(mid0, mid1, fine))
        left, x, st = [], mid0, fine
        while x > lo:
            st = min(st * 1.12, coarse)
            x -= st
            left.append(x)
        right, x, st = [], a[-1], fine
        while x < hi:
            st = min(st * 1.12, coarse)
            x += st
            right.append(x)
        return left[::-1] + a + right
    xs, ys = axis(-230, 210, -19, 7, .20, 12), axis(-220, 220, -10, 10, .20, 12)
    v = [(x, y, height(x, y) - .02) for y in ys for x in xs]
    uv = [(x / TILE["cesped"], y / TILE["cesped"]) for y in ys for x in xs]
    n = len(xs)
    f = [(j * n + i, j * n + i + 1, (j + 1) * n + i + 1, (j + 1) * n + i) for j in range(len(ys) - 1) for i in range(n - 1)]
    o = mesh("terreno", v, f, "cesped", uv, True)
    o.data.materials.append(M["tierra"])
    for p in o.data.polygons:
        c = p.center
        if bed(c.x, c.y) > 0 or (EX - .8 < c.x < HX + .8 and HY0 - .8 < c.y < HY1 + .8):
            p.material_index = 1
    # La tierra de los parterres, algo abombada, tapa la costura.
    st = .12
    gx, gy = np.arange(-19, EX, st), np.arange(-8.2, 7.4, st)
    idx, vv, uu, ff = {}, [], [], []

    def vert(i, j):
        if (i, j) not in idx:
            x, y = float(gx[i]), float(gy[j])
            b = bed(x, y)
            idx[i, j] = len(vv)
            vv.append((x, y, height(x, y) + min(.10, max(b, -.12) * .30) + (.012 * math.sin(9 * x) * math.sin(11 * y) if b > 0 else 0)))
            uu.append((x / TILE["tierra"], y / TILE["tierra"]))
        return idx[i, j]
    for j in range(len(gy) - 1):
        for i in range(len(gx) - 1):
            if bed(float(gx[i]) + st / 2, float(gy[j]) + st / 2) > -.10:
                ff.append((vert(i, j), vert(i + 1, j), vert(i + 1, j + 1), vert(i, j + 1)))
    mesh("parterre", vv, ff, "tierra", uu, True)
    # La terraza, con su borde de sillería, y el camino.
    box("terraza", (-8.45, -5.55, -.4), (EX + .02, 4.55, -.045), "losas")
    for lo, hi in (((-8.62, -5.72, -.4), (-8.42, 4.72, -.030)), ((-8.62, -5.72, -.4), (EX, -5.52, -.030)), ((-8.62, 4.52, -.4), (EX, 4.72, -.030))):
        box("bordillo", lo, hi, "sillar", .012)
    pts = [Vector((-8.55, -1.32))] + [Vector(p) for p in PATH]
    dense = []
    for a, b in zip(pts, pts[1:]):
        dense += [a.lerp(b, k / 14) for k in range(14)]
    for _ in range(10):
        dense = [dense[0]] + [(dense[k - 1] + dense[k] * 2 + dense[k + 1]) / 4 for k in range(1, len(dense) - 1)] + [dense[-1]]
    vv, uu, ff, along = [], [], [], 0.0
    for k, p in enumerate(dense):
        d = (dense[min(k + 1, len(dense) - 1)] - dense[max(k - 1, 0)]).normalized()
        s = Vector((-d.y, d.x))
        along += (p - dense[k - 1]).length if k else 0
        for q in range(5):
            e = (q / 4 - .5) * 1.5
            c = p + s * e
            vv.append((c.x, c.y, height(c.x, c.y) + .012 - (.05 if q in (0, 4) else 0)))
            uu.append((c.x / TILE["losas"], c.y / TILE["losas"]))
    for k in range(len(dense) - 1):
        ff += [(5 * k + q, 5 * k + q + 1, 5 * k + q + 6, 5 * k + q + 5) for q in range(4)]
    mesh("camino", vv, ff, "losas", uu, True)


PROTOS = {}


def proto(name, objs):
    """Un molde: sus mallas juntas en una, en el origen. No se ve: sólo sus copias (instance)."""
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.data = o.data.copy()
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    o = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    o.name = "molde_" + name
    o["rt_proto"] = name
    o.hide_render = True
    PROTOS[name] = o
    return o


def cutout(img):
    """Hay texturas de hojas sobre fondo negro y sin transparencia: el recorte se saca de ese negro, y el
    color de las hojas se extiende por el fondo para que los bordes no queden oscuros. None si no lo es."""
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)
    top = px[..., :3].max(-1)
    if px[..., 3].min() < .9 or (top < .02).mean() < .25:
        return None
    path = f"{os.path.dirname(OUT)}/recorte_{img.name.split('.')[0]}.png"
    if not os.path.exists(path):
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
        i.filepath_raw, i.file_format = path, "PNG"
        i.save()
        bpy.data.images.remove(i)
    return bpy.data.images.load(path, check_existing=True)


def plants(asset, pick=None, tint=None):
    """Las variantes de una planta, cada una con el pie en el origen."""
    out = []
    for o in load(asset, pick):
        lo, hi = bounds([o])
        c = o.matrix_world.translation
        # El origen de cada variante está en su tallo; en vertical, su punto más bajo.
        o.matrix_world = Matrix.Translation((-c.x, -c.y, -lo.z)) @ o.matrix_world
        for m in o.data.materials:
            if not m or m.get("rt_leaf"):
                continue
            m["rt_leaf"] = 1
            nt = m.node_tree
            b = nt.nodes.get("Principled BSDF")
            for l in list(b.inputs["Metallic"].links):  # algunas traen ahí otra cosa y salían negras
                nt.links.remove(l)
            b.inputs["Metallic"].default_value = 0
            links = b.inputs["Base Color"].links
            if links and links[0].from_node.type == "TEX_IMAGE":
                tex = links[0].from_node
                cut = cutout(tex.image)
                if cut:
                    tex.image = cut
                    nt.links.new(tex.outputs["Alpha"], b.inputs["Alpha"])
                    m.blend_method = "CLIP"
            if tint and links:
                mx = nt.nodes.new("ShaderNodeMix")
                mx.data_type, mx.blend_type = "RGBA", "MULTIPLY"
                mx.inputs[0].default_value = 1.0
                src = links[0].from_socket
                nt.links.new(src, mx.inputs[6])
                mx.inputs[7].default_value = (*tint, 1)
                nt.links.new(mx.outputs[2], b.inputs["Base Color"])
            if m.blend_method != "OPAQUE" or "leaves" in m.name:
                m["rt_leaf"] = 2  # una hoja: la luz la atraviesa (en Cycles, no: es sólo una comparación)
        out.append(o)
    bpy.context.view_layer.update()
    return out


def instance(name, x, y, yaw=0.0, scale=1.0, z=None, tilt=0.0):
    src = PROTOS[name]
    o = bpy.data.objects.new("copia_" + name, src.data)
    o["rt_of"] = name
    o.matrix_world = Matrix.Translation((x, y, height(x, y) if z is None else z)) @ Matrix.Rotation(yaw, 4, "Z") @ \
        Matrix.Rotation(tilt, 4, "X") @ Matrix.Scale(scale, 4)
    sc.collection.objects.link(o)
    return o


def lawn_patch(name, tufts, seed, n, wild):
    """Un metro cuadrado de césped: matas de varias clases, giradas y encogidas a su aire."""
    r = random.Random(seed)
    parts = []
    for k in range(n):
        src = r.choice(tufts)
        o = src.copy()
        s = r.uniform(.65, 1.05) * (1.35 if wild else 1.15)
        o.matrix_world = Matrix.Translation(((k % 12 + r.random()) / 12 - .5, (k // 12 + r.random()) / (n / 12) - .5, -.012)) @ \
            Matrix.Rotation(r.uniform(0, 6.28), 4, "Z") @ Matrix.Diagonal((s, s, s * r.uniform(.50, .80) * (1.4 if wild else .85), 1)) @ src.matrix_world
        sc.collection.objects.link(o)
        parts.append(o)
    proto(name, parts)


def garden():
    r = random.Random(21)
    M["barro"] = material("barro", (0.42, 0.17, 0.09), 0.8)
    ground()

    # Moldes.
    tufts = plants("grass_medium_02", None, (0.62, 0.92, 0.45))
    low = plants("grass_bermuda_01", lambda n: any(k in n for k in ("medium", "seedling")), (0.80, 1.0, 0.62))
    for k in range(4):
        lawn_patch("cesped%d" % k, tufts[:4] + low, k, 240, False)
    lawn_patch("prado0", tufts, 9, 108, True)
    lawn_patch("prado1", tufts, 10, 108, True)
    kinds = {}
    for name, asset, pick in (("laurel", "searsia_burchellii", None), ("lucida", "searsia_lucida", lambda n: any(k in n for k in ("_a_", "_b_", "_c_", "_d_", "_e_"))),
                              ("mata", "shrub_04", None), ("espiga", "shrub_03", None), ("helecho", "fern_02", None), ("vinca", "periwinkle_plant", None),
                              ("gazania", "flower_gazania", lambda n: any(k in n for k in ("_d_", "_e_", "_f_", "_g_", "_h_"))), ("lirio", "flower_empodium", None),
                              ("rooibos", "wild_rooibos_bush", None), ("diente", "dandelion_01", lambda n: "_a_" not in n and "_b_" not in n), ("celidonia", "celandine_01", None),
                              ("arbol", "island_tree_02", None), ("acacia", "tree_small_02", None)):
        kinds[name] = [proto(f"{name}{k}", [o])["rt_proto"] for k, o in enumerate(plants(asset, pick))]
    for name, asset in (("roca", "namaqualand_boulder_06"), ("musgo", "rock_moss_set_01"), ("penasco", "boulder_01")):
        ob = load(asset)
        for o in ob:
            lo, hi = bounds([o])
            o.matrix_world = Matrix.Translation((-(lo.x + hi.x) / 2, -(lo.y + hi.y) / 2, -lo.z)) @ o.matrix_world
        bpy.context.view_layer.update()
        kinds[name] = [proto(f"{name}{k}", [o])["rt_proto"] for k, o in enumerate(ob)]
    for o in tufts + low:
        bpy.data.objects.remove(o)

    house = lambda x, y, m: HX + m > x > EX - m and HY1 + m > y > HY0 - m
    terrace = lambda x, y, m: -8.6 - m < x < EX + m and -5.7 - m < y < 4.7 + m
    # Césped: un parche por metro cuadrado, y donde ya no se distingue, más grandes y separados.
    for i in range(-34, 22):
        for j in range(-26, 27):
            x, y = i + .5 + r.uniform(-.1, .1), j + .5 + r.uniform(-.1, .1)
            d = math.hypot(x + 6, y)
            if house(x, y, .5) or terrace(x, y, .5) or bed(x, y) > -.22 or path_distance(x, y) < 1.02 or d > 28:
                continue
            wild = d > 14 + 2 * math.sin(3 * math.atan2(y, x + 6))
            instance(("prado%d" % r.randint(0, 1)) if wild else ("cesped%d" % r.randint(0, 3)), x, y, r.randint(0, 3) * math.pi / 2, r.uniform(1.0, 1.1))
            if not wild and r.random() < .10:
                instance(r.choice(kinds["diente"]), x + r.uniform(-.4, .4), y + r.uniform(-.4, .4), r.uniform(0, 6.28), r.uniform(.7, 1.0))
    # Parterres: de fuera a dentro, de las matas bajas a los arbustos.
    placed = []

    def try_place(names, x, y, room, lo, hi, sink=.0):
        if any(math.hypot(x - a, y - b) < (room + c) for a, b, c in placed):
            return False
        placed.append((x, y, room))
        instance(r.choice(names), x, y, r.uniform(0, 6.28), r.uniform(lo, hi), height(x, y) + .05 - sink)
        return True
    spots = lambda n: ((r.uniform(-18.6, EX - .3), r.uniform(-7.9, 7.0)) for _ in range(n))
    instance(kinds["arbol"][0], -15.6, 3.4, .6, 1.25)
    placed.append((-15.6, 3.4, .75))
    for x, y, s, a in ((-10.0, 1.9, .8, .4), (-9.6, -4.4, .7, 2.0), (-13.9, 4.6, .9, 1.0), (-10.1, 5.6, .6, 3.0), (-17.2, 2.2, .7, 5.0)):
        instance(r.choice(kinds["roca"] + kinds["musgo"][:3]) if s < .85 else kinds["penasco"][0], x, y, a, s * .55, height(x, y) - .08)
        placed.append((x, y, .5 * s))
    for x, y in spots(500):
        if bed(x, y) > .55:
            try_place(kinds["lucida"] + kinds["rooibos"][:3], x, y, .52, .62, .95)
    for x, y in spots(2200):
        if bed(x, y) > .30:
            try_place(kinds["helecho"][1:3] + kinds["rooibos"] + kinds["lucida"][3:], x, y, .20, .85, 1.3)
    for x, y in spots(12000):
        b = bed(x, y)
        if b > .04:
            patch = math.sin(1.1 * x + 2) * math.sin(1.4 * y)
            low_ones = kinds["gazania"] if patch > .25 else kinds["vinca"] if patch > -.25 else kinds["lirio"] + kinds["espiga"]
            try_place(low_ones if r.random() < .8 else kinds["mata"] + kinds["celidonia"], x, y, .060, 1.0, 1.6)
    # Seto y árboles alrededor, que cierran la vista hasta el fondo.
    for k in range(120):
        a = 2 * math.pi * k / 120 + r.uniform(-.02, .02)
        d = 23.5 + r.uniform(-1.6, 4.0)
        x, y = -4 + d * math.cos(a) * 1.12, d * math.sin(a)
        if path_distance(x, y) < 2.2:
            continue
        instance(r.choice(kinds["laurel"][:2] + kinds["lucida"][:2]), x, y, r.uniform(0, 6.28), r.uniform(.9, 1.45))
    for x, y, s in ((-19.5, 11.5, 1.6), (-13.0, 15.5, 1.5), (-21.5, -12.0, 1.7), (-12.5, -14.0, 1.45), (-27, 3.0, 1.8), (-4, 17.5, 1.6), (-3, -17, 1.6), (9.5, 12, 1.7), (11, -10, 1.7),
                    (-25, -3.0, 1.5), (-24, 14.0, 1.9), (3, 20, 1.8), (13, 1, 1.8)):
        instance(kinds["acacia"][0], x, y, r.uniform(0, 6.28), s)
    for x, y, s in ((-22.5, 8.0, 1.5), (-18.0, -13.0, 1.4), (7.5, 16.0, 1.6), (6, -16, 1.5)):
        instance(kinds["arbol"][0], x, y, r.uniform(0, 6.28), s)

    # Y a lo lejos, un bosque que tapa el horizonte.
    for k in range(420):
        a, d = r.uniform(0, 2 * math.pi), 31 + 75 * r.random() ** 1.3
        x, y = -4 + d * math.cos(a), d * math.sin(a)
        if path_distance(x, y) < 3:
            continue
        big = r.random() < .45
        instance(r.choice(kinds["acacia"] + kinds["arbol"]) if big else r.choice(kinds["laurel"][:2]), x, y, r.uniform(0, 6.28),
                 r.uniform(1.5, 2.4) if big else r.uniform(1.0, 1.9))

    # La terraza.
    z = -.045
    tset = load("outdoor_table_chair_set_01")
    place(tset, -6.35, 2.45, 24, z=z)
    top = surface_below(-6.35, 2.45, 1.2)
    place(load("wooden_lantern_01"), -6.42, 2.40, 30, z=z + .73 if top < .4 else top)
    place(load("painted_wooden_bench"), EX - .36, -.02, 90, z=z)
    place(load("watering_can_metal_01"), EX - .42, -3.0, 60, z=z)
    place(load("stone_fire_pit"), -6.4, -3.7, 20, z=z - .02)
    for x, y, yaw, a in ((EX - .34, 3.05, 90, "planter_box_02"), (EX - .38, -3.55, 90, "planter_box_02")):
        place(load(a), x, y, yaw, z=z)
        for k in range(13):
            instance(r.choice(kinds["vinca"][:3] + kinds["gazania"][2:] + kinds["lirio"][:2]), x + r.uniform(-.12, .12), y - .46 + .92 * k / 12, r.uniform(0, 6.28), r.uniform(.8, 1.1), z + .30)
    place(load("planter_box_03"), -8.05, 4.0, 0, z=z)
    for k in range(9):
        instance(r.choice(kinds["mata"] + kinds["vinca"]), -8.35 + .6 * k / 8, 4.0 + r.uniform(-.15, .15), r.uniform(0, 6.28), 1.1, z + .68)
    for asset, x, y, yaw, s in (("potted_plant_01", EX - .42, -.50 - 2.1, 40, 1.0), ("potted_plant_02", EX - .48, 2.32, 120, 1.05), ("potted_plant_02", -8.0, -5.0, 20, 1.2)):
        place(load(asset), x, y, yaw, z=z, scale=s)


def outdoors():
    """El jardín: un trozo de esfera lejos con la foto HDR, que además es lo que ilumina (en Cycles)."""
    img = bpy.data.images.load(f"{SRC}/symmetrical_garden_02_4k.hdr")
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)[..., :3]
    bpy.data.images.remove(img)
    px = np.roll(px, int(SKY_TURN * w), axis=1)
    half = px[:, w // 4:3 * w // 4]  # la otra mitad de la foto tiene una pérgola: se repite ésta en espejo
    px = np.concatenate([half[:, :w // 4][:, ::-1], half, half[:, w // 4:][:, ::-1]], 1)
    lo, hi = int(h * .46), h  # de un poco bajo el horizonte al cenit: lo demás lo tapa el jardín
    px = px[lo:hi]
    clipped = np.minimum(px, SKY_CLIP)
    sc["rt_ambient"] = AMBIENT
    sc["rt_room"] = [X0 - .20, Y0, 0.0, X1, Y1, H]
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
    nu, nv, R = 128, 40, 75.0
    v, uv, f = [], [], []
    for j in range(nv + 1):
        e = (lo + (hi - lo) * j / nv) / h * math.pi - math.pi / 2
        for k in range(nu + 1):
            a = 2 * math.pi * k / nu  # la vuelta entera; el centro de la foto queda en -x
            v.append((R * math.cos(e) * math.cos(a), R * math.cos(e) * math.sin(a), 1.4 + R * math.sin(e)))
            uv.append((1 - k / nu, j / nv))
    for j in range(nv):
        for k in range(nu):
            a = j * (nu + 1) + k
            f.append((a, a + 1, a + nu + 2, a + nu + 1))
    o = mesh("jardin", v, f, "jardin", uv, True)
    o["rt_group"] = "fondo"
    o.visible_shadow = False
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
M["oscuro"] = material("oscuro", (0.015, 0.014, 0.013), 0.9)
room()
furnish()
garden()
facade()
outdoors()
camera()
bpy.ops.outliner.orphans_purge(do_recursive=True)
sc.view_settings.view_transform, sc.view_settings.look = "Filmic", "High Contrast"
sc.render.engine = "CYCLES"
print("triángulos:", sum(len(p.vertices) - 2 for o in sc.objects if o.type == "MESH" for p in o.data.polygons), "objetos:", len(sc.objects))
bpy.ops.wm.save_as_mainfile(filepath=OUT, compress=True)
