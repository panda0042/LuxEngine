#include "Props.hpp"

#include <LuxEngine/Assets/ModelAsset.hpp>
#include <algorithm>
#include <limits>
#include <ostream>
#include <stdexcept>

namespace BootCamp {
using namespace LuxEngine;
namespace fs = std::filesystem;

std::string Utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

fs::path FromUtf8(std::string_view text) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

namespace {
struct Flat {
    const char* name;
    Vec4 color;
    float roughness, metallic;
};

// Blender에서 붙인 재질 이름 → 색·거칠기·금속성(선형 색)
constexpr Flat FlatMaterials[]{
    {"k2_metal", {.034f, .035f, .037f, 1}, .42f, .75f},
    {"k2_polymer", {.026f, .027f, .028f, 1}, .66f, 0},
    {"k2_rubber", {.014f, .014f, .014f, 1}, .88f, 0},
    {"k2_dark", {.005f, .005f, .005f, 1}, .9f, 0},
    {"gren_body", {.11f, .13f, .065f, 1}, .48f, .15f},
    {"gren_band", {.62f, .46f, .05f, 1}, .5f, 0},
    {"gren_metal", {.42f, .43f, .4f, 1}, .38f, .85f},
    {"smoke_body", {.1f, .115f, .08f, 1}, .55f, .2f},
    {"smoke_band", {.82f, .82f, .78f, 1}, .6f, 0},
    {"ibs_rubber", {.022f, .023f, .024f, 1}, .5f, 0},
    {"ibs_floor", {.034f, .036f, .034f, 1}, .82f, 0},
    {"ibs_rope", {.16f, .17f, .12f, 1}, .9f, 0},
    {"ibs_paint", {.75f, .75f, .72f, 1}, .55f, 0},
    {"paddle_shaft", {.07f, .075f, .055f, 1}, .55f, 0},
    {"paddle_blade", {.055f, .06f, .045f, 1}, .5f, 0},
    {"wire_metal", {.22f, .21f, .19f, 1}, .45f, .9f},
    {"tire_rubber", {.022f, .022f, .022f, 1}, .84f, 0},
    {"rope_fiber", {.42f, .34f, .2f, 1}, .95f, 0},
    {"sandbag", {.36f, .32f, .22f, 1}, .96f, 0},
    {"target_back", {.55f, .5f, .4f, 1}, .9f, 0},
    {"rail_paint", {.55f, .06f, .05f, 1}, .5f, 0},
    {"flag_pole", {.75f, .76f, .78f, 1}, .3f, 1},
    {"flag_gold", {.8f, .6f, .2f, 1}, .25f, 1},
};

// 그림이 붙는 재질(생성 텍스처)
constexpr std::pair<const char*, const char*> Pictures[]{
    {"target_paper", "gen/target_paper.png"},
    {"podium_banner", "gen/podium_banner.png"},
};
} // namespace

Material3D Props::MaterialFor(const std::string& name, bool& ok) const {
    Material3D m;
    m.alphaMode = MaterialAlphaMode::Opaque;
    m.doubleSided = false;
    m.textureSampling.anisotropic = true;
    ok = true;
    const auto file = [&](const fs::path& relative) {
        const auto path = assets_ / relative;
        if (!fs::is_regular_file(path))
            ok = false;
        return Utf8(path);
    };
    for (const auto& f : FlatMaterials)
        if (name == f.name) {
            m.doubleSided = name == "wire_metal" || name == "ibs_floor";
            m.albedoColor = f.color;
            m.roughness = f.roughness;
            m.metallic = f.metallic;
            return m;
        }
    for (const auto& [key, picture] : Pictures)
        if (name == key) {
            m.baseColorTexture = file(picture);
            m.doubleSided = true;
            m.roughness = .85f;
            m.textureSampling.addressMode = TextureAddressMode::Clamp;
            return m;
        }
    // tex_<이름>: Poly Haven 텍스처 세트
    if (name.starts_with("tex_")) {
        const std::string set = name.substr(4);
        m.baseColorTexture = file(fs::path("textures") / (set + "_albedo.jpg"));
        m.normalTexture = file(fs::path("textures") / (set + "_normal.png"));
        m.roughnessTexture = file(fs::path("textures") / (set + "_rough.png"));
        m.roughness = 1;
        return m;
    }
    // Poly Haven 모델(재질 이름에 모델 이름이 들어 있다)
    for (const char* model : {"wooden_crate_02", "barrel_03", "boulder_01", "grass_bermuda_01"}) {
        if (name.find(model) == std::string::npos)
            continue;
        const bool grass = std::string_view(model) == "grass_bermuda_01";
        m.baseColorTexture =
            file(fs::path("models") / (std::string(model) + (grass ? "_albedo.png" : "_albedo.jpg")));
        m.normalTexture = file(fs::path("models") / (std::string(model) + "_normal.png"));
        m.roughnessTexture = file(fs::path("models") / (std::string(model) + "_rough.png"));
        m.roughness = 1;
        m.metallic = std::string_view(model) == "barrel_03" ? .6f : 0;
        if (grass) {
            m.alphaMode = MaterialAlphaMode::Mask;
            m.alphaCutoff = .45f;
            m.doubleSided = true;
            m.textureSampling.addressMode = TextureAddressMode::Clamp;
        }
        return m;
    }
    ok = false;
    m.albedoColor = {1, 0, 1, 1}; // 표에 없는 재질은 분홍으로 드러낸다
    return m;
}

void Props::Load(GpuDevice* gpu, const fs::path& assets) {
    assets_ = assets;
    for (const char* folder : {"props", "models"}) {
        const auto dir = assets / folder;
        if (!fs::is_directory(dir))
            throw std::runtime_error("소품 폴더가 없습니다: " + Utf8(dir));
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() != ".fbx")
                continue;
            const auto key = Utf8(entry.path().stem());
            std::string error;
            const auto asset = ModelAsset::LoadFbx(Utf8(entry.path()), error);
            if (!asset)
                throw std::runtime_error("소품 " + key + ": " + error);
            Model model;
            model.path = Utf8(entry.path());
            constexpr double inf = std::numeric_limits<double>::infinity();
            model.low = {inf, inf, inf};
            model.high = {-inf, -inf, -inf};
            const bool bakeOnly = key == "grass_bermuda_01";
            // 같은 재질 조각은 한 메시로 합친다(그리기 호출 줄이기)
            std::map<std::string, size_t> byMaterial;
            for (const auto& submesh : asset->submeshes) {
                const auto& node = asset->nodes.at(submesh.node).worldTransform;
                const std::string materialName =
                    submesh.material >= 0 ? asset->materials.at(size_t(submesh.material)).name
                                          : std::string("(없음)");
                auto found = byMaterial.find(materialName);
                if (found == byMaterial.end()) {
                    Part part;
                    part.materialName = materialName;
                    bool ok = true;
                    part.material = MaterialFor(materialName, ok);
                    if (!ok)
                        missing_.push_back(key + " / " + materialName);
                    model.parts.push_back(std::move(part));
                    found = byMaterial.emplace(materialName, model.parts.size() - 1).first;
                }
                auto& data = model.parts[found->second].data;
                const auto base = uint32_t(data.vertices.size());
                for (const auto& v : submesh.vertices) {
                    const auto p = node.TransformPoint(v.position);
                    model.low = {std::min(model.low.x, p.x), std::min(model.low.y, p.y),
                                 std::min(model.low.z, p.z)};
                    model.high = {std::max(model.high.x, p.x), std::max(model.high.y, p.y),
                                  std::max(model.high.z, p.z)};
                    data.vertices.push_back(
                        {p, node.TransformDirection(v.normal).Normalized(), v.texCoords});
                }
                for (const auto i : submesh.indices)
                    data.indices.push_back(base + i);
            }
            if (!bakeOnly && gpu)
                for (auto& part : model.parts) {
                    part.mesh = std::make_unique<Mesh3D>();
                    if (!part.data.Upload(*gpu, *part.mesh))
                        throw std::runtime_error("소품 업로드 실패: " + key);
                }
            models_.emplace(key, std::move(model));
        }
    }
    for (const char* need : {"k2", "grenade", "grenade_pin", "smoke", "ibs", "paddle", "wall",
                             "beam", "wire", "tire", "ropeframe", "sandbag", "target", "podium",
                             "flagpole", "wooden_crate_02", "barrel_03", "boulder_01",
                             "grass_bermuda_01"})
        if (!Has(need))
            throw std::runtime_error(std::string("소품이 없습니다: ") + need);
}

