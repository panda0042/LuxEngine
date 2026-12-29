#include <LuxEngine/Assets/ModelAsset.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string_view>

namespace LuxEngine {

ModelSkinPalette ModelAsset::ValidateSkin(const ModelSubmesh& part, const std::vector<Mat4>& worlds,
                                          const std::vector<ModelVertex>& source,
                                          const std::vector<Vec3>* positions) {
    if (!part.skinned || part.morphTargets || part.bones.empty() || part.bones.size() > 1024 ||
        part.node >= worlds.size() || source.empty() || source.size() != part.vertices.size() ||
        (positions && positions->size() != source.size()))
        return {};
    ModelSkinPalette result;
    auto& palette = result.matrices;
    palette.reserve(part.bones.size());
    try {
        const auto inverse = worlds[part.node].InverseAffine();
        for (const auto& bone : part.bones) {
            if (bone.node >= worlds.size())
                return {};
            palette.push_back(inverse * worlds[bone.node] * bone.inverseBind);
        }
    } catch (const std::invalid_argument&) {
        return {};
    }
    const auto extent = part.boundsMax - part.boundsMin;
    const double maxErrorSquared = .00015 * .00015 * std::max(1., extent.Dot(extent));
    Vec3 low = positions ? positions->front() : source.front().position, high = low;
    for (size_t i = 0; i < source.size(); ++i) {
        const auto& bind = part.vertices[i];
        const auto& p = bind.position;
        Vec3 expected{};
        double sum = 0;
        for (const auto& w : bind.weights) {
            if (w.bone >= palette.size() || !(w.weight >= 0 && std::isfinite(w.weight)))
                return {};
            const auto& m = palette[w.bone].elements;
            expected.x += (m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) * w.weight;
            expected.y += (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) * w.weight;
            expected.z += (m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]) * w.weight;
            sum += w.weight;
        }
        const auto& actual = positions ? (*positions)[i] : source[i].position;
        if (sum == 0)
            expected = p;
        const double scale = sum > 0 ? 1. / sum : 1.;
        const double x = expected.x * scale - actual.x;
        const double y = expected.y * scale - actual.y;
        const double z = expected.z * scale - actual.z;
        if (!(x * x + y * y + z * z <= maxErrorSquared))
            return {};
        low = {std::min(low.x, actual.x), std::min(low.y, actual.y), std::min(low.z, actual.z)};
        high = {std::max(high.x, actual.x), std::max(high.y, actual.y), std::max(high.z, actual.z)};
    }
    result.minimum = low;
    result.maximum = high;
    return result;
}

bool ModelAsset::IsGltfPath(const std::string& filepath) {
    const auto dot = filepath.find_last_of("./\\");
    if (dot == std::string::npos || filepath[dot] != '.')
        return false;
    const auto extension = std::string_view(filepath).substr(dot);
    const auto matches = [&](std::string_view target) {
        return std::ranges::equal(extension, target, [](char a, char b) {
            return (a >= 'A' && a <= 'Z' ? a + ('a' - 'A') : a) == b;
        });
    };
    return matches(".gltf") || matches(".glb");
}

Ref<ModelAsset> ModelAsset::Load(const std::string& filepath, std::string& error) {
    return IsGltfPath(filepath) ? ReadGltf(filepath, error) : LoadFbx(filepath, error);
}

ModelAsset::ModelAsset() = default;

ModelAsset::~ModelAsset() = default;

} // namespace LuxEngine
