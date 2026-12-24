#include "scene_file.h"

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace {

constexpr int kVersion = 1;

// El número más corto que al leerlo da exactamente el mismo float, y con punto decimal sea cual sea el idioma del sistema.
std::string num(float v) {
    char text[32];
    const auto r = std::to_chars(text, text + sizeof text, v);
    return std::string(text, r.ptr);
}
std::string num(const Vec3& v) { return num(v.x) + " " + num(v.y) + " " + num(v.z); }

struct Line {
    std::istringstream in;
    explicit Line(const std::string& s) : in(s) { in.imbue(std::locale::classic()); }
    bool get(float& v) { return bool(in >> v); }
    bool get(Vec3& v) { return bool(in >> v.x >> v.y >> v.z); }
    bool get(int& v) { return bool(in >> v); }
    bool get(uint32_t& v) { return bool(in >> v); }
    bool word(std::string& v) { return bool(in >> v); }
    bool quoted(std::string& v) { return bool(in >> std::quoted(v)); }
};

std::string quote(const std::string& s) {
    std::string flat = s;
    for (char& c : flat)
        if (c == '\n' || c == '\r') c = ' '; // una propiedad, una línea
    std::ostringstream o;
    o << std::quoted(flat);
    return o.str();
}

// Una línea de una entidad. Devuelve 1 si la ha entendido, 0 si no la conoce y -1 si está mal.
int readProperty(const std::string& key, Line& l, Entity& e) {
    const auto ok = [](bool b) { return b ? 1 : -1; };
    if (key == "padre") return ok(l.get(e.parent));
    if (key == "posicion") return ok(l.get(e.transform.position));
    if (key == "giro") return ok(l.get(e.transform.rotation));
    if (key == "escala") return ok(l.get(e.transform.scale));
    if (key == "color") return ok(l.get(e.tint));
    if (key == "reflejo") return ok(l.get(e.reflectivity));
    if (key == "invisible") return e.visible = false, 1;
    if (key == "bloqueada") return e.locked = true, 1;
    if (key == "caja") return e.shape = Entity::Shape::Box, 1;
    if (key == "esfera") return e.shape = Entity::Shape::Sphere, 1;
    if (key == "malla") {
        e.shape = Entity::Shape::Mesh;
        return ok(l.quoted(e.mesh));
    }
    if (key == "luz") {
        LightSource s;
        if (!l.get(s.color)) return -1;
        for (std::string k; l.word(k);) {
            float v;
            if (!l.get(v)) return -1;
            if (k == "intensidad") s.intensity = v;
            else if (k == "alcance") s.range = v;
            else if (k == "radio") s.radius = v;
        }
        e.light = s;
        return 1;
    }
    return 0;
}

} // namespace

std::string writeScene(const SceneDocument& doc) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const Environment& v = doc.environment;
    o << "escena " << kVersion << "\nescenario " << v.scenario << "\n";
    if (v.night) o << "noche\n";
    if (v.clock) o << "reloj " << num(v.hour) << "\n";
    if (v.scenario == "ciudad") {
        const CityLook& c = v.city;
        o << "ciudad semilla " << c.seed << " vegetacion " << num(c.vegetation) << " mobiliario " << num(c.furniture) << " aparcados " << num(c.parked) << " altura " << num(c.height) << " alcance "
          << num(c.reach) << " trafico " << num(c.traffic) << " mojado " << num(c.wet) << "\n";
    }
    for (ObjectId id : doc.hidden()) o << "oculto " << std::hex << id << std::dec << "\n";
    for (const auto& [id, e] : doc.entities()) {
        const Entity base;
        const auto differs = [](const Vec3& a, const Vec3& b) { return a.x != b.x || a.y != b.y || a.z != b.z; };
        o << "entidad " << id << " " << quote(e.name) << "\n";
        if (e.parent) o << "  padre " << e.parent << "\n";
        if (e.shape == Entity::Shape::Mesh) o << "  malla " << quote(e.mesh) << "\n";
        if (e.shape == Entity::Shape::Box) o << "  caja\n";
        if (e.shape == Entity::Shape::Sphere) o << "  esfera\n";
        o << "  posicion " << num(e.transform.position) << "\n";
        if (differs(e.transform.rotation, base.transform.rotation)) o << "  giro " << num(e.transform.rotation) << "\n";
        if (differs(e.transform.scale, base.transform.scale)) o << "  escala " << num(e.transform.scale) << "\n";
        if (differs(e.tint, base.tint)) o << "  color " << num(e.tint) << "\n";
        if (e.reflectivity != base.reflectivity) o << "  reflejo " << num(e.reflectivity) << "\n";
        if (e.light) o << "  luz " << num(e.light->color) << " intensidad " << num(e.light->intensity) << " alcance " << num(e.light->range) << " radio " << num(e.light->radius) << "\n";
        if (!e.visible) o << "  invisible\n";
        if (e.locked) o << "  bloqueada\n";
        for (const std::string& x : e.extra) o << "  " << x << "\n";
    }
    return o.str();
}

