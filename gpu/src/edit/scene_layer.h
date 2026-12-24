// Dibuja las entidades de un SceneDocument encima del escenario que haya. Mientras nada cambia van en un lote quieto, que no cuesta
// nada; el fotograma en que algo se mueve se escriben enteras, con su sitio anterior, para que el DLSS sepa hacia dónde van.
#pragma once
#include "scenario.h"
#include "scene_document.h"

#include <array>
#include <memory>
#include <unordered_map>

class SceneLayer final : public ObjectSource {
public:
    explicit SceneLayer(const SceneDocument& document) : doc(document) {}
    void build(BuildContext& ctx) override;
    void reset(); // antes de soltar las mallas del escenario
    // Las mallas que pide la escena y no están en la biblioteca (son de otro escenario, o falta el modelo).
    const std::vector<std::string>& missing() const { return absent; }

private:
    template <class Add> void each(BuildContext& ctx, const Add& add);
    const SceneDocument& doc;
    std::unique_ptr<InstanceBatch> still;
    std::unordered_map<EntityId, std::array<float, 12>> before; // dónde estaba cada una
    std::vector<std::string> absent;
    uint64_t batched = 0, last = 0; // con qué versión se hizo el lote, y la del fotograma anterior
    uint32_t meshes = 0;
};
