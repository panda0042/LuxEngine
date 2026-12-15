#include "Coast.hpp"
#include <LuxEngine/LuxEngine.hpp>
#include <algorithm>
#include <memory>
#include <numbers>
#include <stdexcept>

namespace Haeundae {
namespace {
double Ease(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}

Vec3 Mix(Vec3 a, Vec3 b, double t) {
    return a + (b - a) * t;
}
} // namespace

double IslandHeight(double x, double z) {
    const double u = (x - 212.) / 235., v = (z - 919.) / 177.;
    const double r = u * u + v * v;
    const double hill =
        55. * (1. - r) + std::sin(x * .08 + z * .03) * 2.6 + std::sin(z * .11) * 1.9 - x * .016;
    const double ramp = 91. + .83 * (z - 744.) + 11. * std::sin(z * .084);
    const double neck =
        std::clamp(3.8 + .021 * (z - 744.) - .16 * std::max(0., x - ramp + 22.), -14., 7.);
    const double fade = Ease((z - 731.) / 13.) * (1. - Ease((z - 860.) / 90.));
    return std::max(std::lerp(-14., neck, fade), hill);
}

double Distance(Vec3 a, Vec3 b) {
    return std::sqrt((a - b).Dot(a - b));
}

Vec2 SandCoordinates(Vec3 p, double z0) {
    const double z = p.z;
    const double u = p.x + .085 * std::sin(.7 * p.x + z * .13);
    const double v = z + .135 * std::sin(z * .39 + .31 * p.x);
    return {u / SandTile, v / SandTile - std::floor(z0 / SandTile)};
}

Vec3 SwashPoint(double d, double z) {
    if (!(std::abs(d) <= 9 && std::abs(z) <= 744))
        throw std::out_of_range("point outside detailed swash mesh");
    const double z0 = std::floor(z * 2.) * .5;
    const double d0 = std::floor(d / .375) * .375;
    const double t = (z - z0) * 2., u = (d - d0) / .375;
    const Vec3 b = BeachPoint(d0, z0 + .5), c = BeachPoint(d0 + .375, z0);
    if (u + t <= 1.)
        return BeachPoint(d0, z0) * (1. - u - t) + c * u + b * t;
    return BeachPoint(d0 + .375, z0 + .5) * (u + t - 1.) + b * (1. - u) + c * (1. - t);
}

double Width(double z) {
    return 60. + 7.8 * std::cos(z * .0078) + 5.4 * std::sin(z * .016 - .2) -
           2.8 * std::cos(z * .022);
}

double Bed(double x, double z) {
    const double d = Beach.ShoreX(z) - x;
    if (d < 0)
        return -std::min(18., -d * (.078 + .009 * std::sin(z * .037)) + .00093 * d * d) +
               Ease(-d / 12.) * (.16 * std::sin(z * .11 + d * .61) + .12 * std::cos(z * .34 + d));
    const double width = Width(z);
    if (d >= width)
        return 3.85;
    const double swash = std::min(d, 14.) * (.084 + .006 * std::sin(z * .22));
    const double berm =
        1. + .21 * std::sin(.042 * z + d * .23) + .12 * std::cos(d * .76 + z * .072);
    const double rises = Ease((d - 2.) / 18.) * berm;
    const double ridges =
        std::sin(1.19 * d + z * .064 + std::sin(z * .32)) + .36 * std::cos(z * 1.5 + d * .78);
    const double h = swash + rises + std::max(d - 14., 0.) * .037 + .032 * Ease(d / 7.) * ridges;
    return std::lerp(h, 3.85, Ease((d - width + 8.) / 8.));
}

Vec3 BeachPoint(double d, double z, double h) {
    const double x = Beach.ShoreX(z) + d;
    return {x, Bed(x, z) + h, z};
}

OceanSpectrumSettings Spectrum() {
    OceanSpectrumSettings settings;
    settings.resolution = 256;
    settings.patchLength = Patch;
    settings.windDirection = {-.96, -.28};
    settings.windSpeed = 6.7;
    settings.spectrumAmplitude = .000064;
    settings.choppiness = 1.14;
    settings.foamThreshold = .938;
    settings.foamSoftness = .115;
    settings.foamHalfLifeSeconds = 1.3;
    settings.seed = 12916;
    settings.swells = {{{2, 1, .157, 1.94}, {5, -1, .092, .67}, {8, 3, .043, 2.2}}};
    return settings;
}

View CameraAt(Shot shot, double seconds) {
    const double t = seconds;
    switch (shot) {
    case Shot::East:
        return {BeachPoint(-4.9, 268. - 3.6 * t, 2.81), {23., 56., -336.}, 53.};
    case Shot::Aerial:
        return {{919. + 2. * t, 383., 629. - 18. * t}, {-55, 71, -49}, 55.};
    case Shot::West:
        return {BeachPoint(-4.3, -126 + 2.7 * t, 2.1), {40., 19., 432.}, 47.};
    case Shot::Surf:
        return {{.52, 1.085, 5.2 + .36 * t}, {6.2, .25, 15.}, 52.};
    case Shot::Sand:
        return {BeachPoint(-8.326, 123.012 - t * .003, .035),
                BeachPoint(-8.294, 122.978 - t * .003), 42.};
    case Shot::Marina:
        return {{357., 42., -635. + 6. * t}, {60., 38., 880.}, 36.};
    case Shot::Promenade:
        return {BeachPoint(-35., 7. - .96 * t, 1.65), BeachPoint(-4., -6., 1.6), 56.};
    case Shot::Shore:
        return {BeachPoint(-3.46, -80. + .035 * t, .38), BeachPoint(1.36, -76. + .035 * t, .31),
                47.};
    case Shot::Offshore:
        return {{165. - 4. * t, 8.5, 341. - 6. * t}, {-18., 85., -392.}, 50.};
    default:
        throw std::invalid_argument("Invalid beach camera");
    }
}

View Tour(double seconds) {
    const auto phase = std::clamp(seconds / 24., 0., 1.);
    const auto along = std::lerp(540., -276., phase);
    const double high = 1. - Ease(phase / .61);
    const double d = 178. * high * high + 3.6 - 8.1 * Ease((phase - .48) / .42);
    const double y = 126. * high * high + 2.4 + 10. * Ease((phase - .75) / .25);
    const Vec3 eye{Beach.ShoreX(along) + d, y, along};
    return {eye, Mix({-14., 25., -425.}, {34., 54., -800.}, phase), 52. + 5. * high};
}

void Tide::Initialize(double startTime) {
    if (ready_ || !std::isfinite(startTime) || startTime < 0 || !ocean_.Initialize(Spectrum()) ||
        !ocean_.Update(startTime))
        throw std::runtime_error("Invalid ocean initialization");
    time_ = lastFft_ = startTime;
    auto bed = std::make_shared<TriangleMeshCollider3DData>();
    constexpr uint32 nx = 57, nz = 373;
    for (uint32 j = 0; j < nz; ++j)
        for (uint32 i = 0; i < nx; ++i) {
            bed->vertices.push_back(BeachPoint(-66. + i * 3., j * 4. - 744.));
            if (j + 1 < nz && i + 1 < nx) {
                const auto a = j * nx + i, b = a + nx;
                bed->indices.insert(bed->indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    auto shore = scene_.CreateEntity("Haeundae foreshore");
    shore.AddComponent<Rigidbody3DComponent>().type = BodyType::Static;
    shore.AddComponent<TriangleMeshCollider3DComponent>().mesh = bed;
    for (int i = 0; i < BuoyCount; ++i) {
        const double z = (i - BuoyCount / 2) * 43.;
        auto& buoy = bodies_[i];
        buoy = scene_.CreateEntity("Swimming boundary");
        anchors_[i] = {Beach.ShoreX(z) + 42. + 4.5 * std::sin(.028 * z), 0, z};
        auto& p = buoy.GetComponent<TransformComponent>().position;
        p = anchors_[i];
        p.y = WaterAt(p).displacement.y + .1;
        buoy.AddComponent<Rigidbody3DComponent>().mass = 30;
        buoy.AddComponent<BoxCollider3DComponent>().size = {.56, .53, .56};
    }
    scene_.OnUpdate(scene_.GetSettings().fixedStep);
    for (double z : {-615., -243., 2., 371., 660.}) {
        RaycastHit3D hit;
        const auto probe = BeachPoint(-2.5, z);
        if (!scene_.Raycast3D(probe + Vec3{0, 7, 0}, {0, -1, 0}, 12, hit) ||
            hit.entityId != shore.GetId())
            throw std::runtime_error("Foreshore collider unavailable");
        error_ = std::max(error_, std::abs(probe.y - hit.point.y));
    }
    if (error_ > .1)
        throw std::runtime_error("Foreshore collision mismatch");
    ready_ = true;
}

Vec3 Tide::FloatAt(int i) const {
    return bodies_.at(i).GetComponent<TransformComponent>().position;
}

OceanSample Tide::WaterAt(Vec3 p) const {
    const auto wave = ocean_.SampleAtSurface({p.x + Patch * .5, p.z + Patch * .5});
    if (!wave)
        throw std::runtime_error("Ocean query unavailable");
    auto result = *wave;
    if (std::abs(p.x - Beach.ShoreX(p.z)) < 21.) {
        auto crest = Beach.Sample({p.x, p.z}, time_, SurfHeight).value();
        crest = Beach.Sample({p.x - crest.displacement.x, p.z}, time_, SurfHeight).value();
        result.displacement += crest.displacement;
        result.velocity += crest.velocity;
        result.normal = (result.normal + crest.normal - Vec3{0, 1, 0}).Normalized();
        result.foam = std::max(result.foam, crest.foam);
    }
    return result;
}

bool Tide::Advance(double dt) {
    if (!ready_ || !(dt >= 0 && dt <= .25))
        return false;
    const double step = scene_.GetSettings().fixedStep;
    remainder_ += dt;
    while (remainder_ + 1.e-9 >= step) {
        time_ += step;
        remainder_ -= step;
        if (time_ >= lastFft_ + 1. / 30. - 1.e-8) {
            if (!ocean_.Update(float(time_)))
                throw std::runtime_error("Ocean FFT failed");
            lastFft_ = time_;
        }
        for (int i = 0; i < BuoyCount; ++i) {
            const auto& body = bodies_[i].GetComponent<Rigidbody3DComponent>();
            const auto p = FloatAt(i);
            auto wave = WaterAt(p);
            wave.velocity.y = std::clamp(wave.velocity.y, -2., 2.);
            auto kick = OceanBuoyancyImpulse(wave, p.y, body.velocity, body.mass, step,
                                             {.radius = .285, .fluidDensity = 1025., .drag = 5.});
            const auto tether = (anchors_[i] - p) * 2.85 - body.velocity * .87;
            kick += Vec3{tether.x, 0, tether.z} * (body.mass * step);
            if (!scene_.AddImpulse3D(bodies_[i].GetId(), kick))
                throw std::runtime_error("Jolt buoy impulse failed");
        }
        scene_.OnUpdate(step);
        ++updates_;
    }
    return true;
}
} // namespace Haeundae
