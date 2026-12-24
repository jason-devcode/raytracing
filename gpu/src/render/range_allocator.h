// Reparte trozos seguidos de un buffer grande. Los libres se guardan por su principio y se vuelven a unir con sus vecinos al soltarlos.
#pragma once
#include <cstdint>
#include <iterator>
#include <map>

class RangeAllocator {
public:
    static constexpr uint32_t kNone = UINT32_MAX;
    explicit RangeAllocator(uint32_t size = 0) { reset(size); }
    void reset(uint32_t size) {
        holes.clear();
        if (size) holes[0] = size;
        available = size;
    }
    uint32_t allocate(uint32_t count) {
        for (auto it = holes.begin(); count && it != holes.end(); ++it) {
            if (it->second < count) continue;
            const uint32_t first = it->first, left = it->second - count;
            holes.erase(it);
            if (left) holes[first + count] = left;
            available -= count;
            return first;
        }
        return kNone;
    }
    void release(uint32_t first, uint32_t count) {
        if (!count) return;
        available += count;
        auto next = holes.lower_bound(first);
        if (next != holes.end() && first + count == next->first) {
            count += next->second;
            next = holes.erase(next);
        }
        if (next != holes.begin())
            if (auto before = std::prev(next); before->first + before->second == first) {
                before->second += count;
                return;
            }
        holes[first] = count;
    }
    uint32_t free() const { return available; }
    size_t pieces() const { return holes.size(); }

private:
    std::map<uint32_t, uint32_t> holes; // principio -> cuántos
    uint32_t available = 0;
};
