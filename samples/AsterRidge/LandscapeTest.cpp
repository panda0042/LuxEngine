#include "Landscape.hpp"
#include "AssetWait.hpp"
#include "TerrainLod.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

int main() {
    using namespace AsterRidge;
    constexpr std::array edges{LuxEngine::Vec2{-310.5564, -900}, LuxEngine::Vec2{185.0445, -800},
                               LuxEngine::Vec2{-209.95185, -400},
                               LuxEngine::Vec2{-228.72776, -350}};
    std::vector<LuxEngine::Vertex3D> grid;
    for (int z = 0; z <= 12; ++z)
        for (int x = 0; x <= 12; ++x)
            grid.push_back({{double(x), double((x % 2) + (z % 2)), double(z)}, {0, 1, 0}, {}});
    const auto tile = BuildTile(grid, 13, 0, 0, 12, 12);
    if (tile.coarse.size() >= tile.fine.size() || tile.offsets.at(5 * 13 + 5) != -2 ||
        !tile.range.Detailed({0, 0, 0}) || tile.range.Detailed({5000, 0, 0}))
        return 1;
    double area = 0;
    for (size_t i = 0; i < tile.coarse.size(); i += 3) {
        const auto a = grid.at(tile.coarse[i]).position;
        const auto b = grid.at(tile.coarse[i + 1]).position;
        const auto c = grid.at(tile.coarse[i + 2]).position;
        const auto face = (b - a).Cross(c - a);
        if (face.y <= 0)
            return 1;
        area += face.y / 2;
    }
    if (area != 144)
        return 1;
    for (size_t i = 0; i < grid.size(); ++i)
        if ((i % 13 == 0 || i % 13 == 12 || i / 13 == 0 || i / 13 == 12) &&
            (tile.offsets[i] != 0 || std::ranges::find(tile.coarse, i) == tile.coarse.end()))
            return 1;
    try {
        BuildTile(grid, 13, 0, 0, 11, 12);
        return 1;
    } catch (const std::invalid_argument&) {
    }
    using namespace std::chrono_literals;
    AssetWait wait;
    const auto firstFrame = AssetWait::Clock::now() + 70s;
    if (wait.Expired(false, firstFrame) || wait.Expired(false, firstFrame + 60s) ||
        !wait.Expired(false, firstFrame + 61s) || wait.Expired(true, firstFrame + 62s) ||
        wait.Expired(false, firstFrame + 65s)) {
        std::cerr << "asset timeout must start at first pending frame and reset on recovery\n";
        return 1;
    }
    LuxEngine::WaterSurface water;
    const std::array waves{LuxEngine::WaterWave{{1, 0}, .08, 5, 1.2, .5, .2}};
    DriftIce ice;
    const auto start = ice.Position(0);
    if (ice.Advance(water, 1. / 60) || ice.Position(0).y != start.y ||
        !water.Configure({{340, 240}, 4, 4, 0}, waves))
        return 1;
    double low = start.y, high = start.y;
    for (int i = 1; i <= 240; ++i) {
        const double time = i / 60.;
        if (!water.SetTime(time) || !ice.Advance(water, time))
            return 1;
        const auto sample = ice.Position(0);
        if (!std::isfinite(sample.y) || std::abs(sample.y - start.y) > .7 ||
            !ice.Advance(water, time) || ice.Position(0).y != sample.y)
            return 1;
        low = std::min(low, sample.y);
        high = std::max(high, sample.y);
    }
    std::cout << "Jolt drift ice range " << low << " to " << high << '\n';
    if (high - low < .05 || ice.Advance(water, 3.) || !ice.Advance(water, 4. + 1. / 60))
        return 1;
    for (int i = 0; i < 48; ++i) {
        const double x = -168 + i * .25;
        if (std::abs(SnowDepth(x + .25, 213) - SnowDepth(x, 213)) > .10) {
            std::cerr << "abrupt snow bank at " << x << '\n';
            return 1;
        }
    }
    const auto shore = FlightGround(-119.25, 195.75, true, true);
    std::cout << "winter shore floor " << shore << '\n';
    if (shore < 45.844 || shore > 45.847 || FlightGround(-133, 229, true, true) < 52.736 ||
        FlightGround(-141, 185, true, true) < 43 ||
        FlightGround(115, -118, false, false) != Observatory.y)
        return 1;
    const auto timber = ChaletMaterials(64);
    if (timber.wood.size() != 4096 || timber.grainNormal.size() != 4096 ||
        timber.glow.size() != 4096 || timber.wood == timber.grainNormal ||
        timber.wood != ChaletMaterials(64).wood ||
        timber.glow[0][0] >= timber.glow[32 * 64 + 32][0])
        return 1;
    for (const auto& pixel : timber.grainNormal)
        if (pixel[2] < 220 || pixel[3] != 255)
            return 1;
    for (auto side : {0u, 7u, 4096u}) {
        try {
            static_cast<void>(ChaletMaterials(side));
            return 1;
        } catch (const std::invalid_argument&) {
        }
    }
    const auto entrance = SnowFieldHeight(-123, 225);
    if (!std::isfinite(entrance) || entrance + 1.65 > 52.4)
        return 1;
    bool valid = true;
    for (const auto edge : edges) {
        const auto left = GroundHeight(edge.x - .001, edge.y, true);
        const auto right = GroundHeight(edge.x + .001, edge.y, true);
        const auto gap = std::abs(left - right);
        std::cout << "ridge " << edge.x << ", " << edge.y << " delta " << gap << '\n';
        valid &= std::isfinite(gap) && gap < .1;
    }
    return valid && GroundHeight(Observatory.x, Observatory.z, true) == Observatory.y ? 0 : 1;
}
