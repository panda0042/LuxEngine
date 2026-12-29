#include "Cove.hpp"
#include <algorithm>
#include <numbers>
#include <stdexcept>

namespace Cove {
namespace {
double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3. - 2. * x);
}

Vec3 mix(Vec3 a, Vec3 b, double t) {
    return a + (b - a) * smooth(t);
}

double hash(int n) {
    auto s = std::sin(73.17 * n + 3.1) * 25999.;
    return s - std::floor(s);
}
} // namespace

double World::Base(double x, double z) {
    const double sand = .006 * std::sin(8 * x + 4 * z) * std::sin(5 * z - 2 * x) +
                        .009 * std::cos(3.5 * x + 1.9 * z);
    return .112 * z + .02 * std::sin(x * 1.5 + z * .54) + sand -
           smooth(-z / 5) * (.47 + .063 * std::sin(5. * x + 1.8 * z) + .04 * std::cos(4 * z) +
                             .022 * std::sin(13 * z + 3 * std::sin(x * 2)));
}

double World::Bed(double x, double z) const {
    return Base(x, z) + bed.Height(x, z);
}

World::Site World::SampleSite(double x, double z) {
    constexpr double halfPi = std::numbers::pi / 2;
    const double offshore = smooth((-z - .12) / 4);
    const double chop = .28 + .72 * smooth((.68 - z) / 1.8);
    Site site{{}, Base(x, z)};
    auto add = [&](int i, double amplitude, double phase) {
        site.waves[2 * i] = amplitude * std::sin(phase);
        site.waves[2 * i + 1] = amplitude * std::cos(phase);
    };
    add(0, .078 * (1 - offshore), halfPi - .35 * x + .17 * std::sin(2 * x));
    add(1, .038 * (1 - offshore), .65 * x);
    add(2, .025 * chop, z * 4.3 + .67 * x + .4 * std::sin(x * 1.8));
    add(3, .011 * chop, 8 * z - 2 * x);
    add(4, .009 * chop, halfPi + 10 * x + 4.5 * z);
    add(5, .006 * chop, halfPi + 13 * z + 8 * x);
    add(6, .081 * offshore, 1.1 * z - .17 * x);
    add(7, .042 * offshore, 2.4 * z + .89 * x);
    const double near = smooth((.4 - z) / 1.8) * (1 - smooth((-z - 4) / 2));
    add(8, .012 * near, halfPi + 11.2 * z + 5.7 * x);
    add(9, .007 * near, halfPi + 19.1 * z - 7.1 * x);
    add(10, .24, 1.03 * x + .24 * z + .33 * std::sin(2.2 * x));
    add(11, .052 * chop, 1.94 * x + 2.43 * z + .65 * std::cos(.81 * x - .41 * z));
    add(12, .018 * chop, 4.41 * z - 4.95 * x + .35 * std::sin(3.3 * z + 1.7 * x));
    return site;
}

World::WavePhase World::PhaseAt(double seconds) {
    WavePhase phase;
    constexpr std::array frequency{1.47, 2.2,  -3.4, -4.6, 3.6,   -5.,  -1.7,
                                   -2.6, -5.5, -6.2, -.79, -4.61, -7.43};
    for (size_t i = 0; i < frequency.size(); ++i) {
        phase[2 * i] = std::cos(frequency[i] * seconds);
        phase[2 * i + 1] = std::sin(frequency[i] * seconds);
    }
    return phase;
}

void World::SetWaveTime() {
    oscillation = PhaseAt(time);
}

double World::WaveLevel(const Site& site, const WavePhase& phase, const BeachWave* wave, double z) {
    double level = 0;
    for (size_t i = 0; i < 16; ++i)
        level += site.waves[i] * phase[i];
    if (wave) {
        const double offshore = smooth((-z - 9.) / 52.);
        double ripple = 0;
        for (size_t i = 16; i < 20; ++i)
            ripple += site.waves[i] * phase[i];
        const double group = site.waves[20] * phase[20] + site.waves[21] * phase[21];
        double crossSwell = 0;
        for (size_t i = 22; i < site.waves.size(); ++i)
            crossSwell += site.waves[i] * phase[i];
        level = (wave->height * (1 + group) + crossSwell + ripple +
                 level * (.31 + .52 * smooth(-z / 4))) *
                (1 - .91 * offshore);
    }
    return level;
}

