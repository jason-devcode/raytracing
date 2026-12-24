# Exporta una escena de Blender (.blend) a lo que entiende el motor GPU:
#
#   escena.glb   la geometría (con los modificadores aplicados) y materiales PBR sencillos
#   escena.luces las luces (las de Blender y las superficies que emiten) y la cámara, en texto
#
# Se ejecuta dentro de Blender, sin ventana:
#
#   blender -b escena.blend --python gpu/tools/export_blend.py -- salida.glb \
#           [--texturas carpeta] [--max-tex 1024] [--suelo "nombre de material" 4096]
#
# Los materiales de Cycles pueden ser redes de nodos arbitrarias (ruidos, mezclas, rampas...).
# El motor sólo entiende "color (o textura) + metal + rugosidad + emisión + cristal + recorte
# por alfa", así que cada material se reconstruye con esas piezas:
#   - Color base: el valor, o la primera textura que llega al enchufe (atravesando mezclas,
#     grupos y ajustes de color, que se pierden).
#   - Rugosidad: una textura si llega directa (o por una rampa); si no, una estimación.
#   - Alfa: la textura que llega al enchufe (con recorte al 50 %), metida en el canal alfa del
#     color base, que es donde la busca glTF.
#   - Mezclas con Transparent/Glass: cristal (KHR_materials_transmission).
#   - Emission: emisión con su intensidad (KHR_materials_emissive_strength).
# Las texturas proyectadas con coordenadas de objeto (no UV) se convierten en UVs, y el suelo
# (si se indica con --suelo) se hornea entero con Cycles: color y rugosidad a dos texturas, así
# se conservan los charcos y las mezclas procedurales tal cual.
#
# Las coordenadas pasan de Blender (Z arriba) a las del motor (Y arriba): (x, y, z) -> (x, z, -y),
# igual que hace el exportador de glTF.
import bpy
import math
import os
import resource
import sys

import numpy as np
from mathutils import Vector


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not argv:
        raise SystemExit("uso: blender -b escena.blend --python export_blend.py -- salida.glb [opciones]")
    opts = {"out": argv[0], "textures": None, "max_tex": 1024, "floor": None, "floor_res": 4096}
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--texturas":
            opts["textures"] = argv[i + 1]; i += 2
        elif a == "--max-tex":
            opts["max_tex"] = int(argv[i + 1]); i += 2
        elif a == "--suelo":
            opts["floor"] = argv[i + 1]; opts["floor_res"] = int(argv[i + 2]); i += 3
        else:
            raise SystemExit("opción desconocida: " + a)
    return opts


def paso(texto):
    """Traza de avance con la memoria máxima usada (las escenas grandes pueden agotar la RAM)."""
    mb = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024
    print("[%4.0f MB] %s" % (mb, texto), flush=True)


def yup(v):
    return [v[0], v[2], -v[1]]


# ------------------------------------------------------------------ imágenes

def find_missing_images(tex_dir):
    """Las imágenes que no están empaquetadas ni en su ruta se buscan por nombre en tex_dir."""
    if not tex_dir:
        return
    by_name = {}
    for root, _, files in os.walk(tex_dir):
        for f in files:
            by_name[f.lower()] = os.path.join(root, f)
    for img in bpy.data.images:
        if img.packed_file or img.source != "FILE":
            continue
        if os.path.exists(bpy.path.abspath(img.filepath)):
            continue
        base = os.path.basename(img.filepath.replace("\\", "/")).lower()
        if base in by_name:
            img.filepath = by_name[base]
            img.reload()


def image_ok(img):
    return img is not None and img.size[0] > 0 and img.size[1] > 0


def pixels(img):
    a = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
    img.pixels.foreach_get(a)
    return a.reshape(img.size[1], img.size[0], 4)


_prepared = {}


def new_image(name, px, colorspace):
    """Imagen nueva con esos píxeles (h, w, 4). Siempre nueva y no una copia retocada: de una
    imagen empaquetada, el exportador de glTF mete en el .glb los bytes originales (JPEG y sin
    los cambios)."""
    h, w = px.shape[:2]
    out = bpy.data.images.new("rt_" + name, w, h, alpha=True)
    out.colorspace_settings.name = colorspace
    out.pixels.foreach_set(px.astype(np.float32).ravel())
    out.file_format = "PNG"
    out.pack()  # si no, Blender puede descartar el contenido y dejarla negra
    return out


def prepared(img, max_size):
    """La imagen como PNG y como mucho de max_size de lado."""
    key = (img.name, max_size)
    if key not in _prepared:
        w, h = img.size
        s = min(1.0, max_size / max(w, h))
        c = img.copy()
        if s < 1.0:
            c.scale(max(1, int(round(w * s))), max(1, int(round(h * s))))
        _prepared[key] = new_image(img.name, pixels(c), img.colorspace_settings.name)
        bpy.data.images.remove(c)
    return _prepared[key]


# ------------------------------------------------------------------ análisis de los nodos

FACTOR_NAMES = {"Fac", "Factor"}


def upstream_image(sock, depth=0):
    """La primera textura que alimenta el enchufe (las entradas de color antes que los factores).
    Devuelve (nodo de imagen, nombre de su salida) o (None, None)."""
    if depth > 12 or not sock.is_linked:
        return None, None
    link = sock.links[0]
    n = link.from_node
    if n.type == "TEX_IMAGE" and image_ok(n.image):
        return n, link.from_socket.name
    if n.type == "GROUP":
        # Dentro del grupo no se entra: se prueba con sus entradas (casi siempre la textura
        # viene de fuera, como "base color" en un preset de material).
        pass
    ins = [i for i in n.inputs if i.is_linked]
    ins.sort(key=lambda i: i.name in FACTOR_NAMES)
    for i in ins:
        r = upstream_image(i, depth + 1)
        if r[0] is not None:
            return r
    return None, None


def base_image(sock, depth=0):
    """La textura que da el color base, atravesando ajustes de color, presets y mezclas (por su
    lado A). None si el color sale de mezclar colores lisos (entonces, color_estimate)."""
    if depth > 12 or not sock.is_linked:
        return None
    n = sock.links[0].from_node
    if n.type == "TEX_IMAGE":
        return n if image_ok(n.image) else None
    if n.type == "GROUP":
        nxt = [i for i in n.inputs if i.name.lower() == "base color"]
    elif n.type == "MIX":
        nxt = [n.inputs[6]]
    elif n.type == "MIX_RGB":
        nxt = [n.inputs[1]]
    elif n.type == "REROUTE":
        nxt = [n.inputs[0]]
    else:
        nxt = [i for i in n.inputs if i.name == "Color"]
    return base_image(nxt[0], depth + 1) if nxt else None


