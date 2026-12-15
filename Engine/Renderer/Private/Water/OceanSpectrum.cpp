#include "../Forge/Shaders/LuxCoastalBreaker.h"
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>
#include <random>
#include <vector>

namespace LuxEngine {
namespace {

using Complex = std::complex<double>;
constexpr Complex I{0, 1};
constexpr double Pi = std::numbers::pi;
constexpr double Tau = 2 * Pi;
constexpr double Gravity = 9.81;

struct WaveMode {
    Complex seed;
    Vec2 choppyDirection;
    uint32 frequency = 0;
};

// A complex inverse transform can yield two real fields. Each input field has
// Hermitian symmetry, so the complex result's real and imaginary parts separate them.
using WaveFields = std::array<Complex, 3>;

struct DisplacementSlope {
    Vec3 x, z;
};

bool InRange(double value, double min, double max) {
    return value >= min && value <= max;
}

bool ValidCoastalBreakerInput(Vec2 xz, double time, float height) {
    return std::isfinite(xz.x) && std::isfinite(xz.y) && std::isfinite(time) &&
           InRange(height, 0, 4.0);
}

bool Finite(Vec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

double Wrap(double value, double period) {
    double result = std::fmod(value, period);
    return result < 0 ? result + period : result;
}

Vec3 UpwardNormal(const Vec3& direction) {
    const double length = std::hypot(direction.x, direction.y, direction.z);
    if (length <= 1e-10)
        return {0, 1, 0};
    return direction * (direction.y < 0 ? -1 / length : 1 / length);
}

bool Valid(const OceanSpectrumSettings& s) {
    const int32 half = static_cast<int32>(std::min(s.resolution, 256u) / 2);
    const bool validSwells = std::ranges::all_of(s.swells, [half](const OceanSwell& wave) {
        return InRange(wave.amplitude, 0, 8) && std::isfinite(wave.phase) &&
               (wave.amplitude == 0 ||
                ((wave.modeX || wave.modeZ) && wave.modeX > -half && wave.modeX < half &&
                 wave.modeZ > -half && wave.modeZ < half));
    });
    return s.resolution >= 8 && s.resolution <= 256 && std::has_single_bit(s.resolution) &&
           InRange(s.patchLength, 1, 10000) && InRange(s.windSpeed, 0, 80) &&
           InRange(s.spectrumAmplitude, 0, .04) && InRange(s.choppiness, 0, 4) &&
           InRange(s.foamThreshold, 0, 1) && InRange(s.foamSoftness, .001, 1) &&
           InRange(s.foamHalfLifeSeconds, 0, 60) &&
           InRange(std::hypot(s.windDirection.x, s.windDirection.y), 1e-6, 1e6) && validSwells;
}

} // namespace

struct OceanSpectrum::State {
    static constexpr uint32 ColumnBatch = 8;

