#pragma once

#include <LuxEngine/Core/Math.hpp>
#include <span>
#include <vector>

namespace LuxEngine {
class LUX_API StaticInstanceIndex {
public:
    bool Build(std::span<const Vec3> centers);
    bool QuerySphere(Vec3 eye, double radius, std::vector<uint32>& indices) const;

private:
    struct Entry {
        Vec3 center;
        uint32 index;
    };

    std::vector<Entry> entries_;
};
} // namespace LuxEngine