void Props::Release() {
    for (auto& [key, model] : models_)
        for (auto& part : model.parts)
            if (part.mesh)
                part.mesh->Release();
    for (auto& part : baked_)
        if (part.mesh)
            part.mesh->Release();
    models_.clear();
    baked_.clear();
}

bool Props::Has(std::string_view key) const {
    return models_.find(key) != models_.end();
}

Vec3 Props::Size(std::string_view key) const {
    const auto& m = models_.find(key)->second;
    return m.high - m.low;
}

Vec3 Props::Minimum(std::string_view key) const {
    return models_.find(key)->second.low;
}

void Props::Draw(Renderer3D::Context& renderer, std::string_view key, const Mat4& transform) const {
    const auto found = models_.find(key);
    if (found == models_.end())
        throw std::runtime_error("알 수 없는 소품: " + std::string(key));
    for (const auto& part : found->second.parts)
        if (part.mesh)
            renderer.DrawMesh(*part.mesh, transform, part.material);
}

void Props::Draw(Renderer3D::Context& renderer, std::string_view key, const Mat4& transform,
                 const Material3D& override) const {
    const auto found = models_.find(key);
    if (found == models_.end())
        throw std::runtime_error("알 수 없는 소품: " + std::string(key));
    for (const auto& part : found->second.parts)
        if (part.mesh)
            renderer.DrawMesh(*part.mesh, transform, override);
}