def value_adjust(sock, depth=0):
    """Cuánto oscurecen los nodos Hue/Saturation/Value que hay de camino a la textura."""
    if depth > 12 or not sock.is_linked:
        return 1.0
    n = sock.links[0].from_node
    k = n.inputs["Value"].default_value if n.type == "HUE_SAT" and not n.inputs["Value"].is_linked else 1.0
    nxt = [i for i in n.inputs if i.name in ("Color", "Input")]
    return k * (value_adjust(nxt[0], depth + 1) if nxt else 1.0)


def color_estimate(sock, depth=0):
    """Color medio aproximado de una red de mezclas."""
    if not sock.is_linked:
        v = sock.default_value
        return np.array([v] * 3 if isinstance(v, float) else v[:3], np.float32)
    n = sock.links[0].from_node
    if depth > 12:
        return np.full(3, 0.5, np.float32)
    if n.type == "TEX_IMAGE" and image_ok(n.image):
        return image_at(n.image, 64, 64)[..., :3].mean(axis=(0, 1))
    if n.type == "MIX" and n.data_type == "RGBA":
        f = 0.3 if n.inputs[0].is_linked else n.inputs[0].default_value
        a, b = color_estimate(n.inputs[6], depth + 1), color_estimate(n.inputs[7], depth + 1)
        return a + f * ((a * b if n.blend_type in ("MULTIPLY", "OVERLAY") else b) - a)
    if n.type == "REROUTE":
        return color_estimate(n.inputs[0], depth + 1)
    return np.full(3, 0.5, np.float32)


def group_tint(sock, img):
    """Presets de material con "color overlay" (la pintura de las columnas): cuánto cambia el
    overlay el color medio de la textura, como un factor que la multiplica."""
    n = sock.links[0].from_node
    if n.type != "GROUP" or "color overlay" not in n.inputs or "col_ovr_val" not in n.inputs:
        return (1.0, 1.0, 1.0)
    f, b = n.inputs["col_ovr_val"].default_value, np.array(n.inputs["color overlay"].default_value[:3])
    a = image_at(img, 64, 64)[..., :3].mean(axis=(0, 1))
    o = np.where(a < 0.5, a * (1 - f + 2 * f * b), 1 - (1 - f + 2 * f * (1 - b)) * (1 - a))
    return tuple(float(x) for x in np.clip(o / a, 0, 1))


def multiply_tint(sock):
    """Textura multiplicada por un color liso (un nodo Mix en modo Multiply): ese color."""
    n = sock.links[0].from_node
    if n.type == "MIX" and n.data_type == "RGBA" and n.blend_type == "MULTIPLY" and not n.inputs[7].is_linked and not n.inputs[0].is_linked:
        f = n.inputs[0].default_value
        return tuple(1 - f + f * c for c in n.inputs[7].default_value[:3])
    return (1.0, 1.0, 1.0)


def mapping_of(img_node):
    """Escala (uniforme o no) y salida de coordenadas que usa una textura: ((sx, sy), 'UV'|'Object'|...)."""
    sock = img_node.inputs["Vector"]
    scale = (1.0, 1.0)
    coord = "UV"
    depth = 0
    while sock.is_linked and depth < 8:
        n = sock.links[0].from_node
        if n.type == "MAPPING":
            sc = n.inputs["Scale"].default_value
            scale = (scale[0] * sc[0], scale[1] * sc[1])
            sock = n.inputs["Vector"]
        elif n.type == "TEX_COORD":
            coord = sock.links[0].from_socket.name
            break
        elif n.type == "REROUTE":
            sock = n.inputs[0]
        else:
            break  # otro mapeo (grupos de mapeo): se queda con lo que haya
        depth += 1
    return scale, coord


def scalar_estimate(sock, default):
    """Valor aproximado de un enchufe numérico conectado a algo que no es una textura directa."""
    if not sock.is_linked:
        v = sock.default_value
        return float(v) if isinstance(v, float) else float(v[0])
    n = sock.links[0].from_node
    if n.type == "VALTORGB":
        cols = [sum(e.color[:3]) / 3 for e in n.color_ramp.elements]
        return sum(cols) / len(cols)
    if n.type == "REROUTE":
        return scalar_estimate(n.inputs[0], default)
    if n.type == "MATH" and n.operation in ("MULTIPLY", "ADD", "SUBTRACT"):
        a = scalar_estimate(n.inputs[0], default)
        b = scalar_estimate(n.inputs[1], default)
        return {"MULTIPLY": a * b, "ADD": a + b, "SUBTRACT": a - b}[n.operation]
    return default


def surface_node(mat):
    if not mat.use_nodes:
        return None
    outs = [n for n in mat.node_tree.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output]
    if not outs or not outs[0].inputs["Surface"].is_linked:
        return None
    n = outs[0].inputs["Surface"].links[0].from_node
    while n.type == "REROUTE" and n.inputs[0].is_linked:
        n = n.inputs[0].links[0].from_node
    return n


def shader_nodes(n, acc):
    """Todos los shaders de una mezcla (MIX_SHADER/ADD_SHADER anidados)."""
    if n.type in ("MIX_SHADER", "ADD_SHADER"):
        for i in n.inputs:
            if i.type == "SHADER" and i.is_linked:
                m = i.links[0].from_node
                while m.type == "REROUTE" and m.inputs[0].is_linked:
                    m = m.inputs[0].links[0].from_node
                shader_nodes(m, acc)
    else:
        acc.append(n)
    return acc


def orm_image(bsdf):
    """La textura con la rugosidad en el verde y el metal en el azul (la de glTF), y por cuánto se
    multiplica el metal (0 si no lo usa). (None, 0) si la rugosidad no viene así."""
    r = bsdf.inputs["Roughness"]
    if not r.is_linked or r.links[0].from_node.type != "SEPARATE_COLOR" or r.links[0].from_socket.name != "Green":
        return None, 0.0
    sep = r.links[0].from_node
    if not sep.inputs[0].is_linked or sep.inputs[0].links[0].from_node.type != "TEX_IMAGE":
        return None, 0.0
    img = sep.inputs[0].links[0].from_node.image
    m, k = bsdf.inputs["Metallic"], 1.0
    if not m.is_linked:
        return (img if image_ok(img) else None), (1.0 if m.default_value > 0.99 else 0.0)
    src = m.links[0].from_node
    if src.type == "MATH" and src.operation == "MULTIPLY":
        k = next((i.default_value for i in src.inputs[:2] if not i.is_linked), 1.0)
    return (img if image_ok(img) else None), float(k)