    explicit State(const OceanSpectrumSettings& config)
        : settings(config), n(settings.resolution), mask(n - 1), spacing(settings.patchLength / n),
          modes(n * n), angularFrequencies(n * n / 2 + 1), phases(angularFrequencies.size()),
          roots(n), bitReverse(n), fields(n * n), columns(n * ColumnBatch), surface(n * n) {
        for (uint32 i = 0; i < n; ++i) {
            roots[i] = std::polar(1.0, Tau * i / n);
            for (uint32 bit = 1, value = i; bit < n; bit <<= 1, value >>= 1)
                bitReverse[i] = (bitReverse[i] << 1) | (value & 1);
        }

        const bool windActive = settings.windSpeed > 0 && settings.spectrumAmplitude > 0;
        active = windActive || std::ranges::any_of(settings.swells, [](const OceanSwell& wave) {
                     return wave.amplitude > 0;
                 });
        if (!active)
            return;
        const double step = Tau / settings.patchLength;
        const Vec2 wind = settings.windDirection *
                          (1 / std::hypot(settings.windDirection.x, settings.windDirection.y));
        const double windLength = settings.windSpeed * settings.windSpeed / Gravity;
        const double damping = .1 * spacing;
        std::mt19937 random(settings.seed);
        const auto uniform = [&]() { return (random() + .5) / 4294967296.0; };
        const auto waveNumber = [this](uint32 i) {
            return i <= n / 2 ? static_cast<int>(i) : static_cast<int>(i) - static_cast<int>(n);
        };
        for (uint32 z = 0; z < n; ++z) {
            const int iz = waveNumber(z);
            for (uint32 x = 0; x < n; ++x) {
                const int ix = waveNumber(x);
                const auto radiusSquared = static_cast<uint32>(ix * ix + iz * iz);
                if (!radiusSquared)
                    continue;
                const double magnitude = step * std::sqrt(radiusSquared);
                angularFrequencies[radiusSquared] = std::sqrt(Gravity * magnitude);
                const Vec2 direction{step * ix / magnitude, step * iz / magnitude};
                auto& mode = modes[Index(x, z)];
                if (windActive) {
                    const auto alongWind = direction.x * wind.x + direction.y * wind.y;
                    const double largeWave = magnitude * windLength;
                    const double smallWave = magnitude * damping;
                    const double spectrum =
                        settings.spectrumAmplitude * alongWind * alongWind *
                        std::exp(-1 / (largeWave * largeWave) - smallWave * smallWave) /
                        std::pow(magnitude, 4) * (alongWind < 0 ? .07 : 1);
                    const double radius = std::sqrt(-std::log(uniform()) * spectrum) * step;
                    mode.seed = std::polar(radius, Tau * uniform());
                }
                mode.frequency = radiusSquared;
                // The Nyquist coordinate mirrors onto itself. A derivative multiplier on
                // that axis would break Hermitian symmetry and leak into the packed field.
                mode.choppyDirection = {x == n / 2 ? 0 : direction.x * settings.choppiness,
                                        z == n / 2 ? 0 : direction.y * settings.choppiness};
            }
        }
        for (const auto& wave : settings.swells)
            if (wave.amplitude > 0)
                modes[Index(static_cast<uint32>(wave.modeX), static_cast<uint32>(wave.modeZ))]
                    .seed += std::polar(.5 * wave.amplitude, wave.phase);
    }

    size_t Index(uint32 x, uint32 z) const {
        return static_cast<size_t>(z & mask) * n + (x & mask);
    }

    void TransformBitReversed(std::span<WaveFields> line) const {
        for (uint32 length = 4; length <= n; length *= 4) {
            const uint32 quarter = length / 4, stride = n / length;
            for (uint32 group = 0; group < n; group += length)
                for (uint32 i = 0; i < quarter; ++i) {
                    auto& a = line[group + i];
                    auto& b = line[group + i + quarter];
                    auto& c = line[group + i + 2 * quarter];
                    auto& d = line[group + i + 3 * quarter];
                    const Complex firstRoot = roots[2 * i * stride];
                    const Complex evenRoot = roots[i * stride],
                                  oddRoot = roots[(i + quarter) * stride];
                    for (size_t field = 0; field < a.size(); ++field) {
                        const Complex bRotated = b[field] * firstRoot;
                        const Complex dRotated = d[field] * firstRoot;
                        const Complex leftSum = a[field] + bRotated;
                        const Complex leftDifference = a[field] - bRotated;
                        const Complex rightSum = (c[field] + dRotated) * evenRoot;
                        const Complex rightDifference = (c[field] - dRotated) * oddRoot;
                        a[field] = leftSum + rightSum;
                        b[field] = leftDifference + rightDifference;
                        c[field] = leftSum - rightSum;
                        d[field] = leftDifference - rightDifference;
                    }
                }
        }
        if (std::countr_zero(n) % 2 == 0)
            return;
        const uint32 half = n / 2;
        for (uint32 i = 0; i < half; ++i) {
            auto& a = line[i];
            auto& b = line[i + half];
            const Complex root = roots[i];
            for (size_t field = 0; field < a.size(); ++field) {
                const Complex rotated = b[field] * root;
                b[field] = a[field] - rotated;
                a[field] += rotated;
            }
        }
    }

