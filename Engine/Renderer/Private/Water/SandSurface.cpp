#include <LuxEngine/Renderer/Water/SandSurface.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace LuxEngine {
namespace {
float Random01(uint32& state) {
    state = state * 747796405u + 2891336453u;
    uint32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8) / 16777216.f;
}

uint8 Byte(float value) {
    return static_cast<uint8>(std::clamp(value * 255.f + .5f, 0.f, 255.f));
}

struct Grain {
    float r, g, b, rough;
};

Grain Mineral(uint32& state) {
    const float kind = Random01(state);
    float tone = .71f + .24f * Random01(state);
    float warmth = .14f * (Random01(state) - .47f);
    if (kind < .047f) {
        tone = .26f + .28f * Random01(state);
        warmth *= .45f;
    } else if (kind > .83f) {
        tone = .92f + .08f * Random01(state);
        warmth = -.029f;
    } else if (kind < .20f) {
        warmth += .097f;
    }
    return {tone + .48f * warmth, tone - .1f * warmth, tone - .87f * warmth,
            .34f + .32f * Random01(state)};
}
} // namespace

bool BuildSandSurface(const SandGrainSettings& settings, SandSurface& output) {
    const auto n = settings.resolution;
    if (n < 64 || n > 2048 || !std::has_single_bit(n) || settings.grainsPerSide < 4 ||
        settings.grainsPerSide > n / 4 ||
        !(settings.diameterMetres >= .00005 && settings.diameterMetres <= .01) ||
        !(settings.variation >= 0 && settings.variation <= .65))
        return false;
    const auto count = int(settings.grainsPerSide);
    auto state = settings.seed;
    SandSurface tile;
    tile.widthMetres = settings.diameterMetres * count;
    tile.color.resize(size_t(n) * n * 4);
    tile.normal.resize(tile.color.size());
    tile.roughness.resize(tile.color.size());
    const float step = float(count) / float(n);
    const auto random = [&] { return Random01(state); };
    std::vector<float> heights(size_t(n) * n, -.15f);
    std::vector<Grain> grains(heights.size());
    for (auto& grain : grains)
        grain = Mineral(state);
    const auto deposit = [&](float radius, float lift) {
        const float cx = random() * float(n), cy = random() * float(n);
        const float angle = 6.2831853f * random();
        const float cs = std::cos(angle), sn = std::sin(angle);
        const float ratio = .64f + .36f * random();
        const float r = radius / step;
        const float invR = 1.f / r;
        const int bound = int(r * 1.13f + 1.f);
        const float facetX = random() * .57f - .28f;
        const float facetY = random() * .51f - .26f;
        const float cut = .61f + .35f * random();
        const float height = .14f + .36f * radius;
        const auto mineral = Mineral(state);
        for (int y = int(cy) - bound; y <= int(cy) + bound; ++y)
            for (int x = int(cx) - bound; x <= int(cx) + bound; ++x) {
                const float dx = (float(x) + .5f - cx) * invR;
                const float dy = (float(y) + .5f - cy) * invR;
                const float u = dx * cs + dy * sn;
                const float v = (dy * cs - dx * sn) / ratio;
                const float d = u * u + v * v + .08f * u * v * (u - v);
                if (d >= 1.f)
                    continue;
                const float cap = std::min(std::sqrt(1.f - d), cut + facetX * u + facetY * v);
                const float surface = lift + height * cap;
                const auto index = size_t(uint32(y) & (n - 1)) * n + (uint32(x) & (n - 1));
                if (surface > heights[index]) {
                    heights[index] = surface;
                    grains[index] = mineral;
                }
            }
    };
    for (int i = 0; i < count * count * 6; ++i) {
        const float lift = -.17f + .093f * random();
        deposit(.16f + .24f * random(), lift);
    }
    for (int i = 0; i < count * count * 2; ++i) {
        const float radius = .54f * (1.f + float(settings.variation) * (2.f * random() - 1.f));
        deposit(radius, -.094f + .17f * random());
    }
    for (int i = 0; i < count * count / 3; ++i) {
        const float lift = .02f + .064f * random();
        deposit(.10f + .19f * random(), lift);
    }
    const auto h = [&](uint32 x, uint32 y) { return heights[(y & (n - 1)) * n + (x & (n - 1))]; };
    for (uint32 y = 0; y < n; ++y)
        for (uint32 x = 0; x < n; ++x) {
            const float nx = h(x - 1, y) - h(x + 1, y);
            const float ny = h(x, y - 1) - h(x, y + 1);
            const float nz = 3.35f * step;
            const float inv = .5f / std::sqrt(nx * nx + ny * ny + nz * nz);
            const auto p = 4 * (size_t(y) * n + x);
            const auto& g = grains[p / 4];
            const float occlusion = std::clamp(.71f + .94f * h(x, y), .62f, 1.05f);
            const float light = occlusion * (.95f + .08f * random());
            tile.color[p] = Byte(g.r * light);
            tile.color[p + 1] = Byte(g.g * light);
            tile.color[p + 2] = Byte(g.b * light);
            tile.color[p + 3] = 255;
            tile.roughness[p] = tile.roughness[p + 1] = tile.roughness[p + 2] = Byte(g.rough);
            tile.roughness[p + 3] = 255;
            tile.normal[p] = Byte(.5f + nx * inv);
            tile.normal[p + 1] = Byte(.5f + ny * inv);
            tile.normal[p + 2] = Byte(.5f + nz * inv);
            tile.normal[p + 3] = 255;
        }
    output = std::move(tile);
    return true;
}