double World::Surface(const Site& site, double x, double z, const BeachWave* cached) const {
    BeachWave sample;
    if (ocean && !cached) {
        sample = swell.Sample(x, -z, time).value();
        cached = &sample;
    }
    double level = WaveLevel(site, oscillation, cached, z);
    const double age = time - entry.time;
    if (age >= 0 && age < 3.4) {
        const double dx = x - entry.position.x, dz = z - entry.position.z;
        const double d = std::sqrt(dx * dx + dz * dz) - age * 1.49;
        if (std::abs(d) < 1.8)
            level += std::min(.078, entry.speed * .012) * std::exp(-age * 1.35 - 8 * d * d) *
                     std::cos(21 * d);
    }
    return level;
}

double World::Sea(double x, double z) const {
    return Surface(SampleSite(x, z), x, z);
}

void World::Reset() {
    if (!bed.Configure(321, 321, .03125))
        throw std::runtime_error("모래 격자 초기화 실패");
    if (!particles.Configure(8192, 37823))
        throw std::runtime_error("낱알 버퍼 초기화 실패");
    grainTime = -1;
    activePages = 0;
    clodVisible = false;
    fractureSite.reset();
    ocean = false;
    suspendedVolume = 0;
    time = 0;
    lastWash = 0;
    tilt = 0;
    rock = {0, .74, .32};
    velocity = {};
    held = true;
    dragging = false;
    onFloor = false;
    submerged = false;
    filmTime = terrainTime = waveTime = evaluatedTime = -1;
    deformed = false;
    film.Reset();
    std::fill(contacts.begin(), contacts.end(), ShoreContact{});
    impacts = 0;
    cloud = -10;
    entry = {};
    dug = 0;
    droplets.clear();
    seaMist.clear();
    splashDrops.clear();
    impactDrops = 0;
    SetWaveTime();
    UpdateFilm();
}

void World::Splash(Vec3 position, double speed) {
    entry = {position, time, speed};
    ++impacts;
    droplets.clear();
    for (int i = 0; i < 340; i++) {
        double a = 6.283185 * hash(i + 179), s = .07 + 1.55 * hash(i + 73);
        auto direction = Vec3{std::sin(a), 0, std::cos(a)};
        auto p = position + direction * (.027 + .096 * hash(i + 422));
        auto v =
            direction * s + Up * ((.29 + hash(i + 33) * .78) * std::clamp(speed * .77, 1., 4.6));
        droplets.push_back({p, v, .0025 + .008 * hash(i + 79)});
    }
}

void World::ContactSand(Vec3 p, double amount) {
    const double depth = std::clamp(amount, .004, .162);
    auto d = p - lastDrag;
    const int steps = dragging ? std::clamp(int(std::ceil(std::hypot(d.x, d.z) / .036)), 1, 24) : 1;
    for (int i = 1; i <= steps; i++) {
        const auto at = dragging ? lastDrag + d * (double(i) / steps) : p;
        const double distance = dragging ? std::hypot(d.x, d.z) / steps : 0.;
        const bool strike = !dragging && i == 1;
        const uint32 count = strike ? uint32(std::clamp(depth * 42000., 320., 5200.))
                                    : uint32(std::min(124., distance * 3100.));
        double lifted = 0;
        if (!bed.PressAndLift(at.x, at.z, .224, depth, count * 1.1e-9, lifted))
            continue;
        deformed = true;
        dug = std::max(dug, -bed.Height(at.x, at.z));
        if (lifted > 0) {
            const double h = Base(at.x, at.z);
            const double wetness = .16 + .79 * smooth((Sea(at.x, at.z) - h + .24) / .28);
            const double speed = strike ? .60 + 10 * depth : .37 + 2.6 * depth;
            SandBurst burst{{at.x, h + .026, at.z}, .226, speed, wetness, count};
            if (dragging)
                burst.velocity = Vec3{d.x, 0, d.z} * (11. / steps);
            const double emitted = particles.Emit(burst, lifted);
            suspendedVolume += emitted;
            if (!bed.Deposit(at.x, at.z, lifted - emitted))
                throw std::runtime_error("모래 부피 반환 실패");
        }
    }
    lastDrag = p;
    dragging = true;
    if (p.y < Sea(p.x, p.z) - .14 && time - cloud > .9) {
        cloud = time;
        sediment = {p.x, Bed(p.x, p.z), p.z};
    }
}

