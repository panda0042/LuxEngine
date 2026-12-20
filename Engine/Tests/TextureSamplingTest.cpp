#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace LuxEngine;

namespace {
void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void Dimensions() {
    for (const auto dimensions : {std::array<uint32, 2>{1, 1}, {1, 9}, {13, 1}, {7, 5}, {16, 8}}) {
        const auto [width, height] = dimensions;
        std::vector<uint8> pixels(static_cast<size_t>(width) * height * 4, 127);
        std::vector<TextureMipLevel> levels;
        Check(BuildTextureMipChain(width, height, pixels, TextureColorSpace::Linear, false, levels),
              "Valid texture was rejected");
        uint32 w = width, h = height;
        for (const auto& level : levels) {
            Check(level.width == w && level.height == h &&
                      level.pixels.size() == static_cast<size_t>(w) * h * 4,
                  "Mip dimensions or byte budget are wrong");
            for (const auto value : level.pixels)
                Check(value == 127, "Constant image changed during downsampling");
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        Check(levels.back().width == 1 && levels.back().height == 1,
              "Mip chain omitted the final level");
    }
}

void Colour() {
    std::vector<uint8> pixels{0, 0, 0, 255, 255, 255, 255, 255};
    std::vector<TextureMipLevel> levels;
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Srgb, false, levels),
          "sRGB texture was rejected");
    Check(levels[1].pixels[0] >= 187 && levels[1].pixels[0] <= 189,
          "sRGB mip was averaged in encoded space");
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Linear, false, levels),
          "Linear texture was rejected");
    Check(levels[1].pixels[0] == 128, "Data map did not use linear averaging");
    pixels = {255, 0, 0, 255, 0, 0, 255, 0};
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Srgb, false, levels),
          "Alpha texture was rejected");
    Check(levels[1].pixels[0] == 255 && levels[1].pixels[2] == 0 && levels[1].pixels[3] == 128,
          "Transparent texels contaminated the colour mip");
    pixels = {240, 38, 32, 0, 240, 38, 32, 0};
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Srgb, false, levels, 0,
                               TextureMipSemantic::OpaqueColor) &&
              levels.back().pixels == std::vector<uint8>({240, 38, 32, 0}),
          "Opaque mip must preserve sRGB independently of alpha");
    Check(!BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Srgb, false, levels, .5f,
                                TextureMipSemantic::OpaqueColor),
          "Opaque colour filtering and alpha coverage cannot be combined");
    pixels = {0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255};
    Check(BuildTextureMipChain(3, 1, pixels, TextureColorSpace::Linear, false, levels),
          "Odd texture was rejected");
    Check(levels[1].pixels[0] == 85, "Odd-size downsampling lost the final texel");
}

void Normals() {
    const std::array<uint8, 8> pixels{255, 128, 128, 255, 128, 255, 128, 255};
    std::vector<TextureMipLevel> levels;
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Linear, true, levels),
          "Normal map was rejected");
    const auto& normal = levels.back().pixels;
    const float x = normal[0] / 127.5f - 1.f, y = normal[1] / 127.5f - 1.f,
                z = normal[2] / 127.5f - 1.f;
    Check(std::abs(std::sqrt(x * x + y * y + z * z) - 1.f) < .015f,
          "Normal mip was not normalized");
    Check(normal[0] > 210 && normal[1] > 210, "Normal mip orientation is wrong");
    Check(BuildTextureMipChain(2, 1, pixels, TextureColorSpace::Linear, true, levels, 0,
                               TextureMipSemantic::NormalVariance) &&
              std::abs(int(levels.back().pixels[3]) - 181) <= 1,
          "mean normal length must retain subpixel variance");
    const std::array<uint8, 16> varyingLength{159, 128, 159, 32,  128, 222, 222, 64,
                                              159, 128, 159, 128, 128, 222, 222, 192};
    Check(BuildTextureMipChain(4, 1, varyingLength, TextureColorSpace::Linear, true, levels, 0,
                               TextureMipSemantic::NormalVariance),
          "normal variance mips must accept non-unit input normals");
    for (size_t level = 1; level < levels.size(); ++level)
        Check(std::abs(int(levels[level].pixels[0]) - int(levels[level].pixels[1])) <= 2 &&
                  std::abs(int(levels[level].pixels[3]) - 221) <= 2,
              "normal variance must measure directional spread independently of input length");
    const std::array<uint8, 8> roughness{0, 0, 0, 255, 255, 255, 255, 255};
    Check(BuildTextureMipChain(2, 1, roughness, TextureColorSpace::Linear, false, levels, 0,
                               TextureMipSemantic::PerceptualRoughness) &&
              std::abs(int(levels.back().pixels[0]) - 214) <= 1,
          "roughness mips must average GGX slope variance in linear space");
}

void NormalMean() {
    constexpr std::array<uint8, 4> positive{229, 128, 204, 20};
    constexpr std::array<uint8, 4> negative{26, 128, 204, 180};
    std::array<uint8, 32> pixels{};
    for (size_t i = 0; i < 8; ++i) {
        const auto& value = i % 2 == 0 ? positive : negative;
        std::copy(value.begin(), value.end(), pixels.begin() + i * 4);
    }
    const TextureSampling sampling{
        .mipmaps = true, .normalMap = true, .mipSemantic = TextureMipSemantic::NormalMean};
    std::vector<TextureMipLevel> levels;
    Check(BuildTextureMipChain(8, 1, pixels, TextureColorSpace::Linear, sampling.normalMap, levels,
                               0, sampling.mipSemantic) &&
              levels.size() == 4,
          "Variance normal mip chain was rejected");
    Check(std::equal(pixels.begin(), pixels.end(), levels.front().pixels.begin()),
          "Variance mip generation changed the original normal map");
    for (size_t i = 1; i < levels.size(); ++i) {
        const auto& mip = levels[i].pixels;
        for (size_t j = 0; j < mip.size(); j += 4)
            Check(std::abs(int(mip[j]) - 128) <= 1 && std::abs(int(mip[j + 2]) - 204) <= 1 &&
                      mip[j + 3] == 100,
                  "Filtered normals lost variance or affected the alpha channel");
    }
    Check(BuildTextureMipChain(8, 1, pixels, TextureColorSpace::Linear, true, levels) &&
              levels.back().pixels[2] == 255,
          "Legacy normal mip path no longer normalizes its direction");
}