bool readScene(const std::string& text, SceneDocument& doc, std::string& error) {
    SceneDocument fresh;
    std::vector<ObjectId> hidden;
    std::istringstream in(text);
    std::string raw;
    int number = 0;
    EntityId id = 0;
    Entity e;
    const auto fail = [&](const std::string& what) {
        error = "línea " + std::to_string(number) + ": " + what + " («" + raw + "»)";
        return false;
    };
    const auto finish = [&] {
        if (id) fresh.restore(id, std::move(e));
        id = 0;
        e = {};
    };
    bool header = false;
    while (std::getline(in, raw)) {
        ++number;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        const size_t from = raw.find_first_not_of(" \t");
        if (from == std::string::npos || raw[from] == '#') continue;
        Line l(raw.substr(from));
        std::string key;
        l.word(key);
        if (!header) {
            int v;
            if (key != "escena" || !l.get(v)) return fail("no es un archivo de escena");
            if (v > kVersion) return fail("está hecho con una versión más nueva");
            header = true;
            continue;
        }
        if (key == "entidad") {
            finish();
            if (!l.get(id) || !id || !l.quoted(e.name)) return fail("entidad mal escrita");
            if (fresh.find(id)) return fail("número de entidad repetido");
        } else if (id) {
            const int got = readProperty(key, l, e);
            if (got < 0) return fail("valor mal escrito");
            if (!got) e.extra.push_back(raw.substr(from));
        } else if (key == "escenario") {
            if (!l.word(fresh.environment.scenario)) return fail("falta el escenario");
        } else if (key == "noche") {
            fresh.environment.night = true;
        } else if (key == "reloj") {
            fresh.environment.clock = true;
            if (!l.get(fresh.environment.hour)) return fail("falta la hora");
        } else if (key == "ciudad") {
            CityLook& c = fresh.environment.city;
            for (std::string k; l.word(k);) {
                float v;
                if (!l.get(v)) return fail("falta un valor");
                if (k == "semilla") c.seed = int(v);
                else if (k == "vegetacion") c.vegetation = v;
                else if (k == "mobiliario") c.furniture = v;
                else if (k == "aparcados") c.parked = v;
                else if (k == "altura") c.height = v;
                else if (k == "alcance") c.reach = v;
                else if (k == "trafico") c.traffic = v;
                else if (k == "mojado") c.wet = v;
            }
        } else if (key == "oculto") {
            ObjectId o = 0;
            if (!(l.in >> std::hex >> o)) return fail("identificador mal escrito");
            hidden.push_back(o);
        }
    }
    if (!header) return fail("está vacío");
    finish();
    // Los padres: que existan y que no den vueltas.
    for (const auto& [k, x] : fresh.entities()) {
        size_t steps = 0;
        for (EntityId up = x.parent; up; up = fresh.find(up)->parent) {
            if (fresh.find(up) && ++steps <= fresh.entities().size()) continue;
            error = "la entidad " + std::to_string(k) + " cuelga de una que no existe o de sí misma";
            return false;
        }
    }
    fresh.restoreHidden(std::move(hidden));
    // Con las versiones de doc por delante, para que quien lo dibuja note que ha cambiado.
    const Environment environment = fresh.environment;
    const auto entities = fresh.entities();
    const auto gone = fresh.hidden();
    doc.clear();
    doc.environment = environment;
    for (const auto& [k, x] : entities) doc.restore(k, x);
    doc.restoreHidden(gone);
    doc.markSaved();
    return true;
}

bool saveScene(const std::string& path, SceneDocument& doc, std::string& error) {
    // A un nombre provisional y luego renombrar: si algo falla a medias, el de antes sigue entero.
    const std::string tmp = path + ".tmp";
    std::error_code ec;
    if (const auto dir = std::filesystem::path(path).parent_path(); !dir.empty()) std::filesystem::create_directories(dir, ec);
    {
        std::ofstream f(tmp, std::ios::binary);
        f << writeScene(doc);
        f.close();
        if (!f) {
            error = "no se pudo escribir " + tmp;
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        error = "no se pudo guardar " + path + ": " + ec.message();
        return false;
    }
    doc.markSaved();
    return true;
}

bool loadScene(const std::string& path, SceneDocument& doc, std::string& error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "no se pudo abrir " + path;
        return false;
    }
    std::ostringstream all;
    all << f.rdbuf();
    if (readScene(all.str(), doc, error)) return true;
    error = path + ", " + error;
    return false;
}
