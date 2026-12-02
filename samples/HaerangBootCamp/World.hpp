#pragma once

#include "BootCampGame.hpp"

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <vector>

// 훈련소 지형·건물·배치. 모두 CPU에서 한 번 만든다.
// 좌표: +Y 위, 미터. 연병장 가운데가 원점, 바다는 +X(동쪽), 교관 단상은 -Z(북쪽).
namespace BootCamp {
using LuxEngine::Vec2;
using LuxEngine::Vec4;

struct MeshData {
    std::vector<LuxEngine::Vertex3D> vertices;
    std::vector<uint32_t> indices;

    void Append(const MeshData& other);
    void AppendTransformed(const MeshData& other, const LuxEngine::Mat4& transform);
    // a→b→c→d 반시계(앞에서 볼 때). uv는 각 꼭짓점 텍스처 좌표
    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 color, Vec2 uva = {0, 0}, Vec2 uvb = {1, 0},
              Vec2 uvc = {1, 1}, Vec2 uvd = {0, 1});
    // 축 정렬 상자. 텍스처는 월드 크기(tile m마다 한 번 반복)
    void Box(Vec3 center, Vec3 size, Vec4 color, double tile = 2);
    bool Upload(LuxEngine::GpuDevice& device, LuxEngine::Mesh3D& mesh) const;
    uint64_t Bytes() const;
};

// ---------------------------------------------------------------- 배치
namespace Layout {
constexpr Vec3 Podium{0, 0, -17};                      // 교관 단상(앞이 +Z)
constexpr Vec3 Formation{0, 0, 4};                     // 훈련병 대열 가운데
constexpr Vec3 CourseStart{-58, 0, 34};                // 유격 출발선(진행 -Z)
constexpr double LaneGap = 3.4;                        // 레인 간격
constexpr Vec3 RangeLine{44, 0, -24};                  // 사선(사격 방향 -Z)
constexpr Vec3 ThrowLine{88, -.7, -22};                // 투척호 바닥(던지는 방향 -Z)
constexpr double Shore = 146;                          // 물이 닿는 해안선 x
constexpr double BoatLane = -40;                       // IBS가 들어오는 z
constexpr Vec3 Gate{0, 0, 44};                         // 정문
constexpr double WaterLevel = 0;
} // namespace Layout

double LaneX(int lane); // 0 = 해랑이, 1..3 = 동기
Vec3 CoursePoint(double s, int lane);
double TerrainHeight(double x, double z);
Vec3 TerrainNormal(double x, double z);

// ---------------------------------------------------------------- 메시
MeshData Terrain();                  // 큰 지형: 흙(기본) + 모래(층, 정점 알파)
MeshData ParadeGround();             // 연병장 모래 마당
MeshData CourseTrack();              // 유격 코스 흙길 + 철조망 진흙(층)
MeshData Barracks(Vec3 center, double length, double depth, double height, int floors,
                  MeshData& roof, MeshData& glass, MeshData& trim);
MeshData GateFrame(MeshData& sign);  // 정문 기둥·보 + 간판 면
MeshData Flag(double time, double width, double height); // 펄럭이는 깃발(원점=깃대 위쪽)
MeshData UnitQuad();                 // XY 평면 -0.5..0.5, +Z를 본다
MeshData UnitCylinder(uint32_t segments);
MeshData Sphere(uint32_t segments);
MeshData Disc(uint32_t segments);    // XZ 평면 반지름 1
MeshData Ring(double inner, uint32_t segments);
MeshData LaneMarkers();              // 사격장 레인 번호판·사선 표시

// 흩뿌림(풀, 바위, 상자…): 위치·방향·크기
struct Scatter {
    Vec3 position;
    double yaw = 0, scale = 1;
};
std::vector<Scatter> GrassClumps();
std::vector<Scatter> Boulders();
std::vector<Scatter> Crates();
} // namespace BootCamp