def describe(mat, opts):
    """Lo que el motor puede usar de un material: dict con color, texturas, metal, rugosidad,
    emisión, cristal y alfa."""
    d = {"color": (0.8, 0.8, 0.8), "tex": None, "metal": 0.0, "rough": 0.5, "rough_tex": None,
         "normal_tex": None, "emit": (0.0, 0.0, 0.0), "glass": False, "alpha": None,
         "coat": 0.0, "object_coords": None, "emit_tex": None, "backdrop": bool(mat.get("rt_backdrop")), "leaf": mat.get("rt_leaf") == 2,
         "max_tex": int(mat.get("rt_max_tex", 0)) or opts["max_tex"]}
    n = surface_node(mat)
    if n is None:
        return d
    parts = shader_nodes(n, [])
    types = {p.type for p in parts}
    if "BSDF_TRANSPARENT" in types or "BSDF_GLASS" in types:
        # Cristal (o el truco de Cycles de "transparente para las sombras", que en los
        # calcos de las paredes es un recorte por alfa, no un cristal: ver más abajo).
        pr = [p for p in parts if p.type == "BSDF_PRINCIPLED"]
        if pr and pr[0].inputs["Alpha"].is_linked:
            n = pr[0]  # calco con alfa: se trata como un Principled normal
        else:
            frosted = [p for p in parts if p.type == "BSDF_GLASS" and not p.inputs["Roughness"].is_linked
                       and p.inputs["Roughness"].default_value > 0.3]
            if frosted:
                # Vidrio esmerilado: no se ve a través, difunde lo que tiene dentro (ver frosted_covers).
                d["frosted"] = True
                d["color"] = tuple(frosted[0].inputs["Color"].default_value[:3])
                d["rough"] = 0.4
                return d
            d["glass"] = True
            tint = [1.0, 1.0, 1.0]
            for p in parts:
                if p.type == "BSDF_TRANSPARENT" and not p.inputs["Color"].is_linked:
                    tint = list(p.inputs["Color"].default_value[:3])
                if p.type in ("BSDF_GLOSSY", "BSDF_GLASS", "BSDF_PRINCIPLED") and "Color" in p.inputs:
                    c = p.inputs["Color"].default_value
                    if max(c[:3]) < 0.7:  # un tinte de verdad (rojo de los pilotos)
                        tint = list(c[:3])
            d["color"] = tuple(tint)
            d["rough"] = 0.0
            return d
    if n.type == "EMISSION":
        c = n.inputs["Color"].default_value
        s = n.inputs["Strength"].default_value
        d["color"] = (0.0, 0.0, 0.0)
        d["emit"] = (c[0] * s, c[1] * s, c[2] * s)
        return d
    if n.type == "GROUP":
        # Un grupo como shader (la luz que parpadea): su color, como emisión.
        for i in n.inputs:
            if i.type == "RGBA" and not i.is_linked:
                c = i.default_value
                d["color"] = (0.0, 0.0, 0.0)
                k = n.inputs["Brightness"].default_value if "Brightness" in n.inputs else 10.0
                k *= 0.04  # el grupo la enciende y la apaga: encendida del todo deslumbra
                d["emit"] = (c[0] * k, c[1] * k, c[2] * k)
                return d
        return d
    if n.type == "BSDF_GLOSSY":
        d["color"] = tuple(n.inputs["Color"].default_value[:3])
        d["metal"] = 1.0
        d["rough"] = scalar_estimate(n.inputs["Roughness"], 0.2)
        return d
    if n.type == "MIX_SHADER":
        # Mezcla de un brillo y un Principled (la pintura del coche): el Principled, con barniz.
        pr = [p for p in parts if p.type == "BSDF_PRINCIPLED"]
        if not pr:
            return d
        n = pr[0]
        d["coat"] = 1.0
    if n.type != "BSDF_PRINCIPLED":
        return d

    bc = n.inputs["Base Color"]
    if bc.is_linked:
        img = base_image(bc)
        if img is not None:
            d["tex"] = img.image  # la imagen, no el nodo: los nodos se borran al reconstruir
            k = value_adjust(bc)
            d["color"] = tuple(k * c * t for c, t in zip(group_tint(bc, img.image), multiply_tint(bc)))
            scale, coord = mapping_of(img)
            if coord in ("Object", "Generated"):
                d["object_coords"] = (scale, img.projection)
            d["tex_scale"] = scale
        else:
            d["color"] = tuple(float(c) for c in color_estimate(bc))
    else:
        d["color"] = tuple(bc.default_value[:3])
    d["metal"] = scalar_estimate(n.inputs["Metallic"], 0.0)
    r = n.inputs["Roughness"]
    d["orm"], metal_k = orm_image(n)
    if d["orm"] is not None:
        d["metal"] = metal_k
    if (r.is_linked and r.links[0].from_node.type == "TEX_IMAGE" and d["object_coords"] is None
            and image_ok(r.links[0].from_node.image)):
        d["rough_tex"] = r.links[0].from_node.image
    d["rough"] = scalar_estimate(r, 0.5) if d["rough_tex"] is None else 1.0
    a = n.inputs["Alpha"]
    if a.is_linked:  # Cycles mira siempre el alfa, diga lo que diga blend_method
        # El alfa, evaluado del todo al tamaño de la textura de color (o de la del alfa).
        ref = d["tex"] if d["tex"] is not None else upstream_image(a)[0]
        ref = ref.image if hasattr(ref, "image") else ref
        if ref is not None:
            s = min(1.0, min(d["max_tex"], opts["max_tex"]) / max(ref.size))
            w, h = max(1, int(round(ref.size[0] * s))), max(1, int(round(ref.size[1] * s)))
            A = eval_socket(a, w, h)
            if A is not None:
                A = np.clip(to_scalar(A), 0.0, 1.0)
                partial = float(np.mean((A > 0.15) & (A < 0.85)))
                if partial > 0.5:
                    # Casi todo semitransparente: no es un recorte, es un cristal tintado (las
                    # ventanillas): transmite lo que deja pasar el alfa.
                    t = 1.0 - float(A.mean())
                    d["glass"] = True
                    d["color"] = (t, t, t)
                    d["tex"] = None
                    d["rough"] = 0.0
                    return d
                if A.min() < 0.5:  # si es opaco entero, no hay nada que recortar
                    d["alpha"] = A
    sp = n.inputs["Specular IOR Level"]
    if not sp.is_linked:
        d["specular"] = 2.0 * sp.default_value  # 0.5 es lo normal: 4 % de frente
    elif upstream_image(sp)[0] is not None:
        d["specular"] = 2.0 * float(image_at(upstream_image(sp)[0].image, 64, 64)[..., :3].mean())
    nm = n.inputs["Normal"]
    for x in walk_nodes(nm):
        if x.type == "NORMAL_MAP" and x.inputs["Color"].is_linked:
            src = x.inputs["Color"].links[0].from_node
            if src.type == "TEX_IMAGE" and image_ok(src.image):
                d["normal_tex"] = src.image
            break
    if "Coat Weight" in n.inputs and not n.inputs["Coat Weight"].is_linked:
        d["coat"] = max(d["coat"], n.inputs["Coat Weight"].default_value)
    es = n.inputs["Emission Strength"].default_value
    ec = n.inputs["Emission Color"]
    if es > 0 and ec.is_linked:
        img = base_image(ec)
        if img is not None:
            d["emit_tex"], d["emit"] = img.image, (es, es, es)
    elif es > 0:
        c = ec.default_value
        d["emit"] = (c[0] * es, c[1] * es, c[2] * es)
    return d