void World::Hold(Vec3 target, double dt, bool pressing) {
    if (!held)
        dragging = false;
    held = true;
    onFloor = false;
    const auto prev = rock;
    const auto base = Base(target.x, target.z);
    const double push = base + Radius - target.y;
    rock = target;
    if (pressing && push > 0 && rock.z >= -5. && rock.z <= 5.) {
        ContactSand(rock, push);
        rock.y = std::max(target.y, Bed(rock.x, rock.z) + Radius * .81);
    } else
        dragging = false;
    if (pressing && push > -.14 && rock.y < Sea(rock.x, rock.z) - .2 && time - cloud > 1.85) {
        cloud = time;
        sediment = {rock.x, Bed(rock.x, rock.z), rock.z};
    }
    rock.y = std::max(rock.y, Bed(rock.x, rock.z) + Radius * .76);
    const double sea = Sea(rock.x, rock.z);
    if (!submerged && rock.y - Radius < sea && prev.y - Radius >= sea && prev.y - rock.y > dt * .6)
        Splash({rock.x, sea, rock.z}, std::min(6., (prev.y - rock.y) / dt));
    submerged = rock.y - Radius < sea;
    velocity = (rock - prev) * (1. / dt);
    tilt += dt * .35;
}

void World::Throw(Vec3 v) {
    if (!held)
        return;
    held = false;
    velocity = v;
    dragging = false;
    onFloor = false;
}

void World::Step(double dt) {
    time += dt;
    SetWaveTime();
    if (time - lastWash > .05) {
        if (deformed) {
            const double front = Sea(0, 0) / .112;
            bed.Wash(front - .5, .9, .021);
        }
        lastWash = time;
    }
    if (!held)
        MoveRock(dt);
    UpdateFilm();
    StepGrains(dt);
}

void World::MoveRock(double dt) {
    const int substeps = std::max(1, int(std::ceil(dt * 180)));
    const double h = dt / substeps;
    for (int i = 0; i < substeps; i++) {
        const double oldSea = Sea(rock.x, rock.z);
        const double immersion = std::clamp(.5 + (oldSea - rock.y) / (2 * Radius), 0., 1.);
        const double fraction = immersion * immersion * (3. - 2. * immersion);
        velocity.y -= 9.81 * (1. - .44 * fraction) * h;
        velocity =
            velocity * std::exp(-fraction * (1.42 + .41 * std::sqrt(velocity.Dot(velocity))) * h);
        rock += velocity * h;
        const double sea = Sea(rock.x, rock.z);
        if (!submerged && rock.y - Radius < sea && velocity.y < -.55)
            Splash({rock.x, sea, rock.z}, -velocity.y);
        submerged = rock.y - Radius < sea;
        const auto ground = Bed(rock.x, rock.z);
        if (rock.y < ground + Radius * .86) {
            if (!onFloor)
                ContactSand(rock, std::clamp(-velocity.y * .032, .028, .158));
            rock.y = Bed(rock.x, rock.z) + Radius * .86;
            velocity.y = std::max(0., -velocity.y * .085 - .12);
            velocity.x *= std::exp(-h * 17.);
            velocity.z *= std::exp(-h * 17.);
            onFloor = true;
        } else if (rock.y > ground + Radius * .86 + .008)
            onFloor = false;
        tilt += h * (std::hypot(velocity.x, velocity.z) / Radius + std::abs(velocity.y));
    }
}

void World::Direct(double t, double dt) {
    if (ocean) {
        Step(dt);
        return;
    }
    if (!held)
        pickup = rock;
    if (t < 1.65)
        Hold(mix({.28, .88, .34}, {-.14, .85, .36}, t / 1.65), dt, false);
    else if (t < 2.7)
        Throw({-.28, -.6, 0});
    else if (t < 5.4)
        Hold(mix(pickup, {1.1, .74, 1.15}, (t - 2.7) / 1.75), dt, false);
    else if (t < 6.8)
        Throw({.1, -1.8, .21});
    else if (t < 10.1)
        Hold(mix(pickup, {.31, .85, .67}, (t - 6.8) / 1.8), dt, false);
    else if (t < 11.3)
        Throw({0, -1.2, 0});
    else if (t < 12.6)
        Hold(mix(pickup, {-.86, .25, 2.35}, (t - 11.3) / 1.3), dt, false);
    else if (t < 15.3) {
        auto p = mix({-.86, 0, 2.35}, {.24, 0, .19}, (t - 12.6) / 2.7);
        p.x += .105 * std::sin((t - 12.6) * 2.327);
        p.y = Base(p.x, p.z) + .046;
        Hold(p, dt, true);
    } else if (t < 17.15)
        Hold(mix({.24, .04, .19}, {.27, 1.04, .03}, (t - 15.3) / 1.55), dt, false);
    else if (t < 19.75)
        Throw({.76, 1.0, -5.1});
    else if (t < 21.6)
        Hold(mix(pickup, {.47, .86, .38}, (t - 19.75) / 1.36), dt, false);
    else if (t < 28.4)
        Throw({-.83, 1.18, -5.82});
    else if (t < 30.5)
        Hold(mix(pickup, {-.18, -1.04, -4.62}, (t - 28.4) / 2.0), dt, true);
    else if (t < 32.3)
        Hold(mix({-.18, -1.04, -4.62}, {.36, -.56, -4.65}, (t - 30.5) / 1.52), dt, false);
    else
        Throw({-.34, .04, -.96});
    Step(dt);
}

