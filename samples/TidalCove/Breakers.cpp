#include "Cove.hpp"
#include <algorithm>
#include <stdexcept>

namespace Cove {
namespace {
double Ramp(double a, double b, double x) {
    const double u = std::clamp((x - a) / (b - a), 0., 1.);
    return u * u * (3. - 2. * u);
}

struct Crest {
    double z = 0;
    double energy = 0;
};

struct Lip {
    double distance, elevation, foam;
};

constexpr std::array<Lip, 16> profile{{
    {-.32, -.19, .29},
    {-.19, .002, .34},
    {-.07, .088, .40},
    {.07, .153, .49},
    {.22, .181, .58},
    {.37, .177, .65},
    {.51, .124, .76},
    {.615, .017, .87},
    {.671, -.133, .93},
    {.665, -.248, .95},
    {.63, -.327, .94},
    {.558, -.353, .88},
    {.516, -.306, .76},
    {.477, -.238, .54},
    {.35, -.186, .32},
    {.11, -.335, .19},
}};
} // namespace

int World::Cell(double v) const {
    if (std::abs(v) < 3.32)
        return int(v / Spacing + Grid::Side / 2);
    const auto it = std::upper_bound(axis.begin(), axis.end(), v);
    return std::clamp(int(it - axis.begin()) - 1, 0, Grid::Side - 2);
}

double World::WaterHeight(double x, double z) const {
    const int i = Cell(x), j = Cell(z + 1.47);
    const double u = std::clamp((x - axis[i]) / (axis[i + 1] - axis[i]), 0., 1.);
    const double v = std::clamp((z + 1.47 - axis[j]) / (axis[j + 1] - axis[j]), 0., 1.);
    const int k = j * Grid::Side + i;
    const auto& vs = water.v;
    const double right = vs[k + 1].position.y, far = vs[k + Grid::Side].position.y;
    if (u + v <= 1.) {
        const double base = vs[k].position.y;
        return base + u * (right - base) + v * (far - base);
    }
    const double base = vs[k + Grid::Side + 1].position.y;
    return base + (1. - u) * (far - base) + (1. - v) * (right - base);
}

std::span<const Vertex3D> World::BreakerVertices() const {
    return ocean ? std::span<const Vertex3D>(breaker.v) : std::span<const Vertex3D>{};
}

void World::BuildBreaker() {
    constexpr int n = Grid::Side;
    std::array<Crest, n> raw{};
    const int start = Cell(1.47 - 4.88), end = Cell(1.47 - .49);
    for (int i = 0; i < n; ++i) {
        const double x = axis[i];
        double sum = 0, center = 0, peak = 0;
        for (int j = start; j < end; ++j) {
            const int k = j * n + i;
            const auto& p = water.v[k].position;
            const auto& wave = waveGrid[k];
            const double drop = p.y - water.v[k + 10 * n].position.y;
            const double reach = Ramp(-4.88, -3.94, p.z) * (1 - Ramp(-1.14, -.49, p.z));
            const double energy = reach * Ramp(.12, .39, p.y) * Ramp(.072, .38, drop) *
                                  (.28 + .44 * wave.foam + .46 * wave.spray);
            const double w = energy * energy * energy;
            center += p.z * w;
            sum += w;
            peak = std::max(peak, energy);
        }
        raw[i] = {sum > 1.e-9 ? center / sum : -2.5, peak * (1 - Ramp(3.6, 4.7, std::abs(x)))};
    }

    breaker.v.resize(n * profile.size());
    for (int i = 0; i < n; ++i) {
        double sum = 0, position = 0, weights = 0;
        for (int j = std::max(0, i - 5); j <= std::min(n - 1, i + 5); ++j) {
            const double w = 6. - std::abs(i - j);
            sum += w * raw[j].energy;
            position += w * raw[j].energy * raw[j].z;
            weights += w;
        }
        const double x = axis[i];
        const double z = sum > .0001 ? position / sum : -2.5;
        const double top = WaterHeight(x, z);
        const double drop = top - WaterHeight(x, z + .42);
        const double packet = .58 * std::sin(3.73 * x - time * 3.47 + .88 * z) +
                              .24 * std::sin(6.1 * x + 6.2 * time) +
                              .18 * std::sin(14.5 * x - 7.3 * time);
        const double active = Ramp(.12, .71, sum / weights + packet * .28) * Ramp(.135, .41, drop);
        if (active <= .001) {
            for (size_t j = 0; j < profile.size(); ++j)
                breaker.v[j * n + i] = {{x, top - .065, z}, Up, {}, {1, 1, 1, 1}};
            continue;
        }
        const double length = std::clamp(drop, .09, .55) * (.70 + .23 * packet);
        const double ripple = .56 * std::sin(8.7 * x - 6.3 * time) +
                              .28 * std::sin(23 * x + 8 * time) +
                              .16 * std::sin(39 * x - 11 * time);
        for (size_t j = 0; j < profile.size(); ++j) {
            auto& v = breaker.v[j * n + i];
            const auto& p = profile[j];
            const double torn = std::sin(39.5 * x + 12.6 * time + .62 * double(j) + 2.48 * ripple);
            const double reach = length * (.79 + .26 * ripple);
            const double along = z + p.distance * reach + .019 * active * torn * p.foam;
            const double base = WaterHeight(x, along);
            const double lip = top + length * (p.elevation + (.13 * ripple + .087 * torn) * p.foam);
            const double y = j == 0 || j + 1 == profile.size()
                                 ? base - .038
                                 : std::lerp(base - .038, lip, active);
            const double foam =
                p.foam * std::clamp(.82 + .17 * ripple + .23 * torn, .3, 1.) * active;
            v.position = {x, y, along};
            v.texCoords = {.033 * foam, .1 + .028 * double(j)};
            v.color = {1, 1.21f, 1.06f, float(1 - foam)};
        }
    }
    breaker.Normals(*jobs);
}

namespace {
double Seed(uint32 id) {
    id ^= id >> 16u;
    id *= 0x7feb352du;
    id ^= id >> 15u;
    id *= 0x846ca68bu;
    return double(id ^ (id >> 16u)) / 4294967296.;
}
} // namespace

size_t World::ImpactDrops() const {
    return impactDrops;
}

void World::InitSpray() {
    const auto jets = [&](const Pebble& rock) {
        if (rock.p.z > -.5 || rock.p.z < -15 || rock.scale < .42)
            return;
        const bool offshore = rock.p.z < -6;
        const int count = offshore ? 46 : 174;
        const auto seed = uint32(sources.size());
        for (int i = 0; i < count; ++i) {
            const double theta = (Seed(seed + i) - .5) * (offshore ? 3.4 : 2.96);
            const double reach = rock.scale * (.65 + .31 * Seed(seed + i + 469));
            const double x = rock.p.x + std::sin(theta) * reach;
            const double z = rock.p.z + (offshore ? 1. : -1.) * std::cos(theta) * reach;
            sources.push_back(
                {x, z, .94 * Seed(seed + i + 5212), std::min(1.42, .55 + .64 * rock.scale)});
        }
    };
    for (const auto& b : pebbles)
        jets(b);
    for (const auto& b : reef)
        jets(b);
}

void World::UpdateSpray() {
    splashDrops.clear();
    seaMist.clear();
    impactDrops = 0;
    for (uint32 i = 0; i < sources.size(); ++i) {
        auto& source = sources[i];
        const bool impact = source.obstacle > 0;
        const auto x = source.x, z = source.z;
        const double life = impact ? .94 : .51;
        const double epoch = std::floor((time + source.offset) / life);
        const double birth = epoch * life - source.offset;
        const double age = time - birth;
        if (source.birth != birth) {
            source.birth = birth;
            auto wave = swell.Sample(x, -z, birth).value();
            source.impulse = 0;
            if (impact || wave.spray >= .135) {
                const auto site = SampleSite(x, z);
                wave.height = WaveLevel(site, PhaseAt(birth), &wave, z);
                if (impact) {
                    constexpr double dt = .085;
                    auto earlier = swell.Sample(x, -z, birth - dt).value();
                    const double old = WaveLevel(site, PhaseAt(birth - dt), &earlier, z);
                    const double rise = (wave.height - old) / dt;
                    source.impulse =
                        source.obstacle * Ramp(.22, 1.04, rise) * Ramp(-.28, .06, wave.height);
                } else {
                    source.impulse = std::sqrt(wave.spray);
                }
            }
            source.launch = wave;
        }
        const auto& wave = source.launch;
        const double strength = source.impulse;
        if (strength < .12)
            continue;
        const auto seed = i + uint32(epoch) * 9293u;
        const auto forward = impact ? .36 + 1.25 * Seed(seed + 321) : wave.speed * .89;
        const auto drift = impact ? 3.4 * (Seed(seed + 138) - .51) : .95 - Seed(seed + 321);
        const auto launch =
            impact ? 2.68 + 2.33 * Seed(seed + 215) : 1.02 + 2.21 * Seed(seed + 313);
        const double v = std::min(5.4, launch * strength);
        const Vec3 p{x + age * (drift + .46 * age), wave.height + .012 + age * (v - 4.905 * age),
                     z + age * forward};
        const double clearance = p.y - WaterHeight(p.x, p.z);
        if (clearance < 0 || (impact && p.y < Base(p.x, p.z)))
            continue;
        const double tail = 1 - Ramp(.70, 1., age / life);
        const double visibility = Ramp(.0, .047, clearance) * tail;
        if (visibility < .02)
            continue;
        if (impact)
            ++impactDrops;
        if (i % 5 != 0 || impact) {
            const double r = (.0011 + .0042 * Seed(seed + 51)) * (impact ? 1.34 : 1.);
            splashDrops.push_back({p, r * std::sqrt(visibility), 1});
        }
        if (i % 5 == 0 || (impact && i % 2 == 1)) {
            const double r = (.043 + (impact ? .41 : .31) * age) * (.64 + .72 * Seed(seed + 20));
            const double alpha =
                visibility * (impact ? .28 : .205) * strength * std::exp(-3.4 * age);
            seaMist.push_back({p, r, alpha});
        }
    }
    for (int i = 1; i < Grid::Side - 1; ++i) {
        const auto& edge = breaker.v[9 * Grid::Side + i];
        const double air = 1 - edge.color.w;
        if (air < .18)
            continue;
        for (uint32 j = 0; j < 3; ++j) {
            const uint32 key = 5 * i + j;
            const double phase = 15 * time + 65 * Seed(key);
            const double w = .019 + .029 * Seed(key + 627);
            const Vec3 pos = edge.position + Vec3{.013 * std::cos(phase), .049 * std::sin(phase),
                                                  .022 + .024 * std::cos(.73 * phase)};
            seaMist.push_back({pos, w * (1 + air), air * .27});
        }
    }
}

void World::DrawSurf(Renderer3D::Context& renderer, const PerspectiveCamera& camera) {
    Material3D spray;
    spray.alphaMode = MaterialAlphaMode::Opaque;
    spray.gpuInstancing = true;
    spray.albedoColor = {.72f, .88f, .92f, 1};
    spray.roughness = .24f;
    spray.emissive = lowSun ? Vec3{.38, .28, .21} : Vec3{.58, .65, .7};
    for (const auto& drop : splashDrops) {
        const double r = drop.radius;
        renderer.DrawMesh(particle, Mat4::Translate(drop.point) * Mat4::Scale({r, 1.4 * r, r}),
                          spray);
    }
    if (seaMist.empty())
        return;
    const auto dir = (camera.GetTarget() - camera.GetPosition()).Normalized();
    const auto& m = camera.GetViewMatrix().elements;
    const Vec3 right{m[0], m[4], m[8]}, up{m[1], m[5], m[9]};
    size_t k = 0;
    for (const auto& patch : seaMist) {
        if (k + 4 > mistVertices.size())
            throw std::runtime_error("물안개 메시 용량 초과");
        for (int j = 0; j < 4; ++j) {
            auto& v = mistVertices[k++];
            v.position =
                patch.point +
                (right * (j == 1 || j == 2 ? 1. : -1.) + up * (j < 2 ? -.84 : .84)) * patch.radius;
            v.normal = dir * -1.;
            v.color = {.87f, .95f, 1, float(patch.opacity)};
        }
    }
    for (; k < mistVertices.size(); ++k)
        mistVertices[k].position = {};
    if (!mistMesh.UpdateVertices(mistVertices))
        throw std::runtime_error("물안개 메시 갱신 실패");
    Material3D mist;
    mist.alphaMode = MaterialAlphaMode::Blend;
    mist.emissive = lowSun ? Vec3{.26, .235, .215} : Vec3{.95, 1.03, 1.1};
    renderer.DrawMesh(mistMesh, Mat4::Identity(), mist, &aerosol);
}
} // namespace Cove