def walk_nodes(sock, depth=0, acc=None):
    acc = [] if acc is None else acc
    if depth > 10 or not sock.is_linked:
        return acc
    n = sock.links[0].from_node
    acc.append(n)
    for i in n.inputs:
        walk_nodes(i, depth + 1, acc)
    return acc


# ------------------------------------------------------------------ evaluación numérica de nodos
#
# Para el alfa de los calcos (grafitis: "invertir el rojo, pasarlo por una rampa y multiplicarlo
# por una textura de suciedad") hace falta el valor de verdad, no una aproximación: se calcula
# con numpy, píxel a píxel, recorriendo los nodos (los que se usan en la práctica para esto).

LUMA = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def srgb_to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4).astype(np.float32)


def to_scalar(v):
    return v if v.ndim == 2 else v[..., :3] @ LUMA


def to_color(v):
    return np.repeat(v[..., None], 3, axis=2) if v.ndim == 2 else v[..., :3]


_resized = {}


def image_at(img, w, h):
    key = (img.name, w, h)
    if key not in _resized:
        c = img.copy()
        if tuple(c.size) != (w, h):
            c.scale(w, h)
        p = pixels(c).copy()
        bpy.data.images.remove(c)
        if img.colorspace_settings.name == "sRGB":
            p[..., :3] = srgb_to_linear(p[..., :3])
        _resized[key] = p
    return _resized[key]


def eval_socket(sock, w, h, depth=0):
    """Valor del enchufe en cada píxel de una imagen de w x h (en el espacio UV): (h, w) si es un
    número, (h, w, 3) si es un color. None si aparece un nodo que no se sabe evaluar."""
    if depth > 24:
        return None
    if not sock.is_linked:
        v = sock.default_value
        if isinstance(v, (float, int)):
            return np.full((h, w), float(v), np.float32)
        return np.broadcast_to(np.array(v[:3], np.float32), (h, w, 3)).copy()
    link = sock.links[0]
    n, out = link.from_node, link.from_socket.name
    ev = lambda s: eval_socket(s, w, h, depth + 1)
    if n.type == "REROUTE":
        return ev(n.inputs[0])
    if n.type == "TEX_IMAGE":
        if not image_ok(n.image) or mapping_of(n) != ((1.0, 1.0), "UV"):
            return None  # no está, o no está en el mismo espacio UV que las demás
        p = image_at(n.image, w, h)
        return p[..., 3] if out == "Alpha" else p[..., :3]
    if n.type in ("SEPARATE_COLOR", "SEPRGB"):
        c = ev(n.inputs[0])
        if c is None:
            return None
        return to_color(c)[..., {"Red": 0, "R": 0, "Green": 1, "G": 1, "Blue": 2, "B": 2}[out]]
    if n.type == "VALTORGB":
        f = ev(n.inputs["Fac"])
        if f is None:
            return None
        f = to_scalar(f)
        els = n.color_ramp.elements
        pos = [e.position for e in els]
        if n.color_ramp.interpolation == "CONSTANT":
            idx = np.clip(np.searchsorted(pos, f, side="right") - 1, 0, len(els) - 1)
            cols = np.array([list(e.color) for e in els], np.float32)
            r = cols[idx]
        else:
            r = np.stack([np.interp(f, pos, [e.color[c] for e in els]) for c in range(4)], axis=-1).astype(np.float32)
        return r[..., 3] if out == "Alpha" else r[..., :3]
    if n.type == "INVERT":
        fac, c = ev(n.inputs["Fac"]), ev(n.inputs["Color"])
        if fac is None or c is None:
            return None
        fac = to_scalar(fac)
        fac = fac[..., None] if c.ndim == 3 else fac
        return fac * (1.0 - c) + (1.0 - fac) * c
    if n.type in ("MIX", "MIX_RGB"):
        if n.type == "MIX":
            if n.data_type == "FLOAT":
                fs, a_s, b_s = n.inputs[0], n.inputs[2], n.inputs[3]
            elif n.data_type == "RGBA":
                fs, a_s, b_s = n.inputs[0], n.inputs[6], n.inputs[7]
            else:
                return None
        else:
            fs, a_s, b_s = n.inputs[0], n.inputs[1], n.inputs[2]
        f, a, b = ev(fs), ev(a_s), ev(b_s)
        if f is None or a is None or b is None:
            return None
        color = a.ndim == 3 or b.ndim == 3
        if color:
            a, b = to_color(a), to_color(b)
        f = to_scalar(f)
        f = f[..., None] if color else f
        bt = n.blend_type
        if bt == "MIX":
            r = a + f * (b - a)
        elif bt == "MULTIPLY":
            r = a * (1 - f + f * b)
        elif bt == "ADD":
            r = a + f * b
        elif bt == "SUBTRACT":
            r = a - f * b
        elif bt == "SCREEN":
            r = 1 - (1 - f + f * (1 - b)) * (1 - a)
        elif bt == "OVERLAY":
            r = np.where(a < 0.5, a * (1 - f + 2 * f * b), 1 - (1 - f + 2 * f * (1 - b)) * (1 - a))
        else:
            return None
        clamp = getattr(n, "clamp_result", False) or getattr(n, "use_clamp", False)
        return np.clip(r, 0, 1) if clamp else r
    if n.type == "MATH":
        a, b = ev(n.inputs[0]), ev(n.inputs[1])
        if a is None or b is None:
            return None
        a, b = to_scalar(a), to_scalar(b)
        ops = {"MULTIPLY": lambda: a * b, "ADD": lambda: a + b, "SUBTRACT": lambda: a - b,
               "POWER": lambda: np.power(np.maximum(a, 0), b), "GREATER_THAN": lambda: (a > b).astype(np.float32),
               "LESS_THAN": lambda: (a < b).astype(np.float32), "MINIMUM": lambda: np.minimum(a, b),
               "MAXIMUM": lambda: np.maximum(a, b), "DIVIDE": lambda: a / np.where(b == 0, 1, b)}
        if n.operation not in ops:
            return None
        r = ops[n.operation]()
        return np.clip(r, 0, 1) if n.use_clamp else r
    if n.type in ("HUE_SAT", "BRIGHTCONTRAST", "GAMMA", "CURVE_RGB"):
        return ev(n.inputs["Color"])  # ajustes de color: se ignoran
    return None


