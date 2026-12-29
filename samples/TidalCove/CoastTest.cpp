#include "Cove.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace Cove;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void checkRowJobs() {
    for (unsigned concurrency : {1u, 4u}) {
        RowJobs jobs(concurrency);
        for (int row : {3, 111, 226}) {
            const auto message = "행 계산 실패 " + std::to_string(row);
            bool caught = false;
            try {
                jobs.Run(3, 227, [&](int first, int end) {
                    if (first <= row && row < end)
                        throw std::runtime_error(message);
                });
            } catch (const std::runtime_error& error) {
                caught = message == error.what();
            }
            check(caught, "작업자 오류가 그대로 전달되지 않았습니다");
            std::array<int, 241> touched{};
            jobs.Run(3, 227, [&](int first, int end) {
                for (int i = first; i < end; ++i)
                    ++touched[i];
            });
            for (int i = 0; i < 241; ++i)
                check(touched[i] == int(3 <= i && i < 227), "오류 복구 후 행 누락 또는 중복");
        }
    }
}

struct Snapshot {
    std::vector<Vertex3D> water;
    double thickness;
};

Snapshot run(World& world, int ticks) {
    world.SetOcean(true);
    for (int i = 0; i < ticks; ++i) {
        world.Direct(i / 60.);
        if (i % 7 == 0)
            world.EvaluateTerrain();
    }
    world.EvaluateTerrain();
    const auto vertices = world.WaterVertices();
    check(vertices.size() == 241 * 241, "수면 격자 크기 오류");
    for (const auto& v : vertices) {
        check(std::isfinite(v.position.y) && std::abs(v.position.y) < 2, "잘못된 수위");
        check(std::abs(v.normal.Dot(v.normal) - 1.) < 1.e-9 && v.normal.y > 0,
              "수면 법선이 뒤집혔습니다");
        check(v.color.w >= 0 && v.color.w <= 1 && v.texCoords.x >= 0 && v.texCoords.x <= .045 &&
                  v.texCoords.y >= 0,
              "거품 범위 오류");
    }
    return {{vertices.begin(), vertices.end()}, world.peakFoamThickness};
}

bool same(const Snapshot& a, const Snapshot& b) {
    return a.thickness == b.thickness &&
           std::ranges::equal(a.water, b.water, [](const auto& x, const auto& y) {
               return x.position == y.position && x.normal == y.normal &&
                      x.texCoords == y.texCoords && x.color == y.color;
           });
}
} // namespace

int main() try {
    checkRowJobs();
    World world;
    try {
        world.EvaluateTerrain();
        check(false, "초기화되지 않은 수면을 허용했습니다");
    } catch (const std::runtime_error& e) {
        check(world.WaterVertices().empty() &&
                  std::string_view(e.what()).find("격자") != std::string_view::npos,
              "실패한 초기화가 격자를 변경했습니다");
    }
    world.InitSimulation();
    const auto crest = run(world, 156);
    check(crest.thickness > .005, "쇄파 거품 누락");
    check(!same(crest, run(world, 97)), "파도가 정지했습니다");
    world.SetOcean(false);
    world.Hold({-.43, .02, .63}, 1. / 60., true);
    world.Step(1. / 60.);
    world.EvaluateTerrain();
    check(same(crest, run(world, 156)), "해안 전환 후 수면이 달라졌습니다");
    size_t overturned = 0, sprayPeak = 0, sprayMin = 99999;
    world.SetOcean(true);
    for (int step = 0; step < 240; ++step) {
        world.Step(1. / 60.);
        if (step % 4)
            continue;
        world.EvaluateTerrain();
        sprayPeak = std::max(sprayPeak, world.ImpactDrops());
        sprayMin = std::min(sprayMin, world.ImpactDrops());
        for (const auto& v : world.BreakerVertices()) {
            check(std::isfinite(v.position.y) && std::abs(v.position.y) < 2 && v.texCoords.x >= 0 &&
                      v.texCoords.x <= .045 && v.color.w >= 0 && v.color.w <= 1 &&
                      std::abs(v.normal.Dot(v.normal) - 1.) < 1.e-8,
                  "쇄파 표면 범위 오류");
            if (v.normal.y < -.12 && v.position.y > .14)
                ++overturned;
        }
    }
    check(overturned > 500, "파봉이 앞으로 말리지 않았습니다");
    check(sprayPeak > sprayMin + 25, "암초 충돌에 따른 물보라 변화가 없습니다");
    world.SetOcean(false);
    world.EvaluateTerrain();
    check(world.BreakerVertices().empty() && !world.ImpactDrops(),
          "해안 시연에 쇄파 메시가 남았습니다");
    std::cout << "암초 물보라 " << sprayMin << " ~ " << sprayPeak << '\n';
    std::cout << "말린 파봉 정점 " << overturned << '\n';
    std::cout << "수면, 거품, 장면 전환 및 재현성 검사 통과\n";
    return 0;
} catch (const std::exception& error) {

    std::cerr << error.what() << '\n';
    return 1;
}
