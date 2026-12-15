#pragma once

#include "Coast.hpp"
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <deque>
#include <filesystem>
#include <numbers>

namespace Haeundae {
inline constexpr double Tau = 2 * std::numbers::pi;
inline constexpr Vec4 Porcelain{.86f, .86f, .81f, 1};
inline constexpr Vec4 Navy{.016f, .045f, .086f, 1};
inline constexpr Vec4 Signal{.94f, .075f, .025f, 1};
inline constexpr Vec4 Timber{.38f, .235f, .125f, 1};
inline constexpr Vec4 Gold{1.f, .59f, .058f, 1};
inline constexpr Vec4 Chrome{.44f, .49f, .5f, 1};

Vec4 Tint(Vec4 c, double brightness);
Vec4 MixColor(Vec4 a, Vec4 b, double t);
Mat4 Place(Vec3 p, double angle = 0, Vec3 scale = {1, 1, 1});
Material3D Matte(float roughness = .78f);
double Hash(uint32 id);
std::string Utf8(const std::filesystem::path& path);

struct Draft {
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;
    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color, Vec2 tile = {1, 1}, Vec2 uv = {});
    void Box(Vec3 center, Vec3 size, Vec4 color, Vec2 tile = {1, 1}, double yaw = 0);
    void Rod(Vec3 a, Vec3 b, double radius, Vec4 color, int sides = 8, double end = -1);
    void Oval(Vec3 center, Vec3 radius, Vec4 color, int sides = 9, int rows = 5, double rugged = 0);
    void Grid(uint32 columns, uint32 rows);
    void Upload(GpuDevice& gpu, Mesh3D& mesh);
};

struct Batch {
    Mesh3D mesh;
    Material3D material;
    MaterialTextures3D maps;
    std::vector<Mat4> models;
};

class District {
public:
    explicit District(GpuDevice& device) : gpu(device) {}

    Batch& Add(Draft& draft, Material3D material, bool placed = true);
    void Draw(Renderer3D::Context& renderer);
    void BuildCity(const std::filesystem::path& assets);
    void BuildBeach(const std::filesystem::path& assets);
    void BuildForest(const std::filesystem::path& assets);
    size_t Count() const;

private:
    GpuDevice& gpu;
    std::deque<Batch> batches;
    GpuTexture glazing_, windowLights_, claddingNormal_, claddingRoughness_;
};

void BuildDinghy(Draft& boat, bool sail);
void BuildBuoy(Draft& draft);
} // namespace Haeundae