# ------------------------------------------------------------------ reconstrucción

def rebuild(mat, d, opts):
    """Sustituye la red de nodos del material por un Principled con lo que describe d."""
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    bsdf.inputs["Base Color"].default_value = (*d["color"], 1.0)
    bsdf.inputs["Metallic"].default_value = min(1.0, max(0.0, d["metal"]))
    bsdf.inputs["Roughness"].default_value = min(1.0, max(0.0, d["rough"]))
    max_tex = min(d["max_tex"], opts["max_tex"])

    def tex_node(img, colorspace, scale=None):
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = img
        img.colorspace_settings.name = colorspace
        if scale and (abs(scale[0] - 1) > 1e-4 or abs(scale[1] - 1) > 1e-4):
            # Escala de las UV: el exportador la convierte en KHR_texture_transform.
            m = nt.nodes.new("ShaderNodeMapping")
            uv = nt.nodes.new("ShaderNodeTexCoord")
            m.inputs["Scale"].default_value = (scale[0], scale[1], 1.0)
            nt.links.new(uv.outputs["UV"], m.inputs["Vector"])
            nt.links.new(m.outputs["Vector"], t.inputs["Vector"])
        return t

    if d.get("baked_color") is not None:
        t = tex_node(d["baked_color"], "sRGB")
        nt.links.new(t.outputs["Color"], bsdf.inputs["Base Color"])
    elif d["tex"] is not None or d["alpha"] is not None:
        if d["alpha"] is None:
            img = prepared(d["tex"], max_tex)
        else:
            # Cada material, su textura: el color (o la textura de color) con su alfa.
            h, w = d["alpha"].shape
            p = np.empty((h, w, 4), np.float32)
            if d["tex"] is not None:
                c = d["tex"].copy()
                if tuple(c.size) != (w, h):
                    c.scale(w, h)
                p[:] = pixels(c)
                bpy.data.images.remove(c)
            else:
                p[..., :3] = np.where(np.array(d["color"]) <= 0.0031308, np.array(d["color"]) * 12.92,
                                      1.055 * np.maximum(d["color"], 1e-6) ** np.float32(1 / 2.4) - 0.055)
            p[..., 3] = d["alpha"]
            img = new_image(mat.name + "_alfa", p, "sRGB")
        if d["tex"] is None:
            bsdf.inputs["Base Color"].default_value = (1, 1, 1, 1)
        scale = None if d["object_coords"] else d.get("tex_scale")
        t = tex_node(img, "sRGB", scale)
        if d["tex"] is not None and max(abs(c - 1) for c in d["color"]) > 0.001:
            # Textura por un color: el exportador lo pasa a baseColorFactor.
            mx = nt.nodes.new("ShaderNodeMix")
            mx.data_type, mx.blend_type = "RGBA", "MULTIPLY"
            mx.inputs[0].default_value = 1.0
            nt.links.new(t.outputs["Color"], mx.inputs[6])
            mx.inputs[7].default_value = (*d["color"], 1.0)
            nt.links.new(mx.outputs[2], bsdf.inputs["Base Color"])
        else:
            nt.links.new(t.outputs["Color"], bsdf.inputs["Base Color"])
        if d["alpha"] is not None:
            nt.links.new(t.outputs["Alpha"], bsdf.inputs["Alpha"])
    if d.get("baked_rough") is not None:
        t = tex_node(d["baked_rough"], "Non-Color")
        nt.links.new(t.outputs["Color"], bsdf.inputs["Roughness"])
    elif d.get("orm") is not None:
        t = tex_node(prepared(d["orm"], max_tex), "Non-Color")
        sep = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(t.outputs["Color"], sep.inputs["Color"])
        nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
        if d["metal"] > 0:
            nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])
    elif d["rough_tex"] is not None:
        t = tex_node(prepared(d["rough_tex"], max_tex), "Non-Color")
        nt.links.new(t.outputs["Color"], bsdf.inputs["Roughness"])
    if d["normal_tex"] is not None:
        t = tex_node(prepared(d["normal_tex"], max_tex), "Non-Color")
        nm = nt.nodes.new("ShaderNodeNormalMap")
        nt.links.new(t.outputs["Color"], nm.inputs["Color"])
        nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    if d["glass"]:
        bsdf.inputs["Transmission Weight"].default_value = 1.0
    if d["coat"] > 0:
        bsdf.inputs["Coat Weight"].default_value = d["coat"]
    e = d["emit"]
    if max(e) > 0:
        s = max(e)
        bsdf.inputs["Emission Color"].default_value = (e[0] / s, e[1] / s, e[2] / s, 1.0)
        bsdf.inputs["Emission Strength"].default_value = s
        if d["emit_tex"] is not None:
            t = tex_node(prepared(d["emit_tex"], max_tex), "sRGB")
            nt.links.new(t.outputs["Color"], bsdf.inputs["Emission Color"])
    # Marca para el lector del motor: usar metal y rugosidad de verdad (ver Mesh::Material::pbr).
    mat["rt_pbr"] = 1
    if d.get("decal"):
        mat["rt_decal"] = 1
    if d.get("leaf"):
        mat["rt_leaf"] = 1
    elif "rt_leaf" in mat:
        del mat["rt_leaf"]
    if d.get("backdrop"):
        mat["rt_backdrop"] = 1
    mat["rt_specular"] = d.get("specular", 1.0)
    has_alpha = d["alpha"] is not None
    mat.blend_method = "CLIP" if has_alpha else "OPAQUE"
    mat.alpha_threshold = 0.5


