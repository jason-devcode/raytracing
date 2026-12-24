#!/usr/bin/env python3
"""Descarga de Poly Haven (polyhaven.com, licencia CC0) los objetos escaneados del estudio y su jardín.

    python3 gpu/tools/estudio_descarga.py assets/estudio/fuente      (unos 900 MB)

Sólo la biblioteca estándar. Comprueba el MD5 de cada archivo y no repite los que ya estén."""
import hashlib, json, os, sys, urllib.request
from concurrent.futures import ThreadPoolExecutor

MODELS = """mid_century_lounge_chair Ottoman_01 vintage_cabinet_01 modern_coffee_table_01 side_table_01
ClassicConsole_01 throw_pillows_01 chess_set tea_set_01 marble_bust_01 mantel_clock_01
vintage_grandfather_clock_01 Camera_01 vintage_binocular vintage_microscope magnifying_glass_01
round_spectacles horse_statue_01 Ukulele_01 vintage_suitcase wicker_basket_01 brass_candleholders
desk_lamp_arm_01 modern_ceiling_lamp_01 fancy_picture_frame_01 fancy_picture_frame_02
hanging_picture_frame_01 standing_picture_frame_01 ceramic_vase_01 ceramic_vase_03
antique_ceramic_vase_01 brass_vase_01 potted_plant_01 potted_plant_02 potted_plant_04
book_encyclopedia_set_01
island_tree_02 tree_small_02 searsia_burchellii searsia_lucida shrub_01 shrub_02 shrub_03 shrub_04
fern_02 periwinkle_plant flower_gazania flower_empodium dandelion_01 celandine_01 wild_rooibos_bush
grass_medium_02 grass_bermuda_01 boulder_01 namaqualand_boulder_02 namaqualand_boulder_06
rock_moss_set_01 outdoor_table_chair_set_01 planter_box_02 planter_box_03 stone_fire_pit
painted_wooden_bench wooden_lantern_01 watering_can_metal_01""".split()
TEXTURES = {"diagonal_parquet": "4k", "white_plaster_02": "4k", "quatrefoil_jacquard_fabric": "2k", "rough_linen": "2k",
            "leafy_grass": "4k", "stone_pathway_02": "4k", "sandstone_blocks_08": "4k", "grey_roof_tiles_02": "2k",
            "brown_mud_leaves_01": "2k"}
AGENT = {"User-Agent": "scene-builder/1.0"}


def get(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=60).read()


def files(asset):
    return json.loads(get("https://api.polyhaven.com/files/" + asset))


def package(entry, folder, name):
    """Un archivo principal (gltf o blend) y los que incluye."""
    out = [(entry["url"], entry["md5"], f"{folder}/{name}")]
    return out + [(f["url"], f["md5"], f"{folder}/{path}") for path, f in entry.get("include", {}).items()]


def main():
    root = os.path.abspath(sys.argv[1])
    todo = []
    with ThreadPoolExecutor(8) as pool:
        for asset, j in zip(MODELS, pool.map(files, MODELS)):
            todo += package(j["gltf"]["2k"]["gltf"], asset, asset + ".gltf")
    todo += package(files("decorative_book_set_01")["blend"]["1k"]["blend"], "decorative_book_set_01", "decorative_book_set_01.blend")
    for asset, res in TEXTURES.items():
        j = files(asset)
        for kind in ("Diffuse", "nor_gl", "arm"):
            f = j[kind][res]["jpg"]
            todo.append((f["url"], f["md5"], f"{asset}/{kind}.jpg"))
    f = files("symmetrical_garden_02")["hdri"]["4k"]["hdr"]
    todo.append((f["url"], f["md5"], "symmetrical_garden_02_4k.hdr"))

    def fetch(item):
        url, md5, rel = item
        path = os.path.normpath(os.path.join(root, rel))
        if not path.startswith(root + os.sep) or not url.startswith("https://dl.polyhaven.org/"):
            raise SystemExit(f"Ruta o dirección inesperada: {rel} {url}")
        if os.path.exists(path) and hashlib.md5(open(path, "rb").read()).hexdigest() == md5:
            return 0
        data = get(url)
        if hashlib.md5(data).hexdigest() != md5:
            raise SystemExit("MD5 distinto: " + rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "wb").write(data)
        return len(data)

    with ThreadPoolExecutor(8) as pool:
        total = sum(pool.map(fetch, todo))
    print(f"{len(todo)} archivos, {total / 1e6:.0f} MB descargados")


main()
