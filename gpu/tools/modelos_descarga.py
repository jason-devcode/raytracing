#!/usr/bin/env python3
"""Descarga los edificios, árboles y objetos de la ciudad a assets/ciudad/modelos/ (unos 556 MB).

Modelos gratuitos de Sketchfab con licencia Creative Commons, tal como los guarda Objaverse 1.0. No van en el repositorio: cada cual
los baja y respeta su licencia. Uso: python3 gpu/tools/modelos_descarga.py
"""
import pathlib
import sys
import urllib.request

BASE = "https://huggingface.co/datasets/allenai/objaverse/resolve/main/"
# nombre, fichero, bytes, título, autor, licencia
MODELOS = [
    ('casa_verde', 'glbs/000-109/ec516ba32f03403f97954472c5d4b2cf.glb', 15747440,
     'White Silver Green Residence', 'topfrank2013', 'CC Attribution'),
    ('casa_gris', 'glbs/000-082/e70c4aebc911429ba9a894b38146892c.glb', 15249588,
     'House', 'jeandiz', 'CC Attribution'),
    ('casa_madera', 'glbs/000-044/0ed14367314946b298d9a58db66da040.glb', 33490588,
     'Abandoned | Building | Shop | Old | House', 'yadrogames', 'CC Attribution'),
    ('casa_chapa', 'glbs/000-002/a0d3931586a14385b6617cf7160aaa47.glb', 18195548,
     'Post-Apocalyptic | House | Dirty | Old | Wooden', 'yadrogames', 'CC Attribution'),
    ('casa_porche', 'glbs/000-023/2b90d4b8ffa64ace97c293b770d00e48.glb', 20762932,
     'Wooden house (House in the woods project)', 'Helindu', 'CC Attribution'),
    ('local_ladrillo', 'glbs/000-156/ccee05071ce64524adf1c28648e90ac3.glb', 2080228,
     'Building Game-Ready!', 'alihaghshenas821', 'CC Attribution'),
    ('casa_mural', 'glbs/000-149/e74f7497dbcb43b2b29111d6393224c4.glb', 11338752,
     '#5 - "Take it From the Top: Latin Rock" House', 'azadbal', 'CC Attribution'),
    ('nave_ladrillo', 'glbs/000-151/0dafa7aaadfd4666bb4a32776c84b14e.glb', 10556204,
     'Old Industrial Building', 'gazdahrco', 'CC Attribution'),
    ('nave_vieja', 'glbs/000-143/f220479855da4aa0a5bbfda99e5a86e4.glb', 12723476,
     'Old Building [3D Scan]', 'MrUnityCreations', 'CC Attribution'),
    ('casa_baja', 'glbs/000-004/a4ba41df514e447095c2106f85734093.glb', 13732104,
     'Low | House | Building | Apocalypse | Dirty', 'yadrogames', 'CC Attribution'),
    ('edificio_escalera', 'glbs/000-068/079f41aea433477788656b65fdea60a4.glb', 7129704,
     'Old City Building', 'stevemm', 'CC Attribution-NonCommercial'),
    ('local_tienda', 'glbs/000-135/5a5defb86867408883f83e99c53f2a01.glb', 12670612,
     'old building', 'Helindu', 'CC Attribution'),
    ('edificio_katz', 'glbs/000-018/cb97cea9a1184ccc9a50cc80bec9c313.glb', 16112916,
     'HW9: Automapping', 'Vladislav..Soloshuk', 'CC Attribution'),
    ('motel', 'glbs/000-085/ca86a44635054d9aa43f91b49694c3cc.glb', 11198760,
     'Motel', 'YD92', 'CC Attribution'),
    ('diner', 'glbs/000-093/15789955fbe642b19994da3cd9e725a8.glb', 9355968,
     'DINER', 'Elbolilloduro', 'CC Attribution'),
    ('almacen', 'glbs/000-146/08a4f422bc634033b8023d53beaf8242.glb', 2219408,
     'Warehouse Building', 'rajibkc', 'CC Attribution'),
    ('bloque_pisos', 'glbs/000-046/3bac35744c344c00b63d681c58fa27f1.glb', 2510792,
     'Building', 'jeandiz', 'Free Standard'),
    ('bloque_viejo', 'glbs/000-075/dd400ed693cf416e940c5b8e3107205e.glb', 33990484,
     'Old Residential Building [4k]', 'andrej.grave', 'CC Attribution'),
    ('oficina_baja', 'glbs/000-003/dcf171dca9174000a0fa8d44660253d0.glb', 822912,
     'Low rise wall to wall office building', 'aitortilla01', 'CC Attribution'),
    ('oficina_media', 'glbs/000-147/4d2c3f3450ef4e849056b88b49873ce2.glb', 912136,
     'Mid rise wall to wall office building', 'aitortilla01', 'CC Attribution'),
    ('cartel_motel', 'glbs/000-007/c64f69ab7a6e4674826de6600f1a61d6.glb', 5659608,
     'Mojave Motel Sign', 'aocrisan', 'CC Attribution'),
    ('local_grafiti', 'glbs/000-146/9e12d721fec84688b73ec381dec272e6.glb', 10893556,
     'Graffiti Building', 'jimbogies', 'CC Attribution'),
    ('arbol_claro', 'glbs/000-081/f91d3c3c527d47fdb217c291e4c7df4b.glb', 9109064,
     'Tree For Games', 'dangry', 'CC Attribution'),
    ('arboles_dos', 'glbs/000-097/08b4a9eac77a40419fd59402cc7b2deb.glb', 70866688,
     'Realistic Trees Pack of 2 Free', 'Nicholas01', 'CC Attribution'),
    ('roble', 'glbs/000-063/3dc59560f2d24345bdbe65c44636453b.glb', 2482864,
     'Oak tree', 'greg-l', 'CC Attribution'),
    ('arbol_urbano', 'glbs/000-124/c6c7cebef37544ee8a80780034a03737.glb', 13579552,
     'Fast Urban Tree', 'rodrigogelmi', 'CC Attribution'),
    ('arbol_viejo', 'glbs/000-016/5793911821d04f73926ac4ab1d46727a.glb', 15809824,
     'Old Tree', 'rodrigogelmi', 'CC Attribution'),
    ('arbol_flor', 'glbs/000-093/d44222f5e9994ad6b4a975951c0ada44.glb', 14038648,
     'TreeA', 'bosch00', 'CC Attribution'),
    ('robles', 'glbs/000-001/d841c3bcc5324daebee50f45619e05fc.glb', 9347356,
     'oak trees', 'bumstrum', 'CC Attribution'),
    ('platanera', 'glbs/000-124/bcee47f9119f46a1a758064690f21941.glb', 777280,
     'Banana Plant', 'coffe0wolf', 'CC Attribution'),
    ('follaje', 'glbs/000-008/12379c14d8284592a9c5cdb93d80b03f.glb', 1144276,
     'Greenhouse Foliage', 'matsdewind', 'CC Attribution'),
    ('pino', 'glbs/000-060/d45218a3fab349e5b1de040f29e7b6f9.glb', 4937388,
     'Pine Tree', 'evolveduk', 'CC Attribution'),
    ('platano', 'glbs/000-115/ef48485b7c534acc905c0d9964c5fe7c.glb', 12224108,
     'Platano Tree', 'rodrigogelmi', 'CC Attribution'),
    ('plantas', 'glbs/000-057/2edf52774f4d4cde8d8c3a19b8dda205.glb', 14549304,
     'Plants Asset Set', 'emarshall', 'CC Attribution'),
    ('alambrada', 'glbs/000-001/bd85a8005ff0403cab2f1e9845016b8f.glb', 2798324,
     'Modular Chain Link Fence Set', 'FrodoUndead', 'CC Attribution'),
    ('valla_madera', 'glbs/000-068/c094a54cbaae4638bbee03625fbd9610.glb', 5357832,
     'Wood Fence', 'Nelesh_surve', 'CC Attribution-NonCommercial'),
    ('postes', 'glbs/000-149/a76b68b838424a89b7db8a38f4c3d546.glb', 6070112,
     'Telephone Poles', 'caboose3d', 'CC Attribution'),
    ('banco_hierro', 'glbs/000-117/84426d6537ac4cdc837d602ccabe7036.glb', 5846428,
     'Park Bench', 'dutrabr98', 'CC Attribution'),
    ('banco_largo', 'glbs/000-001/2ee2bc87756d4bf0932d83ab860ddb8f.glb', 4933896,
     'Park Bench', 'RBG_illustrations', 'CC Attribution'),
    ('contenedor', 'glbs/000-047/989ea7f01b924859b3484ee27103e8d9.glb', 6255908,
     'dumpster', 'YJ_', 'CC Attribution'),
    ('cubos', 'glbs/000-009/fba6b5a8afdd4eb0a43be29aabceb3d6.glb', 12352728,
     'Garbage Bin', 'roberto_ortiz', 'CC Attribution'),
    ('cubos_reciclar', 'glbs/000-112/f61aeec14ff441abb0f6add5485a2e90.glb', 4509888,
     'Trash Can', 'longtail', 'CC Attribution'),
    ('calle_conjunto', 'glbs/000-105/27a6775c51e44bfda8e1ac8725eb3e9e.glb', 5404340,
     'Street and City Props Dumpster Traffic Light', 'spookyghostboo', 'CC Attribution'),
    ('mesas_picnic', 'glbs/000-064/c962b28e2612421b9392d3ee403b9309.glb', 6047132,
     'Picnic Tables', 'caboose3d', 'CC Attribution'),
    ('carrito', 'glbs/000-009/d363905ab6db442789acf06e031e2b21.glb', 5540512,
     'New York Hot Dog Cart', 'outlier_spa', 'CC Attribution'),
    ('conos', 'glbs/000-050/e03b1d2dfdc0416bb8324d15573ea60c.glb', 5019420,
     'Traffic Cones', 'notanotherapocalypticco', 'CC Attribution'),
    ('barreras', 'glbs/000-044/23c4dfca76a24bf0b21894847867af2a.glb', 26351476,
     'Barrier & Traffic Cone Pack', 'sabriayes', 'CC Attribution'),
    ('valla_anuncio', 'glbs/000-076/47287a74a2744979b149c64ab32ee5f7.glb', 455336,
     'Billboard', 'arhona', 'CC Attribution'),
    ('periodicos', 'glbs/000-071/29cca5a8e99e438c8fb644d1aea3587e.glb', 3541008,
     'Rusty Old Newspaper Vending Machine', 'chrisg4919', 'CC Attribution'),
    ('refrescos', 'glbs/000-014/d0b81fdb4e514859bfcc95165144e8c7.glb', 7397544,
     'Outdoor Vending Machines', 'caboose3d', 'CC Attribution'),
    ('clima', 'glbs/000-028/82797367c2b94fb1981e556577a3c898.glb', 4541916,
     'Industrial Air Conditioner', 'HusarL', 'CC Attribution'),
    ('barca', 'glbs/000-005/385b039e95754dca8d8c045ed0c515cf.glb', 7389600,
     'Fisher boat', 'Batuhan13', 'CC Attribution'),
]


def main():
    out = pathlib.Path(__file__).resolve().parents[2] / "assets/ciudad/modelos"
    out.mkdir(parents=True, exist_ok=True)
    for name, path, size, title, author, licence in MODELOS:
        to = out / (name + ".glb")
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
