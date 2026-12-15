#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <algorithm>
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
