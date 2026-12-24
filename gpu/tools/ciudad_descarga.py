#!/usr/bin/env python3
"""Descarga de Poly Haven (polyhaven.com, licencia CC0) las piezas escaneadas de la ciudad.

    python3 gpu/tools/ciudad_descarga.py assets/ciudad      (unos 550 MB)

Sólo la biblioteca estándar. Comprueba el MD5 de cada archivo y no repite los que ya estén. La ciudad se genera
en el propio programa (gpu/src/city*): no hace falta Blender."""
import hashlib, json, os, sys, urllib.request
from concurrent.futures import ThreadPoolExecutor

MODELS = """modular_urban_apartments_facade modular_fire_escape rollershutter_door rollershutter_window_01
exterior_aircon_unit modular_airduct_rectangular_01 security_camera_01 street_lamp_01 street_lamp_02
fire_hydrant concrete_road_barrier modular_street_seating utility_box_01 metal_trash_can water_manhole_cover
trashbag cardboard_box_01 covered_car lifebuoy plastic_monobloc_chair_01 modular_chainlink_fence modular_electricity_poles jacaranda_tree pachira_aquatica_01
calathea_orbifolia_01 anthurium_botany_01 weed_plant_02 utility_box_02 wooden_picnic_table garden_hose_wall_mounted_01 security_light
planter_pot_clay bark_debris_01""".split()
TEXTURES = {"asphalt_02": "4k", "concrete_pavement_02": "4k", "coast_sand_01": "4k", "square_brick_paving": "2k",
            "painted_concrete": "2k", "brick_wall_003": "2k", "grey_plaster_02": "2k"}
# Con su mapa de altura: el relieve de calles y paredes (rt/city.glsl). El orden es el de kRelief en city_moulds.cpp.
RELIEF = """road_damaged_2 worn_asphalt asphalt_07 brushed_concrete_03 square_concrete_pavers red_brick_pavers white_stucco
white_rough_plaster worn_cracked_plaster painted_brick red_bricks_02 concrete_block_wall clay_roof_tiles_02
rectangular_facade_tiles_02 gravel_embedded_concrete brick_pavement_02 leafy_grass sparse_grass concrete_pavement
coral_fort_wall_01""".split()
AGENT = {"User-Agent": "scene-builder/1.0"}


def get(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=60).read()


def files(asset):
    return json.loads(get("https://api.polyhaven.com/files/" + asset))


def main():
    root = os.path.abspath(sys.argv[1])
    todo = []
    with ThreadPoolExecutor(8) as pool:
        for asset, j in zip(MODELS, pool.map(files, MODELS)):
            e = j["gltf"]["2k"]["gltf"]
            todo.append((e["url"], e["md5"], f"{asset}/{asset}.gltf"))
            todo += [(f["url"], f["md5"], f"{asset}/{path}") for path, f in e.get("include", {}).items()]
    for asset, res in TEXTURES.items():
        j = files(asset)
        for kind in ("Diffuse", "nor_gl", "arm"):
            f = j[kind][res]["jpg"]
            todo.append((f["url"], f["md5"], f"{asset}/{kind}.jpg"))

    for asset, j in zip(RELIEF + ["asphalt_02", "square_brick_paving"], map(files, RELIEF + ["asphalt_02", "square_brick_paving"])):
        for kind in ("Diffuse", "nor_gl", "arm", "Displacement") if asset in RELIEF else ("Displacement",):
            f = j[kind]["2k"]["jpg"]
            todo.append((f["url"], f["md5"], f"{asset}/{kind}.jpg"))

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
