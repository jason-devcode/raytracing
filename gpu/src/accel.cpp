#include "accel.h"

#include <algorithm>
#include <cstring>

static VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

// Construye un BLAS a partir de una geometría ya descrita (comandos de un solo uso).
static AccelStruct buildBlas(VkContext& vk, const VkAccelerationStructureGeometryKHR& geom, uint32_t primitiveCount) {
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | // se construye una vez: que trace rápido
                 VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vk.vkGetAccelerationStructureBuildSizesKHR(vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info,
                                               &primitiveCount, &sizes);

    AccelStruct as;
    as.buffer = vk.createBuffer(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                                false);
    VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = as.buffer.buffer;
    ci.size = sizes.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VK_CHECK(vk.vkCreateAccelerationStructureKHR(vk.device, &ci, nullptr, &as.handle));

    const VkDeviceSize align = vk.asProps.minAccelerationStructureScratchOffsetAlignment;
    Buffer scratch = vk.createBuffer(sizes.buildScratchSize + align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    info.dstAccelerationStructure = as.handle;
    info.scratchData.deviceAddress = alignUp(scratch.address, align);

    VkAccelerationStructureBuildRangeInfoKHR range{primitiveCount, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    // Se reserva para el peor caso; construido, se pregunta cuánto ocupa de verdad (la mitad o menos) y se
    // copia a uno a su medida.
    VkQueryPool query;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    qi.queryCount = 1;
    VK_CHECK(vkCreateQueryPool(vk.device, &qi, nullptr, &query));
    VkCommandBuffer cmd = vk.beginOneShot();
    vkCmdResetQueryPool(cmd, query, 0, 1);
    vk.vkCmdBuildAccelerationStructuresKHR(cmd, 1, &info, &ranges);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0,
                         1, &mb, 0, nullptr, 0, nullptr);
    vk.vkCmdWriteAccelerationStructuresPropertiesKHR(cmd, 1, &as.handle, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, query, 0);
    vk.endOneShot(cmd);
    vk.destroyBuffer(scratch);
    VkDeviceSize compact = 0;
    vkGetQueryPoolResults(vk.device, query, 0, 1, sizeof compact, &compact, sizeof compact, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    vkDestroyQueryPool(vk.device, query, nullptr);
    if (compact > 0 && compact < sizes.accelerationStructureSize) {
        AccelStruct small;
        small.buffer = vk.createBuffer(compact, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
        ci.buffer = small.buffer.buffer;
        ci.size = compact;
        VK_CHECK(vk.vkCreateAccelerationStructureKHR(vk.device, &ci, nullptr, &small.handle));
        VkCopyAccelerationStructureInfoKHR cp{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
        cp.src = as.handle;
        cp.dst = small.handle;
        cp.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
        cmd = vk.beginOneShot();
        vk.vkCmdCopyAccelerationStructureKHR(cmd, &cp);
        vk.endOneShot(cmd);
        destroyAccel(vk, as);
        as = small;
    }

    VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    ai.accelerationStructure = as.handle;
    as.address = vk.vkGetAccelerationStructureDeviceAddressKHR(vk.device, &ai);
    return as;
}

AccelStruct buildBlasAabb(VkContext& vk, const float mn[3], const float mx[3]) {
    VkAabbPositionsKHR box{mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]};
    Buffer buf = vk.createBuffer(sizeof box,
                                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 false);
    vk.upload(buf, &box, sizeof box);
    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    geom.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    geom.geometry.aabbs.data.deviceAddress = buf.address;
    geom.geometry.aabbs.stride = sizeof(VkAabbPositionsKHR);
    AccelStruct as = buildBlas(vk, geom, 1);
    vk.destroyBuffer(buf);
    return as;
}

AccelStruct buildBlasTriangles(VkContext& vk, const Buffer& vertices, uint32_t vertexCount, const Buffer& indices,
                               uint32_t triangleCount, bool opaque) {
    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // Opaco: el hardware acepta el impacto sin preguntar al shader.
    geom.flags = opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VkGeometryFlagsKHR(0);
    auto& tri = geom.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vertices.address;
    tri.vertexStride = 3 * sizeof(float);
    tri.maxVertex = vertexCount - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = indices.address;
    return buildBlas(vk, geom, triangleCount);
}

void destroyAccel(VkContext& vk, AccelStruct& as) {
    if (as.handle) vk.vkDestroyAccelerationStructureKHR(vk.device, as.handle, nullptr);
    vk.destroyBuffer(as.buffer);
    as = AccelStruct{};
}

// ---------------------------------------------------------------- TLAS

static VkAccelerationStructureBuildGeometryInfoKHR tlasInfo(VkAccelerationStructureGeometryKHR& geom,
                                                            VkDeviceAddress instances) {
    geom = VkAccelerationStructureGeometryKHR{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geom.geometry.instances.data.deviceAddress = instances;
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    // Se reconstruye cada fotograma: preferimos que se construya rápido.
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries = &geom;
    return info;
}

void Tlas::init(VkContext& vk, uint32_t maxInst) {
    maxInstances = maxInst;
    instanceBuffer = vk.createBuffer(sizeof(VkAccelerationStructureInstanceKHR) * maxInst,
                                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, VkContext::Memory::Shared);
    VkAccelerationStructureGeometryKHR geom;
    auto info = tlasInfo(geom, instanceBuffer.address);
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vk.vkGetAccelerationStructureBuildSizesKHR(vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info,
                                               &maxInst, &sizes);
    as.buffer = vk.createBuffer(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                                false);
    VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = as.buffer.buffer;
    ci.size = sizes.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    VK_CHECK(vk.vkCreateAccelerationStructureKHR(vk.device, &ci, nullptr, &as.handle));
    scratch = vk.createBuffer(sizes.buildScratchSize + vk.asProps.minAccelerationStructureScratchOffsetAlignment,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
}

void Tlas::build(VkContext& vk, VkCommandBuffer cmd, const std::vector<VkAccelerationStructureInstanceKHR>& inst) {
    uint32_t count = uint32_t(std::min<size_t>(inst.size(), maxInstances));
    std::memcpy(instanceBuffer.mapped, inst.data(), count * sizeof(VkAccelerationStructureInstanceKHR));
    VkAccelerationStructureGeometryKHR geom;
    auto info = tlasInfo(geom, instanceBuffer.address);
    info.dstAccelerationStructure = as.handle;
    info.scratchData.deviceAddress = alignUp(scratch.address, vk.asProps.minAccelerationStructureScratchOffsetAlignment);
    VkAccelerationStructureBuildRangeInfoKHR range{count, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    vk.vkCmdBuildAccelerationStructuresKHR(cmd, 1, &info, &ranges);
}

void Tlas::destroy(VkContext& vk) {
    destroyAccel(vk, as);
    vk.destroyBuffer(instanceBuffer);
    vk.destroyBuffer(scratch);
}