    void Evolve(double time, double retention = 0) {
        if (!active)
            return;
        for (size_t i = 0; i < angularFrequencies.size(); ++i) {
            const double frequency = angularFrequencies[i];
            if (frequency == 0)
                continue;
            const double period = Tau / frequency;
            phases[i] = std::polar(1.0, std::remainder(time, period) * frequency);
        }
        for (uint32 z = 0; z < n; ++z)
            for (uint32 x = 0; x < n; ++x) {
                const size_t index = Index(x, z);
                const auto& mode = modes[index];
                const auto phase = phases[mode.frequency];
                const auto forward = mode.seed * phase;
                const auto backward = std::conj(modes[Index(n - x, n - z)].seed * phase);
                const auto height = forward + backward;
                const auto heightRate =
                    I * angularFrequencies[mode.frequency] * (forward - backward);
                const auto displacementX = I * mode.choppyDirection.x * height;
                const auto displacementZ = I * mode.choppyDirection.y * height;
                const auto velocityX = I * mode.choppyDirection.x * heightRate;
                const auto velocityZ = I * mode.choppyDirection.y * heightRate;
                // Coefficients carry the frequency-domain sample area, so the inverse
                // sum is unnormalized and amplitude does not shrink with grid size.
                fields[Index(bitReverse[x], z)] = {height + I * displacementX,
                                                   displacementZ + I * heightRate,
                                                   velocityX + I * velocityZ};
            }
        for (uint32 z = 0; z < n; ++z)
            TransformBitReversed(std::span(fields).subspan(Index(0, z), n));
        for (uint32 start = 0; start < n; start += ColumnBatch) {
            for (uint32 z = 0; z < n; ++z) {
                const auto* row = fields.data() + Index(start, z);
                auto* destination = columns.data() + bitReverse[z];
                for (uint32 x = 0; x < ColumnBatch; ++x)
                    destination[x * n] = row[x];
            }
            for (uint32 x = 0; x < ColumnBatch; ++x)
                TransformBitReversed(std::span(columns).subspan(x * n, n));
            for (uint32 z = 0; z < n; ++z) {
                const auto* source = columns.data() + z;
                auto* row = surface.data() + Index(start, z);
                for (uint32 x = 0; x < ColumnBatch; ++x) {
                    const auto& value = source[x * n];
                    row[x].displacement = {value[0].imag(), value[0].real(), value[1].real()};
                    row[x].velocity = {value[2].real(), value[1].imag(), value[2].imag()};
                }
            }
        }
        for (uint32 z = 0; z < n; ++z)
            for (uint32 x = 0; x < n; ++x) {
                const Vec3 dx = (surface[Index(x + 1, z)].displacement -
                                 surface[Index(x - 1, z)].displacement) *
                                (.5 / spacing);
                const Vec3 dz = (surface[Index(x, z + 1)].displacement -
                                 surface[Index(x, z - 1)].displacement) *
                                (.5 / spacing);
                auto& sample = surface[Index(x, z)];
                sample.jacobian = (1 + dx.x) * (1 + dz.z) - dz.x * dx.z;
                const double generated = std::clamp(
                    (settings.foamThreshold - sample.jacobian) / settings.foamSoftness, 0.0, 1.0);
                sample.foam = std::max(generated, sample.foam * retention);
                sample.normal = UpwardNormal((dz + Vec3{0, 0, 1}).Cross(dx + Vec3{1, 0, 0}));
            }
    }

    OceanSample At(Vec2 point, DisplacementSlope* slope = nullptr) const {
        const double x = Wrap(point.x, settings.patchLength) / spacing;
        const double z = Wrap(point.y, settings.patchLength) / spacing;
        const auto ix = static_cast<uint32>(x), iz = static_cast<uint32>(z);
        const double u = x - ix, v = z - iz;
        const auto& a = surface[Index(ix, iz)];
        const auto& b = surface[Index(ix + 1, iz)];
        const auto& c = surface[Index(ix, iz + 1)];
        const auto& d = surface[Index(ix + 1, iz + 1)];
        if (slope) {
            slope->x = ((b.displacement - a.displacement) * (1 - v) +
                        (d.displacement - c.displacement) * v) *
                       (1 / spacing);
            slope->z = ((c.displacement - a.displacement) * (1 - u) +
                        (d.displacement - b.displacement) * u) *
                       (1 / spacing);
        }
        const auto mix = [&](auto channel) {
            return (a.*channel * (1 - u) + b.*channel * u) * (1 - v) +
                   (c.*channel * (1 - u) + d.*channel * u) * v;
        };
        return {mix(&OceanSample::displacement), UpwardNormal(mix(&OceanSample::normal)),
                mix(&OceanSample::velocity), mix(&OceanSample::jacobian), mix(&OceanSample::foam)};
    }