# ------------------------------------------------------------------ geometría

def take_instances():
    """Copias (plantas, césped): objetos con la propiedad rt_of = nombre de su molde, un objeto con rt_proto. De cada
    copia sólo se guarda la matriz, y se borra: aplicarles los modificadores una a una llenaría la memoria. Devuelve
    las líneas del .copias, en los ejes del motor, y los moldes."""
    protos = [o for o in bpy.data.objects if "rt_proto" in o]
    lines = ["# molde nombre (en escena_nombre.glb)", "# copia molde  matriz de 3x4, por filas"]
    index = {}
    for o in protos:
        index[o["rt_proto"]] = len(index)
        lines.append("molde " + o["rt_proto"])
        o.hide_render = False
    for o in [o for o in bpy.data.objects if "rt_of" in o]:
        m = o.matrix_world
        # Cambio de ejes a los dos lados: el molde también se exporta con la y hacia arriba.
        rows = [m[0], m[2], [-v for v in m[1]]]
        rows = [[r[0], r[2], -r[1], r[3]] for r in rows]
        lines.append("copia %d " % index[o["rt_of"]] + " ".join("%.5g" % v for r in rows for v in r))
        bpy.data.objects.remove(o)
    return lines if protos else [], protos


def realize_objects():
    """Aplica los modificadores (arrays, espejos, biseles) de todos los objetos visibles y quita
    los ocultos: así las coordenadas de objeto son las mismas que ve Cycles."""
    dg = bpy.context.evaluated_depsgraph_get()
    keep = []
    for o in list(bpy.data.objects):
        visible = o.name in bpy.context.view_layer.objects and o.visible_get() and not o.hide_render
        if o.type == "MESH" and visible:
            ev = o.evaluated_get(dg)
            me = bpy.data.meshes.new_from_object(ev, preserve_all_data_layers=True, depsgraph=dg)
            o.modifiers.clear()
            o.data = me
            keep.append(o)
        elif o.type in ("CURVE", "FONT", "SURFACE") and visible:
            ev = o.evaluated_get(dg)
            me = bpy.data.meshes.new_from_object(ev, depsgraph=dg)
            new = bpy.data.objects.new(o.name + "_malla", me)
            new.matrix_world = o.matrix_world
            bpy.context.scene.collection.objects.link(new)
            keep.append(new)
    return keep


def object_coord_uvs(objs, mats_obj):
    """Para los materiales que proyectan su textura con coordenadas de objeto: UV = (x, y) del
    objeto (con la escala del nodo Mapping), que es lo que hace Cycles con la proyección plana."""
    for o in objs:
        me = o.data
        if not me.uv_layers:
            me.uv_layers.new(name="UVMap")
        uv = me.uv_layers.active.data
        for p in me.polygons:
            if p.material_index >= len(o.material_slots):
                continue
            m = o.material_slots[p.material_index].material
            if m is None or m.name not in mats_obj:
                continue
            (sx, sy), proj = mats_obj[m.name]
            for li in p.loop_indices:
                co = me.vertices[me.loops[li].vertex_index].co
                if proj == "BOX":
                    # Caja: el eje que más se parece a la normal decide qué plano se usa.
                    nx, ny, nz = (abs(c) for c in p.normal)
                    a, b = (co.y, co.z) if nx >= max(ny, nz) else ((co.x, co.z) if ny >= nz else (co.x, co.y))
                else:
                    a, b = co.x, co.y
                uv[li].uv = (a * sx, b * sy)


BAKE_TILE = 2048  # hornear 4096x4096 de una vez gasta 8 GB; por baldosas, 2


