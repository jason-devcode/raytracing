// Estructuras de aceleración del hardware de ray tracing.
//
// Es la misma idea de dos niveles que en la versión CPU (rejilla + BVH de la tetera), pero
// ahora la construye y la recorre la GPU con sus RT cores:
//   - BLAS (bottom level): la geometría de UN objeto, en su propio espacio. Se construye
//     una vez: una caja para la esfera unidad, los triángulos de la tetera.
//   - TLAS (top level): la lista de instancias (qué BLAS, con qué transformación). Se
//     reconstruye cada fotograma porque los objetos se mueven con las olas.
#pragma once
#include "vk_context.h"

struct AccelStruct {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    Buffer buffer;
    VkDeviceAddress address = 0;
};

// BLAS con una sola caja (geometría "procedural": la intersección exacta la hace el shader).
AccelStruct buildBlasAabb(VkContext& vk, const float minXYZ[3], const float maxXYZ[3]);

// BLAS de triángulos (posiciones xyz float, índices uint32).
AccelStruct buildBlasTriangles(VkContext& vk, const Buffer& vertices, uint32_t vertexCount, const Buffer& indices,
                               uint32_t triangleCount, bool opaque = true); // false: el shader decide cada impacto (alfa)

void destroyAccel(VkContext& vk, AccelStruct& as);

// TLAS que se reconstruye cada fotograma desde una lista de instancias.
class Tlas {
public:
    void init(VkContext& vk, uint32_t maxInstances);
    void destroy(VkContext& vk);
    // Dónde se escriben las instancias del fotograma (memoria de la tarjeta: sólo escribir).
    VkAccelerationStructureInstanceKHR* instances() const { return static_cast<VkAccelerationStructureInstanceKHR*>(instanceBuffer.mapped); }
    // Graba la construcción con las count primeras. Después hay que poner una barrera antes de usarla en un shader.
    void build(VkContext& vk, VkCommandBuffer cmd, uint32_t count);
    VkAccelerationStructureKHR handle() const { return as.handle; }
    uint32_t capacity() const { return maxInstances; }

private:
    AccelStruct as;
    Buffer instanceBuffer, scratch;
    uint32_t maxInstances = 0;
};
