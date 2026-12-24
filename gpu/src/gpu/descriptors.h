// Junta varias escrituras de descriptores de un mismo set y las hace de una vez.
#pragma once
#include "vk_context.h"

#include <array>

class DescriptorWriter {
public:
    DescriptorWriter(VkDevice device, VkDescriptorSet set) : device(device), set(set) {}
    ~DescriptorWriter() { flush(); }
    DescriptorWriter(const DescriptorWriter&) = delete;
    DescriptorWriter& operator=(const DescriptorWriter&) = delete;

    DescriptorWriter& storage(uint32_t binding, const Buffer& b) { return buffer(binding, b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER); }
    DescriptorWriter& uniform(uint32_t binding, const Buffer& b) { return buffer(binding, b, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER); }
    DescriptorWriter& target(uint32_t binding, VkImageView view) { return image(binding, VK_NULL_HANDLE, view, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); }
    DescriptorWriter& texture(uint32_t binding, VkSampler s, VkImageView view) { return image(binding, s, view, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER); }
    DescriptorWriter& accel(uint32_t binding, VkAccelerationStructureKHR handle) {
        flush();
        VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        as.accelerationStructureCount = 1;
        as.pAccelerationStructures = &handle;
        VkWriteDescriptorSet w = blank(binding, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
        w.pNext = &as;
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        return *this;
    }
    void flush() {
        if (n) vkUpdateDescriptorSets(device, n, writes.data(), 0, nullptr);
        n = 0;
    }

private:
    static constexpr uint32_t kMax = 16;
    VkWriteDescriptorSet blank(uint32_t binding, VkDescriptorType type) const {
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = binding;
        w.descriptorCount = 1;
        w.descriptorType = type;
        return w;
    }
    DescriptorWriter& buffer(uint32_t binding, const Buffer& b, VkDescriptorType type) {
        if (n == kMax) flush();
        buffers[n] = {b.buffer, 0, VK_WHOLE_SIZE};
        writes[n] = blank(binding, type);
        writes[n].pBufferInfo = &buffers[n];
        ++n;
        return *this;
    }
    DescriptorWriter& image(uint32_t binding, VkSampler s, VkImageView view, VkDescriptorType type) {
        if (n == kMax) flush();
        images[n] = {s, view, VK_IMAGE_LAYOUT_GENERAL};
        writes[n] = blank(binding, type);
        writes[n].pImageInfo = &images[n];
        ++n;
        return *this;
    }
    VkDevice device;
    VkDescriptorSet set;
    uint32_t n = 0;
    std::array<VkWriteDescriptorSet, kMax> writes;
    std::array<VkDescriptorBufferInfo, kMax> buffers;
    std::array<VkDescriptorImageInfo, kMax> images;
};