void AlphaMaskCoverage() {
    const std::array<uint8, 16> pixels{255, 0, 0, 192, 0, 0, 255, 64, 0, 0, 255, 64, 0, 0, 255, 64};
    std::vector<TextureMipLevel> levels;
    Check(BuildTextureMipChain(4, 1, pixels, TextureColorSpace::Srgb, false, levels, .5f),
          "Alpha mask mip chain was rejected");
    Check(std::equal(pixels.begin(), pixels.end(), levels.front().pixels.begin()),
          "Mask mip generation changed the original texture");
    Check(levels.back().pixels == std::vector<uint8>({255, 0, 0, 64}),
          "Minified mask did not preserve coverage and covered texel color");
    Check(BuildTextureMipChain(4, 1, pixels, TextureColorSpace::Srgb, false, levels, .2f) &&
              levels.back().pixels[3] == 255,
          "Mask coverage ignored the material cutoff");

    // Irregular 13x7 footprints must preserve the integral even at 3x1 and 1x1.
    std::vector<uint8> thin(13 * 7 * 4, 0);
    unsigned covered = 0;
    for (unsigned y = 0; y < 7; ++y)
        for (unsigned x = 0; x < 13; ++x) {
            const bool leaf = (x + y * 2) % 5 == 0;
            thin[4 * (y * 13 + x) + 3] = leaf ? 191 : 48;
            covered += leaf;
        }
    Check(BuildTextureMipChain(13, 7, thin, TextureColorSpace::Srgb, false, levels, .5f),
          "Irregular alpha-coverage mips build");
    const double expected = double(covered) / 91.;
    for (size_t i = 1; i < levels.size(); ++i) {
        double total = 0;
        for (size_t a = 3; a < levels[i].pixels.size(); a += 4)
            total += levels[i].pixels[a] / 255.;
        Check(std::abs(total / (levels[i].width * levels[i].height) - expected) <= 1.5 / 255.,
              "A masked NPOT mip lost source coverage");
    }
}

void MipPrecision() {
    std::vector<TextureMipLevel> levels;
    std::vector<uint8> pixels(256 * 4);
    pixels[0] = 255;
    pixels[3] = 1;
    pixels[255 * 4 + 1] = 255;
    pixels[255 * 4 + 3] = 255;
    Check(BuildTextureMipChain(256, 1, pixels, TextureColorSpace::Srgb, false, levels),
          "sparse alpha chain");
    const auto& color = levels.back().pixels;
    Check(color[0] == 13 && color[1] == 255 && color[3] == 1,
          "small alpha cannot accumulate rounding bias across successive mip levels");

    const std::array<uint8, 16> normals{255, 128, 128, 255, 0,   127, 127, 255,
                                        128, 255, 128, 255, 128, 255, 128, 255};
    Check(BuildTextureMipChain(4, 1, normals, TextureColorSpace::Linear, true, levels) &&
              levels.back().pixels[1] == 255 && levels.back().pixels[2] <= 129,
          "cancelled normals must not reintroduce the fallback axis into later mips");

    for (auto width : {1u, 7u, 32u, 257u}) {
        const uint32 height = 39;
        pixels.resize(width * height * 4);
        uint32 total = 0;
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i] = static_cast<uint8>((i * 13 + i / 3) % 251);
            total += pixels[i];
        }
        const auto mean = static_cast<uint8>(std::lround(double(total) / (width * height)));
        Check(
            BuildTextureMipChain(width, height, pixels, TextureColorSpace::Linear, false, levels) &&
                levels.back().pixels[0] == mean,
            "odd and narrow mip chains preserve mean energy");
    }
}

void AtomicFailure() {
    std::vector<TextureMipLevel> levels{{1, 1, {1, 2, 3, 4}}};
    const std::array<uint8, 4> pixel{};
    Check(!BuildTextureMipChain(0, 1, pixel, TextureColorSpace::Linear, false, levels),
          "Zero dimension was accepted");
    Check(!BuildTextureMipChain(8193, 1, pixel, TextureColorSpace::Linear, false, levels),
          "Oversize dimension was accepted");
    Check(!BuildTextureMipChain(2, 1, pixel, TextureColorSpace::Linear, false, levels),
          "Truncated pixels were accepted");
    Check(!BuildTextureMipChain(1, 1, pixel, TextureColorSpace::Srgb, true, levels),
          "sRGB normal map was accepted");
    Check(levels.size() == 1 && levels[0].pixels == std::vector<uint8>({1, 2, 3, 4}),
          "Failed mip generation replaced the existing chain");
}
} // namespace

int main() {
    try {
        Dimensions();
        Colour();
        Normals();
        NormalMean();
        AlphaMaskCoverage();
        MipPrecision();
        AtomicFailure();
        std::cout << "Texture mip dimensions, colour space, normals and failure contracts passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
