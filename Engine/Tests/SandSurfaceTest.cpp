#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

using namespace LuxEngine;

namespace {
void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace

int main() {
    try {
        BeachSwell surf;
        Check(!surf.Sample(0, 0, 0) && !surf.Configure({0, .5, .15}) &&
                  surf.Configure({3.6, .64, .17}),
              "swell setup");
        const auto breaker = surf.Sample(.6, 2.3, .75);
        Check(breaker && !surf.Configure({NAN, .5, .17}) && !surf.Sample(0, NAN, .1) &&
                  surf.Sample(.6, 2.3, .75) == breaker,
              "swell validation preserves prior settings");
        double foamPeak = 0, crest = -10, trough = 10;
        for (int t = 0; t < 360; ++t) {
            const auto near = surf.Sample(.6, 2.3, t / 60.);
            const auto deep = surf.Sample(.6, 24., t / 60.);
            Check(near && deep && near->speed < deep->speed && near->foam >= 0 && near->foam <= 1 &&
                      deep->foam < .05,
                  "shoaling and bounded foam");
            crest = std::max(crest, near->height);
            trough = std::min(trough, near->height);
            foamPeak = std::max(foamPeak, near->foam);
        }
        Check(crest - trough > .29 && foamPeak > .65, "visible breaking crest");
        const std::array along{-.4, 0., 1.3, 3.5};
        const std::array offshore{-1., .15, 2.7, 20.};
        std::array<BeachWave, 16> patch{};
        Check(surf.SampleGrid(along, offshore, 3.6, patch), "swell grid");
        for (size_t j = 0; j < offshore.size(); ++j)
            for (size_t i = 0; i < along.size(); ++i)
                Check(surf.Sample(along[i], offshore[j], 3.6) == patch[j * along.size() + i],
                      "CPU query and rendered wave grid agree");
        const auto savedPatch = patch;
        auto badAxis = offshore;
        badAxis.back() = NAN;
        Check(!surf.SampleGrid(along, badAxis, 3.6, patch) && patch == savedPatch &&
                  !surf.SampleGrid(along, offshore, 3.6, std::span(patch).first(15)) &&
                  patch == savedPatch,
              "bad wave grid must preserve output");
        for (int i = 0; i < 120; ++i) {
            bool aboveWater = false;
            for (int j = 0; j < 100; ++j) {
                const double inland = j * .015;
                const auto wave = surf.Sample(.6, -inland, i / 30.);
                const bool covered = wave && wave->height > inland * .112;
                Check(!covered || !aboveWater, "a wave cannot restart beyond the dry shore");
                aboveWater |= !covered;
            }
        }
        std::cout << "wave_range=" << crest - trough << " foam_peak=" << foamPeak << '\n';
        ShoreFilm film;
        Check(film.Advance(.1, .15, .1, .8) && film.retainedDepth > .07 && film.wetness == 1 &&
                  film.foam == .8,
              "a crest fills a fresh depression");
        const auto savedFilm = film;
        Check(!film.Advance(0, .1, .05, 0) && !film.Advance(.1, NAN, .05, 0) &&
                  !film.Advance(.1, .1, -.1, 0) && !film.Advance(.1, .1, .1, 2) &&
                  film.foam == savedFilm.foam && film.retainedDepth == savedFilm.retainedDepth &&
                  film.wetness == savedFilm.wetness &&
                  film.previousDepth == savedFilm.previousDepth,
              "invalid swash must not advance history");
        Check(film.Advance(.1, -.15, .1, 0) && film.retainedDepth > .05 && film.foam < .8 &&
                  film.wetness > .98,
              "water drains while the bed stays wet");
        Check(film.Advance(.1, -.2, 0, 0) && film.retainedDepth == 0,
              "levelled sand does not hold a floating pool");
        ShoreFilm swash;
        Check(swash.Advance(.1, .002, 0, 1) && swash.Advance(.1, .022, 0, 1) && swash.foam > .8,
              "advancing water entrains air");
        const double incoming = swash.foam;
        Check(swash.Advance(.1, .016, 0, 1) && swash.foam < incoming && swash.foam > .5,
              "receding water must not regenerate a solid foam band");
        for (int i = 0; i < 60; ++i)
            Check(swash.Advance(.1, .016, 0, 1), "stable film");
        Check(swash.foam < .002 && swash.wetness > .9, "still pools clear while wet");
        ShoreFilmGrid grid;
        std::array<ShoreContact, 15> contacts{};
        Check(!grid.Advance(.1, contacts) && !grid.Configure(0, 5, .1) &&
                  !grid.Configure(3, 5, 0) && grid.Configure(3, 5, .1),
              "film grid setup");
        contacts[4] = {.035, .05, 1};
        Check(grid.Advance(.1, contacts) && grid.Cells()[4].foam > .99, "fresh wave front");
        contacts[4] = {-.005, .05, 0};
        contacts[7] = {.035, 0, 0, {0, 1}};
        auto invalidContacts = contacts;
        invalidContacts.back().velocity.x = NAN;
        const auto previous = grid.Cells()[4];
        Check(!grid.Advance(.1, invalidContacts) &&
                  !grid.Advance(.1, std::span(contacts).first(14)) &&
                  !grid.Advance(-.1, contacts) && !grid.Configure(3, 5, NAN) &&
                  grid.Cells()[4].foam == previous.foam &&
                  grid.Cells()[4].previousDepth == previous.previousDepth &&
                  grid.Cells()[4].wetness == previous.wetness &&
                  grid.Cells()[4].retainedDepth == previous.retainedDepth,
              "rejected film step leaves history intact");
        Check(grid.Advance(.1, contacts) && grid.Cells()[7].foam > .8 &&
                  grid.Cells()[7].retainedDepth == 0 && grid.Cells()[4].retainedDepth > .03 &&
                  grid.Cells()[4].wetness > .95,
              "foam travels but trapped water stays in the pit");
        contacts[7].velocity = {200, 0};
        Check(grid.Advance(.1, contacts) && grid.Cells()[7].foam == 0,
              "no foam enters through the edge of the grid");
        grid.Reset();
        Check(grid.Cells().size() == 15 && grid.Cells()[4].wetness == 0 &&
                  grid.Cells()[4].previousDepth == 0,
              "replay resets wetness and air history");
        contacts.fill({});
        contacts[4] = {.34, 0, 0, {}, 1};
        Check(grid.Advance(.05, contacts) && grid.Cells()[4].foamThickness > .01 &&
                  grid.Cells()[4].foamAge == 0,
              "breaking crests build a fresh foam layer");
        const auto crestFilm = grid.Cells()[4];
        contacts[7] = {.34, 0, 0, {0, 2}};
        contacts[4].breaking = 0;
        Check(grid.Advance(.05, contacts) && grid.Cells()[7].foamThickness > 0 &&
                  grid.Cells()[7].foamThickness < crestFilm.foamThickness &&
                  std::abs(grid.Cells()[7].foamAge - .05) < 1.e-9,
              "transport carries foam thickness and aging");
        const auto stored = grid.Cells()[7];
        contacts.back().breaking = NAN;
        Check(!grid.Advance(.05, contacts) && grid.Cells()[7].foamAge == stored.foamAge &&
                  grid.Cells()[7].foamThickness == stored.foamThickness,
              "invalid breaker must not advance the foam layer");
        contacts.fill({});
        Check(grid.Advance(.05, contacts) && grid.Cells()[7].foamThickness == 0,
              "dry sand cannot lift a foam sheet");
        SandBed bed;
        Check(!bed.Press(0, 0, .25, .1) && bed.Configure(121, 101, .025),
              "sand bed requires a grid");
        Check(bed.Press(0, 0, .25, .10) && bed.Height(0, 0) < -.095 && bed.Height(.325, 0) > 0,
              "the displaced sand forms a raised rim");
        const auto volume = [&] {
            double sum = 0;
            for (int j = -50; j <= 50; ++j)
                for (int i = -60; i <= 60; ++i)
                    sum += bed.Height(i * .025, j * .025);
            return sum;
        };
        const double depression = bed.Height(0, 0);
        Check(!bed.Configure(0, 9, .1) && !bed.Press(NAN, 0, .1, .05) &&
                  !bed.Press(20, 0, .25, .1) && !bed.Press(0, 0, .25, .5) &&
                  bed.Height(0, 0) == depression && std::abs(volume()) < .001,
              "invalid edits preserve the previous bed");
        for (int i = 1; i <= 40; ++i)
            Check(bed.Press(i * .025, 0, .25, .1), "continuous drag across the beach");
        Check(bed.Height(.5, 0) < -.09 && std::abs(volume()) < .001,
              "a continuous furrow conserves sediment");
        Check(bed.Wash(0, 1, .6) && bed.Height(.5, 0) > -.09 && std::abs(volume()) < .001,
              "swash levels the wet bed without losing sand");
        bed.Reset();
        Check(bed.Height(.5, 0) == 0 && bed.Press(.5, 0, .25, .1), "reset permits another contact");
        SandSurface tile;
        SandGrainSettings settings{256, 40, .00036, .35, 71};
        Check(BuildSandSurface(settings, tile), "valid sand tile rejected");
        Check(std::abs(tile.widthMetres - .0144) < 1.e-9 && tile.normal.size() == 256 * 256 * 4 &&
                  tile.roughness.size() == tile.normal.size() &&
                  tile.color.size() == tile.normal.size(),
              "grain scale and channels");
        size_t flecks = 0, pale = 0;
        for (size_t i = 0; i < tile.normal.size(); i += 4) {
            const auto n = [&](int c) { return tile.normal[i + c] / 127.5 - 1.; };
            Check(std::abs(n(0) * n(0) + n(1) * n(1) + n(2) * n(2) - 1.) < .02 && n(2) > 0,
                  "normal length");
            Check(tile.normal[i + 3] == 255 && tile.roughness[i] >= 40,
                  "base level roughness and coverage");
            flecks += tile.color[i] < 135;
            pale += tile.color[i] > 210;
        }
        Check(flecks > 300 && pale > 300, "light and dark particles");
        double lattice = 0;
        for (size_t axis : {size_t(1), size_t(256)}) {
            double cosine = 0., sine = 0., sum = 0.;
            for (size_t i = 0; i < tile.color.size() / 4; ++i) {
                const double phase = (2. * std::numbers::pi * settings.grainsPerSide / 256.) *
                                     double((i / axis) % 256);
                const auto intensity = tile.color[4 * i];
                cosine += intensity * std::cos(phase);
                sine += intensity * std::sin(phase);
                sum += intensity;
            }
            lattice = std::max(lattice, std::hypot(cosine, sine) / sum);
        }
        std::cout << "grain_lattice=" << lattice << '\n';
        Check(lattice < .009, "periodic grain grid visible at nominal grain frequency");
        std::vector<TextureMipLevel> levels;
        Check(BuildTextureMipChain(256, 256, tile.normal, TextureColorSpace::Linear, true, levels,
                                   0, TextureMipSemantic::NormalVariance) &&
                  levels.back().width == 1 && levels.back().pixels[3] < 254 &&
                  levels.back().pixels[3] > 185 &&
                  std::abs(int(levels.back().pixels[0]) - 128) <= 3 &&
                  std::abs(int(levels.back().pixels[1]) - 128) <= 3,
              "distant mips retain variance without a directional bias");
        const auto saved = tile;
        for (int i = 0; i < 6; ++i) {
            auto bad = settings;
            if (i == 0)
                bad.resolution = 16384;
            if (i == 1)
                bad.grainsPerSide = 0;
            if (i == 2)
                bad.diameterMetres = std::numeric_limits<double>::infinity();
            if (i == 3)
                bad.variation = -1;
            if (i == 4)
                bad.grainsPerSide = 128;
            if (i == 5)
                bad.resolution = 257;
            Check(!BuildSandSurface(bad, tile) && tile == saved,
                  "invalid settings changed existing output");
        }
        ++settings.seed;
        Check(BuildSandSurface(settings, tile) && tile != saved, "seed variation");
        --settings.seed;
        Check(BuildSandSurface(settings, tile) && tile == saved, "deterministic retry");
        std::cout << "sand grains, mip variance, validation and recovery verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