def bake_floor(objs, mat_name, res, cache):
    """Hornea el color y la rugosidad del material del suelo (con Cycles) en dos texturas, sobre
    unas UV nuevas que cubren el suelo entero sin repetir. Devuelve (color, rugosidad).
    cache: prefijo de los PNG donde se guardan; si ya existen no se vuelve a hornear."""
    targets = [o for o in objs if any(s.material and s.material.name == mat_name for s in o.material_slots)]
    if not targets:
        print("Aviso: ningún objeto usa el material", mat_name)
        return None, None
    # UV nuevas: la planta del suelo (x, y del objeto) escalada a [0, 1]. Son las únicas que
    # quedan (serán TEXCOORD_0). El material proyecta con coordenadas de objeto: no le afecta.
    base_uv = []
    for o in targets:
        me = o.data
        while me.uv_layers:
            me.uv_layers.remove(me.uv_layers[0])
        me.uv_layers.new(name="horneado")
        co = np.array([me.vertices[l.vertex_index].co[:2] for l in me.loops], np.float32)
        lo, hi = co.min(axis=0), co.max(axis=0)
        base_uv.append((co - lo) / (hi - lo))
        me.uv_layers["horneado"].data.foreach_set("uv", base_uv[-1].ravel())

    files = {k: "%s_%s_%d.png" % (cache, k, res) for k in ("color", "rugosidad")}
    if all(os.path.exists(f) for f in files.values()):
        imgs = [bpy.data.images.load(files[k]) for k in ("color", "rugosidad")]
        imgs[1].colorspace_settings.name = "Non-Color"
        return tuple(imgs)

    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = 4
    sc.render.bake.margin = 0
    mat = bpy.data.materials[mat_name]
    tiles = max(1, math.ceil(res / BAKE_TILE))
    ts = res // tiles
    tile = bpy.data.images.new("rt_baldosa", ts, ts, alpha=False)
    node = mat.node_tree.nodes.new("ShaderNodeTexImage")
    node.image = tile
    mat.node_tree.nodes.active = node
    bpy.ops.object.select_all(action="DESELECT")
    for o in targets:
        o.select_set(True)
    bpy.context.view_layer.objects.active = targets[0]
    # El color y la rugosidad no dependen de lo que haya alrededor: sin el resto de la escena,
    # Cycles no carga sus mallas ni sus texturas.
    hidden = [o for o in sc.objects if o not in targets and not o.hide_render]
    for o in hidden:
        o.hide_render = True
    # La rugosidad se hornea como si fuera luz (un shader de emisión con ese valor): el horneado
    # "ROUGHNESS" de Cycles la mezcla con la del difuso y devuelve poco más de la mitad.
    nt = mat.node_tree
    out_node = [n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output][0]
    bsdf = surface_node(mat)
    emit = nt.nodes.new("ShaderNodeEmission")
    r = bsdf.inputs["Roughness"]
    if r.is_linked:
        nt.links.new(r.links[0].from_socket, emit.inputs["Color"])
    else:
        emit.inputs["Color"].default_value = (r.default_value,) * 3 + (1.0,)
    result = []
    for kind in ("color", "rugosidad"):
        tile.colorspace_settings.name = "sRGB" if kind == "color" else "Non-Color"
        full = np.ones((res, res, 4), np.float32)
        if kind == "rugosidad":
            nt.links.new(emit.outputs["Emission"], out_node.inputs["Surface"])
        for ty in range(tiles):
            for tx in range(tiles):
                # La baldosa (tx, ty) ocupa todo [0, 1]; lo que cae fuera no se hornea.
                for o, uv in zip(targets, base_uv):
                    t = uv * tiles - np.array([tx, ty], np.float32)
                    o.data.uv_layers["horneado"].data.foreach_set("uv", t.ravel())
                    o.data.update()
                if kind == "color":
                    bpy.ops.object.bake(type="DIFFUSE", pass_filter={"COLOR"}, use_clear=True)
                else:
                    bpy.ops.object.bake(type="EMIT", use_clear=True)
                full[ty * ts:(ty + 1) * ts, tx * ts:(tx + 1) * ts] = pixels(tile)
        img = bpy.data.images.new("rt_suelo_" + kind, res, res, alpha=False)
        img.colorspace_settings.name = tile.colorspace_settings.name
        full[..., 3] = 1.0
        img.pixels.foreach_set(full.ravel())
        img.file_format = "PNG"
        img.filepath_raw = files[kind]
        img.save()
        result.append(img)
    for o in hidden:
        o.hide_render = False
    for o, uv in zip(targets, base_uv):
        o.data.uv_layers["horneado"].data.foreach_set("uv", uv.ravel())
    mat.node_tree.nodes.remove(node)
    return tuple(result)


# ------------------------------------------------------------------ luces y cámara

def lights_and_camera(objs, emissive):
    """Todo lo que ilumina, como cilindros: un segmento a-b con un radio y una radiancia (rgb).
    Así el motor tiene un solo tipo de luz: un tubo fluorescente lo es de verdad, una bombilla
    es un segmento muy corto y un panel, uno tan ancho como largo que sólo emite hacia dir.
    Los segmentos cortos miden pi*r/2: con esa longitud tapan lo mismo que una esfera."""
    lines = []

    def emitter(name, a, b, r, rad, d=None, lamp=0):
        v = yup(a) + yup(b) + [r] + list(rad) + (yup(d) if d else [0, 0, 0]) + [lamp]
        lines.append("emisor " + " ".join("%.5g" % x for x in v) + " # " + name)

    if "rt_ambient" in bpy.context.scene:
        lo, hi = (list(bpy.context.scene["rt_room"][k:k + 3]) for k in (0, 3)) if "rt_room" in bpy.context.scene else (None, None)
        if lo:  # la habitación: fuera de ella ilumina el cielo, y dentro, los paneles de las ventanas
            lines.append("habitacion " + " ".join("%.5g" % x for x in (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1])))
        lines.append("ambiente " + " ".join("%.5g" % x for x in bpy.context.scene["rt_ambient"]))
    for o in bpy.context.scene.objects:
        if o.type != "LIGHT" or not o.visible_get() or o.hide_render:
            continue
        l, M = o.data, o.matrix_world
        c, R = M.translation, M.to_3x3().normalized()
        col = np.array(l.color)
        if l.type == "AREA":
            s = l.size * M.to_scale().x
            h = l.size_y * M.to_scale().y if l.shape in ("RECTANGLE", "ELLIPSE") else s
            half = R @ Vector((s / 2, 0, 0))
            # La potencia de Cycles repartida por el panel.
            # foco = 2: ilumina, pero no se ve en los reflejos (la luz de cielo de una ventana).
            emitter(o.name, c - half, c + half, h / 2, col * l.energy / (4 * s * h), R @ Vector((0, 0, -1)),
                    lamp=1 if o.visible_glossy else 2)
        elif l.type == "SUN":
            lines.append("sol " + " ".join("%.5g" % x for x in yup(R @ Vector((0, 0, 1))) + list(col * l.energy / math.pi) + [math.tan(l.angle / 2)]))
        elif l.type in ("POINT", "SPOT"):
            r = max(l.shadow_soft_size, 0.05)
            half = Vector((math.pi * r / 4, 0, 0))
            emitter(o.name, c - half, c + half, r, col * l.energy / (4 * math.pi ** 2 * r * r), lamp=1)
    for o in objs:
        me, M = o.data, o.matrix_world
        for mi, slot in enumerate(o.material_slots):
            m = slot.material
            if m is None or m.name not in emissive:
                continue
            area, c, pts = 0.0, Vector((0, 0, 0)), []
            for p in me.polygons:
                if p.material_index != mi:
                    continue
                v = [M @ me.vertices[i].co for i in p.vertices]
                a = sum((v[i] - v[0]).cross(v[i + 1] - v[0]).length / 2 for i in range(1, len(v) - 1))
                area += a
                c += sum(v, Vector((0, 0, 0))) / len(v) * a
                pts += v
            if area <= 0:
                continue
            c /= area
            P = np.array([list(p - c) for p in pts])
            axis = np.linalg.eigh(P.T @ P)[1][:, 2]
            t = P @ axis
            length = float(t.max() - t.min())
            # Radio del cilindro con esa superficie (con sus tapas): 2*pi*r*(l + r) = área.
            r = (-length + math.sqrt(length ** 2 + 2 * area / math.pi)) / 2
            half = length / 2
            if length < 4 * r:  # rechoncho (una caja, una bombilla): la esfera equivalente
                r = math.sqrt(area / (4 * math.pi))
                half = math.pi * r / 4
            ax = Vector(axis) * half
            emitter(o.name + "/" + m.name, c - ax, c + ax, r, emissive[m.name])
    cam = bpy.context.scene.camera
    if cam:
        M, r = cam.matrix_world, bpy.context.scene.render
        fwd = (M.to_3x3() @ Vector((0, 0, -1))).normalized()
        aspect = r.resolution_x / r.resolution_y
        # Campo de visión vertical en grados (con el encuadre horizontal de la cámara).
        fov = 2 * math.degrees(math.atan(math.tan(cam.data.angle_x / 2) / aspect))
        lines.append("camara " + " ".join("%.5g" % x for x in yup(M.translation) + yup(fwd) + [fov]))
    return lines


