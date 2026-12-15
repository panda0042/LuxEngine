#pragma once

#include <LuxEngine/Core/Math.hpp>
#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <array>
#include <optional>
#include <string>
#include <type_traits>

namespace LuxEngine {
enum class MaterialAlphaMode { Opaque, Mask, Blend };

struct WaterMaterial3D {
    // Beer–Lambert absorption coefficients in inverse world units.
    Vec3 absorption{.36, .14, .065};
    float indexOfRefraction = 1.333f;
    float rippleStrength =
        0; // Strength of wind-driven surface slopes below the mesh resolution, 0..1.
};

// Secondary PBR layer for opaque custom meshes. Vertex3D::color.a selects the
// layer weight, and both layers use the mesh UVs. RGB vertex tint is shared.
struct TerrainLayer3D {
    std::string baseColorTexture;
    std::string normalTexture;
    std::string roughnessTexture;
    std::string heightTexture; // Linear red, white is the top of the surface.
    float heightBlend = 0;     // Height contrast in [0,1]; zero keeps the vertex-only blend.
    // Four biome pairs in a 4x2 wrapped atlas. RGB vertex weights select three families
    // (the fourth is the remainder). Alpha blends the two members of each family.
    // baseColorTexture is sRGB, roughnessTexture holds linear normal XY, roughness and height.
    bool palette = false;
};

enum class SurfaceModel : uint32 { Standard, Foliage, Skin, Hair, Cloth, Cornea, Character };

struct PrincipledSurface {
    SurfaceModel model = SurfaceModel::Standard;
    float clearCoat = 0, coatRoughness = .12f, anisotropy = 0, sheen = 0;
    float transmission = 0, indexOfRefraction = 1.5f, detailScale = 8;
    Vec3 specularTint{1, 1, 1};
    bool impostorDepth =
        false; // Alpha of the normal map encodes front-surface depth, in card widths.
    std::string thicknessTexture, coatNormalTexture;
    std::string detailColorTexture, detailNormalTexture, detailRoughnessTexture;
    float foliageSnow = 0;

    bool IsValid() const {
        const auto range = [](double value, double low, double high) {
            return value >= low && value <= high;
        };
        return model <= SurfaceModel::Character && range(clearCoat, 0, 1) &&
               range(foliageSnow, 0, 1) && (foliageSnow == 0 || model == SurfaceModel::Foliage) &&
               range(coatRoughness, .02, 1) && range(anisotropy, -.95f, .95f) &&
               range(sheen, 0, 1) && range(transmission, 0, 1) &&
               range(indexOfRefraction, 1, 2.5) && range(detailScale, .1f, 1024) &&
               range(specularTint.x, 0, 1) && range(specularTint.y, 0, 1) &&
               range(specularTint.z, 0, 1);
    }
};

struct Material3D {
    Vec4 albedoColor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallic = 0.0f;
    float roughness = 0.5f;
    std::string baseColorTexture;
    std::string normalTexture;
    std::string metallicTexture;
    std::string roughnessTexture;
    std::string occlusionTexture;
    float normalScale = 1.f;
    float occlusionStrength = 1.f;
    TextureSampling textureSampling{true, TextureAddressMode::Repeat, true, false};
    MaterialAlphaMode alphaMode = MaterialAlphaMode::Mask;
    float alphaCutoff = 0.001f;
    bool doubleSided = true;
    std::optional<WaterMaterial3D> water;
    std::optional<TerrainLayer3D> terrainLayer;
    // Nonzero, stable ID for this placement in one render context. Mesh buffers distinguish
    // its parts. Supply separate IDs for moving copies of the same mesh.
    uint64 motionInstance = 0;
    float wettingResponse = 0;     // Exposed surface fraction that can develop a rain film.
    float windAmplitude = 0;       // Maximum vertex displacement, in world metres.
    Vec3 subsurfaceRadius{};       // RGB diffusion lengths, in metres.
    float subsurfaceThickness = 0; // Authored thickness for thin-sheet transmission, in metres.
    bool overrideEmissive = false;
    bool specularAntialiasing = false;
    float triplanarScale = 0.f;
    Vec3 emissive{};             // Linear HDR radiance added after lighting, before camera effects.
    std::string emissiveTexture; // sRGB color multiplied by emissive.
    std::string heightTexture;   // Linear height, sampled for opaque mesh relief.
    float parallaxDepth = 0;     // Maximum virtual relief below the mesh surface, in metres.
    std::optional<PrincipledSurface> surface;
    bool gpuSkinning =
        false; // Opt into compute for linear, non-morph rigs with matching pose palettes.
    // For paired LODs, +t fades out the near mesh and -t fades in the far mesh.
    float lodTransition = 0;
    bool gpuInstancing = false;
};

// Enumerate all file references, including an optional terrain layer, for editing and packaging.
template <typename Material> auto MaterialTexturePaths(Material& material) {
    using Path = std::remove_reference_t<decltype((material.heightTexture))>;

    struct Paths {
        std::array<Path*, 16> values;
        size_t count;

        auto begin() const {
            return values.begin();
        }

        auto end() const {
            return values.begin() + count;
        }
    };

    Paths paths{{&material.baseColorTexture, &material.normalTexture, &material.metallicTexture,
                 &material.roughnessTexture, &material.occlusionTexture, &material.emissiveTexture,
                 &material.heightTexture},
                7};
    if (auto& layer = material.terrainLayer) {
        for (auto* path : {&layer->baseColorTexture, &layer->normalTexture,
                           &layer->roughnessTexture, &layer->heightTexture})
            paths.values[paths.count++] = path;
    }
    if (auto& surface = material.surface) {
        for (auto* path :
             {&surface->thicknessTexture, &surface->coatNormalTexture, &surface->detailColorTexture,
              &surface->detailNormalTexture, &surface->detailRoughnessTexture})
            paths.values[paths.count++] = path;
    }
    return paths;
}
} // namespace LuxEngine