bool SandBed::Configure(uint32 columns, uint32 rows, double spacing) {
    if (columns < 5 || rows < 5 || columns > 2049 || rows > 2049 || !std::isfinite(spacing) ||
        spacing < .001 || spacing > 10)
        return false;
    std::vector<double> next(size_t(columns) * rows, 0);
    heights_.swap(next);
    columns_ = columns;
    rows_ = rows;
    spacing_ = spacing;
    return true;
}

void SandBed::Reset() {
    std::fill(heights_.begin(), heights_.end(), 0.f);
}

double SandBed::Height(double x, double z) const {
    if (heights_.empty())
        return 0;
    const double u = x / spacing_ + (columns_ - 1) * .5;
    const double v = z / spacing_ + (rows_ - 1) * .5;
    if (!(u >= 0 && v >= 0 && u <= columns_ - 1 && v <= rows_ - 1))
        return 0;
    const auto i = std::min(uint32(u), columns_ - 2);
    const auto j = std::min(uint32(v), rows_ - 2);
    const auto sample = [&](uint32 row) {
        const auto k = row * columns_ + i;
        return std::lerp(double(heights_[k]), double(heights_[k + 1]), u - i);
    };
    return std::lerp(sample(j), sample(j + 1), v - j);
}

bool SandBed::Press(double x, double z, double radius, double depth) {
    double volume = 0;
    return PressAndLift(x, z, radius, depth, 0, volume);
}

