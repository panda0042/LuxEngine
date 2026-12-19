#include <LuxEngine/Physics/GranularSand.hpp>
#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace LuxEngine;

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

double Volume(const GranularSand& sand) {
    double sum = 0;
    for (const auto& g : sand.Grains())
        sum += g.Volume();
    return sum;
}
} // namespace

int main() {
    try {
        SandBed bed;
        Check(bed.Configure(81, 81, .01), "bed");
        const auto volume = [&] {
            double total = 0;
            for (int i = -40; i <= 40; ++i)
                for (int j = -40; j <= 40; ++j)
                    total += bed.Height(i * .01, j * .01);
            return total * .0001;
        };
        double lifted = 0.;
        Check(!bed.PressAndLift(0, 0, .1, .05, NAN, lifted) && volume() == 0,
              "invalid extraction changed the bed");
        Check(bed.PressAndLift(0, 0, .1, .05, .000001, lifted) && lifted > 0 &&
                  std::abs(volume() + lifted) < 1.e-12,
              "grains were double-counted on extraction");
        Check(!bed.Deposit(0, 0, NAN) && !bed.Deposit(NAN, 0, lifted) &&
                  std::abs(volume() + lifted) < 1.e-12,
              "invalid deposit changed the bed");
        const auto ground = [](double, double) { return SandSupport{}; };
        GranularSand sand;
        SandBurst burst{{0, .005, 0}, .09, 1.2, .76, 512};
        Check(!sand.Configure(0, 1234) && sand.Configure(512, 1234), "particle pool");
        auto bad = burst;
        bad.speed = NAN;
        Check(sand.Emit(bad, lifted) == 0 && sand.Grains().empty(), "invalid burst");
        const double launched = sand.Emit(burst, lifted);
        Check(launched > 0 && launched <= lifted && std::abs(Volume(sand) - launched) < 1.e-15,
              "incorrect launch volume");
        Check(bed.Deposit(0, 0, lifted - launched), "return unused grains");
        const auto initial = sand.Grains().size();
        const auto first = sand.Grains().front();
        Check(initial > 0 && initial < 512 && sand.Emit(burst, lifted) == 0,
              "fragment capacity was not reserved");
        Check(!sand.Configure(0, 9) && !sand.Advance(.1, {}) && !sand.Advance(-.01, ground) &&
                  !sand.Advance(.016, [](double, double) { return SandSupport{NAN}; }) &&
                  sand.Grains().front() == first && sand.Grains().size() == initial &&
                  sand.Fractures() == 0,
              "failure must not mutate active particles");
        double collected = 0;
        bool refused = false;
        for (int i = 0; i < 240; ++i) {
            Check(sand.Advance(1. / 60, ground), "step");
            for (const auto& g : sand.Grains())
                Check(g.radius > 0 && g.position.y >= g.radius - 1.e-7 && std::isfinite(g.spin),
                      "particle below support");
            if (i == 45)
                Check(sand.Fractures() > 0 && sand.Grains().size() > initial &&
                          sand.Grains().size() <= 512,
                      "clods did not fracture into grains");
            if (i >= 90)
                sand.Collect([&](const SandGrain& grain) {
                    if (!refused) {
                        refused = true;
                        return false;
                    }
                    if (!bed.Deposit(grain.position.x, grain.position.z, grain.Volume()))
                        return false;
                    collected += grain.Volume();
                    return true;
                });
            Check(std::abs(Volume(sand) + collected - launched) < 1.e-14,
                  "volume changed during fracture or collection");
        }
        Check(refused && sand.Grains().empty() && std::abs(volume()) < 1.e-12,
              "deposit retry failed to preserve mass");
        std::cout << "launch=" << initial << " fractures=" << sand.Fractures()
                  << " deposited_m3=" << collected << " error_m3=" << volume() << '\n';
        sand.Reset();
        Check(sand.Emit(burst, lifted) == launched && sand.Grains().front() == first,
              "reset did not reproduce the seeded burst");
        auto submerged = sand;
        Check(sand.Advance(.05, ground) &&
                  submerged.Advance(.05,
                                    [](double, double) { return SandSupport{0, {0, 1, 0}, .6}; }),
              "air and water steps");
        Check(submerged.Grains().front().velocity.Dot(submerged.Grains().front().velocity) <
                  sand.Grains().front().velocity.Dot(sand.Grains().front().velocity),
              "immersed grains must experience drag");
        Check(sand.Configure(8, 474), "single clod");
        SandBurst clod{{0, .015, 0}, 0, .02, .85, 8, {.04, -.25, .01}};
        const auto volumeBefore = sand.Emit(clod, .000001);
        Check(sand.Grains().size() == 1 && sand.Grains()[0].units == 8, "expected bonded clod");
        std::array<SandGrain, 8> before{};
        for (uint32 i = 0; i < 8; ++i)
            before[i] = sand.Grains()[0].Part(i);
        for (int i = 0; i < 360 && !sand.Fractures(); ++i)
            Check(sand.Advance(1. / 2400, ground), "macro step");
        Check(sand.Grains().size() == 8 && sand.Fractures() == 1 &&
                  std::abs(Volume(sand) - volumeBefore) < 1e-15,
              "one to eight fracture");
        for (uint32 i = 0; i < 8; ++i)
            Check(sand.Grains()[i].id == before[i].id &&
                      sand.Grains()[i].radius == before[i].radius,
                  "preserve grain identity and size through fracture");
        Check(sand.Advance(.03, ground), "after fracture");
        const auto gap = sand.Grains().front().position - sand.Grains().back().position;
        Check(gap.Dot(gap) > .00004, "fragments spread apart");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