def frosted_covers(objs, descs):
    """Las tapas esmeriladas de una lámpara brillan con la luz de dentro: pasa a ellas la emisión de la
    bombilla de su mismo objeto, algo aclarada, y la bombilla (que ya no se ve) se apaga."""
    for o in objs:
        ds = [descs[s.material.name] for s in o.material_slots if s.material]
        lit = [d for d in ds if max(d["emit"]) >= 1.0]
        for d in ds:
            if d.get("frosted") and lit:
                e, m = lit[0]["emit"], max(lit[0]["emit"])
                d["emit"] = tuple(c + 0.10 * m for c in e)
                d["color"] = (0.0, 0.0, 0.0)
                for x in lit:
                    x["emit"] = (0.0, 0.0, 0.0)


def mark_decals(objs, descs):
    """Calcomanías: materiales con alfa que sólo están en mallas planas (un grafiti sobre la pared)."""
    flat = {}
    for o in objs:
        co = np.array([list(o.matrix_world @ v.co) for v in o.data.vertices])
        c = co - co.mean(axis=0)
        n = np.linalg.eigh(c.T @ c)[1][:, 0]
        thin = float(np.ptp(c @ n)) < 0.02
        for s in o.material_slots:
            if s.material:
                flat[s.material.name] = flat.get(s.material.name, True) and thin
    for name, d in descs.items():
        d["decal"] = d["alpha"] is not None and flat.get(name, False)


# ------------------------------------------------------------------ principal

def main():
    opts = parse_args()
    find_missing_images(opts["textures"])
    # Grupos que no van al motor (el paisaje de fondo que usa Cycles: aquí el cielo es de verdad).
    for o in [o for o in bpy.data.objects if o.get("rt_group") == "fondo"]:
        bpy.data.objects.remove(o)
    copies, protos = take_instances()
    objs = realize_objects()
    paso("modificadores aplicados: %d objetos" % len(objs))
    used = {}
    for o in objs:
        for s in o.material_slots:
            if s.material:
                used[s.material.name] = s.material
    descs = {name: describe(m, opts) for name, m in used.items()}

    frosted_covers(objs, descs)
    mark_decals(objs, descs)
    paso("materiales analizados")
    if opts["floor"]:
        col, rough = bake_floor(objs, opts["floor"], opts["floor_res"],
                                os.path.splitext(opts["out"])[0] + "_suelo")
        if col is not None:
            d = descs[opts["floor"]]
            d.update({"baked_color": col, "baked_rough": rough, "tex": None, "rough_tex": None,
                      "object_coords": None, "color": (1.0, 1.0, 1.0), "rough": 1.0, "metal": 0.0})

        paso("suelo horneado")
    object_coord_uvs(objs, {n: d["object_coords"] for n, d in descs.items() if d["object_coords"]})
    emissive = {}
    for name, d in descs.items():
        rebuild(used[name], d, opts)
        if max(d["emit"]) >= 1.0 and d["emit_tex"] is None and not d["backdrop"]:
            emissive[name] = d["emit"]
        print("material %-34s color=%s tex=%s metal=%.2f rough=%.2f%s%s%s%s" % (
            name, tuple(round(c, 3) for c in d["color"]), d["tex"].name if d["tex"] else "-",
            d["metal"], d["rough"], " cristal" if d["glass"] else "", " calcomanía" if d.get("decal") else " alfa" if d["alpha"] is not None else "",
            " emite=%s" % (tuple(round(c, 2) for c in d["emit"]),) if max(d["emit"]) > 0 else "",
            " coords-objeto" if d["object_coords"] else ""))

    # Lo que ya no hace falta (texturas originales, cachés) fuera antes de exportar.
    _resized.clear()
    bpy.data.orphans_purge(do_recursive=True)
    paso("materiales reconstruidos")
    lines = lights_and_camera(objs, emissive)
    lights_path = os.path.splitext(opts["out"])[0] + ".luces"
    with open(lights_path, "w") as f:
        f.write("# emisor ax ay az bx by bz radio r g b dx dy dz foco (d = 0: emite en todas direcciones;\n"
                "# foco = 1: una luz de Blender, sin malla; 2: además, no sale en los reflejos)\n"
                "# sol dx dy dz r g b radio\n# ambiente r g b (los rebotes que el motor no traza)\n# habitacion x0 y0 z0 x1 y1 z1 (fuera de esta caja hay cielo)\n"
                "# camara px py pz dx dy dz fov_vertical\n" + "\n".join(lines) + "\n")
    paso("%d luces -> %s" % (len(lines) - 1, lights_path))

    base = os.path.splitext(opts["out"])[0]
    if copies:
        with open(base + ".copias", "w") as f:
            f.write("\n".join(copies) + "\n")
    moulds = {o.name for o in protos}
    export([o for o in objs if o.name not in moulds], opts["out"])
    for o in protos:
        export([o], "%s_%s.glb" % (base, o["rt_proto"]))
    paso("%d moldes, %d copias" % (len(protos), len([l for l in copies if l.startswith("copia ")])))


def export(objs, path):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.ops.export_scene.gltf(
        filepath=path, export_format="GLB", use_selection=True, export_apply=True,
        export_yup=True, export_texcoords=True, export_normals=True, export_tangents=False,
        export_materials="EXPORT", export_image_format="AUTO", export_cameras=False,
        export_lights=False, export_extras=True, export_animations=False, export_skins=False,
        export_morph=False)
    paso("escrito " + path)


main()
