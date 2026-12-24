#!/usr/bin/env python3
"""Descarga los coches y las palmeras de la ciudad a assets/ciudad/coches/ y palmeras/ (unos 385 MB).

Son modelos gratuitos de Sketchfab con licencia Creative Commons, tal como los guarda el conjunto de datos Objaverse 1.0
(huggingface.co/datasets/allenai/objaverse). No van en el repositorio: cada cual los baja y respeta su licencia (la lista
dice de quién es cada uno). Uso: python3 gpu/tools/coches_descarga.py
"""
import pathlib
import sys
import urllib.request

BASE = "https://huggingface.co/datasets/allenai/objaverse/resolve/main/"
# nombre, fichero, bytes, título, autor, licencia
COCHES = [
    ('oldsmobile', 'glbs/000-080/78f76d386a4341b0b71745bdc50fd5ab.glb', 12138196,
     "Oldsmobile Cutlass Supreme Sedan '71", 'barbo-autos', 'CC Attribution'),
    ('bmw_e30', 'glbs/000-123/8fa21fe97a6042a2a09e0b09fd546b91.glb', 13784020,
     'BMW M3 Coupe (E30) 1986', 'Lexyc16', 'CC Attribution-NonCommercial'),
    ('mercedes_a45', 'glbs/000-105/9482f251f9c34a6e91d7777db5934cfc.glb', 19016596,
     'Mercedes-Benz A45 AMG 2018', 'Lexyc16', 'CC Attribution-NonCommercial'),
    ('challenger', 'glbs/000-046/38a1fd572beb433fa2d26d8c1070c8fa.glb', 6037160,
     '( FREE ) Dodge Challenger SRT', 'Lambo_SC04', 'CC Attribution'),
    ('sprinter', 'glbs/000-001/f69de1315bb049c8946d57f6006acd73.glb', 6639928,
     'Mercedes Benz Sprinter 2006', 'Max-7215', 'CC Attribution'),
    ('tesla_3', 'glbs/000-119/5ef9b845aaf44203b6d04e2c677e444f.glb', 22671680,
     'Tesla 2018 Model 3', 'uchiha.321abc', 'CC Attribution'),
    ('taxi', 'glbs/000-006/2429a825ff1646568e8e6e1453f9c501.glb', 12490820,
     '2001 Crown Victoria Taxi Game Prop', 'haoliu95', 'CC Attribution'),
    ('policia', 'glbs/000-122/9f30d360cee343efb5a441978ddb57bd.glb', 13620508,
     '2001 Crown Victoria Police Interceptor Game Prop', 'haoliu95', 'CC Attribution'),
    ('mercedes_e', 'glbs/000-132/119c5e10733142b197aa53b86f6aeb04.glb', 37334564,
     'Mercedes E Class W212', 'better_peter', 'CC Attribution'),
    ('corvette', 'glbs/000-082/790c40ccff6843eab0b7b4bd18421ff8.glb', 13426320,
     '2019 Chevrolet Corvette C8 Stingray', 'Haris3D', 'CC Attribution'),
    ('autobus', 'glbs/000-018/dbb5b344102a493185d748f1e9be9bf8.glb', 24682024,
     'Marcopolo Torino VW17-230', 'frankfkn', 'CC Attribution'),
    ('chevrolet_s10', 'glbs/000-039/2c2fcccdd96948aaa655f936aa325f0d.glb', 21095056,
     'Chevrolet S10', 'speedmodel', 'CC Attribution'),
    ('audi_rs5', 'glbs/000-104/75d636ab26b1423ca61ffd0fd758fd0a.glb', 26613152,
     'Audi RS5', 'WillisChiejina', 'CC Attribution'),
    ('evoque', 'glbs/000-080/e0bb09118ab84fe0a0530bd0df2fd74a.glb', 8310556,
     'Range Rover Evoque', 'minghau', 'CC Attribution'),
    ('grand_cherokee', 'glbs/000-000/f8024595e11c48119877c9c7cc554abc.glb', 15445208,
     'Jeep Grand Cherokee Trackhawk', 'David_Holiday', 'CC Attribution'),
    ('mustang', 'glbs/000-058/c3be292e50774be98bac9de749579d80.glb', 8847648,
     'Ford Mustang ROUSH 2019 - Stage 3', '_the.render.box_', 'CC Attribution'),
    ('bmw_1', 'glbs/000-054/757bc6c49d894ece85a6950c0a7fbb67.glb', 11221092,
     'BMW Serie 1 2010', 'Max-7215', 'CC Attribution'),
    ('impala', 'glbs/000-063/cb03ce730658410499f084c493f142bd.glb', 6094820,
     'Chevrolet Impala 1967- supernatural', 'negrin', 'CC Attribution'),
    ('miata', 'glbs/000-108/d51fcd44b74f4daf8012c41e0400c041.glb', 1925024,
     'Mazda Miata MX-5 NA', 'Lexyc16', 'CC Attribution'),
    ('civic', 'glbs/000-066/b9604dd71c6546ec842702682019492a.glb', 19364232,
     'Honda Civic Type R -98 (Free Asset)', 'tiedtke', 'CC Attribution'),
    ('buick', 'glbs/000-057/2c60afeb98c3492f8007ac509de7698b.glb', 19528728,
     '1953 Buick Skylark Convertible', 'everhard', 'CC Attribution'),
    ('vespa', 'glbs/000-069/bf3699774a564ecb9671146281859b41.glb', 10096768,
     'VESPA', 'sa3d', 'CC Attribution'),
    ('vw_t2', 'glbs/000-077/4e19f98e9e804a309ddd81e8b235ab88.glb', 15525372,
     'VW Bus 1971', 'Batuhan13', 'CC Attribution'),
    # Las palmeras.
    ('../palmeras/cocotero', 'glbs/000-004/26e787f2ff2e4c0fb004c3b0210805a3.glb', 14630204,
     'Coconut Palm', 'evolveduk', 'CC Attribution'),
    ('../palmeras/datilera', 'glbs/000-151/11acf710e6c149daa8d6fb8cdc5d087f.glb', 10256088,
     'Date Palm', 'evolveduk', 'CC Attribution'),
    ('../palmeras/abanico', 'glbs/000-068/00f2b57dd0e844edbeb116034fa471ec.glb', 8947316,
     'Curly Palm', 'evolveduk', 'CC Attribution'),
    ('../palmeras/reales', 'glbs/000-080/20f8a8d5054b4191afb7cf3270dbd586.glb', 8800608,
     'Palm Trees', 'ElectroNick', 'CC Attribution'),
]


def main():
    out = pathlib.Path(__file__).resolve().parents[2] / "assets/ciudad/coches"
    out.mkdir(parents=True, exist_ok=True)
    for name, path, size, title, author, licence in COCHES:
        to = (out / (name + ".glb")).resolve()
        to.parent.mkdir(exist_ok=True)
        if to.exists() and to.stat().st_size == size:
            continue
        req = urllib.request.Request(BASE + path, headers={"User-Agent": "scene-builder/1.0"})
        with urllib.request.urlopen(req, timeout=300) as r:
            data = r.read()
        if len(data) != size or data[:4] != b"glTF":
            sys.exit(f"{name}: el fichero no es el esperado")
        to.write_bytes(data)
        print(f"{name}: {title}, de {author} ({licence}), {size / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
