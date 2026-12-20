#include "TextureMipChain.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>

namespace LuxEngine {
namespace {
float Decode(float value) {
    return value <= .04045f ? value / 12.92f : std::pow((value + .055f) / 1.055f, 2.4f);
}

const auto SrgbToLinear = [] {
    std::array<float, 256> table{};
    for (size_t index = 0; index < table.size(); ++index)
        table[index] = Decode(static_cast<float>(index) / 255.f);
    return table;
}();

float Encode(float value) {
    return value <= .0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.f / 2.4f) - .055f;
}

uint8 Byte(float value) {
    return static_cast<uint8>(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
}

using LinearTexel = std::array<float, 4>;

struct FilterRow {
    uint32 index = UINT32_MAX;
    std::vector<LinearTexel> texels;
};

struct MipFilter {
    bool srgb, normal, variance, normalMean, roughness, alphaWeighted;
    float cutoff;

    LinearTexel DecodeTexel(const uint8* pixel) const {
        float alpha = pixel[3] / 255.f;
        if (cutoff > 0)
            alpha = float(alpha >= cutoff);
        LinearTexel value{0, 0, 0, alpha};
        for (unsigned c = 0; c < 3; ++c) {
            float channel = srgb ? SrgbToLinear[pixel[c]] : pixel[c] / 255.f;
            if (normal)
                channel = channel * 2.f - 1.f;
            else if (roughness) {
                channel *= channel;
                channel *= channel;
            } else if (alphaWeighted)
                channel *= alpha;
            value[c] = channel;
        }
        if (variance || normalMean) {
            const auto scale = 1.f / Length(value);
            for (unsigned c = 0; c < 3; ++c)
                value[c] *= scale;
        }
        return value;
    }

    static float Length(const LinearTexel& v) {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    }

    void StoreTexel(const LinearTexel& value, uint8* dst) const {
        const float length = normal && !normalMean ? Length(value) : 0.f;
        for (unsigned c = 0; c < 3; ++c) {
            float channel = value[c];
            if (normalMean)
                channel = channel * .5f + .5f;
            else if (normal)
                channel = length > 1e-8f ? channel / length * .5f + .5f : (c == 2 ? 1.f : .5f);
            else if (roughness)
                channel = std::sqrt(std::sqrt(std::max(0.f, channel)));
            else {
                if (alphaWeighted)
                    channel = value[3] > 0 ? channel / value[3] : 0.f;
                if (srgb)
                    channel = Encode(channel);
            }
            dst[c] = Byte(channel);
        }
        dst[3] = Byte(variance ? length : value[3]);
    }
};

void AccumulateRow(const std::vector<LinearTexel>& source, std::vector<LinearTexel>& target,
                   float vertical) {
    const auto width = static_cast<uint32>(source.size());
    const auto next = static_cast<uint32>(target.size());
    if (width == 2 * next) {
        for (uint32 x = 0; x < next; ++x)
            for (unsigned c = 0; c < 4; ++c)
                target[x][c] += (source[2 * x][c] + source[2 * x + 1][c]) * (.5f * vertical);
        return;
    }
    if (width == 1) {
        for (unsigned c = 0; c < 4; ++c)
            target[0][c] += source[0][c] * vertical;
        return;
    }
    // An odd width 2n+1 overlaps three texels in proportions n-x, n, x+1.
    for (uint32 x = 0; x < next; ++x) {
        const float left = static_cast<float>(next - x);
        const float right = static_cast<float>(x + 1);
        for (unsigned c = 0; c < 4; ++c)
            target[x][c] += (source[2 * x][c] * left + source[2 * x + 1][c] * next +
                             source[2 * x + 2][c] * right) *
                            (vertical / width);
    }
}
} // namespace

bool Rhi::BuildTextureMipTail(uint32 width, uint32 height, std::span<const uint8> pixels,
                              TextureColorSpace colorSpace, bool normalMap,
                              std::vector<TextureMipLevel>& output, float alphaMaskCutoff,
                              TextureMipSemantic semantic) {
    const auto layout = GetTextureLayout(width, height, true);
    if (!layout.mipCount || (!pixels.empty() && pixels.size() != size_t(width) * height * 4) ||
        (colorSpace != TextureColorSpace::Linear && colorSpace != TextureColorSpace::Srgb) ||
        !ValidMipSemantic(semantic, normalMap, colorSpace, alphaMaskCutoff) ||
        !std::isfinite(alphaMaskCutoff) || alphaMaskCutoff < 0 || alphaMaskCutoff > 1)
        return false;
    try {
        std::vector<TextureMipLevel> levels;
        levels.reserve(layout.mipCount - 1);
        const bool srgb = colorSpace == TextureColorSpace::Srgb;
        const MipFilter filter{srgb,
                               normalMap,
                               semantic == TextureMipSemantic::NormalVariance,
                               semantic == TextureMipSemantic::NormalMean,
                               semantic == TextureMipSemantic::PerceptualRoughness,
                               (srgb && semantic != TextureMipSemantic::OpaqueColor) ||
                                   alphaMaskCutoff > 0,
                               alphaMaskCutoff};
        std::array<FilterRow, MaxTextureMipLevels> rows;
        for (uint32 level = 0; level < layout.mipCount; ++level) {
            const uint32 w = std::max(1u, width >> level);
            const uint32 h = std::max(1u, height >> level);
            rows[level].texels.resize(w);
            if (level)
                levels.push_back({w, h, std::vector<uint8>(size_t(w) * h * 4)});
        }

        // Keep one row per level in linear space. Quantization only affects the GPU output.
        const auto resolve = [&](auto&& self, uint32 level,
                                 uint32 y) -> const std::vector<LinearTexel>& {
            auto& row = rows[level];
            if (row.index == y)
                return row.texels;
            row.index = y;
            if (!level) {
                constexpr std::array<uint8, 4> blank{};
                for (uint32 x = 0; x < width; ++x)
                    row.texels[x] = filter.DecodeTexel(
                        pixels.empty() ? blank.data() : &pixels[(size_t(y) * width + x) * 4]);
                return row.texels;
            }
            auto& target = levels[level - 1];
            const uint32 previous = std::max(1u, height >> (level - 1));
            const uint32 top = y * previous, bottom = top + previous;
            std::fill(row.texels.begin(), row.texels.end(), LinearTexel{});
            for (uint32 sy = top / target.height; sy * target.height < bottom; ++sy) {
                const uint32 overlap =
                    std::min(bottom, (sy + 1) * target.height) - std::max(top, sy * target.height);
                AccumulateRow(self(self, level - 1, sy), row.texels, float(overlap) / previous);
            }
            for (uint32 x = 0; x < target.width; ++x)
                filter.StoreTexel(row.texels[x],
                                  &target.pixels[(size_t(y) * target.width + x) * 4]);
            return row.texels;
        };
        if (layout.mipCount > 1)
            resolve(resolve, layout.mipCount - 1, 0);
        output = std::move(levels);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool BuildTextureMipChain(uint32 width, uint32 height, std::span<const uint8> pixels,
                          TextureColorSpace colorSpace, bool normalMap,
                          std::vector<TextureMipLevel>& output, float alphaMaskCutoff,
                          TextureMipSemantic semantic) {
    std::vector<TextureMipLevel> levels;
    if (pixels.empty() || !Rhi::BuildTextureMipTail(width, height, pixels, colorSpace, normalMap,
                                                    levels, alphaMaskCutoff, semantic))
        return false;
    try {
        levels.insert(levels.begin(), {width, height, {pixels.begin(), pixels.end()}});
        if (semantic == TextureMipSemantic::NormalVariance)
            for (size_t i = 3; i < levels.front().pixels.size(); i += 4)
                levels.front().pixels[i] = 255;
        output = std::move(levels);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
} // namespace LuxEngine
