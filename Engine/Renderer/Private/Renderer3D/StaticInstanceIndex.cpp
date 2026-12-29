#include <LuxEngine/Renderer/Renderer3D/StaticInstanceIndex.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace LuxEngine {
namespace {
bool FiniteCenter(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

bool StaticInstanceIndex::Build(std::span<const Vec3> centers) {
    if (centers.size() > std::numeric_limits<uint32>::max())
        return false;
    std::vector<Entry> sorted;
    sorted.reserve(centers.size());
    for (const auto center : centers) {
        if (!FiniteCenter(center))
            return false;
        sorted.push_back({center, static_cast<uint32>(sorted.size())});
    }
    std::ranges::sort(sorted, {}, [](const Entry& entry) { return entry.center.x; });
    entries_.swap(sorted);
    return true;
}

bool StaticInstanceIndex::QuerySphere(Vec3 eye, double radius, std::vector<uint32>& indices) const {
    const double limit = radius * radius;
    if (!FiniteCenter(eye) || !(radius > 0) || !(limit > 0) || !std::isfinite(limit))
        return false;
    const auto begin =
        std::partition_point(entries_.begin(), entries_.end(),
                             [&](const Entry& entry) { return entry.center.x - eye.x < -radius; });
    const auto end = std::partition_point(begin, entries_.end(), [&](const Entry& entry) {
        return entry.center.x - eye.x <= radius;
    });
    indices.reserve(static_cast<size_t>(end - begin));
    indices.clear();
    for (auto it = begin; it != end; ++it) {
        const auto& center = it->center;
        if (std::abs(center.z - eye.z) > radius)
            continue;
        const auto delta = center - eye;
        if (delta.Dot(delta) < limit)
            indices.push_back(it->index);
    }
    std::ranges::sort(indices);
    return true;
}
} // namespace LuxEngine