bool SandBed::PressAndLift(double x, double z, double radius, double depth, double limit,
                           double& volume) {
    if (heights_.empty() || !std::isfinite(x) || !std::isfinite(z) || !std::isfinite(limit) ||
        limit < 0 ||
        !(radius >= 2 * spacing_ && radius <= std::min(columns_, rows_) * spacing_ / 4 &&
          depth > 0 && depth <= radius))
        return false;
    const double u = x / spacing_ + (columns_ - 1) * .5;
    const double v = z / spacing_ + (rows_ - 1) * .5;
    const double r = radius / spacing_;
    if (u < 0 || v < 0 || u > columns_ - 1 || v > rows_ - 1)
        return false;
    const auto left = uint32(std::max(0., u - 2.4 * r));
    const auto top = uint32(std::max(0., v - 2.4 * r));
    const auto right = uint32(std::min(columns_ - 1., u + 2.4 * r));
    const auto bottom = uint32(std::min(rows_ - 1., v + 2.4 * r));
    double removed = 0, rim = 0, redistributed = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (uint32 j = top; j <= bottom; ++j) {
            for (uint32 i = left; i <= right; ++i) {
                const double d = std::sqrt((i - u) * (i - u) + (j - v) * (j - v)) / r;
                if (d >= 2.4)
                    continue;
                auto& h = heights_[j * columns_ + i];
                if (d < 1) {
                    const double target = -depth * (1 - d * d) * (1 - d * d);
                    if (h <= target)
                        continue;
                    if (pass == 0)
                        removed += h - target;
                    else
                        h = std::lerp(h, target, std::min(1., rim / removed));
                } else {
                    if (h < -.001)
                        continue;
                    const double edge = (d - 1.29) / .39;
                    const double weight = std::exp(-edge * edge) * std::max(0., .52 * radius - h);
                    if (pass == 0)
                        rim += weight;
                    else
                        h += weight * redistributed;
                }
            }
        }
        if (removed == 0) {
            volume = 0;
            return true;
        }
        if (rim <= 0)
            return false;
        if (pass == 0) {
            const double area = spacing_ * spacing_;
            const double moved = std::min(removed, rim);
            volume = std::min(limit, moved * area);
            redistributed = std::max(0., moved - volume / area) / rim;
        }
    }
    const auto settle = [&](double& h, double& other) {
        const double difference = double(h) - other;
        const double slip = std::max(0., std::abs(difference) - spacing_ * .92);
        const double transfer = std::copysign(.41 * slip, difference);
        h -= transfer;
        other += transfer;
    };
    for (int step = 0; step < 3; ++step)
        for (uint32 j = top; j < bottom; ++j)
            for (uint32 i = left; i < right; ++i) {
                const auto k = j * columns_ + i;
                settle(heights_[k], heights_[k + 1]);
                settle(heights_[k], heights_[k + columns_]);
            }
    return true;
}

bool SandBed::Deposit(double x, double z, double volume) {
    if (heights_.empty() || !std::isfinite(x) || !std::isfinite(z) ||
        !(volume >= 0 && volume <= spacing_ * spacing_ * 10))
        return false;
    const double u = std::clamp(x / spacing_ + (columns_ - 1) * .5, 0., columns_ - 1.);
    const double v = std::clamp(z / spacing_ + (rows_ - 1) * .5, 0., rows_ - 1.);
    const auto i = std::min(uint32(u), columns_ - 2), j = std::min(uint32(v), rows_ - 2);
    const double dx = u - i, dz = v - j, h = volume / (spacing_ * spacing_);
    const auto k = j * columns_ + i;
    heights_[k] += h * (1 - dx) * (1 - dz);
    heights_[k + 1] += h * dx * (1 - dz);
    heights_[k + columns_] += h * (1 - dx) * dz;
    heights_[k + columns_ + 1] += h * dx * dz;
    return true;
}

bool SandBed::Wash(double centerZ, double radius, double fraction) {
    if (heights_.empty() || !std::isfinite(centerZ) || !std::isfinite(radius) || radius <= 0 ||
        !(fraction >= 0 && fraction <= 1))
        return false;
    double displaced = 0, sum = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (uint32 j = 0; j < rows_; ++j) {
            const double z = (j - (rows_ - 1) * .5) * spacing_;
            const double wet = std::max(0., 1 - std::abs(z - centerZ) / radius);
            if (wet == 0)
                continue;
            for (uint32 i = 0; i < columns_; ++i) {
                auto& h = heights_[j * columns_ + i];
                if (pass == 0) {
                    displaced += wet * h;
                    sum += wet;
                } else
                    h += fraction * wet * (displaced / sum - h);
            }
        }
        if (sum == 0)
            return true;
    }
    return true;
}

namespace {
bool ValidContact(const ShoreContact& c) {
    return std::isfinite(c.waterDepth) && c.depression >= 0 && c.depression <= 10 &&
           c.turbulence >= 0 && c.turbulence <= 1 && std::isfinite(c.velocity.x) &&
           std::isfinite(c.velocity.y) && c.breaking >= 0 && c.breaking <= 1;
}

struct EntrainedAir {
    double foam, depth, ageMoment;

    static EntrainedAir From(const ShoreFilm& f) {
        return {f.foam, f.foamThickness, f.foamThickness * f.foamAge};
    }