void Props::Bake(GpuDevice& gpu, std::string_view key, const std::vector<Mat4>& transforms) {
    const auto found = models_.find(key);
    if (found == models_.end())
        throw std::runtime_error("알 수 없는 소품: " + std::string(key));
    constexpr uint64_t Budget = 24ull << 20;
    for (const auto& source : found->second.parts) {
        const uint64_t each = std::max<uint64_t>(1, source.data.Bytes());
        const size_t perBatch = size_t(std::max<uint64_t>(1, Budget / each));
        for (size_t start = 0; start < transforms.size(); start += perBatch) {
            Part part;
            part.material = source.material;
            part.materialName = source.materialName;
            for (size_t i = start; i < std::min(transforms.size(), start + perBatch); ++i)
                part.data.AppendTransformed(source.data, transforms[i]);
            part.mesh = std::make_unique<Mesh3D>();
            if (!part.data.Upload(gpu, *part.mesh))
                throw std::runtime_error("소품 굽기 실패: " + std::string(key));
            part.data = {};
            baked_.push_back(std::move(part));
        }
    }
}

void Props::DrawBaked(Renderer3D::Context& renderer) const {
    for (const auto& part : baked_)
        renderer.DrawMesh(*part.mesh, Mat4::Identity(), part.material);
}

int Props::Report(std::ostream& out) const {
    for (const auto& [key, model] : models_) {
        const Vec3 s = model.high - model.low;
        size_t tris = 0;
        for (const auto& p : model.parts)
            tris += p.data.indices.size() / 3;
        out << "  prop " << key << "  " << model.parts.size() << " parts, " << tris
            << " tris, size " << s.x << " x " << s.y << " x " << s.z << " m\n";
    }
    for (const auto& m : missing_)
        out << "  MISS material " << m << '\n';
    return int(missing_.size());
}
} // namespace BootCamp
