// La escena editable: lo que un editor abre, cambia y guarda. No sabe nada de la tarjeta ni de la ventana (scene_layer.h la dibuja y
// scene_file.h la lee y la escribe), así que se puede probar sola.
//
// Se monta encima de un escenario: tiene entidades propias (mallas de la biblioteca, cajas, esferas y luces, con padres e hijos) y la
// lista de lo que se ha escondido de lo que genera el escenario.
//
// Todo cambio pasa por aquí y queda apuntado, así que se puede deshacer. Varios cambios seguidos pueden ser un solo paso (Step).
#pragma once
#include "look.h"
#include "transform.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

using EntityId = uint32_t; // 0: ninguna. No se reutilizan
using ObjectId = uint64_t; // instances.h: lo que se señala con el ratón; una entidad es su propio número

struct LightSource {
    Vec3 color{1.0f, 0.8f, 0.55f};
    float intensity = 4.0f;
    float range = 12.0f;  // más allá no ilumina
    float radius = 0.08f; // de la bombilla
};

struct Entity {
    enum class Shape { Empty, Mesh, Box, Sphere }; // Empty: sólo agrupa, o sólo alumbra
    std::string name;
    EntityId parent = 0;
    Transform transform; // respecto a su padre
    bool visible = true, locked = false;
    Shape shape = Shape::Empty;
    std::string mesh; // su nombre en la biblioteca (MeshLibrary::find)
    Vec3 tint{1, 1, 1};
    float reflectivity = 0;
    std::optional<LightSource> light;
    std::vector<std::string> extra; // líneas del archivo que esta versión no entiende: se guardan tal cual
};

// Dónde está y con qué luz.
struct Environment {
    std::string scenario = "mar"; // ScenarioInfo::id
    bool night = false, clock = false;
    float hour = 17.0f;
    CityLook city;
};

class SceneDocument {
public:
    Environment environment;

    const std::map<EntityId, Entity>& entities() const { return all; }
    const Entity* find(EntityId id) const {
        const auto it = all.find(id);
        return it == all.end() ? nullptr : &it->second;
    }
    std::vector<EntityId> children(EntityId id) const; // 0: las de arriba del todo
    bool visible(EntityId id) const;                   // ella y todos sus padres
    bool world(EntityId id, Xform& out) const;
    const std::vector<ObjectId>& hidden() const { return gone; } // ordenada

    // --- cambios
    EntityId create(Entity e);
    bool remove(EntityId id); // con sus hijos
    EntityId duplicate(EntityId id); // con sus hijos
    // merge: si el paso anterior fue el mismo cambio en la misma entidad, se funden (arrastrar un deslizador es un solo paso).
    bool edit(EntityId id, const std::string& label, const std::function<void(Entity&)>& change, bool merge = false);
    bool reparent(EntityId id, EntityId parent); // sin que se mueva de su sitio. Falso si haría un círculo
    // Saca algo de lo que genera el escenario para poder cambiarlo: esconde el suyo y pone en su sitio una entidad igual.
    EntityId adopt(ObjectId object, Entity replacement);
    void hide(ObjectId object);
    void show(ObjectId object);

    // Todo lo que se cambie mientras viva es un solo paso.
    class Step {
    public:
        Step(SceneDocument& d, std::string label) : doc(d) { doc.open(std::move(label)); }
        ~Step() { doc.close(); }
        Step(const Step&) = delete;
        Step& operator=(const Step&) = delete;

    private:
        SceneDocument& doc;
    };
    bool undo();
    bool redo();
    const std::string* undoLabel() const { return past.empty() ? nullptr : &past.back().label; }
    const std::string* redoLabel() const { return future.empty() ? nullptr : &future.back().label; }

    uint64_t revision() const { return version; }        // cambia con cualquier cosa
    uint32_t hiddenRevision() const { return hiddenVersion; } // ... y esta, sólo con lo escondido
    bool modified() const { return version != saved; }
    void markSaved() { saved = version; }
    void clear(); // vacía, y sin historia

    // Para scene_file.h: poner una entidad con su número, sin historia.
    void restore(EntityId id, Entity e);
    void restoreHidden(std::vector<ObjectId> objects);
    EntityId nextId() const { return next; }

private:
    struct Change {
        EntityId id = 0; // una entidad: cómo era y cómo queda (nada: no existe)...
        std::optional<Entity> before, after;
        ObjectId object = 0; // ... o algo escondido
        bool nowHidden = false;
    };
    struct Record {
        std::string label;
        std::vector<Change> changes;
        bool mergeable = false;
    };
    void open(std::string label);
    void close();
    void commit(Change c, const std::string& label, bool merge = false);
    void apply(const Change& c, bool forward);
    static constexpr size_t kHistory = 500;

    std::map<EntityId, Entity> all;
    std::vector<ObjectId> gone;
    EntityId next = 1;
    std::vector<Record> past, future;
    Record current;
    int depth = 0; // pasos abiertos, uno dentro de otro
    uint64_t version = 1, saved = 1;
    uint32_t hiddenVersion = 0;
};