    static EntrainedAir Mix(EntrainedAir a, EntrainedAir b, double t) {
        return {std::lerp(a.foam, b.foam, t), std::lerp(a.depth, b.depth, t),
                std::lerp(a.ageMoment, b.ageMoment, t)};
    }
};

struct FilmStep {
    explicit FilmStep(double dt)
        : drying(std::exp(-dt / 11.)), drainage(std::exp(-dt / 3.7)), decay(std::exp(-dt / .69)),
          riseScale(std::max(1.e-15, .12 * dt)), seconds(dt), collapse(std::exp(-dt / .51)) {}

    ShoreFilm Apply(const ShoreFilm& old, EntrainedAir transported, const ShoreContact& c) const {
        const double flooded = std::clamp(c.waterDepth / .012, 0., 1.);
        const double wet = std::max(flooded, old.wetness * drying);
        const double pool =
            std::min(c.depression * .72, std::max(old.retainedDepth * drainage, c.waterDepth));
        const double rise = std::clamp((c.waterDepth - old.previousDepth) / riseScale, 0., 1.);
        const double entrained =
            flooded * std::max(c.breaking, c.turbulence * rise * rise * (3 - 2 * rise));
        const double retained = transported.depth * collapse;
        const double added = std::max(0., entrained * (.009 + .027 * c.breaking) - retained);
        const double depth = std::min(retained + added, .62 * std::max(pool, c.waterDepth));
        const double age =
            depth > .00001
                ? (transported.ageMoment * collapse + retained * seconds) / (retained + added)
                : 0.;
        return {wet, pool, std::max(entrained, transported.foam * decay), c.waterDepth, depth, age};
    }

    double drying, drainage, decay, riseScale, seconds, collapse;
};
} // namespace

bool ShoreFilm::Advance(double dt, double waterDepth, double depression, double turbulence) {
    const ShoreContact c{waterDepth, depression, turbulence};
    if (!(dt > 0 && dt <= .25) || !ValidContact(c))
        return false;
    *this = FilmStep(dt).Apply(*this, EntrainedAir::From(*this), c);
    return true;
}

bool ShoreFilmGrid::Configure(uint32 columns, uint32 rows, double spacing) {
    if (columns < 2 || rows < 2 || columns > 2049 || rows > 2049 ||
        !(spacing >= .001 && spacing <= 10))
        return false;
    std::vector<ShoreFilm> current(size_t(columns) * rows), next(current.size());
    cells_.swap(current);
    next_.swap(next);
    columns_ = columns;
    rows_ = rows;
    spacing_ = spacing;
    return true;
}

bool ShoreFilmGrid::Advance(double dt, std::span<const ShoreContact> contacts) {
    if (cells_.empty() || contacts.size() != cells_.size() || !(dt > 0 && dt <= .25))
        return false;
    const FilmStep step(dt);
    const double travel = dt / spacing_;
    const auto sample = [&](double x, double z) {
        if (x < 0 || x > columns_ - 1 || z < 0 || z > rows_ - 1)
            return EntrainedAir{};
        const uint32 i = std::min(uint32(x), columns_ - 2), j = std::min(uint32(z), rows_ - 2);
        const auto row = [&](uint32 r) {
            const auto k = r * columns_ + i;
            return EntrainedAir::Mix(EntrainedAir::From(cells_[k]),
                                     EntrainedAir::From(cells_[k + 1]), x - i);
        };
        return EntrainedAir::Mix(row(j), row(j + 1), z - j);
    };
    for (uint32 j = 0; j < rows_; ++j) {
        for (uint32 i = 0; i < columns_; ++i) {
            const auto k = j * columns_ + i;
            const auto& c = contacts[k];
            if (!ValidContact(c))
                return false;
            auto foam = EntrainedAir::From(cells_[k]);
            if (c.velocity.x != 0 || c.velocity.y != 0)
                foam = sample(i - travel * c.velocity.x, j - travel * c.velocity.y);
            next_[k] = step.Apply(cells_[k], foam, c);
        }
    }
    cells_.swap(next_);
    return true;
}

std::span<const ShoreFilm> ShoreFilmGrid::Cells() const {
    return cells_;
}

void ShoreFilmGrid::Reset() {
    std::fill(cells_.begin(), cells_.end(), ShoreFilm{});
}

} // namespace LuxEngine
