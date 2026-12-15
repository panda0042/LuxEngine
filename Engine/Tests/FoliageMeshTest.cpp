#include <LuxEngine/Renderer/Renderer3D/Foliage.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

using namespace LuxEngine;

namespace {
bool Same(const Vertex3D& a, const Vertex3D& b) {
    return a.position == b.position && a.normal == b.normal && a.texCoords == b.texCoords &&
           a.color == b.color && a.windWeight == b.windWeight;
}
} // namespace

int main() {
    PerspectiveCamera camera(ToRadians(90), 1, .1, 1000);
    camera.SetPosition({1e12, 0, 0});
    camera.SetTarget({1e12, 0, -1});
    const auto lod = [&](double z, uint32 height) {
        return SelectMeshLod(camera, {1e12, 0, -z}, 2, height, std::array{100., 40.});
    };
    const auto near = lod(5, 1000), middle = lod(15, 1000), far = lod(30, 1000);
    const auto transition = lod(10, 1000), resized = lod(10, 500);
    if (!near || !middle || !far || !transition || !resized || near->level || middle->level != 1 ||
        far->level != 2 || resized->level != 1 || std::abs(transition->blend - .5f) > .001f ||
        std::abs(transition->projectedPixels - 100.) > 1e-7)
        return std::cerr << "Incorrect projected LOD or crossfade\n", 1;
    camera.SetPerspective(ToRadians(45), 1, .1, 1000);
    const auto zoomed = lod(15, 1000);
    if (!zoomed || zoomed->level || zoomed->blend || lod(1, 0) ||
        SelectMeshLod(camera, {}, 1, 720, std::array{40., 100.}) ||
        SelectMeshLod(camera, {}, 1, 720, std::array{40., 39.}) ||
        SelectMeshLod(camera, {}, -1, 720, std::array{40.}) ||
        SelectMeshLod(camera, {}, 1, 720, std::array{40.}, 1.))
        return std::cerr << "Projection or invalid LOD input was ignored\n", 1;
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;
    for (int card = 0; card < 2; ++card) {
        const double scale = card + 1;
        const uint32 first = static_cast<uint32>(vertices.size());
        for (int corner : {0, 2, 1, 1, 2, 3, 2, 4, 3, 3, 4, 5}) {
            const int x = corner % 2;
            const int z = corner / 2;
            indices.push_back(static_cast<uint32>(vertices.size()));
            vertices.push_back({{1e12 + card * 10 + x * scale, 3, z * scale},
                                {0, 1, 0},
                                {double(x), card + z * .25},
                                {},
                                float(z) * .5f});
        }
        if (card)
            std::reverse(indices.begin() + first, indices.end());
    }
    const auto original = vertices;
    const auto faces = indices;
    auto invalid = indices;
    invalid.back() = 5000;
    if (PrepareFoliageMesh(vertices, invalid, .1) || invalid.back() != 5000 ||
        PrepareFoliageMesh(vertices, indices, -.01) ||
        PrepareFoliageMesh(vertices, indices, .126) ||
        PrepareFoliageMesh(vertices, indices, std::numeric_limits<double>::quiet_NaN()) ||
        indices != faces ||
        !std::equal(vertices.begin(), vertices.end(), original.begin(), original.end(), Same))
        return std::cerr << "Invalid mesh changed the input\n", 1;
    if (!PrepareFoliageMesh(vertices, indices, .1) || vertices.size() != 12 ||
        indices.size() != faces.size())
        return std::cerr << "Two cards must compact independently\n", 1;
    for (size_t i = 0; i < indices.size(); ++i) {
        auto expected = original[faces[i]];
        if (expected.windWeight == .5f)
            expected.position.y -= std::sqrt(2.) * .1 * (i < 12 ? 1 : 2);
        auto actual = vertices.at(indices[i]);
        if (std::abs(actual.position.y - expected.position.y) > 1e-12)
            return std::cerr << "Unexpected sag depth\n", 1;
        actual.position.y = expected.position.y;
        if (!Same(actual, expected))
            return std::cerr << "Unexpected bend, endpoint or vertex attribute change\n", 1;
    }
    std::vector<Vertex3D> simplified;
    std::vector<uint32> reduced;
    if (!BuildFoliageCardLod(vertices, indices, simplified, reduced) || simplified.size() != 8 ||
        reduced.size() != 12)
        return std::cerr << "Expected two simplified cards\n", 1;
    for (size_t i = 0; i < reduced.size(); i += 3) {
        const auto a = simplified.at(reduced[i]);
        const auto b = simplified.at(reduced[i + 1]);
        const auto c = simplified.at(reduced[i + 2]);
        const auto n = (b.position - a.position).Cross(c.position - a.position);
        if ((i < 6 ? n.y : -n.y) <= 0 || a.position.y != 3 || b.position.y != 3 ||
            c.position.y != 3)
            return std::cerr << "Simplified card lost its winding or endpoints\n", 1;
    }
    const auto valid = reduced;
    if (BuildFoliageCardLod(vertices, std::span(indices).first(3), simplified, reduced) ||
        BuildFoliageCardLod(vertices, invalid, simplified, reduced) || reduced != valid ||
        simplified.size() != 8 || !BuildFoliageCardLod(vertices, indices, simplified, reduced) ||
        reduced != valid)
        return std::cerr << "Malformed grid corrupted LOD or retry\n", 1;
    {
        const std::array<Vertex3D, 3> card{{{{0, 0, 0}, {0, 1, 0}, {0, 0}},
                                            {{0, 0, 1}, {0, 1, 0}, {0, 1}},
                                            {{1, 0, 0}, {0, 1, 0}, {1, 0}}}};
        constexpr std::array<uint32, 3> face{0, 1, 2};
        std::array<uint8, 4> pixels{40, 60, 20, 0};
        FoliageNeedles options;
        if (!BuildFoliageNeedles(card, face, pixels, 1, 1, options, simplified, reduced) ||
            !simplified.empty() || !reduced.empty())
            return std::cerr << "Transparent texels sprouted needles\n", 1;
        pixels[3] = 255;
        if (!BuildFoliageNeedles(card, face, pixels, 1, 1, options, simplified, reduced) ||
            simplified.size() != 4 * options.samplesPerTriangle ||
            reduced.size() != 6 * options.samplesPerTriangle ||
            std::abs(simplified[3].position.y) <= options.width)
            return std::cerr << "Needles must extend out of the source plane\n", 1;
        const auto previous = simplified;
        options.width = -1;
        if (BuildFoliageNeedles(card, face, pixels, 1, 1, options, simplified, reduced) ||
            !std::equal(previous.begin(), previous.end(), simplified.begin(), simplified.end(),
                        Same))
            return std::cerr << "Invalid width overwrote the previous needles\n", 1;
        options = {};
        if (BuildFoliageNeedles(card, face, pixels, 2, 1, options, simplified, reduced) ||
            !BuildFoliageNeedles(card, face, pixels, 1, 1, options, simplified, reduced) ||
            !std::equal(previous.begin(), previous.end(), simplified.begin(), simplified.end(),
                        Same))
            return std::cerr << "Needle generation failed to recover deterministically\n", 1;
    }
    auto split = original;
    indices = faces;
    split[3].texCoords.x = .8;
    split[4].normal.x = .3;
    split[6].windWeight = .4f;
    split[9].color.w = .75f;
    const auto seams = split;
    if (!PrepareFoliageMesh(split, indices) || split.size() != 16)
        return std::cerr << "Distinct vertex attributes must keep separate indices\n", 1;
    for (size_t i = 0; i < indices.size(); ++i)
        if (!Same(split.at(indices[i]), seams[faces[i]]))
            return std::cerr << "Compaction changed a triangle corner\n", 1;
    auto flat = original;
    indices = faces;
    for (auto& v : flat)
        v.texCoords.y = 0;
    flat.back().windWeight = std::numeric_limits<float>::infinity();
    if (PrepareFoliageMesh(flat, indices, .125) || flat.size() != original.size() ||
        indices != faces || !std::isinf(flat.back().windWeight))
        return std::cerr << "Invalid attribute changed the input\n", 1;
    flat.back().windWeight = original.back().windWeight;
    if (!PrepareFoliageMesh(flat, indices, .125) ||
        !std::all_of(flat.begin(), flat.end(), [](const auto& v) { return v.position.y == 3; }))
        return std::cerr << "Constant V should keep original positions\n", 1;
    std::cout << "Foliage mesh compaction, seams, sag and retry passed\n";
}