    OceanSpectrumSettings settings;
    bool active = false;
    std::optional<double> lastUpdate;
    uint32 n, mask;
    double spacing;
    std::vector<WaveMode> modes;
    std::vector<double> angularFrequencies;
    std::vector<Complex> phases, roots;
    std::vector<uint32> bitReverse;
    std::vector<WaveFields> fields, columns;
    std::vector<OceanSample> surface;
};

OceanSpectrum::OceanSpectrum() = default;

namespace {
template <class Evaluate>
OceanSample BreakerDifferentials(Vec2 xz, double time, const Evaluate& evaluate) {
    constexpr double delta = .025;
    const auto wave = evaluate(xz.x, xz.y, time);
    const auto x = evaluate(xz.x + delta, xz.y, time);
    const auto z = evaluate(xz.x, xz.y + delta, time);
    const auto future = evaluate(xz.x, xz.y, time + delta);
    const Vec3 across{delta + x.horizontal - wave.horizontal, x.height - wave.height, 0};
    const Vec3 along{z.horizontal - wave.horizontal, z.height - wave.height, delta};
    return {
        {wave.horizontal, wave.height, 0},
        UpwardNormal(along.Cross(across)),
        {(future.horizontal - wave.horizontal) / delta, (future.height - wave.height) / delta, 0},
        1,
        wave.foam};
}

template <auto Evaluate> OceanSample SampleBreaker(Vec2 xz, double time, float height) {
    if (!ValidCoastalBreakerInput(xz, time, height))
        return {};
    const auto evaluate = [&](double x, double z, double at) {
        return Evaluate(static_cast<float>(x), static_cast<float>(z),
                        static_cast<float>(std::remainder(at, 256.)), height, false);
    };
    return BreakerDifferentials(xz, time, evaluate);
}

template <auto Evaluate> double SampleBreakerHorizontal(Vec2 xz, double time, float height) {
    if (!ValidCoastalBreakerInput(xz, time, height))
        return 0;
    return Evaluate(static_cast<float>(xz.x), static_cast<float>(xz.y),
                    static_cast<float>(std::remainder(time, 256.)), height, true)
        .horizontal;
}
} // namespace

OceanSample SampleCoastalBreaker(Vec2 xz, double time, float height) {
    return SampleBreaker<CoastalBreakerDetail::EvaluateCoastalBreakerSample>(xz, time, height);
}

double SampleCoastalBreakerHorizontal(Vec2 xz, double time, float height) {
    return SampleBreakerHorizontal<CoastalBreakerDetail::EvaluateCoastalBreakerSample>(xz, time,
                                                                                       height);
}

OceanSample SampleCoastalSpillingBreaker(Vec2 xz, double time, float height) {
    return SampleBreaker<CoastalBreakerDetail::EvaluateCoastalSpillingBreakerSample>(xz, time,
                                                                                     height);
}

double SampleCoastalSpillingBreakerHorizontal(Vec2 xz, double time, float height) {
    return SampleBreakerHorizontal<CoastalBreakerDetail::EvaluateCoastalSpillingBreakerSample>(
        xz, time, height);
}

std::optional<double> CoastalSpillingCrestX(double z, double time, float height) {
    if (!ValidCoastalBreakerInput({0, z}, time, height) || height == 0 || std::abs(z) >= 31)
        return std::nullopt;
    const auto profile = CoastalBreakerDetail::SpillingProfileAt(
        static_cast<float>(z), static_cast<float>(std::remainder(time, 256.)));
    const auto crest = CoastalBreakerDetail::EvaluateCoastalSpillingProfile(profile.crestX, height,
                                                                            profile, false);
    if (crest.foam < .22f || crest.height < .11f)
        return std::nullopt;
    return profile.crestX;
}

bool CoastalArc::IsValid() const {
    return InRange(center.x, -1.e6, 1.e6) && InRange(center.y, -1.e6, 1.e6) &&
           InRange(halfLength, 4., 100000.) && InRange(sagitta, -halfLength, halfLength) &&
           InRange(periodSeconds, 1., 30.);
}

double CoastalArc::ShoreX(double z) const {
    const double u = (z - center.y) / halfLength;
    return center.x + sagitta * u * u;
}

float CoastalArc::WaveTime(double seconds) const {
    const double repeat = periodSeconds * 64.;
    double wrapped = std::fmod(seconds, repeat);
    if (wrapped < 0)
        wrapped += repeat;
    return static_cast<float>(wrapped * 4. / periodSeconds);
}

std::optional<OceanSample> CoastalArc::Sample(Vec2 xz, double seconds, float height) const {
    if (!IsValid() || !ValidCoastalBreakerInput(xz, seconds, height))
        return std::nullopt;
    if (std::abs(xz.y - center.y) >= halfLength || std::abs(xz.x - ShoreX(xz.y)) >= 21.)
        return OceanSample{};
    return BreakerDifferentials(xz, seconds, [&](double x, double z, double time) {
        return CoastalBreakerDetail::EvaluateArcBreaker(float(x - ShoreX(z)), float(z - center.y),
                                                        WaveTime(time), height, halfLength);
    });
}

std::optional<double> CoastalArc::CrestX(double z, double seconds, float height) const {
    if (!IsValid() || !ValidCoastalBreakerInput({0, z}, seconds, height) || height == 0 ||
        std::abs(z - center.y) >= halfLength)
        return std::nullopt;
    const auto local = float(z - center.y);
    auto p = CoastalBreakerDetail::SpillingProfileAt(local, WaveTime(seconds));
    p.alongShore = CoastalBreakerDetail::ArcAttenuation(local, halfLength);
    const auto crest =
        CoastalBreakerDetail::EvaluateCoastalSpillingProfile(p.crestX, height, p, false);
    if (crest.foam <= .08f || crest.height <= .09f)
        return std::nullopt;
    return ShoreX(z) + 4. + p.crestX;
}

std::optional<float> CoastalArc::Wetness(Vec2 xz, double seconds, float height) const {
    if (!IsValid() || !ValidCoastalBreakerInput(xz, seconds, height))
        return std::nullopt;
    if (std::abs(xz.y - center.y) >= halfLength)
        return 0.f;
    return CoastalBreakerDetail::CoastalFilm(float(std::clamp(xz.x - ShoreX(xz.y), -10., 1.)),
                                             float(xz.y - center.y), WaveTime(seconds), height,
                                             halfLength);
}

OceanSpectrum::~OceanSpectrum() = default;
OceanSpectrum::OceanSpectrum(OceanSpectrum&&) noexcept = default;
OceanSpectrum& OceanSpectrum::operator=(OceanSpectrum&&) noexcept = default;

bool OceanSpectrum::Initialize(const OceanSpectrumSettings& settings) {
    if (!Valid(settings))
        return false;
    auto candidate = std::make_unique<State>(settings);
    candidate->Evolve(0);
    state_ = std::move(candidate);
    return true;
}

bool OceanSpectrum::Update(double timeSeconds) {
    if (!state_ || !std::isfinite(timeSeconds))
        return false;
    if (state_->lastUpdate && timeSeconds == *state_->lastUpdate)
        return true;
    const double halfLife = state_->settings.foamHalfLifeSeconds;
    const double elapsed = state_->lastUpdate ? timeSeconds - *state_->lastUpdate : 0;
    const double retention = elapsed > 0 && halfLife > 0 ? std::exp2(-elapsed / halfLife) : 0.;
    state_->Evolve(timeSeconds, retention);
    state_->lastUpdate = timeSeconds;
    return true;
}

std::span<const OceanSample> OceanSpectrum::Grid() const {
    return state_ ? std::span<const OceanSample>(state_->surface) : std::span<const OceanSample>{};
}

bool OceanSpectrum::BuildGpuSeed(OceanSpectrumSettings& settings, std::vector<float>& modes,
                                 Vec3& displacementBound) const {
    if (!state_)
        return false;
    settings = state_->settings;
    modes.reserve(state_->modes.size() * 8);
    for (const auto& mode : state_->modes) {
        modes.insert(modes.end(),
                     {static_cast<float>(mode.seed.real()), static_cast<float>(mode.seed.imag()),
                      static_cast<float>(mode.choppyDirection.x),
                      static_cast<float>(mode.choppyDirection.y),
                      static_cast<float>(state_->angularFrequencies[mode.frequency]), 0, 0, 0});
        displacementBound.y += 2 * std::abs(mode.seed);
    }
    displacementBound.x = displacementBound.z = displacementBound.y * settings.choppiness;
    return true;
}

std::optional<OceanSample> OceanSpectrum::Sample(Vec2 localXZ) const {
    if (!state_ || !std::isfinite(localXZ.x) || !std::isfinite(localXZ.y))
        return std::nullopt;
    return state_->At(localXZ);
}

std::optional<OceanSample> OceanSpectrum::SampleAtSurface(Vec2 localXZ) const {
    if (!state_ || !std::isfinite(localXZ.x) || !std::isfinite(localXZ.y))
        return std::nullopt;
    const double period = state_->settings.patchLength;
    const Vec2 target{Wrap(localXZ.x, period), Wrap(localXZ.y, period)};
    Vec2 point = target;
    DisplacementSlope slope;
    auto best = state_->At(point, &slope);
    Vec2 error{best.displacement.x, best.displacement.z};
    double distance = std::hypot(error.x, error.y);
    for (int i = 0; i < 8 && distance > state_->spacing * 1e-4; ++i) {
        const double determinant = (1 + slope.x.x) * (1 + slope.z.z) - slope.x.z * slope.z.x;
        Vec2 adjustment = error;
        if (std::abs(determinant) > 1e-6)
            adjustment = Vec2{(1 + slope.z.z) * error.x - slope.z.x * error.y,
                              (1 + slope.x.x) * error.y - slope.x.z * error.x} *
                         (1 / determinant);
        const double length = std::hypot(adjustment.x, adjustment.y);
        if (length > 4 * state_->spacing)
            adjustment = adjustment * (4 * state_->spacing / length);
        bool improved = false;
        for (int backtrack = 0; backtrack < 4; ++backtrack) {
            const Vec2 next = point - adjustment;
            DisplacementSlope nextSlope;
            const auto candidate = state_->At(next, &nextSlope);
            const Vec2 nextError =
                next + Vec2{candidate.displacement.x, candidate.displacement.z} - target;
            const double nextDistance = std::hypot(nextError.x, nextError.y);
            if (nextDistance < distance) {
                point = next;
                best = candidate;
                slope = nextSlope;
                error = nextError;
                distance = nextDistance;
                improved = true;
                break;
            }
            adjustment = adjustment * .5;
        }
        if (!improved)
            break;
    }
    return best;
}

Vec3 OceanBuoyancyImpulse(const OceanSample& water, double bodyHeight, Vec3 bodyVelocity,
                          double bodyMass, double dt, const OceanBuoyancySettings& s) {
    if (!std::isfinite(water.displacement.y) || !Finite(water.velocity) ||
        !std::isfinite(bodyHeight) || !Finite(bodyVelocity) || !InRange(bodyMass, 1e-6, 1e9) ||
        !InRange(dt, 0, .25) || !InRange(s.radius, 1e-4, 50) ||
        !InRange(s.fluidDensity, 0, 100000) || !InRange(s.gravity, 0, 1000) ||
        !InRange(s.drag, 0, 1000))
        return {};
    const double depth = std::clamp(water.displacement.y - bodyHeight + s.radius, 0., 2 * s.radius);
    const double submergedVolume = Pi * depth * depth * (s.radius - depth / 3);
    const double fullVolume = 4.0 / 3.0 * Pi * s.radius * s.radius * s.radius;
    const double dragFraction = -std::expm1(-s.drag * submergedVolume / fullVolume * dt);
    const Vec3 drag = (water.velocity - bodyVelocity) * (bodyMass * dragFraction);
    const Vec3 impulse = drag + Vec3{0, s.fluidDensity * s.gravity * submergedVolume * dt, 0};
    return Finite(impulse) ? impulse : Vec3{};
}

} // namespace LuxEngine
