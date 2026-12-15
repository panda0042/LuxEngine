#include "Coast.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Haeundae;

namespace {
void Require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace

int main() {
    try {
        double length = 0, width = 0;
        for (int z = -742; z <= 742; ++z) {
            if (z > -742)
                length += Distance(BeachPoint(0, z), BeachPoint(0, z - 1));
            width += Width(z);
            Require(Width(z) > 42 && Width(z) < 83, "beach depth");
            Require(std::abs(BeachPoint(0, z).y) < .001 && BeachPoint(-3, z).y > .14 &&
                        BeachPoint(3, z).y < -.14 && BeachPoint(-Width(z), z).y > 2.8,
                    "sand, sea and promenade elevations");
        }
        width /= 1485;
        Require(length > 1490 && length < 1510 && width > 58 && width < 63, "bay dimensions");
        for (int i = 0; i < int(Shot::Count); ++i) {
            const auto v = CameraAt(Shot(i));
            Require(v.eye.y > std::max(0., Bed(v.eye.x, v.eye.z)) &&
                        Distance(v.target, v.eye) > .01 && v.fov > 20 && v.fov < 80,
                    "clear preset camera");
        }
        for (int i = 0; i < 720; ++i) {
            const auto a = Tour(i / 30.);
            Require(a.eye.y > std::max(0., Bed(a.eye.x, a.eye.z)) + .7 &&
                        Distance(a.target, a.eye) > 5,
                    "tour clears ground");
        }
        for (int z = -696; z <= 696; z += 48) {
            const auto p = BeachPoint(-3, z);
            const auto shift = SandCoordinates(p, z - 48.) - SandCoordinates(p, z);
            Require(std::abs(std::remainder(shift.y, 1.)) < 1.e-7 &&
                        std::abs(std::remainder(shift.y * 56., 1.)) < 1.e-6,
                    "base and grain UV must be continuous across sand strips");
        }
        for (double z = 744; z <= 861; z += 3) {
            Require(IslandHeight(55., z) > 0., "Dongbaek shoreline must join the beach");
            Require(IslandHeight(510., z) < 0., "open sea remains outside headland");
        }
        Require(SwashPoint(-3.75, 32) == BeachPoint(-3.75, 32), "swash mesh vertex");
        Require(Distance(SwashPoint(-8.3, 122.93), BeachPoint(-8.3, 122.93)) < .004,
                "shell sits on the interpolated beach");
        bool rejected = false;
        try {
            SwashPoint(-10., 33.);
        } catch (const std::out_of_range&) {
            rejected = true;
        }
        Require(rejected, "no extrapolation past detailed sand");
        Tide tide;
        Require(!tide.Advance(.016), "uninitialized physics");
        tide.Initialize(1.25);
        const auto before = tide.FloatAt(2);
        const auto time = tide.Time();
        Require(!tide.Advance(-.05) && !tide.Advance(std::numeric_limits<double>::infinity()) &&
                    !tide.Advance(2.) && time == tide.Time() && before == tide.FloatAt(2),
                "invalid timestep must preserve positions");
        double travel = 0, excursion = 0;
        for (int step = 0; step < 180; ++step) {
            Require(tide.Advance(1. / 60.), "buoyancy step after failure");
            const auto p = tide.FloatAt(2);
            travel = std::max(travel, std::abs(p.y - before.y));
            excursion = std::max(excursion, Distance(p, before));
        }
        Require(travel > .05 && excursion < 4 && tide.Updates() > 120 && tide.ColliderError() < .10,
                "moored floats and collision");
        std::cout << "length_m=" << length << " mean_width_m=" << width
                  << " buoy_vertical_m=" << travel << " excursion_m=" << excursion
                  << " bed_error_m=" << tide.ColliderError() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
