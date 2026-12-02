#pragma once

#include "World.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

// 정적 소품 FBX(소총·수류탄·보트·장애물·Poly Haven 모델)를 읽어 재질 표와 이어 준다.
namespace BootCamp {

class Props {
public:
    // 이름 → 파일. folder 아래 props/*.fbx, models/*.fbx
    void Load(LuxEngine::GpuDevice* gpu, const std::filesystem::path& assets); // gpu 없으면 검사만
    void Release();
    bool Has(std::string_view key) const;
    // 원점·축은 FBX 그대로(미터, 앞 +Z, 위 +Y)
    void Draw(LuxEngine::Renderer3D::Context& renderer, std::string_view key,
              const LuxEngine::Mat4& transform) const;
    void Draw(LuxEngine::Renderer3D::Context& renderer, std::string_view key,
              const LuxEngine::Mat4& transform, const LuxEngine::Material3D& override) const;
    // 같은 소품 여러 개를 한 메시로 굽는다(풀·모래주머니·타이어…)
    void Bake(LuxEngine::GpuDevice& gpu, std::string_view key,
              const std::vector<LuxEngine::Mat4>& transforms);
    void DrawBaked(LuxEngine::Renderer3D::Context& renderer) const;
    Vec3 Size(std::string_view key) const;     // 경계 상자 크기
    Vec3 Minimum(std::string_view key) const;  // 경계 상자 최소점
    // --check-assets 보고. 빠진 텍스처 수를 돌려준다
    int Report(std::ostream& out) const;

    struct Part {
        MeshData data;
        std::unique_ptr<LuxEngine::Mesh3D> mesh;
        LuxEngine::Material3D material;
        std::string materialName;
    };

private:
    struct Model {
        std::vector<Part> parts;
        Vec3 low, high;
        std::string path;
    };
    LuxEngine::Material3D MaterialFor(const std::string& name, bool& ok) const;
    std::map<std::string, Model, std::less<>> models_;
    std::vector<Part> baked_;
    std::filesystem::path assets_;
    std::vector<std::string> missing_;
};

std::string Utf8(const std::filesystem::path& path);
std::filesystem::path FromUtf8(std::string_view text);
} // namespace BootCamp
