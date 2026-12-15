#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace LuxEngine {
namespace {
float Random01(uint32& state) {
    state = state * 747796405u + 2891336453u;
    uint32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8) / 16777216.f;
}

uint8 Byte(float value) {
    return static_cast<uint8>(std::clamp(value * 255.f + .5f, 0.f, 255.f));
}

struct Grain {
    float r, g, b, rough;
};

Grain Mineral(uint32& state) {
    const float kind = Random01(state);
    float tone = .71f + .24f * Random01(state);
    float warmth = .14f * (Random01(state) - .47f);
    if (kind < .047f) {
        tone = .26f + .28f * Random01(state);
        warmth *= .45f;
    } else if (kind > .83f) {
        tone = .92f + .08f * Random01(state);
        warmth = -.029f;
    } else if (kind < .20f) {
        warmth += .097f;
    }
    return {tone + .48f * warmth, tone - .1f * warmth, tone - .87f * warmth,
            .34f + .32f * Random01(state)};
}
} // namespace

bool BuildSandSurface(const SandGrainSettings& settings, SandSurface& output) {
    const auto n = settings.resolution;
    if (n < 64 || n > 2048 || !std::has_single_bit(n) || settings.grainsPerSide < 4 ||
        settings.grainsPerSide > n / 4 ||
        !(settings.diameterMetres >= .00005 && settings.diameterMetres <= .01) ||
        !(settings.variation >= 0 && settings.variation <= .65))
        return false;
    const auto count = int(settings.grainsPerSide);
    auto state = settings.seed;
    SandSurface tile;
    tile.widthMetres = settings.diameterMetres * count;
    tile.color.resize(size_t(n) * n * 4);
    tile.normal.resize(tile.color.size());
    tile.roughness.resize(tile.color.size());
    const float step = float(count) / float(n);
    const auto random = [&] { return Random01(state); };
    std::vector<float> heights(size_t(n) * n, -.15f);
    std::vector<Grain> grains(heights.size());
    for (auto& grain : grains)
        grain = Mineral(state);
    const auto deposit = [&](float radius, float lift) {
        const float cx = random() * float(n), cy = random() * float(n);
        const float angle = 6.2831853f * random();
        const float cs = std::cos(angle), sn = std::sin(angle);
        const float ratio = .64f + .36f * random();
        const float r = radius / step;
        const float invR = 1.f / r;
        const int bound = int(r * 1.13f + 1.f);
        const float facetX = random() * .57f - .28f;
        const float facetY = random() * .51f - .26f;
        const float cut = .61f + .35f * random();
        const float height = .14f + .36f * radius;
        const auto mineral = Mineral(state);
        for (int y = int(cy) - bound; y <= int(cy) + bound; ++y)
            for (int x = int(cx) - bound; x <= int(cx) + bound; ++x) {
                const float dx = (float(x) + .5f - cx) * invR;
                const float dy = (float(y) + .5f - cy) * invR;
                const float u = dx * cs + dy * sn;
                const float v = (dy * cs - dx * sn) / ratio;
                const float d = u * u + v * v + .08f * u * v * (u - v);
                if (d >= 1.f)
                    continue;
                const float cap = std::min(std::sqrt(1.f - d), cut + facetX * u + facetY * v);
                const float surface = lift + height * cap;
                const auto index = size_t(uint32(y) & (n - 1)) * n + (uint32(x) & (n - 1));
                if (surface > heights[index]) {
                    heights[index] = surface;
                    grains[index] = mineral;
                }
            }
    };
    for (int i = 0; i < count * count * 6; ++i) {
        const float lift = -.17f + .093f * random();
        deposit(.16f + .24f * random(), lift);
    }
    for (int i = 0; i < count * count * 2; ++i) {
        const float radius = .54f * (1.f + float(settings.variation) * (2.f * random() - 1.f));
        deposit(radius, -.094f + .17f * random());
    }
    for (int i = 0; i < count * count / 3; ++i) {
        const float lift = .02f + .064f * random();
        deposit(.10f + .19f * random(), lift);
    }
    const auto h = [&](uint32 x, uint32 y) { return heights[(y & (n - 1)) * n + (x & (n - 1))]; };
    for (uint32 y = 0; y < n; ++y)
        for (uint32 x = 0; x < n; ++x) {
            const float nx = h(x - 1, y) - h(x + 1, y);
            const float ny = h(x, y - 1) - h(x, y + 1);
            const float nz = 3.35f * step;
            const float inv = .5f / std::sqrt(nx * nx + ny * ny + nz * nz);
            const auto p = 4 * (size_t(y) * n + x);
            const auto& g = grains[p / 4];
            const float occlusion = std::clamp(.71f + .94f * h(x, y), .62f, 1.05f);
            const float light = occlusion * (.95f + .08f * random());
            tile.color[p] = Byte(g.r * light);
            tile.color[p + 1] = Byte(g.g * light);
            tile.color[p + 2] = Byte(g.b * light);
            tile.color[p + 3] = 255;
            tile.roughness[p] = tile.roughness[p + 1] = tile.roughness[p + 2] = Byte(g.rough);
            tile.roughness[p + 3] = 255;
            tile.normal[p] = Byte(.5f + nx * inv);
            tile.normal[p + 1] = Byte(.5f + ny * inv);
            tile.normal[p + 2] = Byte(.5f + nz * inv);
            tile.normal[p + 3] = 255;
        }
    output = std::move(tile);
    return true;
}

} // namespace LuxEngine