View FieldView(double seconds) {
    const double x = -.15 + .125 * std::sin(.7 * seconds);
    return {{x - .17, .858, 1.412}, {x, .083, .786}, 28};
}

View OceanView(double seconds) {
    const double travel = 2 * std::numbers::pi * seconds / 16.;
    const double shift = std::cos(travel);
    return {{-1.4 + .92 * shift, 1.21 + .42 * shift, 1.51 + .61 * std::sin(travel)},
            {.46 + .45 * shift, .14 + .12 * std::sin(travel), -2.45},
            60};
}

View ReefView(double seconds) {
    const double phase = 2 * std::numbers::pi * seconds / 18.;
    return {{.12 + .38 * std::sin(phase), .67 + .19 * std::cos(phase), .38 + .25 * std::cos(phase)},
            {2.42, .26, -2.44},
            53};
}

View Tour(double t) {
    struct Key {
        double t;
        Vec3 eye, aim;
        double fov;
    };

    static constexpr Key keys[]{{0, {-1.29, 1.71, 1.54}, {.28, .83, .34}, 58},
                                {1.95, {-1.28, 1.58, 1.6}, {-.19, .21, .39}, 57},
                                {3.4, {-1.03, 1.5, 1.85}, {.17, .23, .67}, 56},
                                {6.5, {-.35, 1.52, 2.1}, {.8, .38, .85}, 58},
                                {8.3, {-.32, 1.69, 2.22}, {.69, .16, .76}, 58},
                                {10.9, {-1., 1.6, 2.25}, {.36, .18, .7}, 57},
                                {12.6, {-1.97, 1.45, 3.13}, {-.84, .22, 2.04}, 61},
                                {15.35, {-.77, 1.69, 2.58}, {.05, .05, .64}, 60},
                                {16.98, {-.21, 1.64, 1.84}, {.27, .84, -.08}, 58},
                                {17.85, {-.19, 1.58, 1.66}, {.75, .18, -3.22}, 55},
                                {19.1, {-.12, 1.46, 1.7}, {.6, .0, -2.77}, 55},
                                {20.45, {-.44, 1.62, 2.48}, {.57, .25, .94}, 62},
                                {21.5, {-.71, 1.51, 2.1}, {.53, .74, .32}, 61},
                                {22.6, {-.77, 1.65, 1.46}, {.12, .07, -2.96}, 60},
                                {24.5, {-.53, 1.17, -.32}, {-.2, .0, -3.8}, 61},
                                {26.4, {-.51, .27, -2.75}, {-.09, -.57, -4.4}, 65},
                                {27.7, {-.72, -.42, -3.3}, {-.2, -.64, -4.91}, 64},
                                {29.7, {-.61, -.47, -3.68}, {-.18, -.9, -4.52}, 65},
                                {31.8, {-.35, -.45, -3.64}, {.23, -.61, -4.64}, 64},
                                {33.7, {-.26, -.5, -4.04}, {.08, -.77, -5.47}, 63},
                                {35.05, {-.3, -.42, -4.7}, {-.31, .42, -6.2}, 65},
                                {36.62, {-.4, .27, -5.1}, {-2.34, .87, -7.82}, 61},
                                {38.8, {-.36, .52, -5.5}, {-2.93, 1.04, -8.61}, 59}};
    for (size_t i = 1; i < std::size(keys); i++) {
        auto& b = keys[i];
        auto& a = keys[i - 1];
        if (t > b.t)
            continue;
        double u = (t - a.t) / (b.t - a.t);
        return {mix(a.eye, b.eye, u), mix(a.aim, b.aim, u), std::lerp(a.fov, b.fov, smooth(u))};
    }
    return {keys[0].eye, keys[0].aim, 58};
}
} // namespace Cove
